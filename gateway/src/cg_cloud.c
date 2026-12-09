/*
 * cg-cloud - uploads the gateway's state to Firebase, from its own process.
 *
 * Every 3 s it fetches a snapshot from canalguardd with
 * devctl(DCMD_CANALGUARD_STATUS) on /dev/canalguard/status (a QNX message to the
 * gateway's resource manager, served at cg-cloud's own priority), then PUTs the
 * latest reading to /weather_station.json: the fields the CanalGuard app reads,
 * plus a "gateway" object. Every 60 s it also POSTs the reading to
 * /weather_history.json.
 *
 * It runs at the default priority 10, apart from the gateway: a slow network,
 * DNS, a TLS handshake or a crash here never delays an alert decision.
 *
 *   cg-cloud -c cloud.conf [-s status_path] [-n node] [-i seconds] [-H seconds] [-1] [-d]
 *     -i  upload interval (default 3 s)
 *     -H  history interval (default 60 s, 0 = no history uploads)
 *     -1  fetch one snapshot, upload once and exit
 *     -d  dry run: build the uploads but don't send them
 *
 * cloud.conf (keep it out of git):
 *   firebase_url=https://<project>-default-rtdb.<region>.firebasedatabase.app
 *   ca_file=/data/canalguard/cacert.pem
 *
 * SIGUSR1 toggles a simulated 10 s network stall before each upload.
 */
#include <curl/curl.h>
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "canalguard_proto.h"
#include "cg_status.h"
#include "gateway_core.h"

#define STALL_SECONDS 10

typedef struct {
    char firebase_url[256];
    char ca_file[256];
} conf_t;

static volatile sig_atomic_t g_stall;
static volatile sig_atomic_t g_stop;

static void on_usr1(int sig)
{
    (void)sig;
    g_stall = !g_stall;
}

static void on_term(int sig)
{
    (void)sig;
    g_stop = 1;
}

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '/'))
        s[--n] = '\0';
}

static int load_conf(const char *path, conf_t *c)
{
    memset(c, 0, sizeof *c);
    snprintf(c->ca_file, sizeof c->ca_file, "/data/canalguard/cacert.pem");
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "cg-cloud: can't open %s: %s\n", path, strerror(errno));
        return -1;
    }
    char line[512];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n')
            continue;
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        char *val = eq + 1;
        trim(val);
        if (!strcmp(line, "firebase_url"))
            snprintf(c->firebase_url, sizeof c->firebase_url, "%s", val);
        else if (!strcmp(line, "ca_file"))
            snprintf(c->ca_file, sizeof c->ca_file, "%s", val);
    }
    fclose(f);
    if (strncmp(c->firebase_url, "https://", 8) != 0) {
        fprintf(stderr, "cg-cloud: %s needs firebase_url=https://...\n", path);
        return -1;
    }
    return 0;
}

static size_t discard_body(void *p, size_t size, size_t n, void *user)
{
    (void)p;
    (void)user;
    return size * n;
}

static const char *mode_name(uint8_t m)
{
    return m == CG_MODE_GATEWAY ? "GATEWAY" : m == CG_MODE_FALLBACK ? "FALLBACK" : "?";
}

static double finite_or(double v, double fallback)
{
    return isfinite(v) ? v : fallback;
}

