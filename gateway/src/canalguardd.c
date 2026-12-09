/*
 * canalguardd - CanalGuard flood-alert gateway for QNX 8.0.
 *
 * Sensor nodes send cg_telemetry_t packets to UDP port 5005. For every valid
 * packet the gateway decides the node's alert level and replies to the sender
 * with a cg_command_t.
 *
 * Threads, with the default real-time setup:
 *   cg-alert   SCHED_FIFO 50  Waits on a private QNX channel created with
 *                             _NTO_CHF_FIXED_PRIORITY for two kinds of pulses:
 *                             "packet" pulses from cg-rx and a 500 ms timer pulse
 *                             (timer_create) for the link check. Decides, sends the
 *                             command, records the latency. Never prints or waits
 *                             on file or terminal I/O.
 *   cg-rx      SCHED_FIFO 40  Blocks in recvfrom(), stamps each packet with
 *                             ClockCycles(), validates it (size, magic, version,
 *                             CRC-32, ranges) and hands it to cg-alert through a
 *                             lock-free ring buffer plus a pulse.
 *   cg-report  default (10)   Prints events and a latency summary every 10 s.
 *   cg-resmgr  client's       Serves /dev/canalguard (resmgr.c); each request runs
 *                             at the priority of the client that sent it.
 *   main       default (10)   Sets everything up, waits for SIGINT or SIGTERM,
 *                             prints the final summary.
 *
 * Latency is measured from the moment io-sock received the packet (SO_TIMESTAMP
 * on the monotonic clock, so time spent waiting in the socket buffer counts) to
 * sendto() returning in cg-alert. A decision slower than the deadline (default
 * 10 ms) is a miss.
 *
 *   canalguardd [-p port] [-d deadline_us] [-r dir] [-N] [-v]
 *     -r  resource manager directory (default /dev/canalguard)
 *     -N  no real-time priorities: every thread runs at the default priority
 *         (for comparison runs under load)
 *     -v  log every decision
 */
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/socket.h>
#include <sys/syspage.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include "canalguard_proto.h"
#include "cg_status.h"
#include "gateway_core.h"
#include "latency.h"
#include "resmgr.h"
#include "spsc_ring.h"

#define MAX_NODES           8
#define PRIO_ALERT          50
#define PRIO_RX             40
#define PULSE_PACKET        (_PULSE_CODE_MINAVAIL + 1)
#define PULSE_TICK          (_PULSE_CODE_MINAVAIL + 2)
#define TICK_MS             500
#define REPORT_EVERY_MS     10000
#define DEFAULT_DEADLINE_US 10000u

/* cg-rx -> cg-alert */
typedef struct {
    cg_telemetry_t t;
    uint64_t       rx_cycles; /* ClockCycles() when recvmsg() returned */
    uint32_t       queue_us;  /* io-sock received the packet -> recvmsg() returned (socket buffer wait) */
    uint32_t       addr;      /* sender, network byte order */
    uint16_t       port;      /* sender, network byte order */
    uint8_t        stamped;   /* queue_us comes from an io-sock arrival time */
} rx_item_t;

CG_DEFINE_RING(rx_ring, rx_item_t, 64)

/* cg-alert -> cg-report: things worth printing, queued so cg-alert never blocks on output */
enum { EV_NEW_NODE, EV_LEVEL, EV_OFFLINE, EV_ONLINE, EV_DECISION };

typedef struct {
    uint8_t  kind;
    uint8_t  node_id;
    uint8_t  from_level;
    uint8_t  to_level;
    uint8_t  source;
    float    distance_cm;
    uint32_t seq;
    uint32_t gap_ms;     /* EV_OFFLINE, EV_ONLINE: time since the previous packet */
    uint32_t latency_us;
    float    rise_cm_min;
    float    eta_merah_s; /* < 0: no clear rise yet */
    uint32_t addr;
    uint16_t port;
} event_t;

CG_DEFINE_RING(ev_ring, event_t, 256)

typedef struct {
    uint64_t packets;      /* valid packets handled */
    uint64_t stale;        /* duplicate or out-of-order packets */
    uint64_t replies;
    uint64_t send_errors;
    uint64_t table_full;   /* packets from a node beyond MAX_NODES */
    uint64_t stamped;      /* packets with an arrival time from io-sock */
    uint32_t max_queue_us; /* longest socket-buffer wait */
} alert_stats_t;

