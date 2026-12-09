#include <math.h>
#include <stdint.h>

#include "alert_logic.h"
#include "canalguard_proto.h"
#include "cg_test.h"

/*
 * computeAlertLevel() copied from the sensor-node firmware (main.cpp), with the
 * global curAlertLevel passed in as a parameter. The gateway must agree with it
 * on every input.
 */
#define ALERT_RED_CM        30.0f
#define ALERT_YELLOW_CM     50.0f
#define ALERT_HYSTERESIS_CM 3.0f
static uint8_t firmware_level(uint8_t curAlertLevel, float d)
{
  if (d <= 0) return curAlertLevel;  // sensor error -> keep last level

  uint8_t up   = (d <= ALERT_RED_CM) ? 2 : (d <= ALERT_YELLOW_CM) ? 1 : 0;
  uint8_t down = (d <= ALERT_RED_CM + ALERT_HYSTERESIS_CM) ? 2 :
                 (d <= ALERT_YELLOW_CM + ALERT_HYSTERESIS_CM) ? 1 : 0;

  if (up > curAlertLevel)        return up;    // escalate immediately
  else if (down < curAlertLevel) return down;  // de-escalate with margin
  return curAlertLevel;
}

static void escalates_at_thresholds(void)
{
    CHECK_EQ(cg_threshold_level(CG_LEVEL_HIJAU, 50.1f), CG_LEVEL_HIJAU);
    CHECK_EQ(cg_threshold_level(CG_LEVEL_HIJAU, 50.0f), CG_LEVEL_KUNING);
    CHECK_EQ(cg_threshold_level(CG_LEVEL_HIJAU, 30.1f), CG_LEVEL_KUNING);
    CHECK_EQ(cg_threshold_level(CG_LEVEL_HIJAU, 30.0f), CG_LEVEL_MERAH);
    CHECK_EQ(cg_threshold_level(CG_LEVEL_KUNING, 30.0f), CG_LEVEL_MERAH);
}

static void steps_down_only_after_hysteresis(void)
{
    CHECK_EQ(cg_threshold_level(CG_LEVEL_MERAH, 33.0f), CG_LEVEL_MERAH);
    CHECK_EQ(cg_threshold_level(CG_LEVEL_MERAH, 33.1f), CG_LEVEL_KUNING);
    CHECK_EQ(cg_threshold_level(CG_LEVEL_KUNING, 53.0f), CG_LEVEL_KUNING);
    CHECK_EQ(cg_threshold_level(CG_LEVEL_KUNING, 53.1f), CG_LEVEL_HIJAU);
    CHECK_EQ(cg_threshold_level(CG_LEVEL_MERAH, 60.0f), CG_LEVEL_HIJAU);
}

static void invalid_distance_keeps_level(void)
{
    for (uint8_t lvl = CG_LEVEL_HIJAU; lvl <= CG_LEVEL_MERAH; lvl++) {
        CHECK_EQ(cg_threshold_level(lvl, 0.0f), lvl);
        CHECK_EQ(cg_threshold_level(lvl, -1.0f), lvl);
        CHECK_EQ(cg_threshold_level(lvl, NAN), lvl);
        CHECK_EQ(cg_threshold_level(lvl, INFINITY), lvl);
        CHECK_EQ(cg_threshold_level(lvl, 5000.0f), lvl);
    }
}

static void matches_firmware_on_sweeps(void)
{
    uint8_t gw = CG_LEVEL_HIJAU;
    uint8_t fw = CG_LEVEL_HIJAU;
    int steps = 0;
    int mismatches = 0;

    /* 120 cm down to 0 cm and back up, in 0.1 cm steps */
    for (int i = 1200; i >= 0; i--) {
        float d = (float)i / 10.0f;
        gw = cg_threshold_level(gw, d);
        fw = firmware_level(fw, d);
        mismatches += (gw != fw);
        steps++;
    }
    for (int i = 0; i <= 1200; i++) {
        float d = (float)i / 10.0f;
        gw = cg_threshold_level(gw, d);
        fw = firmware_level(fw, d);
        mismatches += (gw != fw);
        steps++;
    }

    /* noisy random walk between -5 and 125 cm, fixed seed */
    uint32_t s = 12345u;
    float d = 80.0f;
    for (int i = 0; i < 20000; i++) {
        s = s * 1664525u + 1013904223u;
        d += (float)((int)(s >> 24) - 128) / 64.0f;
        if (d < -5.0f)
            d = -5.0f;
        if (d > 125.0f)
            d = 125.0f;
        gw = cg_threshold_level(gw, d);
        fw = firmware_level(fw, d);
        mismatches += (gw != fw);
        steps++;
    }

    CHECK_EQ(mismatches, 0);
    CHECK(steps > 20000);
}

void test_alert_all(void)
{
    RUN(escalates_at_thresholds);
    RUN(steps_down_only_after_hysteresis);
    RUN(invalid_distance_keeps_level);
    RUN(matches_firmware_on_sweeps);
}
