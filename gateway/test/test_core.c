#include <string.h>

#include "alert_logic.h"
#include "canalguard_proto.h"
#include "cg_test.h"
#include "gateway_core.h"

static cg_telemetry_t reading(uint32_t seq, uint32_t uptime_ms, float distance_cm)
{
    cg_telemetry_t t;
    memset(&t, 0, sizeof t);
    t.node_id = 1;
    t.flags = CG_FLAG_ULTRASONIC_OK | CG_FLAG_DHT_OK;
    t.seq = seq;
    t.uptime_ms = uptime_ms;
    t.distance_cm = distance_cm;
    return t;
}

static void first_reading_sets_level_and_command(void)
{
    cg_node_t n;
    cg_command_t c;
    cg_node_init(&n, 1);
    cg_telemetry_t t = reading(1, 3000, 45.0f);
    CHECK_EQ(cg_node_on_telemetry(&n, &t, 100, &c), 1);
    CHECK_EQ(n.level, CG_LEVEL_KUNING);
    CHECK_EQ(c.level, CG_LEVEL_KUNING);
    CHECK_EQ(c.source, CG_SRC_THRESHOLD);
    CHECK_EQ(c.node_id, 1);
    CHECK_EQ(c.ack_seq, 1);
    CHECK_EQ(c.seq, 1);
    CHECK(c.eta_merah_s < 0.0f);
    CHECK_EQ(n.last_rx_ms, 100);
}

static void duplicate_and_reordered_packets_are_stale(void)
{
    cg_node_t n;
    cg_command_t c;
    cg_node_init(&n, 1);
    cg_telemetry_t a = reading(10, 30000, 45.0f);
    cg_node_on_telemetry(&n, &a, 0, &c);

    cg_telemetry_t dup = reading(10, 30000, 20.0f);   /* same seq, other distance */
    CHECK_EQ(cg_node_on_telemetry(&n, &dup, 1, &c), 0);
    CHECK_EQ(c.level, CG_LEVEL_KUNING);               /* not MERAH: stale data ignored */
    CHECK_EQ(c.ack_seq, 10);

    cg_telemetry_t late = reading(9, 27000, 20.0f);    /* older packet arriving late */
    CHECK_EQ(cg_node_on_telemetry(&n, &late, 2, &c), 0);
    CHECK_EQ(n.level, CG_LEVEL_KUNING);
    CHECK_EQ(n.stale, 2);
    CHECK_EQ(c.seq, 3);                               /* every packet still gets a reply */
}

static void node_reboot_is_detected(void)
{
    cg_node_t n;
    cg_command_t c;
    cg_node_init(&n, 1);
    cg_telemetry_t before = reading(200, 600000, 80.0f);
    cg_node_on_telemetry(&n, &before, 0, &c);
    cg_telemetry_t after = reading(1, 2500, 25.0f);    /* seq and uptime restarted */
    CHECK_EQ(cg_node_on_telemetry(&n, &after, 1, &c), 1);
    CHECK_EQ(c.level, CG_LEVEL_MERAH);
}

static void missing_ultrasonic_reading_holds_level(void)
{
    cg_node_t n;
    cg_command_t c;
    cg_node_init(&n, 1);
    cg_telemetry_t t = reading(1, 3000, 25.0f);
    cg_node_on_telemetry(&n, &t, 0, &c);
    CHECK_EQ(c.level, CG_LEVEL_MERAH);

    cg_telemetry_t lost = reading(2, 6000, 90.0f);     /* fallback distance, no fresh echo */
    lost.flags = CG_FLAG_DHT_OK;
    CHECK_EQ(cg_node_on_telemetry(&n, &lost, 1, &c), 1);
    CHECK_EQ(c.level, CG_LEVEL_MERAH);
    CHECK_EQ(c.source, CG_SRC_SENSOR_LOST);

    cg_telemetry_t back = reading(3, 9000, 90.0f);
    cg_node_on_telemetry(&n, &back, 2, &c);
    CHECK_EQ(c.level, CG_LEVEL_HIJAU);
    CHECK_EQ(c.source, CG_SRC_THRESHOLD);
}