/* Written by cg-alert, read by cg-report and main. */
static struct {
    pthread_mutex_t lock; /* priority-inheritance mutex */
    cg_node_t       node[MAX_NODES];
    int             node_count;
    alert_stats_t   st;
    cg_lat_t        total;
    cg_lat_t        window;        /* since the last 10 s report */
    int             alert_curprio; /* cg-alert's effective priority while it handled a packet */
} S;

/* Written by cg-rx only. */
static _Atomic uint64_t g_bad[CG_ERR_RANGE + 1];
static _Atomic uint64_t g_rx_overflow, g_pulse_errors, g_recv_errors;
/* Written by cg-alert only. */
static _Atomic uint64_t g_ev_dropped;

static atomic_int g_stop;
static rx_ring_t  g_rx;
static ev_ring_t  g_ev;
static int        g_fd = -1, g_chid = -1, g_coid = -1;
static uint64_t   g_cps; /* ClockCycles() per second */
static uint32_t   g_deadline_us = DEFAULT_DEADLINE_US;
static int        g_no_rt, g_verbose;
static uint64_t   g_start_ms;

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static uint32_t add_sat(uint32_t a, uint32_t b)
{
    return a > UINT32_MAX - b ? UINT32_MAX : a + b;
}

static uint32_t cycles_to_us(uint64_t start, uint64_t end)
{
    if (end <= start)
        return 0;
    uint64_t d = end - start;
    if (d > UINT64_MAX / 1000000u)
        return UINT32_MAX;
    uint64_t us = d * 1000000u / g_cps;
    return us > UINT32_MAX ? UINT32_MAX : (uint32_t)us;
}

static const char *ip_str(uint32_t addr, char *buf, size_t len)
{
    struct in_addr a;
    a.s_addr = addr;
    return inet_ntop(AF_INET, &a, buf, (socklen_t)len) ? buf : "?";
}

/* ---- cg-alert --------------------------------------------------------- */

static void push_event(const event_t *e)
{
    if (!ev_ring_push(&g_ev, e))
        atomic_fetch_add_explicit(&g_ev_dropped, 1, memory_order_relaxed);
}

/* Caller holds S.lock. */
static cg_node_t *find_node(uint8_t id, int *created)
{
    *created = 0;
    for (int i = 0; i < S.node_count; i++)
        if (S.node[i].node_id == id)
            return &S.node[i];
    if (S.node_count == MAX_NODES)
        return NULL;
    cg_node_init(&S.node[S.node_count], id);
    *created = 1;
    return &S.node[S.node_count++];
}

static void handle_packet(const rx_item_t *it)
{
    static int prio_checked;
    int curprio = 0;
    if (!prio_checked) {
        /* Confirms the channel flag works: receiving a pulse from the priority-40
         * rx thread must not lower this thread below its own priority. */
        struct sched_param sp;
        if (SchedGet(0, 0, &sp) != -1)
            curprio = sp.sched_curpriority;
        prio_checked = 1;
    }

    uint64_t now = mono_ms();
    cg_command_t cmd;
    int created, came_back = 0;
    uint32_t gap_ms = 0;
    uint8_t before, after, source;
    float rise, eta;

    pthread_mutex_lock(&S.lock);
    if (curprio)
        S.alert_curprio = curprio;
    cg_node_t *n = find_node(it->t.node_id, &created);
    if (!n) {
        S.st.table_full++;
        pthread_mutex_unlock(&S.lock);
        return;
    }
    if (!created && !n->online) {
        came_back = 1;
        gap_ms = (uint32_t)(now - n->last_rx_ms);
    }
    before = n->level;
    if (!cg_node_on_telemetry(n, &it->t, now, &cmd))
        S.st.stale++;
    S.st.packets++;
    S.st.stamped += it->stamped;
    if (it->queue_us > S.st.max_queue_us)
        S.st.max_queue_us = it->queue_us;
    after = n->level;
    source = n->source;
    rise = n->rise_cm_min;
    eta = n->eta_merah_s;
    pthread_mutex_unlock(&S.lock);

    /* The deadline-critical part: finish the command and send it. Times count from the moment
     * io-sock received the packet, so waiting in the socket buffer counts too. */
    cmd.decision_us = add_sat(it->queue_us, cycles_to_us(it->rx_cycles, ClockCycles()));
    cg_command_seal(&cmd);
    struct sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = it->addr;
    to.sin_port = it->port;
    ssize_t sent = sendto(g_fd, &cmd, sizeof cmd, 0, (struct sockaddr *)&to, sizeof to);
    uint32_t latency = add_sat(it->queue_us, cycles_to_us(it->rx_cycles, ClockCycles()));

    pthread_mutex_lock(&S.lock);
    if (sent == (ssize_t)sizeof cmd)
        S.st.replies++;
    else
        S.st.send_errors++;
    cg_lat_add(&S.total, latency);
    cg_lat_add(&S.window, latency);
    pthread_mutex_unlock(&S.lock);

    /* Everything below only queues text for cg-report. */
    event_t e;
    memset(&e, 0, sizeof e);
    e.node_id = it->t.node_id;
    e.from_level = before;
    e.to_level = after;
    e.source = source;
    e.distance_cm = it->t.distance_cm;
    e.seq = it->t.seq;
    e.latency_us = latency;
    e.rise_cm_min = rise;
    e.eta_merah_s = eta;
    e.addr = it->addr;
    e.port = it->port;
    if (created) {
        e.kind = EV_NEW_NODE;
        push_event(&e);
    } else if (came_back) {
        e.kind = EV_ONLINE;
        e.gap_ms = gap_ms;
        push_event(&e);
    }
    if (after != before) {
        e.kind = EV_LEVEL;
        push_event(&e);
    } else if (g_verbose) {
        e.kind = EV_DECISION;
        push_event(&e);
    }
}

