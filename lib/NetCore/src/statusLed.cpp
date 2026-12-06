#include "statusLed.h"

#include "linkQuality.h"

namespace {

bool meshRuns(MeshState state) {
    return state == MeshState::NORMAL_OPERATION || state == MeshState::NETWORK_MANAGER;
}

uint32_t shortFlashes(LedSignal signal) {
    switch (signal) {
        case LedSignal::GOOD:
            return 3;
        case LedSignal::FAIR:
            return 2;
        case LedSignal::POOR:
            return 1;
        case LedSignal::NO_LINK:
            break;
    }
    return 0;
}

}  // namespace

LedSignal ledSignalFor(const StatusSnapshot& snapshot) {
    if (!meshRuns(snapshot.meshState)) return LedSignal::NO_LINK;
    if (snapshot.gateway) {
        return snapshot.wifiConnected && snapshot.mqttConnected ? LedSignal::GOOD
                                                                : LedSignal::NO_LINK;
    }
    switch (linkVerdict(snapshot)) {
        case Verdict::GOOD:
            return LedSignal::GOOD;
        case Verdict::FAIR:
            return LedSignal::FAIR;
        case Verdict::POOR:
            return LedSignal::POOR;
        case Verdict::NONE:
            break;
    }
    return LedSignal::NO_LINK;
}

const char* ledSignalName(LedSignal signal) {
    switch (signal) {
        case LedSignal::GOOD:
            return "GOOD";
        case LedSignal::FAIR:
            return "FAIR";
        case LedSignal::POOR:
            return "POOR";
        case LedSignal::NO_LINK:
            break;
    }
    return "NO_LINK";
}

bool ledLit(LedSignal signal, uint32_t cycleMs) {
    uint32_t ms = cycleMs % LED_CYCLE_MS;
    if (signal == LedSignal::NO_LINK) return ms < LED_LONG_ON_MS;
    constexpr uint32_t FLASH_PERIOD_MS = LED_FLASH_ON_MS + LED_FLASH_OFF_MS;
    return ms / FLASH_PERIOD_MS < shortFlashes(signal) && ms % FLASH_PERIOD_MS < LED_FLASH_ON_MS;
}
