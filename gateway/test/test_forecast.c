#include <math.h>
#include <stdint.h>

#include "cg_test.h"
#include "forecast.h"

static cg_forecast_t f; /* about 1 KB, kept off the stack */

static int near(float a, float b, float tol)
{
    return fabsf(a - b) <= tol;
}

static void needs_enough_samples_and_span(void)
{
    cg_fc_reset(&f);
    for (uint32_t i = 0; i < 4; i++)
        cg_fc_add(&f, 1000u + i * 3000u, 80.0f - 0.1f * (float)i);
    CHECK_EQ(cg_fc_rise(&f).valid, 0); /* 4 samples */
    cg_fc_add(&f, 1000u + 12000u, 79.6f);
    CHECK_EQ(cg_fc_rise(&f).valid, 0); /* 5 samples but only 12 s of history */
    cg_fc_add(&f, 1000u + 15000u, 79.5f);
    cg_rise_t r = cg_fc_rise(&f);
    CHECK_EQ(r.valid, 1);
    CHECK_EQ(r.samples, 6);
    CHECK_EQ(r.span_ms, 15000);
}

static void rate_matches_a_straight_line(void)
{
    cg_fc_reset(&f);
    for (uint32_t i = 0; i <= 20; i++) /* 2 cm/min rise: distance -0.1 cm every 3 s */
        cg_fc_add(&f, 5000u + i * 3000u, 80.0f - 0.1f * (float)i);
    cg_rise_t r = cg_fc_rise(&f);
    CHECK_EQ(r.valid, 1);
    CHECK(near(r.rise_cm_min, 2.0f, 0.1f));
    CHECK(r.stderr_cm_min < 0.01f);

    cg_fc_reset(&f);
    for (uint32_t i = 0; i <= 20; i++) /* falling water gives a negative rate */
        cg_fc_add(&f, 5000u + i * 3000u, 40.0f + 0.2f * (float)i);
    CHECK(near(cg_fc_rise(&f).rise_cm_min, -4.0f, 0.1f));
}

static void rate_is_close_with_small_noise(void)
{
    cg_fc_reset(&f);
    uint32_t s = 777u;
    for (uint32_t i = 0; i <= 30; i++) {
        s = s * 1664525u + 1013904223u;
        float noise = ((float)(s >> 24) - 128.0f) / 128.0f * 0.3f; /* +-0.3 cm */
        cg_fc_add(&f, i * 3000u, 90.0f - 0.2f * (float)i + noise); /* 4 cm/min */
    }
    cg_rise_t r = cg_fc_rise(&f);
    CHECK(near(r.rise_cm_min, 4.0f, 0.4f));
    CHECK(r.stderr_cm_min > 0.0f);
    CHECK(r.rise_cm_min > 3.0f * r.stderr_cm_min);
}

static void keeps_one_sample_per_second(void)
{
    cg_fc_reset(&f);
    for (uint32_t i = 0; i < 100; i++) /* every 100 ms for 10 s */
        cg_fc_add(&f, 20000u + i * 100u, 70.0f);
    CHECK(f.count >= 10 && f.count <= 11);
}

static void drops_samples_older_than_the_window(void)
{
    cg_fc_reset(&f);
    for (uint32_t i = 0; i <= 100; i++) /* 300 s at 3 s steps */
        cg_fc_add(&f, i * 3000u, 70.0f);
    cg_rise_t r = cg_fc_rise(&f);
    CHECK(f.count <= 31);
    CHECK(r.span_ms <= CG_FC_WINDOW_MS);
    CHECK(r.span_ms >= CG_FC_WINDOW_MS - 3000u);
}

static void survives_node_clock_wraparound(void)
{
    cg_fc_reset(&f);
    for (uint32_t i = 0; i <= 20; i++) /* uptime counter wraps past 2^32 ms mid-series */
        cg_fc_add(&f, 0xFFFF0000u + i * 3000u, 80.0f - 0.1f * (float)i);
    cg_rise_t r = cg_fc_rise(&f);
    CHECK_EQ(r.valid, 1);
    CHECK_EQ(r.samples, 21);
    CHECK(near(r.rise_cm_min, 2.0f, 0.1f));
}

static void resets_when_the_clock_goes_back(void)
{
    cg_fc_reset(&f);
    for (uint32_t i = 0; i < 10; i++)
        cg_fc_add(&f, 600000u + i * 3000u, 60.0f);
    cg_fc_add(&f, 2500u, 60.0f); /* the node rebooted */
    CHECK_EQ(f.count, 1);
}

static void ignores_invalid_distances(void)
{
    cg_fc_reset(&f);
    cg_fc_add(&f, 1000u, 0.0f);
    cg_fc_add(&f, 2000u, -1.0f);
    cg_fc_add(&f, 3000u, NAN);
    cg_fc_add(&f, 4000u, 5000.0f);
    CHECK_EQ(f.count, 0);
    cg_fc_add(&f, 5000u, 60.0f);
    CHECK_EQ(f.count, 1);
}

static void eta_math(void)
{
    CHECK(near(cg_fc_eta_s(50.0f, 4.0f, 30.0f), 300.0f, 0.01f));
    CHECK(near(cg_fc_eta_s(30.5f, 1.0f, 30.0f), 30.0f, 0.01f));
    CHECK(near(cg_fc_eta_s(25.0f, 4.0f, 30.0f), 0.0f, 0.01f));
    CHECK(cg_fc_eta_s(60.0f, 0.0f, 30.0f) < 0.0f);
    CHECK(cg_fc_eta_s(60.0f, -2.0f, 30.0f) < 0.0f);
}

void test_forecast_all(void)
{
    RUN(needs_enough_samples_and_span);
    RUN(rate_matches_a_straight_line);
    RUN(rate_is_close_with_small_noise);
    RUN(keeps_one_sample_per_second);
    RUN(drops_samples_older_than_the_window);
    RUN(survives_node_clock_wraparound);
    RUN(resets_when_the_clock_goes_back);
    RUN(ignores_invalid_distances);
    RUN(eta_math);
}
