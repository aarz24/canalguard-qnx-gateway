/*
 * canalguard_proto.h - UDP wire format shared by the ESP32 sensor node (C++)
 * and the QNX gateway (C).
 *
 * Both packets are packed little-endian structs whose fields sit on their
 * natural alignment, so the same bytes mean the same thing on Xtensa (ESP32)
 * and x86_64 (QNX). The last field is a CRC-32 (zlib/IEEE) of every byte
 * before it.
 *
 * Node -> gateway: cg_telemetry_t to UDP port CG_PORT_GATEWAY, sent from
 * CG_PORT_NODE. Gateway -> node: cg_command_t back to the sender's address.
 */
#ifndef CANALGUARD_PROTO_H
#define CANALGUARD_PROTO_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#define CG_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define CG_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#define CG_PROTO_VERSION 1u
#define CG_PORT_GATEWAY  5005u /* gateway listens here */
#define CG_PORT_NODE     5006u /* node sends from, and listens on, this port */

/* "CGTM" and "CGCM" read as little-endian 32-bit values. */
#define CG_MAGIC_TELEMETRY 0x4D544743u
#define CG_MAGIC_COMMAND   0x4D434743u

/* Alert levels: same numbers as the ESP-NOW AlertPacket sent to the display. */
#define CG_LEVEL_HIJAU  0u
#define CG_LEVEL_KUNING 1u
#define CG_LEVEL_MERAH  2u

/* Why the gateway chose a level. */
#define CG_SRC_THRESHOLD   0u /* measured distance crossed a threshold */
#define CG_SRC_PREDICTIVE  1u /* early KUNING from the rise-rate forecast */
#define CG_SRC_SENSOR_LOST 2u /* no valid distance, level held */

/* cg_telemetry_t.flags: sensors that produced a fresh reading this cycle. */
#define CG_FLAG_DHT_OK        0x0001u
#define CG_FLAG_ULTRASONIC_OK 0x0002u
#define CG_FLAG_LIGHT_OK      0x0004u
#define CG_FLAG_WIND_OK       0x0008u
#define CG_FLAG_ADS_OK        0x0010u

/* cg_telemetry_t.mode */
#define CG_MODE_GATEWAY  0u /* node follows the gateway, gateway uploads to the cloud */
#define CG_MODE_FALLBACK 1u /* gateway silent: node decides and uploads by itself */

#define CG_RTT_NONE 0xFFFFu

typedef struct __attribute__((packed)) {
    uint32_t magic;       /* CG_MAGIC_TELEMETRY */
    uint8_t  version;     /* CG_PROTO_VERSION */
    uint8_t  node_id;
    uint16_t flags;       /* CG_FLAG_* */
    uint32_t seq;         /* +1 per packet, starts at 1 */
    uint32_t uptime_ms;   /* node millis() */
    float    distance_cm; /* ultrasonic distance to the water, <= 0 means no echo */
    float    temp_c;
    float    hum_pct;
    float    wind_ms;
    float    light_lux;
    float    rain_mm;     /* total since boot */
    float    battery_v;
    uint8_t  node_level;  /* level from the node's own thresholds */
    uint8_t  mode;        /* CG_MODE_* */
    uint16_t last_rtt_ms; /* previous telemetry -> command round trip, CG_RTT_NONE if none */
    uint32_t crc32;       /* CRC-32 of all bytes above */
} cg_telemetry_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;       /* CG_MAGIC_COMMAND */
    uint8_t  version;     /* CG_PROTO_VERSION */
    uint8_t  node_id;     /* node this command is for */
    uint8_t  level;       /* CG_LEVEL_* */
    uint8_t  source;      /* CG_SRC_* */
    uint32_t seq;         /* +1 per command */
    uint32_t ack_seq;     /* telemetry seq this command answers */
    float    rise_cm_min; /* water rise rate, > 0 means rising */
    float    eta_merah_s; /* seconds until MERAH at this rate, < 0 = not rising or unknown */
    uint32_t decision_us; /* packet received -> command sent, microseconds */
    uint32_t crc32;       /* CRC-32 of all bytes above */
} cg_command_t;

CG_STATIC_ASSERT(sizeof(float) == 4, "float must be IEEE-754 single precision");
CG_STATIC_ASSERT(sizeof(cg_telemetry_t) == 52, "telemetry wire size changed");
CG_STATIC_ASSERT(sizeof(cg_command_t) == 32, "command wire size changed");

/* Results of cg_telemetry_check() and cg_command_check(). */
enum {
    CG_OK          = 0,
    CG_ERR_SIZE    = 1,
    CG_ERR_MAGIC   = 2,
    CG_ERR_VERSION = 3,
    CG_ERR_CRC     = 4,
    CG_ERR_RANGE   = 5
};

/* CRC-32 as used by zlib, PNG and Ethernet: cg_crc32("123456789", 9) == 0xCBF43926. */
static inline uint32_t cg_crc32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    while (len--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

/* Fill in magic, version and CRC just before sending. */
static inline void cg_telemetry_seal(cg_telemetry_t *t)
{
    t->magic = CG_MAGIC_TELEMETRY;
    t->version = CG_PROTO_VERSION;
    t->crc32 = cg_crc32(t, offsetof(cg_telemetry_t, crc32));
}

static inline void cg_command_seal(cg_command_t *c)
{
    c->magic = CG_MAGIC_COMMAND;
    c->version = CG_PROTO_VERSION;
    c->crc32 = cg_crc32(c, offsetof(cg_command_t, crc32));
}

/* Validate a received datagram. On CG_OK, copies it to *out (if out is not NULL). */
static inline int cg_telemetry_check(const void *buf, size_t len, cg_telemetry_t *out)
{
    cg_telemetry_t t;
    if (len != sizeof t)
        return CG_ERR_SIZE;
    memcpy(&t, buf, sizeof t);
    if (t.magic != CG_MAGIC_TELEMETRY)
        return CG_ERR_MAGIC;
    if (t.version != CG_PROTO_VERSION)
        return CG_ERR_VERSION;
    if (t.crc32 != cg_crc32(&t, offsetof(cg_telemetry_t, crc32)))
        return CG_ERR_CRC;
    if (t.node_level > CG_LEVEL_MERAH || t.mode > CG_MODE_FALLBACK)
        return CG_ERR_RANGE;
    if (out)
        *out = t;
    return CG_OK;
}

static inline int cg_command_check(const void *buf, size_t len, cg_command_t *out)
{
    cg_command_t c;
    if (len != sizeof c)
        return CG_ERR_SIZE;
    memcpy(&c, buf, sizeof c);
    if (c.magic != CG_MAGIC_COMMAND)
        return CG_ERR_MAGIC;
    if (c.version != CG_PROTO_VERSION)
        return CG_ERR_VERSION;
    if (c.crc32 != cg_crc32(&c, offsetof(cg_command_t, crc32)))
        return CG_ERR_CRC;
    if (c.level > CG_LEVEL_MERAH || c.source > CG_SRC_SENSOR_LOST)
        return CG_ERR_RANGE;
    if (out)
        *out = c;
    return CG_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* CANALGUARD_PROTO_H */