static void handle_tick(void)
{
    event_t ev[MAX_NODES];
    int count = 0;
    uint64_t now = mono_ms();

    pthread_mutex_lock(&S.lock);
    for (int i = 0; i < S.node_count; i++) {
        cg_node_t *n = &S.node[i];
        if (cg_node_check_link(n, now)) {
            memset(&ev[count], 0, sizeof ev[count]);
            ev[count].kind = EV_OFFLINE;
            ev[count].node_id = n->node_id;
            ev[count].to_level = n->level;
            ev[count].gap_ms = (uint32_t)(now - n->last_rx_ms);
            count++;
        }
    }
    pthread_mutex_unlock(&S.lock);
    for (int i = 0; i < count; i++)
        push_event(&ev[i]);
}

static void *alert_main(void *arg)
{
    (void)arg;
    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(g_chid, &p, sizeof p, NULL) == -1)
            continue; /* EINTR; signals are blocked in this thread anyway */
        /* Drain on every pulse: if a packet pulse were ever lost, the next pulse
         * (at the latest the 500 ms tick) still picks the packet up. */
        rx_item_t it;
        while (rx_ring_pop(&g_rx, &it))
            handle_packet(&it);
        if (p.code == PULSE_TICK)
            handle_tick();
    }
    return NULL;
}

/* ---- cg-rx ------------------------------------------------------------ */

/* Microseconds between io-sock receiving the packet (SO_TIMESTAMP, monotonic clock) and now;
 * 0 if the packet carries no usable arrival time. */
static uint32_t socket_wait_us(struct msghdr *mh, const struct timespec *now, int *stamped)
{
    *stamped = 0;
    if (mh->msg_flags & MSG_CTRUNC)
        return 0;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(mh); c; c = CMSG_NXTHDR(mh, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_MONOTONIC ||
            c->cmsg_len < CMSG_LEN(sizeof(struct timespec)))
            continue;
        struct timespec at;
        memcpy(&at, CMSG_DATA(c), sizeof at);
        int64_t ns = (int64_t)(now->tv_sec - at.tv_sec) * 1000000000 + (now->tv_nsec - at.tv_nsec);
        if (ns < 0 || ns > 120 * (int64_t)1000000000)
            return 0; /* not on the same clock: ignore */
        *stamped = 1;
        return (uint32_t)(ns / 1000);
    }
    return 0;
}

