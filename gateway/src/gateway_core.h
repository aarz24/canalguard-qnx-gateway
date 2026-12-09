/*
 * gateway_core.h - per-node decision state of the gateway. Plain C with no OS
 * calls: unit-tested on the build machine, used by canalguardd on QNX.
 */
#ifndef CG_GATEWAY_CORE_H
#define CG_GATEWAY_CORE_H

#include <stdint.h>

#include "canalguard_proto.h"

/* A node's uptime going back by more than this means it rebooted (not packet reordering). */
#define CG_REBOOT_BACKSTEP_MS 10000u

typedef struct {
    uint8_t        node_id;
    uint8_t        level;      /* level the gateway last decided */
    uint8_t        source;     /* CG_SRC_* behind that level */
    int            have_last;  /* a valid reading has been processed */
    uint32_t       cmd_seq;    /* commands produced for this node */
    uint64_t       last_rx_ms; /* gateway clock of the last valid packet (new or not) */
    uint32_t       fresh;      /* new readings processed */
    uint32_t       stale;      /* duplicate or out-of-order packets */
    cg_telemetry_t last;       /* last new reading */
} cg_node_t;

void cg_node_init(cg_node_t *n, uint8_t node_id);

/*
 * Handle one validated telemetry packet received at now_ms (gateway monotonic
 * clock). Fills *cmd with the decision; the caller sets cmd->decision_us and
 * seals it. Returns 1 for a new reading, 0 for a duplicate or out-of-order
 * packet (state unchanged, *cmd repeats the current level).
 */
int cg_node_on_telemetry(cg_node_t *n, const cg_telemetry_t *t, uint64_t now_ms, cg_command_t *cmd);

const char *cg_level_name(uint8_t level);
const char *cg_source_name(uint8_t source);

#endif /* CG_GATEWAY_CORE_H */
