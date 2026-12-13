/* Portable cloud helpers shared by cg-cloud and the host regression suite. */
#include "cloud_payload.h"

#include <math.h>
#include <stdio.h>

#include "canalguard_proto.h"
#include "gateway_core.h"

const cg_node_status_t *cg_cloud_node(const cg_status_t *s, uint8_t node_id)
{
    unsigned n = s->node_count < CG_STATUS_MAX_NODES ? s->node_count : CG_STATUS_MAX_NODES;
    for (unsigned i = 0; i < n; i++) {
        const cg_node_status_t *node = &s->node[i];
        /* The timer may not yet have cleared online when a reading expires. */
        if (node->node_id == node_id && node->online && node->age_ms < CG_LINK_TIMEOUT_MS)
            return node;
    }
    return NULL;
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
int cg_cloud_payload(const cg_status_t *s, const cg_node_status_t *n, char *buf, size_t len)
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
                     "\"node_seq\":%u,\"sensor_flags\":%u,\"decisions\":%llu,\"deadline_misses\":%llu,\"deadline_us\":%u,"
                     "\"latency_p99_us\":%u,\"latency_max_us\":%u,\"uptime_s\":%u,"
                     "\"updated_at\":{\".sv\":\"timestamp\"}}}",
                     finite_or(n->temp_c, 0), finite_or(n->hum_pct, 0), finite_or(n->wind_ms, 0),
                     finite_or(n->light_lux, 0), finite_or(n->rain_mm, 0), finite_or(n->distance_cm, -1),
                     finite_or(n->battery_v, 0), n->node_id, cg_level_name(n->level), n->level,
                     cg_source_name(n->source), finite_or(n->rise_cm_min, 0), eta, mode_name(n->node_mode), n->seq,
                     (unsigned)n->flags,
                     (unsigned long long)s->decisions, (unsigned long long)s->misses, s->deadline_us, s->lat_p99_us,
                     s->lat_max_us, s->uptime_s);
    return (k > 0 && (size_t)k < len) ? k : -1;
}
