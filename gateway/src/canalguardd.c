/*
 * canalguardd - CanalGuard flood-alert gateway for QNX 8.0.
 *
 * Receives cg_telemetry_t packets from sensor nodes on UDP port 5005, decides
 * the alert level per node and replies with a cg_command_t to the sender.
 * This is the single-threaded version; real-time threads come next.
 *
 *   canalguardd [-p port] [-v]
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "canalguard_proto.h"
#include "gateway_core.h"

#define MAX_NODES       8
#define REPORT_EVERY_NS (10ull * 1000000000ull)

static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static uint64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

typedef struct {
    uint64_t ok;
    uint64_t bad[CG_ERR_RANGE + 1]; /* indexed by CG_ERR_* */
    uint64_t stale;
    uint64_t replies;
    uint64_t send_errors;
    uint64_t table_full;
    uint32_t max_decision_us;
} stats_t;

static cg_node_t *find_node(cg_node_t *nodes, int *count, uint8_t id)
{
    for (int i = 0; i < *count; i++)
        if (nodes[i].node_id == id)
            return &nodes[i];
    if (*count == MAX_NODES)
        return NULL;
    cg_node_init(&nodes[*count], id);
    return &nodes[(*count)++];
}

static void report(const stats_t *s, const cg_node_t *nodes, int count)
{
    uint64_t bad = 0;
    for (int i = 1; i <= CG_ERR_RANGE; i++)
        bad += s->bad[i];
    printf("stats: ok=%llu bad=%llu (size=%llu magic=%llu version=%llu crc=%llu range=%llu) "
           "stale=%llu replies=%llu send_err=%llu max_decision=%u us\n",
           (unsigned long long)s->ok, (unsigned long long)bad,
           (unsigned long long)s->bad[CG_ERR_SIZE], (unsigned long long)s->bad[CG_ERR_MAGIC],
           (unsigned long long)s->bad[CG_ERR_VERSION], (unsigned long long)s->bad[CG_ERR_CRC],
           (unsigned long long)s->bad[CG_ERR_RANGE], (unsigned long long)s->stale,
           (unsigned long long)s->replies, (unsigned long long)s->send_errors, s->max_decision_us);
    for (int i = 0; i < count; i++)
        printf("  node %u: %s (%s) last distance %.1f cm, seq %u\n", nodes[i].node_id,
               cg_level_name(nodes[i].level), cg_source_name(nodes[i].source),
               (double)nodes[i].last.distance_cm, nodes[i].last.seq);
}

int main(int argc, char **argv)
{
    int port = (int)CG_PORT_GATEWAY;
    int verbose = 0;
    int opt;
    while ((opt = getopt(argc, argv, "p:v")) != -1) {
        switch (opt) {
        case 'p': port = atoi(optarg); break;
        case 'v': verbose = 1; break;
        default:
            fprintf(stderr, "usage: %s [-p port] [-v]\n", argv[0]);
            return 2;
        }
    }
    setvbuf(stdout, NULL, _IOLBF, 0);

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("bind");
        return 1;
    }
    printf("canalguardd: listening on UDP port %d\n", port);

    cg_node_t nodes[MAX_NODES];
    int node_count = 0;
    stats_t st;
    memset(&st, 0, sizeof st);
    uint64_t next_report = mono_ns() + REPORT_EVERY_NS;

    while (!g_stop) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        int r = poll(&pfd, 1, 1000);
        if (r > 0 && (pfd.revents & POLLIN)) {
            unsigned char buf[256];
            struct sockaddr_in from;
            socklen_t from_len = sizeof from;
            ssize_t len = recvfrom(fd, buf, sizeof buf, 0, (struct sockaddr *)&from, &from_len);
            uint64_t t_rx = mono_ns();
            if (len < 0) {
                if (errno != EINTR)
                    perror("recvfrom");
                continue;
            }
            cg_telemetry_t t;
            int rc = cg_telemetry_check(buf, (size_t)len, &t);
            if (rc != CG_OK) {
                st.bad[rc]++;
                if (verbose)
                    printf("rejected %zd bytes from %s: error %d\n", len, inet_ntoa(from.sin_addr), rc);
                continue;
            }
            st.ok++;
            cg_node_t *node = find_node(nodes, &node_count, t.node_id);
            if (!node) {
                st.table_full++;
                continue;
            }
            uint8_t before = node->level;
            cg_command_t cmd;
            if (!cg_node_on_telemetry(node, &t, t_rx / 1000000ull, &cmd))
                st.stale++;
            cmd.decision_us = (uint32_t)((mono_ns() - t_rx) / 1000ull);
            cg_command_seal(&cmd);
            if (sendto(fd, &cmd, sizeof cmd, 0, (struct sockaddr *)&from, from_len) == (ssize_t)sizeof cmd)
                st.replies++;
            else
                st.send_errors++;
            if (cmd.decision_us > st.max_decision_us)
                st.max_decision_us = cmd.decision_us;
            if (node->level != before)
                printf("node %u: %s -> %s at %.1f cm (%s:%u)\n", node->node_id, cg_level_name(before),
                       cg_level_name(node->level), (double)t.distance_cm, inet_ntoa(from.sin_addr),
                       ntohs(from.sin_port));
            else if (verbose)
                printf("node %u seq %u %.1f cm -> %s, %u us\n", t.node_id, t.seq, (double)t.distance_cm,
                       cg_level_name(cmd.level), cmd.decision_us);
        } else if (r < 0 && errno != EINTR) {
            perror("poll");
            break;
        }
        if (mono_ns() >= next_report) {
            report(&st, nodes, node_count);
            next_report += REPORT_EVERY_NS;
        }
    }
    close(fd);
    report(&st, nodes, node_count);
    printf("canalguardd: stopped\n");
    return 0;
}
