/*
 * forecast.h - water rise-rate estimate for early warnings. Plain C, no OS calls.
 *
 * Keeps at most one distance sample per second from the last 90 s of node time
 * and fits a least-squares line through them. A positive rise rate means the
 * water is rising (the distance from the sensor down to the water is shrinking).
 */
#ifndef CG_FORECAST_H
#define CG_FORECAST_H

#include <stdint.h>

#define CG_FC_SLOTS          128
#define CG_FC_WINDOW_MS      90000u /* samples older than this are dropped */
#define CG_FC_MIN_SPACING_MS 1000u  /* keep at most one sample per second */
#define CG_FC_MIN_SAMPLES    5
#define CG_FC_MIN_SPAN_MS    15000u /* need this much history before estimating */

typedef struct {
    uint32_t t_ms[CG_FC_SLOTS]; /* node clock (uptime) of each sample */
    float    d_cm[CG_FC_SLOTS];
    int      head;              /* next slot to write */
    int      count;
} cg_forecast_t;

typedef struct {
    int      valid;          /* enough samples over a long enough span */
    float    rise_cm_min;    /* > 0: water rising */
    float    stderr_cm_min;  /* standard error of rise_cm_min */
    int      samples;
    uint32_t span_ms;
} cg_rise_t;

void cg_fc_reset(cg_forecast_t *f);

/* Add a reading taken at node time t_ms. Invalid distances are ignored. If the
 * clock goes backwards (the node rebooted), the history is cleared first. */
void cg_fc_add(cg_forecast_t *f, uint32_t t_ms, float distance_cm);

cg_rise_t cg_fc_rise(const cg_forecast_t *f);

/* Seconds until the distance reaches red_cm at this rise rate: -1 if the water
 * isn't rising, 0 if it's already there. */
float cg_fc_eta_s(float distance_cm, float rise_cm_min, float red_cm);

#endif /* CG_FORECAST_H */