static void *rx_main(void *arg)
{
    (void)arg;
    for (;;) {
        unsigned char buf[256];
        struct sockaddr_in from;
        union {
            struct cmsghdr align;
            unsigned char space[CMSG_SPACE(sizeof(struct timespec)) + CMSG_SPACE(sizeof(struct timeval))];
        } ctl;
        struct iovec iov;
        iov.iov_base = buf;
        iov.iov_len = sizeof buf;
        struct msghdr mh;
        memset(&mh, 0, sizeof mh);
        mh.msg_name = &from;
        mh.msg_namelen = sizeof from;
        mh.msg_iov = &iov;
        mh.msg_iovlen = 1;
        mh.msg_control = ctl.space;
        mh.msg_controllen = sizeof ctl.space;
        ssize_t len = recvmsg(g_fd, &mh, 0);
        uint64_t stamp = ClockCycles();
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (len < 0) {
            if (errno != EINTR) {
                atomic_fetch_add_explicit(&g_recv_errors, 1, memory_order_relaxed);
                usleep(100000); /* don't spin at priority 40 on a broken socket */
            }
            continue;
        }
        rx_item_t it;
        int rc = cg_telemetry_check(buf, (size_t)len, &it.t);
        if (rc != CG_OK) {
            atomic_fetch_add_explicit(&g_bad[rc], 1, memory_order_relaxed);
            continue;
        }
        int stamped;
        it.queue_us = socket_wait_us(&mh, &now, &stamped);
        it.stamped = (uint8_t)stamped;
        it.rx_cycles = stamp;
        it.addr = from.sin_addr.s_addr;
        it.port = from.sin_port;
        if (!rx_ring_push(&g_rx, &it)) {
            atomic_fetch_add_explicit(&g_rx_overflow, 1, memory_order_relaxed);
            continue;
        }
        if (MsgSendPulse(g_coid, -1, PULSE_PACKET, 0) == -1)
            atomic_fetch_add_explicit(&g_pulse_errors, 1, memory_order_relaxed);
    }
    return NULL;
}

/* ---- cg-report and main (default priority, allowed to block) ----------- */

static void print_event(const event_t *e)
{
    char ip[INET_ADDRSTRLEN];
    switch (e->kind) {
    case EV_NEW_NODE:
        printf("node %u: first packet, from %s:%u\n", e->node_id, ip_str(e->addr, ip, sizeof ip), ntohs(e->port));
        break;
    case EV_LEVEL:
        printf("node %u: %s -> %s at %.1f cm (%s)", e->node_id, cg_level_name(e->from_level),
               cg_level_name(e->to_level), (double)e->distance_cm, cg_source_name(e->source));
        if (e->eta_merah_s >= 0.0f)
            printf(", rising %.1f cm/min, MERAH in ~%.1f min", (double)e->rise_cm_min, e->eta_merah_s / 60.0);
        printf(", decided and sent in %u us\n", e->latency_us);
        break;
    case EV_OFFLINE:
        printf("node %u: OFFLINE after %.1f s without telemetry (level %s kept)\n", e->node_id,
               e->gap_ms / 1000.0, cg_level_name(e->to_level));
        break;
    case EV_ONLINE:
        printf("node %u: back ONLINE after %.1f s of silence\n", e->node_id, e->gap_ms / 1000.0);
        break;
    case EV_DECISION:
        printf("node %u seq %u: %.1f cm -> %s, %u us\n", e->node_id, e->seq, (double)e->distance_cm,
               cg_level_name(e->to_level), e->latency_us);
        break;
    default:
        break;
    }
}

static void drain_events(void)
{
    event_t e;
    while (ev_ring_pop(&g_ev, &e))
        print_event(&e);
}

static uint64_t bad_packets(void)
{
    uint64_t sum = 0;
    for (int i = 1; i <= CG_ERR_RANGE; i++)
        sum += atomic_load_explicit(&g_bad[i], memory_order_relaxed);
    return sum;
}

/* ---- /dev/canalguard hooks (called from the cg-resmgr thread at the client's priority) ---- */

