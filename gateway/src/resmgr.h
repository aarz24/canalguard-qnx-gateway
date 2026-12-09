/* resmgr.h - /dev/canalguard resource manager inside canalguardd (QNX only). */
#ifndef CG_RESMGR_H
#define CG_RESMGR_H

#include "cg_status.h"

typedef struct {
    void (*snapshot)(cg_status_t *out); /* copy the gateway's state (takes the shared lock briefly) */
    void (*reset)(void);                /* clear counters and latency histograms */
} cg_resmgr_hooks_t;

/* Attaches <dir>/status, <dir>/stats and <dir>/ctl and starts the cg-resmgr thread.
 * Returns 0, or -1 with errno set. */
int cg_resmgr_start(const char *dir, const cg_resmgr_hooks_t *hooks);

#endif /* CG_RESMGR_H */