/* Live reading in the format the app reads, plus the gateway's decision. */
static int build_payload(const cg_status_t *s, const cg_node_status_t *n, char *buf, size_t len)
{
    char eta[32];
    if (isfinite(n->eta_merah_s) && n->eta_merah_s >= 0.0f)
        snprintf(eta, sizeof eta, "%.0f", (double)n->eta_merah_s);
    else
        snprintf(eta, sizeof eta, "null");
    int k = snprintf(buf, len,
                     "{\"temp\":%.1f,\"hum\":%.1f,\"pres\":1013.25,\"wind\":%.1f,\"light\":%.1f,\"rain\":%.2f,"
                     "\"distance\":%.1f,\"battery\":%.2f,\"isOnline\":true,\"timestamp\":{\".sv\":\"timestamp\"},"
                     "\"gateway\":{\"os\":\"QNX 8.0\",\"node_id\":%u,\"level\":\"%s\",\"level_num\":%u,"
                     "\"source\":\"%s\",\"rise_cm_min\":%.1f,\"eta_merah_s\":%s,\"node_mode\":\"%s\","
                     "\"node_seq\":%u,\"decisions\":%llu,\"deadline_misses\":%llu,\"deadline_us\":%u,"
                     "\"latency_p99_us\":%u,\"latency_max_us\":%u,\"uptime_s\":%u,"
                     "\"updated_at\":{\".sv\":\"timestamp\"}}}",
                     finite_or(n->temp_c, 0), finite_or(n->hum_pct, 0), finite_or(n->wind_ms, 0),
                     finite_or(n->light_lux, 0), finite_or(n->rain_mm, 0), finite_or(n->distance_cm, -1),
                     finite_or(n->battery_v, 0), n->node_id, cg_level_name(n->level), n->level,
                     cg_source_name(n->source), finite_or(n->rise_cm_min, 0), eta, mode_name(n->node_mode), n->seq,
                     (unsigned long long)s->decisions, (unsigned long long)s->misses, s->deadline_us, s->lat_p99_us,
                     s->lat_max_us, s->uptime_s);
    return (k > 0 && (size_t)k < len) ? k : -1;
}

/* Returns the HTTP status, or -1 on a transport error (message in err). */
static long send_json(CURL *h, const char *method, const char *url, const char *body, double *secs, char *err,
                      size_t errlen)
{
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, method);
    curl_easy_setopt(h, CURLOPT_POSTFIELDS, body);
    CURLcode rc = curl_easy_perform(h);
    long code = -1;
    *secs = 0.0;
    curl_easy_getinfo(h, CURLINFO_TOTAL_TIME, secs);
    if (rc == CURLE_OK)
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    else
        snprintf(err, errlen, "%s", curl_easy_strerror(rc));
    return code;
}

static const cg_node_status_t *pick_node(const cg_status_t *s, int node_id)
{
    unsigned n = s->node_count < CG_STATUS_MAX_NODES ? s->node_count : CG_STATUS_MAX_NODES;
    for (unsigned i = 0; i < n; i++)
        if (node_id < 0 ? s->node[i].online : s->node[i].node_id == node_id)
            return &s->node[i];
    return NULL;
}