static void gw_snapshot(cg_status_t *out)
{
    memset(out, 0, sizeof *out);
    uint64_t now = mono_ms();
    pthread_mutex_lock(&S.lock);
    out->version = CG_STATUS_VERSION;
    out->uptime_s = (uint32_t)((now - g_start_ms) / 1000u);
    out->deadline_us = g_deadline_us;
    out->decisions = S.total.count;
    out->misses = S.total.misses;
    out->lat_p50_us = cg_lat_percentile(&S.total, 500);
    out->lat_p99_us = cg_lat_percentile(&S.total, 990);
    out->lat_max_us = S.total.max_us;
    out->lat_mean_us = cg_lat_mean(&S.total);
    out->packets = S.st.packets;
    out->stale = S.st.stale;
    out->replies = S.st.replies;
    out->send_errors = S.st.send_errors;
    int n = S.node_count < CG_STATUS_MAX_NODES ? S.node_count : CG_STATUS_MAX_NODES;
    out->node_count = (uint32_t)n;
    for (int i = 0; i < n; i++) {
        const cg_node_t *src = &S.node[i];
        cg_node_status_t *d = &out->node[i];
        d->node_id = src->node_id;
        d->online = (uint8_t)src->online;
        d->level = src->level;
        d->source = src->source;
        d->node_level = src->last.node_level;
        d->node_mode = src->last.mode;
        d->flags = src->last.flags;
        d->seq = src->last.seq;
        d->age_ms = (uint32_t)(now >= src->last_rx_ms ? now - src->last_rx_ms : 0);
        d->last_rtt_ms = src->last.last_rtt_ms;
        d->distance_cm = src->last.distance_cm;
        d->rise_cm_min = src->rise_cm_min;
        d->eta_merah_s = src->eta_merah_s;
        d->temp_c = src->last.temp_c;
        d->hum_pct = src->last.hum_pct;
        d->wind_ms = src->last.wind_ms;
        d->light_lux = src->last.light_lux;
        d->rain_mm = src->last.rain_mm;
        d->battery_v = src->last.battery_v;
    }
    pthread_mutex_unlock(&S.lock);
    out->rejected = bad_packets();
}

static void gw_reset_stats(void)
{
    pthread_mutex_lock(&S.lock);
    memset(&S.st, 0, sizeof S.st);
    cg_lat_init(&S.total, g_deadline_us);
    cg_lat_init(&S.window, g_deadline_us);
    pthread_mutex_unlock(&S.lock);
    for (int i = 0; i <= CG_ERR_RANGE; i++)
        atomic_store(&g_bad[i], 0);
    atomic_store(&g_rx_overflow, 0);
    atomic_store(&g_pulse_errors, 0);
    atomic_store(&g_recv_errors, 0);
    atomic_store(&g_ev_dropped, 0);
}

static void print_latency(const char *label, const cg_lat_t *l)
{
    printf("%s: %" PRIu64 " decisions | latency p50 %u us, p99 %u us, p99.9 %u us, max %u us, mean %u us"
           " | misses %" PRIu64 " (deadline %u us)\n",
           label, l->count, cg_lat_percentile(l, 500), cg_lat_percentile(l, 990), cg_lat_percentile(l, 999),
           l->max_us, cg_lat_mean(l), l->misses, l->deadline_us);
}

/* final = 0: last 10 s window (and start a new one); final = 1: whole run. */
static void report(int final)
{
    static cg_lat_t lat;
    static cg_node_t nodes[MAX_NODES];
    alert_stats_t st;
    int count, prio;

    pthread_mutex_lock(&S.lock);
    if (final) {
        lat = S.total;
    } else {
        lat = S.window;
        cg_lat_init(&S.window, g_deadline_us);
    }
    st = S.st;
    count = S.node_count;
    memcpy(nodes, S.node, sizeof nodes[0] * (size_t)count);
    prio = S.alert_curprio;
    pthread_mutex_unlock(&S.lock);

    print_latency(final ? "final" : "last 10 s", &lat);
    printf("  packets: %" PRIu64 " valid, %" PRIu64 " stale, %" PRIu64 " rejected (size %" PRIu64 ", magic %" PRIu64
           ", version %" PRIu64 ", crc %" PRIu64 ", range %" PRIu64 ") | replies %" PRIu64 ", send errors %" PRIu64
           " | ring overflow %" PRIu64 ", pulse errors %" PRIu64 ", dropped log lines %" PRIu64 "\n",
           st.packets, st.stale, bad_packets(), atomic_load(&g_bad[CG_ERR_SIZE]), atomic_load(&g_bad[CG_ERR_MAGIC]),
           atomic_load(&g_bad[CG_ERR_VERSION]), atomic_load(&g_bad[CG_ERR_CRC]), atomic_load(&g_bad[CG_ERR_RANGE]),
           st.replies, st.send_errors, atomic_load(&g_rx_overflow), atomic_load(&g_pulse_errors),
           atomic_load(&g_ev_dropped));
    printf("  arrival times from io-sock: %" PRIu64 " of %" PRIu64 " packets; longest socket-buffer wait %u us\n",
           st.stamped, st.packets, st.max_queue_us);
    if (prio)
        printf("  cg-alert effective priority while handling packets: %d\n", prio);
    for (int i = 0; i < count; i++) {
        printf("  node %u: %s (%s), %s, last %.1f cm, seq %u", nodes[i].node_id, cg_level_name(nodes[i].level),
               cg_source_name(nodes[i].source), nodes[i].online ? "online" : "OFFLINE",
               (double)nodes[i].last.distance_cm, nodes[i].last.seq);
        if (nodes[i].eta_merah_s >= 0.0f)
            printf(", rising %.1f cm/min, MERAH in ~%.1f min", (double)nodes[i].rise_cm_min,
                   nodes[i].eta_merah_s / 60.0);
        else if (nodes[i].rise_cm_min != 0.0f)
            printf(", trend %+.1f cm/min", (double)nodes[i].rise_cm_min);
        printf("\n");
    }
}