static void command_survives_the_wire(void)
{
    cg_node_t n;
    cg_command_t c, out;
    memset(&out, 0, sizeof out); /* check() only fills it on success */
    cg_node_init(&n, 7);
    cg_telemetry_t t = reading(5, 15000, 28.0f);
    t.node_id = 7;
    cg_node_on_telemetry(&n, &t, 0, &c);
    c.decision_us = 42;
    cg_command_seal(&c);
    CHECK_EQ(cg_command_check(&c, sizeof c, &out), CG_OK);
    CHECK_EQ(out.node_id, 7);
    CHECK_EQ(out.level, CG_LEVEL_MERAH);
    CHECK_EQ(out.decision_us, 42);
}

static void silent_node_goes_offline_once_and_comes_back(void)
{
    cg_node_t n;
    cg_command_t c;
    cg_node_init(&n, 1);
    CHECK_EQ(n.online, 0);
    cg_telemetry_t t = reading(1, 3000, 45.0f);
    cg_node_on_telemetry(&n, &t, 1000, &c);
    CHECK_EQ(n.online, 1);

    CHECK_EQ(cg_node_check_link(&n, 1000 + CG_LINK_TIMEOUT_MS - 1), 0);
    CHECK_EQ(n.online, 1);
    CHECK_EQ(cg_node_check_link(&n, 1000 + CG_LINK_TIMEOUT_MS), 1);
    CHECK_EQ(n.online, 0);
    CHECK_EQ(n.level, CG_LEVEL_KUNING);                                   /* level kept while offline */
    CHECK_EQ(cg_node_check_link(&n, 1000 + CG_LINK_TIMEOUT_MS + 500), 0); /* reported only once */

    cg_telemetry_t back = reading(2, 16000, 45.0f);
    cg_node_on_telemetry(&n, &back, 15000, &c);
    CHECK_EQ(n.online, 1);
    CHECK_EQ(cg_node_check_link(&n, 15000 + 1000), 0);
}

static void link_check_ignores_unknown_nodes_and_clock_steps(void)
{
    cg_node_t n;
    cg_command_t c;
    cg_node_init(&n, 1);
    CHECK_EQ(cg_node_check_link(&n, 50000), 0); /* never heard from: nothing to report */
    cg_telemetry_t t = reading(1, 3000, 80.0f);
    cg_node_on_telemetry(&n, &t, 20000, &c);
    CHECK_EQ(cg_node_check_link(&n, 19000), 0); /* clock reads earlier than the packet */
    CHECK_EQ(n.online, 1);
}

static void duplicate_packet_still_counts_as_link_alive(void)
{
    cg_node_t n;
    cg_command_t c;
    cg_node_init(&n, 1);
    cg_telemetry_t t = reading(5, 15000, 80.0f);
    cg_node_on_telemetry(&n, &t, 1000, &c);
    cg_node_on_telemetry(&n, &t, 9000, &c); /* same seq again, 8 s later */
    CHECK_EQ(cg_node_check_link(&n, 1000 + CG_LINK_TIMEOUT_MS), 0);
    CHECK_EQ(n.online, 1);
}

/* One reading every 3 s of node time, like the real node. */
static void feed(cg_node_t *n, uint32_t i, float d, cg_command_t *c)
{
    cg_telemetry_t t = reading(i + 1u, 5000u + i * 3000u, d);
    cg_node_on_telemetry(n, &t, (uint64_t)i * 3000u, c);
}

static cg_node_t fn; /* forecast state is about 1 KB, kept off the stack */