int main(int argc, char **argv)
{
    const char *conf_path = "/data/canalguard/cloud.conf";
    const char *status_path = "/dev/canalguard/status";
    int node_id = -1, once = 0, dry = 0, interval_s = 3, history_s = 60, opt;
    while ((opt = getopt(argc, argv, "c:s:n:i:H:1d")) != -1) {
        switch (opt) {
        case 'c': conf_path = optarg; break;
        case 's': status_path = optarg; break;
        case 'n': node_id = atoi(optarg); break;
        case 'i': interval_s = atoi(optarg); break;
        case 'H': history_s = atoi(optarg); break;
        case '1': once = 1; break;
        case 'd': dry = 1; break;
        default:
            fprintf(stderr, "usage: %s [-c conf] [-s status_path] [-n node] [-i s] [-H s] [-1] [-d]\n", argv[0]);
            return 2;
        }
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (interval_s < 1)
        interval_s = 1;

    conf_t conf;
    if (load_conf(conf_path, &conf) != 0 && !dry)
        return 1;

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_usr1;
    sigaction(SIGUSR1, &sa, NULL);
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    curl_global_init(CURL_GLOBAL_DEFAULT);
    CURL *h = curl_easy_init();
    struct curl_slist *hdrs = curl_slist_append(NULL, "Content-Type: application/json");
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(h, CURLOPT_CAINFO, conf.ca_file);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, 5000L);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, discard_body);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "canalguard-qnx-gateway/1.0");

    char live_url[320], hist_url[320];
    snprintf(live_url, sizeof live_url, "%s/weather_station.json", conf.firebase_url);
    snprintf(hist_url, sizeof hist_url, "%s/weather_history.json", conf.firebase_url);

    printf("cg-cloud: pid %d, every %d s from %s%s; SIGUSR1 toggles a %d s simulated stall\n", getpid(), interval_s,
           status_path, dry ? " (dry run)" : "", STALL_SECONDS);

    int fd = -1;
    uint32_t last_seq = 0;
    int was_offline = 0;
    uint64_t last_history = 0;
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);

    while (!g_stop) {
        if (fd < 0 && (fd = open(status_path, O_RDONLY)) < 0) {
            fprintf(stderr, "cg-cloud: can't open %s: %s\n", status_path, strerror(errno));
            if (once)
                return 1;
            sleep(2);
            continue;
        }
        cg_status_t st;
        int rc = devctl(fd, DCMD_CANALGUARD_STATUS, &st, sizeof st, NULL);
        if (rc != EOK || st.version != CG_STATUS_VERSION) {
            fprintf(stderr, "cg-cloud: devctl on %s failed: %s\n", status_path,
                    rc != EOK ? strerror(rc) : "status version mismatch");
            close(fd);
            fd = -1;
            if (once)
                return 1;
            sleep(2);
            continue;
        }

        const cg_node_status_t *n = pick_node(&st, node_id);
        if (once)
            printf("cg-cloud: snapshot: %u nodes, %llu decisions, %llu misses, p99 %u us\n", st.node_count,
                   (unsigned long long)st.decisions, (unsigned long long)st.misses, st.lat_p99_us);
        if (!n || !n->online) {
            if (!was_offline)
                printf("cg-cloud: no online node, not uploading (the node uploads by itself in FALLBACK)\n");
            was_offline = 1;
        } else if (n->seq != last_seq || once) {
            was_offline = 0;
            if (g_stall) {
                printf("cg-cloud: simulated network stall, %d s\n", STALL_SECONDS);
                sleep(STALL_SECONDS);
            }
            char body[1024];
            if (build_payload(&st, n, body, sizeof body) < 0) {
                fprintf(stderr, "cg-cloud: payload too long\n");
            } else if (dry) {
                printf("cg-cloud: dry run, would PUT weather_station: %s\n", body);
            } else {
                char err[256] = "";
                double secs;
                long code = send_json(h, "PUT", live_url, body, &secs, err, sizeof err);
                if (code >= 200 && code < 300)
                    printf("cg-cloud: PUT weather_station %ld in %.2f s (node %u seq %u, %.1f cm, %s)\n", code, secs,
                           n->node_id, n->seq, (double)n->distance_cm, cg_level_name(n->level));
                else
                    printf("cg-cloud: PUT weather_station FAILED (%ld%s%s) after %.2f s\n", code, err[0] ? ", " : "",
                           err, secs);
                uint64_t now = mono_ms();
                if (history_s > 0 && code >= 200 && code < 300 &&
                    (last_history == 0 || now - last_history >= (uint64_t)history_s * 1000u)) {
                    last_history = now;
                    code = send_json(h, "POST", hist_url, body, &secs, err, sizeof err);
                    printf("cg-cloud: POST weather_history %ld in %.2f s\n", code, secs);
                }
            }
            last_seq = n->seq;
        }
        if (once)
            break;

        next.tv_sec += interval_s;
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (now.tv_sec > next.tv_sec + interval_s)
            next = now; /* fell behind (stall): don't try to catch up */
        while (!g_stop && clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL) == EINTR) {
        }
    }

    if (fd >= 0)
        close(fd);
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(h);
    curl_global_cleanup();
    return 0;
}
