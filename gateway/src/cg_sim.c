/*
 * cg-sim - plays a sensor node: sends simulated telemetry to canalguardd and
 * checks every reply. Exits 0 when the levels the gateway chose match -e.
 *
 *   cg-sim [-H host] [-p port] [-s scenario] [-t period_ms] [-w node_ms] [-k steps]
 *          [-c corrupt_pct] [-g gap_ms] [-n node_id] [-r seed] [-e levels] [-a cm]
 *          [-T reply_timeout_ms] [-q]
 *
 * -T: how long to wait for each reply (default 300 ms, like the real node). A late
 * reply to an earlier packet counts as wrong-ack.
 *
 * Scenarios (distance from the sensor down to the water):
 *   steady      80 cm with small noise                         expect 0
 *   flood       80 cm falling to 20 cm                         expect 0,1,2
 *   recede      20 cm rising to 80 cm                          expect 2,1,0
 *   noisy       51 cm +- 2 cm (sits on the KUNING line)        expect 0,1 (changes once)
 *   dropout     45 cm, silent for gap_ms, then 45 cm           expect 1
 *   flood-slow  water rising 4 cm/min from 80 cm to 25 cm, in node time
 *               (use -w 3000 to play 3 s readings fast)        expect 0,1,2 with an early KUNING
 *
 * -w gives every packet this much node time (uptime) instead of real time, so a
 * slow flood plays fast. -k stretches a scenario over more steps.
 * -e takes the distinct levels in the order they appear, e.g. 0,1,2.
 * -a requires the first warning (KUNING or MERAH) while the water is still above cm.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "alert_logic.h"
#include "canalguard_proto.h"

#define MAX_LEVELS       64

static const char *SOURCE_NAMES[] = { "threshold", "predictive", "sensor-lost" };

static uint32_t rng_state = 2463534242u;

static uint32_t rng(void) /* xorshift32 */
{
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng_state = x;
}

static float uniform(float lo, float hi)
{
    return lo + (hi - lo) * (float)(rng() % 10001u) / 10000.0f;
}

static uint64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void sleep_until(uint64_t t_ns)
{
    struct timespec ts = { .tv_sec = (time_t)(t_ns / 1000000000ull), .tv_nsec = (long)(t_ns % 1000000000ull) };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
    }
}

typedef struct {
    const char *name;
    int steps;
} scenario_t;

static const scenario_t SCENARIOS[] = {
    { "steady", 50 },  { "flood", 120 },   { "recede", 120 },
    { "noisy", 200 },  { "dropout", 40 },  { "flood-slow", 276 },
};

/* Distance for step i of n; t_min is the node time in minutes since the start. */
static float scenario_distance(const char *s, int i, int n, double t_min)
{
    float f = (n > 1) ? (float)i / (float)(n - 1) : 0.0f;
    if (!strcmp(s, "steady"))
        return 80.0f + uniform(-0.5f, 0.5f);
    if (!strcmp(s, "flood"))
        return 80.0f - 60.0f * f;
    if (!strcmp(s, "recede"))
        return 20.0f + 60.0f * f;
    if (!strcmp(s, "noisy"))
        return 51.0f + uniform(-2.0f, 2.0f);
    if (!strcmp(s, "flood-slow")) {
        float d = 80.0f - 4.0f * (float)t_min;
        return d < 25.0f ? 25.0f : d;
    }
    return 45.0f; /* dropout */
}

static int parse_levels(const char *s, int *out, int max)
{
    int n = 0;
    while (s && *s && n < max) {
        out[n++] = atoi(s);
        s = strchr(s, ',');
        if (s)
            s++;
    }
    return n;
}

