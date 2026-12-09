/*
 * alert_logic.h - flood alert decisions. Plain C with no OS calls, so the same
 * code is unit-tested on the build machine and runs inside the QNX gateway.
 */
#ifndef CG_ALERT_LOGIC_H
#define CG_ALERT_LOGIC_H

#include <stdint.h>

/* Same thresholds as the sensor-node firmware. */
#define CG_RED_CM        30.0f   /* distance <= 30 cm: MERAH (Bahaya) */
#define CG_YELLOW_CM     50.0f   /* distance <= 50 cm: KUNING (Waspada) */
#define CG_HYSTERESIS_CM 3.0f    /* water must recede 3 cm past a threshold to step down */
#define CG_MAX_VALID_CM  1000.0f /* anything farther is a bad reading */

/*
 * Next alert level for a measured distance (cm from the sensor to the water).
 * Escalates immediately; steps down only once the water has receded
 * CG_HYSTERESIS_CM past a threshold. An invalid distance (<= 0, NaN, or
 * > CG_MAX_VALID_CM) keeps the current level.
 */
uint8_t cg_threshold_level(uint8_t current, float distance_cm);

#endif /* CG_ALERT_LOGIC_H */