static void *report_main(void *arg)
{
    (void)arg;
    uint64_t next = mono_ms() + REPORT_EVERY_MS;
    while (!atomic_load(&g_stop)) {
        struct timespec ts = { 0, 200 * 1000000L };
        nanosleep(&ts, NULL);
        drain_events();
        if (mono_ms() >= next) {
            next += REPORT_EVERY_MS;
            report(0);
        }
    }
    return NULL;
}

static pthread_t start_thread(void *(*fn)(void *), int prio, const char *name)
{
    pthread_attr_t a;
    pthread_t t;
    pthread_attr_init(&a);
    if (prio > 0) {
        struct sched_param sp;
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = prio;
        pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
        pthread_attr_setschedpolicy(&a, SCHED_FIFO);
        pthread_attr_setschedparam(&a, &sp);
    }
    int rc = pthread_create(&t, &a, fn, NULL);
    pthread_attr_destroy(&a);
    if (rc != 0) {
        fprintf(stderr, "canalguardd: can't start %s: %s\n", name, strerror(rc));
        exit(1);
    }
    pthread_setname_np(t, name);
    return t;
}

int main(int argc, char **argv)
{
    int port = (int)CG_PORT_GATEWAY;
    const char *rm_dir = "/dev/canalguard";
    int opt;
    while ((opt = getopt(argc, argv, "p:d:r:Nv")) != -1) {
        switch (opt) {
        case 'p': port = atoi(optarg); break;
        case 'd': g_deadline_us = (uint32_t)strtoul(optarg, NULL, 10); break;
        case 'r': rm_dir = optarg; break;
        case 'N': g_no_rt = 1; break;
        case 'v': g_verbose = 1; break;
        default:
            fprintf(stderr, "usage: %s [-p port] [-d deadline_us] [-r dir] [-N] [-v]\n", argv[0]);
            return 2;
        }
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    g_start_ms = mono_ms();

    /* Only main handles SIGINT and SIGTERM (sigwait); the threads inherit this mask. */
    sigset_t sigs;
    sigemptyset(&sigs);
    sigaddset(&sigs, SIGINT);
    sigaddset(&sigs, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &sigs, NULL);

    /* Lock all memory now and in the future: no page faults on the alert path. */
    int locked = (mlockall(MCL_CURRENT | MCL_FUTURE) == 0);

    g_cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    struct timespec a, b, nap = { 0, 100 * 1000000L };
    clock_gettime(CLOCK_MONOTONIC, &a);
    uint64_t c0 = ClockCycles();
    nanosleep(&nap, NULL);
    uint64_t c1 = ClockCycles();
    clock_gettime(CLOCK_MONOTONIC, &b);
    double ms_clock = (double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
    double ms_cycles = (double)(c1 - c0) * 1e3 / (double)g_cps;

    g_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_fd < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(g_fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("bind");
        return 1;
    }
    /* Ask io-sock to stamp every datagram with its arrival time on the monotonic clock,
     * so the latency includes any time a packet waits in the socket buffer. */
    int ts_clock = SO_TS_MONOTONIC, ts_on = 1;
    int arrival_ts = setsockopt(g_fd, SOL_SOCKET, SO_TS_CLOCK, &ts_clock, sizeof ts_clock) == 0 &&
                     setsockopt(g_fd, SOL_SOCKET, SO_TIMESTAMP, &ts_on, sizeof ts_on) == 0;

    /* Private: no other process may attach. Fixed priority: receiving a pulse never
     * changes the receiving thread's priority. */
    g_chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY | _NTO_CHF_PRIVATE);
    if (g_chid == -1) {
        perror("ChannelCreate");
        return 1;
    }
    g_coid = ConnectAttach(0, 0, g_chid, _NTO_SIDE_CHANNEL, 0);
    if (g_coid == -1) {
        perror("ConnectAttach");
        return 1;
    }

    pthread_mutexattr_t ma;
    pthread_mutexattr_init(&ma);
    int pi_rc = pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
    int mx_rc = pthread_mutex_init(&S.lock, &ma);
    pthread_mutexattr_destroy(&ma);
    if (mx_rc != 0) {
        fprintf(stderr, "pthread_mutex_init: %s\n", strerror(mx_rc));
        return 1;
    }
    cg_lat_init(&S.total, g_deadline_us);
    cg_lat_init(&S.window, g_deadline_us);
    rx_ring_init(&g_rx);
    ev_ring_init(&g_ev);

    struct sched_param mine;
    int policy;
    pthread_getschedparam(pthread_self(), &policy, &mine);
    int base_prio = mine.sched_priority;

    pthread_t alert_t = start_thread(alert_main, g_no_rt ? 0 : PRIO_ALERT, "cg-alert");
    pthread_t rx_t = start_thread(rx_main, g_no_rt ? 0 : PRIO_RX, "cg-rx");
    pthread_t report_t = start_thread(report_main, 0, "cg-report");

    /* Kernel timer that delivers a pulse to the alert channel every TICK_MS. */
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, g_coid, g_no_rt ? base_prio : PRIO_ALERT, PULSE_TICK, 0);
    timer_t timer;
    if (timer_create(CLOCK_MONOTONIC, &ev, &timer) == -1) {
        perror("timer_create");
        return 1;
    }
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    its.it_value.tv_nsec = TICK_MS * 1000000L;
    its.it_interval = its.it_value;
    if (timer_settime(timer, 0, &its, NULL) == -1) {
        perror("timer_settime");
        return 1;
    }

    printf("canalguardd: CanalGuard gateway on UDP port %d, decision deadline %u us\n", port, g_deadline_us);
    if (g_no_rt)
        printf("  real-time priorities OFF (-N): all threads at priority %d\n", base_prio);
    else
        printf("  threads: cg-alert SCHED_FIFO %d (tid %d), cg-rx SCHED_FIFO %d (tid %d), cg-report priority %d (tid %d)\n",
               PRIO_ALERT, (int)alert_t, PRIO_RX, (int)rx_t, base_prio, (int)report_t);
    printf("  alert channel: private, fixed priority; link check every %d ms by timer pulse\n", TICK_MS);
    printf("  shared state: mutex with %s; memory locked: %s\n",
           pi_rc == 0 ? "priority inheritance" : "default protocol", locked ? "yes" : "no");
    printf("  ClockCycles: %" PRIu64 " per second; 100 ms sleep measured %.2f ms (clock_gettime), %.2f ms (ClockCycles)\n",
           g_cps, ms_clock, ms_cycles);
    printf("  latency measured from: %s\n", arrival_ts ? "io-sock packet arrival (SO_TIMESTAMP, SO_TS_MONOTONIC)"
                                                       : "recvmsg() return (arrival timestamps unavailable)");

    const cg_resmgr_hooks_t rm_hooks = { gw_snapshot, gw_reset_stats };
    if (cg_resmgr_start(rm_dir, &rm_hooks) == 0)
        printf("  %s: status (JSON, devctl), stats, ctl - served by the cg-resmgr thread\n", rm_dir);
    else
        printf("  %s: resource manager NOT started (%s)\n", rm_dir, strerror(errno));

    int sig = 0;
    sigwait(&sigs, &sig);
    atomic_store(&g_stop, 1);
    pthread_join(report_t, NULL);
    drain_events();
    report(1);
    printf("canalguardd: stopped by signal %d\n", sig);
    return 0;
}
