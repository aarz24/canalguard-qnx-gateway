#include "gateway_core.h"

#include <string.h>

#include "alert_logic.h"

void cg_node_init(cg_node_t *n, uint8_t node_id)
{
    memset(n, 0, sizeof *n);
    n->node_id = node_id;
    n->level = CG_LEVEL_HIJAU;
    n->source = CG_SRC_THRESHOLD;
}

static int is_new_reading(const cg_node_t *n, const cg_telemetry_t *t)
{
    if (!n->have_last)
        return 1;
    if ((int32_t)(t->seq - n->last.seq) > 0)
        return 1;
    /* seq went back: a reboot if uptime also jumped back a lot, otherwise reordering */
    return t->uptime_ms + CG_REBOOT_BACKSTEP_MS < n->last.uptime_ms;
}

int cg_node_on_telemetry(cg_node_t *n, const cg_telemetry_t *t, uint64_t now_ms, cg_command_t *cmd)
{
    int fresh = is_new_reading(n, t);

    if (fresh) {
        if (t->flags & CG_FLAG_ULTRASONIC_OK) {
            n->level = cg_threshold_level(n->level, t->distance_cm);
            n->source = CG_SRC_THRESHOLD;
        } else {
            /* the node sent its last good distance again: hold the level */
            n->source = CG_SRC_SENSOR_LOST;
        }
        n->last = *t;
        n->have_last = 1;
        n->fresh++;
    } else {
        n->stale++;
    }
    n->last_rx_ms = now_ms;
    n->online = 1; /* any valid packet, new or not, proves the link works */

    memset(cmd, 0, sizeof *cmd);
    cmd->node_id = n->node_id;
    cmd->level = n->level;
    cmd->source = n->source;
    cmd->seq = ++n->cmd_seq;
    cmd->ack_seq = t->seq;
    cmd->rise_cm_min = 0.0f;
    cmd->eta_merah_s = -1.0f;
    return fresh;
}

int cg_node_check_link(cg_node_t *n, uint64_t now_ms)
{
    if (!n->online)
        return 0;
    if (now_ms < n->last_rx_ms || now_ms - n->last_rx_ms < CG_LINK_TIMEOUT_MS)
        return 0;
    n->online = 0;
    return 1;
}

const char *cg_level_name(uint8_t level)
{
    switch (level) {
    case CG_LEVEL_HIJAU:  return "HIJAU";
    case CG_LEVEL_KUNING: return "KUNING";
    case CG_LEVEL_MERAH:  return "MERAH";
    default:              return "?";
    }
}

const char *cg_source_name(uint8_t source)
{
    switch (source) {
    case CG_SRC_THRESHOLD:   return "threshold";
    case CG_SRC_PREDICTIVE:  return "predictive";
    case CG_SRC_SENSOR_LOST: return "sensor-lost";
    default:                 return "?";
    }
}