int main(int argc, char **argv)
{
    const char *host = "127.0.0.1";
    const char *scenario = "flood";
    const char *expect = NULL;
    int port = 5105; /* isolated test gateway */
    int period_ms = 100;
    int warp_ms = 0;
    int corrupt_pct = 0;
    int gap_ms = 12000;
    int node_id = 9;
    int quiet = 0;
    int steps_override = 0;
    float assert_cm = -1.0f;
    int reply_timeout_ms = 300;
    int opt;
    while ((opt = getopt(argc, argv, "H:p:s:t:w:c:g:n:r:e:k:a:T:q")) != -1) {
        switch (opt) {
        case 'H': host = optarg; break;
        case 'p': port = atoi(optarg); break;
        case 's': scenario = optarg; break;
        case 't': period_ms = atoi(optarg); break;
        case 'w': warp_ms = atoi(optarg); break;
        case 'c': corrupt_pct = atoi(optarg); break;
        case 'g': gap_ms = atoi(optarg); break;
        case 'n': node_id = atoi(optarg); break;
        case 'r': rng_state = (uint32_t)strtoul(optarg, NULL, 0) | 1u; break;
        case 'e': expect = optarg; break;
        case 'k': steps_override = atoi(optarg); break;
        case 'a': assert_cm = (float)atof(optarg); break;
        case 'T': reply_timeout_ms = atoi(optarg); break;
        case 'q': quiet = 1; break;
        default:
            fprintf(stderr, "usage: %s [-H host] [-p port] [-s steady|flood|recede|noisy|dropout|flood-slow] "
                            "[-t period_ms] [-w node_ms] [-k steps] [-c corrupt_pct] [-g gap_ms] [-n node] "
                            "[-r seed] [-e 0,1,2] [-a cm] [-T reply_timeout_ms] [-q]\n",
                    argv[0]);
            return 2;
        }
    }
    if (port < 1 || port > UINT16_MAX || port == CG_PORT_GATEWAY) {
        fprintf(stderr, "use a test port (default 5105), port %u is reserved for hardware\n", CG_PORT_GATEWAY);
        return 2;
    }
    int steps = 0;
    for (size_t i = 0; i < sizeof SCENARIOS / sizeof SCENARIOS[0]; i++)
        if (!strcmp(scenario, SCENARIOS[i].name))
            steps = SCENARIOS[i].steps;
    if (!steps) {
        fprintf(stderr, "unknown scenario '%s'\n", scenario);
        return 2;
    }
    if (steps_override > 0)
        steps = steps_override; /* same shape, stretched over more steps */

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in gw;
    memset(&gw, 0, sizeof gw);
    gw.sin_family = AF_INET;
    gw.sin_port = htons((uint16_t)port);
    if (fd < 0 || inet_aton(host, &gw.sin_addr) == 0) {
        fprintf(stderr, "bad socket or host '%s'\n", host);
        return 2;
    }

    int levels[MAX_LEVELS];
    int nlevels = 0;
    unsigned sent = 0, corrupted = 0, replies = 0, timeouts = 0, bad_replies = 0, wrong_ack = 0, leaked = 0;
    uint32_t max_decision_us = 0;
    uint64_t rtt_sum_us = 0, rtt_max_us = 0;
    float first_warn_cm = -1.0f;
    uint8_t first_warn_src = 0;
    uint8_t own_level = CG_LEVEL_HIJAU;
    uint32_t seq = 0;
    uint64_t start = mono_ns();
    uint64_t next = start;
    int half = steps / 2;

    for (int i = 0; i < steps; i++) {
        if (!strcmp(scenario, "dropout") && i == half)
            next += (uint64_t)gap_ms * 1000000ull; /* go silent */
        sleep_until(next);
        next += (uint64_t)period_ms * 1000000ull;

        uint32_t uptime = warp_ms ? 5000u + (uint32_t)i * (uint32_t)warp_ms
                                  : (uint32_t)((mono_ns() - start) / 1000000ull) + 5000u;
        double t_min = (double)(uptime - 5000u) / 60000.0;
        float d = scenario_distance(scenario, i, steps, t_min);
        own_level = cg_threshold_level(own_level, d);
        cg_telemetry_t t;
        memset(&t, 0, sizeof t);
        t.node_id = (uint8_t)node_id;
        t.flags = CG_FLAG_DHT_OK | CG_FLAG_ULTRASONIC_OK | CG_FLAG_LIGHT_OK | CG_FLAG_WIND_OK | CG_FLAG_ADS_OK;
        t.seq = ++seq;
        t.uptime_ms = uptime;
        t.distance_cm = d;
        t.temp_c = 28.0f;
        t.hum_pct = 80.0f;
        t.battery_v = 12.4f;
        t.node_level = own_level;
        t.mode = CG_MODE_GATEWAY;
        t.last_rtt_ms = CG_RTT_NONE;
        cg_telemetry_seal(&t);

        unsigned char pkt[sizeof t];
        memcpy(pkt, &t, sizeof t);
        int is_corrupt = corrupt_pct > 0 && (int)(rng() % 100u) < corrupt_pct;
        if (is_corrupt) {
            pkt[rng() % sizeof pkt] ^= (unsigned char)(1u << (rng() % 8u));
            corrupted++;
        }
        uint64_t t_send = mono_ns();
        if (sendto(fd, pkt, sizeof pkt, 0, (struct sockaddr *)&gw, sizeof gw) != (ssize_t)sizeof pkt) {
            perror("sendto");
            continue;
        }
        sent++;

        /* A corrupted packet must get no reply; a good one must get exactly one. */
        int wait_ms = is_corrupt ? 50 : reply_timeout_ms;
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        if (poll(&pfd, 1, wait_ms) <= 0) {
            if (!is_corrupt)
                timeouts++;
            continue;
        }
        unsigned char buf[256];
        ssize_t len = recv(fd, buf, sizeof buf, 0);
        uint64_t rtt_us = (mono_ns() - t_send) / 1000ull;
        cg_command_t c;
        if (len < 0 || cg_command_check(buf, (size_t)len, &c) != CG_OK) {
            bad_replies++;
            continue;
        }
        if (is_corrupt) {
            leaked++; /* gateway answered a corrupted packet */
            continue;
        }
        if (c.ack_seq != seq || c.node_id != (uint8_t)node_id) {
            wrong_ack++;
            continue;
        }
        replies++;
        rtt_sum_us += rtt_us;
        if (rtt_us > rtt_max_us)
            rtt_max_us = rtt_us;
        if (c.decision_us > max_decision_us)
            max_decision_us = c.decision_us;
        if ((nlevels == 0 || levels[nlevels - 1] != c.level) && nlevels < MAX_LEVELS)
            levels[nlevels++] = c.level;
        if (first_warn_cm < 0.0f && c.level >= CG_LEVEL_KUNING) {
            first_warn_cm = d;
            first_warn_src = c.source;
        }
        if (!quiet) {
            printf("seq %3u  %6.1f cm  -> level %u (%s)", seq, (double)d, c.level, SOURCE_NAMES[c.source]);
            if (c.eta_merah_s >= 0.0f)
                printf("  rising %.1f cm/min, MERAH in ~%.1f min", (double)c.rise_cm_min, c.eta_merah_s / 60.0);
            printf("  rtt %llu us\n", (unsigned long long)rtt_us);
        }
    }

    char seen[3 * MAX_LEVELS + 1] = "";
    for (int i = 0; i < nlevels; i++)
        snprintf(seen + strlen(seen), sizeof seen - strlen(seen), i ? ",%d" : "%d", levels[i]);

    int ok = timeouts == 0 && bad_replies == 0 && wrong_ack == 0 && leaked == 0;
    if (expect) {
        int want[MAX_LEVELS];
        int nwant = parse_levels(expect, want, MAX_LEVELS);
        ok = ok && nwant == nlevels;
        for (int i = 0; ok && i < nwant; i++)
            ok = want[i] == levels[i];
    }
    if (assert_cm >= 0.0f)
        ok = ok && first_warn_cm > assert_cm;

    char warn[96] = "";
    if (first_warn_cm >= 0.0f)
        snprintf(warn, sizeof warn, " | first warning at %.1f cm (%s)", (double)first_warn_cm,
                 SOURCE_NAMES[first_warn_src]);
    printf("%s %-10s node %d: sent %u (corrupted %u), replies %u, timeouts %u, bad %u, wrong-ack %u, "
           "answered-corrupt %u | levels %s%s%s%s | rtt avg %llu max %llu us | decision max %u us\n",
           ok ? "PASS" : "FAIL", scenario, node_id, sent, corrupted, replies, timeouts, bad_replies, wrong_ack,
           leaked, seen[0] ? seen : "-", expect ? " want " : "", expect ? expect : "", warn,
           (unsigned long long)(replies ? rtt_sum_us / replies : 0), (unsigned long long)rtt_max_us,
           max_decision_us);
    close(fd);
    return ok ? 0 : 1;
}
