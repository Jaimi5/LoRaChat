#pragma once

#include <cstdint>

#include "statusScreen.h"

/** What the status LED of a node without a display tells the person next to it. */
enum class LedSignal : uint8_t {
    /** No network, no neighbour heard, or a gateway without WiFi or MQTT. */
    NO_LINK,
    POOR,
    FAIR,
    GOOD,
};

/** The pattern repeats with this period. */
constexpr uint32_t LED_CYCLE_MS = 3000;
/** A short flash and the dark time between two of them. */
constexpr uint32_t LED_FLASH_ON_MS = 150;
constexpr uint32_t LED_FLASH_OFF_MS = 250;
/** The single long flash of NO_LINK. */
constexpr uint32_t LED_LONG_ON_MS = 1500;

/**
 * @return the signal for @p snapshot. A sensor shows the verdict of its link toward the
 *         gateway, as the status screen does. A gateway is GOOD with WiFi, MQTT and a running
 *         mesh, and NO_LINK otherwise.
 */
LedSignal ledSignalFor(const StatusSnapshot& snapshot);

/** @return the name of @p signal for a log line. */
const char* ledSignalName(LedSignal signal);

/**
 * @brief The LED pattern: GOOD is three short flashes, FAIR two, POOR one, and NO_LINK one
 *        long flash. Every pattern starts lit and ends dark.
 * @param cycleMs time since the pattern started. It repeats every LED_CYCLE_MS.
 * @return true while the LED is lit.
 */
bool ledLit(LedSignal signal, uint32_t cycleMs);
