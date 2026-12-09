#include <string.h>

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

void test_core_all(void)
{
    RUN(first_reading_sets_level_and_command);
    RUN(duplicate_and_reordered_packets_are_stale);
    RUN(node_reboot_is_detected);
    RUN(missing_ultrasonic_reading_holds_level);
    RUN(command_survives_the_wire);
    RUN(silent_node_goes_offline_once_and_comes_back);
    RUN(link_check_ignores_unknown_nodes_and_clock_steps);
    RUN(duplicate_packet_still_counts_as_link_alive);
}
