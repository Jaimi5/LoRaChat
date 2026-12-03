#include "batteryLevel.h"

#include <cstddef>

namespace {

struct CurvePoint {
    uint32_t millivolts;
    uint32_t percent;
};

// Resting voltage of a lithium-ion cell, highest first. Values between two points are
// interpolated.
constexpr CurvePoint CURVE[] = {
    {4200, 100}, {4110, 90}, {4020, 80}, {3950, 70}, {3870, 60}, {3840, 50},
    {3800, 40},  {3770, 30}, {3730, 20}, {3690, 10}, {3610, 5},  {3270, 0},
};
constexpr size_t CURVE_POINTS = sizeof(CURVE) / sizeof(CURVE[0]);

}  // namespace

uint8_t batteryPercentFromMv(uint32_t batteryMv) {
    if (batteryMv >= CURVE[0].millivolts) return 100;
    for (size_t i = 1; i < CURVE_POINTS; i++) {
        const CurvePoint& high = CURVE[i - 1];
        const CurvePoint& low = CURVE[i];
        if (batteryMv < low.millivolts) continue;
        uint32_t span = high.millivolts - low.millivolts;
        uint32_t gained = (batteryMv - low.millivolts) * (high.percent - low.percent);
        return static_cast<uint8_t>(low.percent + (gained + span / 2) / span);
    }
    return 0;
}
