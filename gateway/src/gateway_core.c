#include "gateway_core.h"

#include <string.h>

#include "alert_logic.h"

void cg_node_init(cg_node_t *n, uint8_t node_id)
{
    memset(n, 0, sizeof *n);
    n->node_id = node_id;
    n->level = CG_LEVEL_HIJAU;
    n->thr_level = CG_LEVEL_HIJAU;
    n->source = CG_SRC_THRESHOLD;
    n->eta_merah_s = -1.0f;
    cg_fc_reset(&n->fc);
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

/* Threshold level plus the rise-rate early warning, for a reading with a fresh distance. */
static void decide(cg_node_t *n, const cg_telemetry_t *t)
{
    float d = t->distance_cm;
    n->thr_level = cg_threshold_level(n->thr_level, d);

    cg_fc_add(&n->fc, t->uptime_ms, d);
    cg_rise_t r = cg_fc_rise(&n->fc);
    /* A clear rise: fast enough to matter and well above the noise. */
    int rising = r.valid && r.rise_cm_min >= CG_EARLY_RISE_CM_MIN &&
                 r.rise_cm_min >= CG_EARLY_T * r.stderr_cm_min;
    float eta = rising ? cg_fc_eta_s(d, r.rise_cm_min, CG_RED_CM) : -1.0f;
    n->rise_cm_min = r.valid ? r.rise_cm_min : 0.0f;
    /* The ETA is reported only after CG_EARLY_STREAK clear rises in a row, so sensor noise
     * doesn't show up as "MERAH in N min". */
    n->rise_streak = rising ? (n->rise_streak < CG_EARLY_STREAK ? n->rise_streak + 1 : n->rise_streak) : 0;
    n->eta_merah_s = n->rise_streak >= CG_EARLY_STREAK ? eta : -1.0f;

    int warn = rising && eta >= 0.0f && eta <= CG_EARLY_ETA_S;
    if (warn) {
        n->clear_streak = 0;
        if (n->early_streak < CG_EARLY_STREAK)
            n->early_streak++;
        if (n->early_streak >= CG_EARLY_STREAK)
            n->early = 1;
    } else {
        n->early_streak = 0;
        if (n->clear_streak < CG_EARLY_STREAK)
            n->clear_streak++;
        if (n->clear_streak >= CG_EARLY_STREAK)
            n->early = 0;
    }

    /* The early warning can raise HIJAU to KUNING, never more: MERAH needs a measured distance. */
    uint8_t early_level = n->early ? CG_LEVEL_KUNING : CG_LEVEL_HIJAU;
    n->level = n->thr_level > early_level ? n->thr_level : early_level;
    n->source = (n->early && n->thr_level < CG_LEVEL_KUNING) ? CG_SRC_PREDICTIVE : CG_SRC_THRESHOLD;
}

int cg_node_on_telemetry(cg_node_t *n, const cg_telemetry_t *t, uint64_t now_ms, cg_command_t *cmd)
{
    int fresh = is_new_reading(n, t);

    if (fresh) {
        if (t->flags & CG_FLAG_ULTRASONIC_OK) {
            decide(n, t);
        } else {
            /* Hold any warning already issued. A missing echo conveys neither a
             * rise nor a clear, and breaks every run of consecutive readings. */
            n->source = CG_SRC_SENSOR_LOST;
            n->eta_merah_s = -1.0f;
            n->rise_cm_min = 0.0f;
            n->rise_streak = n->early_streak = n->clear_streak = 0;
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
    cmd->rise_cm_min = n->rise_cm_min;
    cmd->eta_merah_s = n->eta_merah_s;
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
