#include <string.h>

#include "canalguard_proto.h"
#include "cg_test.h"

static cg_telemetry_t sample_telemetry(void)
{
    cg_telemetry_t t;
    memset(&t, 0, sizeof t);
    t.node_id = 1;
    t.flags = CG_FLAG_DHT_OK | CG_FLAG_ULTRASONIC_OK;
    t.seq = 42;
    t.uptime_ms = 123456;
    t.distance_cm = 47.5f;
    t.temp_c = 28.3f;
    t.hum_pct = 81.0f;
    t.wind_ms = 1.2f;
    t.light_lux = 5400.0f;
    t.rain_mm = 3.5f;
    t.battery_v = 12.4f;
    t.node_level = CG_LEVEL_KUNING;
    t.mode = CG_MODE_GATEWAY;
    t.last_rtt_ms = 7;
    cg_telemetry_seal(&t);
    return t;
}

static cg_command_t sample_command(void)
{
    cg_command_t c;
    memset(&c, 0, sizeof c);
    c.node_id = 1;
    c.level = CG_LEVEL_MERAH;
    c.source = CG_SRC_THRESHOLD;
    c.seq = 9;
    c.ack_seq = 42;
    c.rise_cm_min = 2.5f;
    c.eta_merah_s = -1.0f;
    c.decision_us = 180;
    cg_command_seal(&c);
    return c;
}

static void crc32_matches_zlib_check_value(void)
{
    CHECK_EQ(cg_crc32("123456789", 9), 0xCBF43926u);
    CHECK_EQ(cg_crc32("", 0), 0x00000000u);
}

static void wire_layout_is_fixed(void)
{
    CHECK_EQ(sizeof(cg_telemetry_t), 52);
    CHECK_EQ(offsetof(cg_telemetry_t, seq), 8);
    CHECK_EQ(offsetof(cg_telemetry_t, distance_cm), 16);
    CHECK_EQ(offsetof(cg_telemetry_t, node_level), 44);
    CHECK_EQ(offsetof(cg_telemetry_t, crc32), 48);
    CHECK_EQ(sizeof(cg_command_t), 32);
    CHECK_EQ(offsetof(cg_command_t, ack_seq), 12);
    CHECK_EQ(offsetof(cg_command_t, crc32), 28);

    unsigned char b[sizeof(cg_telemetry_t)];
    cg_telemetry_t t = sample_telemetry();
    memcpy(b, &t, sizeof t);
    CHECK(memcmp(b, "CGTM", 4) == 0); /* magic reads as text on the wire */
    CHECK_EQ(b[4], CG_PROTO_VERSION);
    CHECK_EQ(b[8], 42);               /* seq is little-endian */
    CHECK_EQ(b[9], 0);

    cg_command_t c = sample_command();
    memcpy(b, &c, sizeof c);
    CHECK(memcmp(b, "CGCM", 4) == 0);
}

static void telemetry_round_trip(void)
{
    cg_telemetry_t t = sample_telemetry();
    cg_telemetry_t out;
    unsigned char buf[sizeof t];
    memcpy(buf, &t, sizeof t);
    memset(&out, 0xAA, sizeof out);
    CHECK_EQ(cg_telemetry_check(buf, sizeof buf, &out), CG_OK);
    CHECK(memcmp(&out, &t, sizeof t) == 0);
}

static void telemetry_rejects_bad_size(void)
{
    cg_telemetry_t t = sample_telemetry();
    unsigned char buf[sizeof t + 1];
    memcpy(buf, &t, sizeof t);
    buf[sizeof t] = 0;
    CHECK_EQ(cg_telemetry_check(buf, sizeof t - 1, NULL), CG_ERR_SIZE);
    CHECK_EQ(cg_telemetry_check(buf, sizeof t + 1, NULL), CG_ERR_SIZE);
    CHECK_EQ(cg_telemetry_check(buf, 0, NULL), CG_ERR_SIZE);
}

