/*
 * cg_status.h - snapshot of the gateway's state, served by its resource manager:
 * as JSON (/dev/canalguard/status), as text (/dev/canalguard/stats), and as this
 * binary struct through devctl(DCMD_CANALGUARD_STATUS) on the status file
 * (used by cg-cloud). The formatters are plain C and unit-tested on the host.
 */
#ifndef CG_STATUS_H
#define CG_STATUS_H

#include <stddef.h>
#include <stdint.h>

#define CG_STATUS_VERSION   1u
#define CG_STATUS_MAX_NODES 8

typedef struct {
    uint8_t  node_id;
    uint8_t  online;
    uint8_t  level;        /* CG_LEVEL_* the gateway decided */
    uint8_t  source;       /* CG_SRC_* */
    uint8_t  node_level;   /* the node's own level */
    uint8_t  node_mode;    /* CG_MODE_* reported by the node */
    uint16_t flags;        /* CG_FLAG_*: sensors with a fresh reading */
    uint32_t seq;          /* last telemetry seq */
    uint32_t age_ms;       /* time since the last valid packet */
    uint32_t last_rtt_ms;  /* round trip seen by the node, CG_RTT_NONE if none */
    float    distance_cm;
    float    rise_cm_min;
    float    eta_merah_s;  /* < 0: no clear rise (see gateway_core.h) */
    float    temp_c;
    float    hum_pct;
    float    wind_ms;
    float    light_lux;
    float    rain_mm;
    float    battery_v;
} cg_node_status_t;

typedef struct {
    uint32_t         version;     /* CG_STATUS_VERSION */
    uint32_t         uptime_s;
    uint32_t         deadline_us;
    uint32_t         node_count;
    uint64_t         decisions;
    uint64_t         misses;
    uint32_t         lat_p50_us;
    uint32_t         lat_p99_us;
    uint32_t         lat_max_us;
    uint32_t         lat_mean_us;
    uint64_t         packets;     /* valid */
    uint64_t         stale;
    uint64_t         rejected;
    uint64_t         replies;
    uint64_t         send_errors;
    cg_node_status_t node[CG_STATUS_MAX_NODES];
} cg_status_t;

#ifdef __QNX__
#include <devctl.h>
/* devctl() on /dev/canalguard/status copies a cg_status_t from the gateway. */
#define DCMD_CANALGUARD_STATUS __DIOF(_DCMD_MISC, 0x43, cg_status_t)
#endif

/* Format s into buf. Returns the length (without the NUL), or -1 if buf is too
 * small; buf then holds an empty string. */
int cg_status_json(const cg_status_t *s, char *buf, size_t len);
int cg_status_text(const cg_status_t *s, char *buf, size_t len);

#endif /* CG_STATUS_H */
