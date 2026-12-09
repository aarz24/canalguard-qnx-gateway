#include "alert_logic.h"

#include "canalguard_proto.h"

uint8_t cg_threshold_level(uint8_t current, float distance_cm)
{
    const float d = distance_cm;

    if (current > CG_LEVEL_MERAH)
        current = CG_LEVEL_MERAH;

    /* !(d > 0) is also true for NaN, so a garbage reading never lowers the level. */
    if (!(d > 0.0f) || d > CG_MAX_VALID_CM)
        return current;

    uint8_t up = (d <= CG_RED_CM)    ? CG_LEVEL_MERAH
               : (d <= CG_YELLOW_CM) ? CG_LEVEL_KUNING
                                     : CG_LEVEL_HIJAU;
    uint8_t down = (d <= CG_RED_CM + CG_HYSTERESIS_CM)    ? CG_LEVEL_MERAH
                 : (d <= CG_YELLOW_CM + CG_HYSTERESIS_CM) ? CG_LEVEL_KUNING
                                                          : CG_LEVEL_HIJAU;

    if (up > current)
        return up;   /* escalate immediately */
    if (down < current)
        return down; /* step down only past the hysteresis margin */
    return current;
}
