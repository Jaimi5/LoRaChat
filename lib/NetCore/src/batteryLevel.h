#pragma once

#include <cstdint>

/**
 * @brief Charge of a single lithium-ion cell estimated from its voltage.
 *
 * The curve is the resting voltage of a cell at room temperature. Under load the voltage sags
 * and under charge it rises, so the result is a guide of about 10 points, not a fuel gauge.
 *
 * @param batteryMv cell voltage in millivolts.
 * @return 0 to 100.
 */
uint8_t batteryPercentFromMv(uint32_t batteryMv);
