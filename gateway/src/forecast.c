#include "forecast.h"

#include <math.h>
#include <string.h>

#include "alert_logic.h"

void cg_fc_reset(cg_forecast_t *f)
{
    memset(f, 0, sizeof *f);
}

static int oldest(const cg_forecast_t *f)
{
    return (f->head - f->count + CG_FC_SLOTS) % CG_FC_SLOTS;
}

static int newest(const cg_forecast_t *f)
{
    return (f->head - 1 + CG_FC_SLOTS) % CG_FC_SLOTS;
}

void cg_fc_add(cg_forecast_t *f, uint32_t t_ms, float distance_cm)
{
    if (!(distance_cm > 0.0f) || distance_cm > CG_MAX_VALID_CM)
        return;
    if (f->count > 0) {
        /* Unsigned differences stay correct when the node's 32-bit uptime wraps. */
        int32_t dt = (int32_t)(t_ms - f->t_ms[newest(f)]);
        if (dt < 0)
            cg_fc_reset(f); /* clock went back: the node rebooted */
        else if ((uint32_t)dt < CG_FC_MIN_SPACING_MS)
            return;
    }
    f->t_ms[f->head] = t_ms;
    f->d_cm[f->head] = distance_cm;
    f->head = (f->head + 1) % CG_FC_SLOTS;
    if (f->count < CG_FC_SLOTS)
        f->count++;
    while (f->count > 1 && t_ms - f->t_ms[oldest(f)] > CG_FC_WINDOW_MS)
        f->count--;
}

cg_rise_t cg_fc_rise(const cg_forecast_t *f)
{
    cg_rise_t r;
    memset(&r, 0, sizeof r);
    r.samples = f->count;
    if (f->count < 2)
        return r;

    const int n = f->count;
    const int first = oldest(f);
    const uint32_t t_new = f->t_ms[newest(f)];
    r.span_ms = t_new - f->t_ms[first];
    if (n < CG_FC_MIN_SAMPLES || r.span_ms < CG_FC_MIN_SPAN_MS)
        return r;

    /* Least-squares line distance = a + b * minutes, with time measured back from the newest sample. */
    double sx = 0.0, sy = 0.0;
    for (int k = 0, i = first; k < n; k++, i = (i + 1) % CG_FC_SLOTS) {
        sx -= (double)(t_new - f->t_ms[i]) / 60000.0;
        sy += f->d_cm[i];
    }
    const double mx = sx / n, my = sy / n;
    double sxx = 0.0, sxy = 0.0;
    for (int k = 0, i = first; k < n; k++, i = (i + 1) % CG_FC_SLOTS) {
        double dx = -(double)(t_new - f->t_ms[i]) / 60000.0 - mx;
        sxx += dx * dx;
        sxy += dx * (f->d_cm[i] - my);
    }
    if (!(sxx > 0.0))
        return r;
    const double slope = sxy / sxx; /* cm of distance per minute */

    double ssr = 0.0;
    for (int k = 0, i = first; k < n; k++, i = (i + 1) % CG_FC_SLOTS) {
        double dx = -(double)(t_new - f->t_ms[i]) / 60000.0 - mx;
        double e = f->d_cm[i] - (my + slope * dx);
        ssr += e * e;
    }
    r.valid = 1;
    r.rise_cm_min = (float)(-slope);
    r.stderr_cm_min = (n > 2) ? (float)sqrt(ssr / (double)(n - 2) / sxx) : 0.0f;
    return r;
}

float cg_fc_eta_s(float distance_cm, float rise_cm_min, float red_cm)
{
    if (!(rise_cm_min > 0.05f))
        return -1.0f;
    if (distance_cm <= red_cm)
        return 0.0f;
    return (distance_cm - red_cm) / rise_cm_min * 60.0f;
}