static void early_warning_comes_before_50cm_on_a_steady_rise(void)
{
    cg_command_t c;
    cg_node_init(&fn, 1);
    float first_d = -1.0f;
    uint8_t first_src = 0xFF;
    int merah_early = 0;
    for (uint32_t i = 0; i <= 275; i++) { /* 4 cm/min = 0.2 cm per 3 s, 80 -> 25 cm */
        float d = 80.0f - 0.2f * (float)i;
        feed(&fn, i, d, &c);
        if (c.level >= CG_LEVEL_KUNING && first_d < 0.0f) {
            first_d = d;
            first_src = c.source;
        }
        if (c.level == CG_LEVEL_MERAH && d > CG_RED_CM)
            merah_early = 1;
        if (i == 150) { /* 50 cm: KUNING by threshold now, ETA 20 cm / 4 cm/min = 300 s */
            CHECK(c.rise_cm_min > 3.9f && c.rise_cm_min < 4.1f);
            CHECK(c.eta_merah_s > 290.0f && c.eta_merah_s < 310.0f);
        }
    }
    CHECK(first_d > 50.0f);
    CHECK(first_d <= 70.6f); /* not before the 10-minute rule allows: 70 cm at 4 cm/min */
    CHECK_EQ(first_src, CG_SRC_PREDICTIVE);
    CHECK_EQ(merah_early, 0);
    CHECK_EQ(c.level, CG_LEVEL_MERAH);
    CHECK_EQ(c.source, CG_SRC_THRESHOLD);
}

static void missing_echo_breaks_forecast_streaks(void)
{
    cg_command_t c;
    cg_node_init(&fn, 1);
    /* Two clear rises at 15 and 18 s, then a missing echo. */
    for (uint32_t i = 0; i < 7; i++)
        feed(&fn, i, 80.0f - (float)i, &c);
    CHECK_EQ(fn.early_streak, 2);
    cg_telemetry_t lost = reading(8, 26000, 74.0f);
    lost.flags = CG_FLAG_DHT_OK;
    cg_node_on_telemetry(&fn, &lost, 21000, &c);
    CHECK_EQ(c.source, CG_SRC_SENSOR_LOST);
    CHECK_EQ(fn.early_streak, 0);
    for (uint32_t i = 8; i < 10; i++) {
        feed(&fn, i, 80.0f - (float)i, &c);
        CHECK_EQ(c.level, CG_LEVEL_HIJAU);
        CHECK(c.eta_merah_s < 0.0f);
    }
    feed(&fn, 10, 70.0f, &c);
    CHECK_EQ(c.level, CG_LEVEL_KUNING);
    CHECK_EQ(c.source, CG_SRC_PREDICTIVE);
    CHECK(c.eta_merah_s > 0.0f);

    lost.seq = 12;
    lost.uptime_ms = 38000;
    cg_node_on_telemetry(&fn, &lost, 33000, &c);
    CHECK_EQ(c.level, CG_LEVEL_KUNING);
    CHECK_EQ(c.source, CG_SRC_SENSOR_LOST);
    CHECK(c.eta_merah_s < 0.0f);
    CHECK(c.rise_cm_min == 0.0f);
    CHECK(fn.eta_merah_s < 0.0f);
    CHECK(fn.rise_cm_min == 0.0f);
    feed(&fn, 12, 68.0f, &c);
    CHECK(c.eta_merah_s < 0.0f);
}

static void prediction_never_gives_merah(void)
{
    cg_command_t c;
    cg_node_init(&fn, 1);
    int merah_early = 0, predicted = 0;
    for (uint32_t i = 0; i <= 23; i++) { /* 60 cm/min: 3 cm per step, 100 -> 31 cm */
        float d = 100.0f - 3.0f * (float)i;
        feed(&fn, i, d, &c);
        merah_early |= (c.level == CG_LEVEL_MERAH);
        predicted |= (c.source == CG_SRC_PREDICTIVE);
    }
    CHECK_EQ(merah_early, 0);
    CHECK_EQ(predicted, 1);
    CHECK_EQ(c.level, CG_LEVEL_KUNING);
    feed(&fn, 24, 28.0f, &c);
    CHECK_EQ(c.level, CG_LEVEL_MERAH);
}

static void falling_water_never_warns_early(void)
{
    cg_command_t c;
    cg_node_init(&fn, 1);
    int predicted = 0;
    for (uint32_t i = 0; i <= 300; i++) { /* 20 -> 80 cm at 4 cm/min */
        feed(&fn, i, 20.0f + 0.2f * (float)i, &c);
        predicted |= (c.source == CG_SRC_PREDICTIVE);
    }
    CHECK_EQ(predicted, 0);
    CHECK_EQ(c.level, CG_LEVEL_HIJAU);
}