static void telemetry_rejects_bad_magic_and_version(void)
{
    cg_telemetry_t t = sample_telemetry();
    t.magic = CG_MAGIC_COMMAND; /* a command sent to the wrong port */
    t.crc32 = cg_crc32(&t, offsetof(cg_telemetry_t, crc32));
    CHECK_EQ(cg_telemetry_check(&t, sizeof t, NULL), CG_ERR_MAGIC);

    t = sample_telemetry();
    t.version = CG_PROTO_VERSION + 1;
    t.crc32 = cg_crc32(&t, offsetof(cg_telemetry_t, crc32));
    CHECK_EQ(cg_telemetry_check(&t, sizeof t, NULL), CG_ERR_VERSION);
}

static void telemetry_rejects_every_single_bit_flip(void)
{
    cg_telemetry_t t = sample_telemetry();
    unsigned char buf[sizeof t];
    int accepted = 0;
    for (size_t i = 0; i < sizeof t; i++) {
        for (int bit = 0; bit < 8; bit++) {
            memcpy(buf, &t, sizeof t);
            buf[i] ^= (unsigned char)(1u << bit);
            if (cg_telemetry_check(buf, sizeof buf, NULL) == CG_OK)
                accepted++;
        }
    }
    CHECK_EQ(accepted, 0);
}

static void telemetry_rejects_out_of_range_fields(void)
{
    cg_telemetry_t t = sample_telemetry();
    t.node_level = CG_LEVEL_MERAH + 1;
    t.crc32 = cg_crc32(&t, offsetof(cg_telemetry_t, crc32));
    CHECK_EQ(cg_telemetry_check(&t, sizeof t, NULL), CG_ERR_RANGE);

    t = sample_telemetry();
    t.mode = CG_MODE_FALLBACK + 1;
    t.crc32 = cg_crc32(&t, offsetof(cg_telemetry_t, crc32));
    CHECK_EQ(cg_telemetry_check(&t, sizeof t, NULL), CG_ERR_RANGE);
}

static void command_round_trip(void)
{
    cg_command_t c = sample_command();
    cg_command_t out;
    unsigned char buf[sizeof c];
    memcpy(buf, &c, sizeof c);
    memset(&out, 0xAA, sizeof out);
    CHECK_EQ(cg_command_check(buf, sizeof buf, &out), CG_OK);
    CHECK(memcmp(&out, &c, sizeof c) == 0);
}

static void command_rejects_bad_packets(void)
{
    cg_command_t c = sample_command();
    CHECK_EQ(cg_command_check(&c, sizeof c - 1, NULL), CG_ERR_SIZE);

    cg_telemetry_t t = sample_telemetry(); /* telemetry is not a command */
    CHECK_EQ(cg_command_check(&t, sizeof c, NULL), CG_ERR_MAGIC);

    c.version = CG_PROTO_VERSION + 1;
    c.crc32 = cg_crc32(&c, offsetof(cg_command_t, crc32));
    CHECK_EQ(cg_command_check(&c, sizeof c, NULL), CG_ERR_VERSION);

    c = sample_command();
    c.level = CG_LEVEL_MERAH + 1;
    c.crc32 = cg_crc32(&c, offsetof(cg_command_t, crc32));
    CHECK_EQ(cg_command_check(&c, sizeof c, NULL), CG_ERR_RANGE);

    c = sample_command();
    c.source = CG_SRC_SENSOR_LOST + 1;
    c.crc32 = cg_crc32(&c, offsetof(cg_command_t, crc32));
    CHECK_EQ(cg_command_check(&c, sizeof c, NULL), CG_ERR_RANGE);

    c = sample_command();
    unsigned char buf[sizeof c];
    int accepted = 0;
    for (size_t i = 0; i < sizeof c; i++) {
        for (int bit = 0; bit < 8; bit++) {
            memcpy(buf, &c, sizeof c);
            buf[i] ^= (unsigned char)(1u << bit);
            if (cg_command_check(buf, sizeof buf, NULL) == CG_OK)
                accepted++;
        }
    }
    CHECK_EQ(accepted, 0);
}

void test_proto_all(void)
{
    RUN(crc32_matches_zlib_check_value);
    RUN(wire_layout_is_fixed);
    RUN(telemetry_round_trip);
    RUN(telemetry_rejects_bad_size);
    RUN(telemetry_rejects_bad_magic_and_version);
    RUN(telemetry_rejects_every_single_bit_flip);
    RUN(telemetry_rejects_out_of_range_fields);
    RUN(command_round_trip);
    RUN(command_rejects_bad_packets);
}
