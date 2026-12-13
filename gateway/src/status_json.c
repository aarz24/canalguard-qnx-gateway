#include "cg_status.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>

#include "canalguard_proto.h"
#include "gateway_core.h"

typedef struct {
    char  *buf;
    size_t len;
    size_t used;
    int    overflow;
} out_t;

static void put(out_t *o, const char *fmt, ...)
{
    if (o->overflow)
        return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(o->buf + o->used, o->len - o->used, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= o->len - o->used) {
        o->overflow = 1;
        return;
    }
    o->used += (size_t)n;
}

/* "key": value, with null for values that aren't finite numbers */
static void put_num(out_t *o, const char *key, float v, int decimals)
{
    if (isfinite(v))
        put(o, "\"%s\": %.*f, ", key, decimals, (double)v);
    else
        put(o, "\"%s\": null, ", key);
}

static const char *mode_name(uint8_t m)
{
    return m == CG_MODE_GATEWAY ? "GATEWAY" : m == CG_MODE_FALLBACK ? "FALLBACK" : "?";
}

static int finish(out_t *o)
{
    if (o->overflow) {
        o->buf[0] = '\0';
        return -1;
    }
    return (int)o->used;
}

static unsigned node_count(const cg_status_t *s)
{
    return s->node_count < CG_STATUS_MAX_NODES ? s->node_count : CG_STATUS_MAX_NODES;
}

int cg_status_json(const cg_status_t *s, char *buf, size_t len)
{
    if (!buf || len == 0)
        return -1;
    out_t o = { buf, len, 0, 0 };
    buf[0] = '\0';
    put(&o, "{\n  \"gateway\": \"canalguardd\", \"status_version\": %u, \"uptime_s\": %u, \"deadline_us\": %u,\n",
        s->version, s->uptime_s, s->deadline_us);
    put(&o, "  \"decisions\": %llu, \"deadline_misses\": %llu,\n", (unsigned long long)s->decisions,
        (unsigned long long)s->misses);
    put(&o, "  \"latency_us\": {\"p50\": %u, \"p99\": %u, \"max\": %u, \"mean\": %u},\n", s->lat_p50_us,
        s->lat_p99_us, s->lat_max_us, s->lat_mean_us);
    put(&o, "  \"packets\": {\"valid\": %llu, \"stale\": %llu, \"rejected\": %llu, \"replies\": %llu, "
            "\"send_errors\": %llu},\n",
        (unsigned long long)s->packets, (unsigned long long)s->stale, (unsigned long long)s->rejected,
        (unsigned long long)s->replies, (unsigned long long)s->send_errors);
    put(&o, "  \"nodes\": [");
    unsigned n = node_count(s);
    for (unsigned i = 0; i < n; i++) {
        const cg_node_status_t *d = &s->node[i];
        put(&o, "%s\n    {\"id\": %u, \"online\": %s, \"age_ms\": %u, \"level\": \"%s\", \"level_num\": %u, "
                "\"source\": \"%s\", ",
            i ? "," : "", d->node_id, d->online ? "true" : "false", d->age_ms, cg_level_name(d->level), d->level,
            cg_source_name(d->source));
        put_num(&o, "distance_cm", d->distance_cm, 1);
        put_num(&o, "rise_cm_min", d->rise_cm_min, 1);
        if (isfinite(d->eta_merah_s) && d->eta_merah_s >= 0.0f)
            put(&o, "\"eta_merah_s\": %.0f,", (double)d->eta_merah_s);
        else
            put(&o, "\"eta_merah_s\": null,");
        put(&o, "\n     ");
        put_num(&o, "temp_c", d->temp_c, 1);
        put_num(&o, "hum_pct", d->hum_pct, 1);
        put_num(&o, "wind_ms", d->wind_ms, 1);
        put_num(&o, "light_lux", d->light_lux, 1);
        put_num(&o, "rain_mm", d->rain_mm, 2);
        put_num(&o, "battery_v", d->battery_v, 2);
        put(&o, "\"sensor_flags\": %u, \"node_level\": \"%s\", \"node_mode\": \"%s\", ", (unsigned)d->flags,
            cg_level_name(d->node_level),
            mode_name(d->node_mode));
        if (d->last_rtt_ms == CG_RTT_NONE)
            put(&o, "\"last_rtt_ms\": null, ");
        else
            put(&o, "\"last_rtt_ms\": %u, ", d->last_rtt_ms);
        put(&o, "\"seq\": %u}", d->seq);
    }
    put(&o, n ? "\n  ]\n}\n" : "]\n}\n");
    return finish(&o);
}

int cg_status_text(const cg_status_t *s, char *buf, size_t len)
{
    if (!buf || len == 0)
        return -1;
    out_t o = { buf, len, 0, 0 };
    buf[0] = '\0';
    put(&o, "canalguardd up %u s, deadline %u us\n", s->uptime_s, s->deadline_us);
    put(&o, "decisions %llu, deadline misses %llu\n", (unsigned long long)s->decisions,
        (unsigned long long)s->misses);
    put(&o, "latency p50 %u us, p99 %u us, max %u us, mean %u us\n", s->lat_p50_us, s->lat_p99_us, s->lat_max_us,
        s->lat_mean_us);
    put(&o, "packets valid %llu, stale %llu, rejected %llu, replies %llu, send errors %llu\n",
        (unsigned long long)s->packets, (unsigned long long)s->stale, (unsigned long long)s->rejected,
        (unsigned long long)s->replies, (unsigned long long)s->send_errors);
    unsigned n = node_count(s);
    for (unsigned i = 0; i < n; i++) {
        const cg_node_status_t *d = &s->node[i];
        put(&o, "node %u: %s (%s), %s, %.1f cm", d->node_id, cg_level_name(d->level), cg_source_name(d->source),
            d->online ? "online" : "OFFLINE", isfinite(d->distance_cm) ? (double)d->distance_cm : 0.0);
        if (isfinite(d->eta_merah_s) && d->eta_merah_s >= 0.0f)
            put(&o, ", rising %.1f cm/min, MERAH in ~%.1f min", (double)d->rise_cm_min, d->eta_merah_s / 60.0);
        put(&o, ", seq %u, node mode %s\n", d->seq, mode_name(d->node_mode));
    }
    return finish(&o);
}