static void noisy_water_never_warns_early(void)
{
    cg_command_t c;
    uint32_t s = 4242u;
    int predicted = 0, eta_shown = 0, eta_soon = 0;
    for (int run = 0; run < 20; run++) { /* 20 runs of 10 minutes at 51 +- 2 cm and 60 +- 2 cm */
        cg_node_init(&fn, 1);
        float base = (run % 2) ? 60.0f : 51.0f;
        for (uint32_t i = 0; i < 200; i++) {
            s = s * 1664525u + 1013904223u;
            float noise = ((float)(s >> 24) - 128.0f) / 128.0f * 2.0f;
            feed(&fn, i, base + noise, &c);
            predicted |= (c.source == CG_SRC_PREDICTIVE);
            eta_shown += (c.eta_merah_s >= 0.0f);
            eta_soon += (c.eta_merah_s >= 0.0f && c.eta_merah_s <= CG_EARLY_ETA_S);
        }
    }
    CHECK_EQ(predicted, 0);
    /* Noise rarely gets an ETA (3 of these 4000 decisions), and never one inside the warning horizon. */
    CHECK(eta_shown <= 4);
    CHECK_EQ(eta_soon, 0);
}

static void slow_creep_has_a_rise_but_no_eta_before_it_is_clear(void)
{
    cg_command_t c;
    cg_node_init(&fn, 1);
    feed(&fn, 0, 90.0f, &c);
    feed(&fn, 1, 89.9f, &c); /* 2 cm/min, but too little history to call it a rise */
    CHECK(c.eta_merah_s < 0.0f);
    for (uint32_t i = 2; i <= 40; i++) /* 0.5 cm/min: real, but below the 1 cm/min rule */
        feed(&fn, i, 90.0f - 0.025f * (float)i, &c);
    CHECK(c.rise_cm_min > 0.4f && c.rise_cm_min < 0.6f);
    CHECK(c.eta_merah_s < 0.0f);
    CHECK_EQ(c.level, CG_LEVEL_HIJAU);
}

static void early_warning_clears_when_the_rise_stops(void)
{
    cg_command_t c;
    cg_node_init(&fn, 1);
    uint32_t i = 0;
    for (; i <= 70; i++) /* 80 -> 66 cm at 4 cm/min */
        feed(&fn, i, 80.0f - 0.2f * (float)i, &c);
    CHECK_EQ(c.level, CG_LEVEL_KUNING);
    CHECK_EQ(c.source, CG_SRC_PREDICTIVE);
    for (uint32_t k = 0; k < 50; k++, i++) /* flat at 66 cm for 150 s */
        feed(&fn, i, 66.0f, &c);
    CHECK_EQ(c.level, CG_LEVEL_HIJAU);
    CHECK_EQ(c.source, CG_SRC_THRESHOLD);
    CHECK(c.eta_merah_s < 0.0f || c.eta_merah_s > CG_EARLY_ETA_S);
}

void test_core_all(void)
{
    RUN(early_warning_comes_before_50cm_on_a_steady_rise);
    RUN(missing_echo_breaks_forecast_streaks);
    RUN(prediction_never_gives_merah);
    RUN(falling_water_never_warns_early);
    RUN(noisy_water_never_warns_early);
    RUN(slow_creep_has_a_rise_but_no_eta_before_it_is_clear);
    RUN(early_warning_clears_when_the_rise_stops);
    RUN(first_reading_sets_level_and_command);
    RUN(duplicate_and_reordered_packets_are_stale);
    RUN(node_reboot_is_detected);
    RUN(missing_ultrasonic_reading_holds_level);
    RUN(command_survives_the_wire);
    RUN(silent_node_goes_offline_once_and_comes_back);
    RUN(link_check_ignores_unknown_nodes_and_clock_steps);
    RUN(duplicate_packet_still_counts_as_link_alive);
}
