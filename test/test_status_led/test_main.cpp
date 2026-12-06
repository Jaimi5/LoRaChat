#include <gtest/gtest.h>

#include "statusLed.h"

namespace {

StatusSnapshot joinedSensor(float snrDb) {
    StatusSnapshot s;
    s.meshState = MeshState::NORMAL_OPERATION;
    s.hasRoute = true;
    s.nextHop = 0x0B12;
    s.nextHopSnrKnown = true;
    s.nextHopSnrDb = snrDb;
    return s;
}

StatusSnapshot healthyGateway() {
    StatusSnapshot s;
    s.gateway = true;
    s.meshState = MeshState::NETWORK_MANAGER;
    s.wifiConnected = true;
    s.mqttConnected = true;
    return s;
}

/** @return the flashes of one cycle and the longest of them in ms. */
void measureCycle(LedSignal signal, unsigned& flashes, uint32_t& longestMs) {
    flashes = 0;
    longestMs = 0;
    uint32_t litSince = 0;
    bool lit = false;
    for (uint32_t ms = 0; ms <= LED_CYCLE_MS; ms++) {
        bool now = ms < LED_CYCLE_MS && ledLit(signal, ms);
        if (now && !lit) {
            flashes++;
            litSince = ms;
        }
        if (!now && lit && ms - litSince > longestMs) longestMs = ms - litSince;
        lit = now;
    }
}

}  // namespace

TEST(StatusLed, SensorSignalFollowsTheLinkVerdict) {
    EXPECT_EQ(ledSignalFor(joinedSensor(3.0F)), LedSignal::GOOD);
    EXPECT_EQ(ledSignalFor(joinedSensor(-5.0F)), LedSignal::FAIR);
    EXPECT_EQ(ledSignalFor(joinedSensor(-10.0F)), LedSignal::POOR);
}

TEST(StatusLed, SensorWithoutNetworkHasNoLink) {
    StatusSnapshot s = joinedSensor(3.0F);
    for (MeshState state : {MeshState::INITIALIZING, MeshState::DISCOVERY, MeshState::JOINING,
                            MeshState::FAULT_RECOVERY, MeshState::NM_ELECTION}) {
        s.meshState = state;
        EXPECT_EQ(ledSignalFor(s), LedSignal::NO_LINK) << static_cast<int>(state);
    }
}

TEST(StatusLed, JoinedSensorThatHearsNobodyHasNoLink) {
    StatusSnapshot s;
    s.meshState = MeshState::NORMAL_OPERATION;
    EXPECT_EQ(ledSignalFor(s), LedSignal::NO_LINK);
}

TEST(StatusLed, SensorWithoutRouteUsesItsBestNeighbour) {
    StatusSnapshot s;
    s.meshState = MeshState::NORMAL_OPERATION;
    StatusNeighbour weak;
    weak.signalKnown = true;
    weak.snrDb = -10.0F;
    weak.rssiDbm = -118;
    StatusNeighbour strong = weak;
    strong.snrDb = 1.0F;
    strong.rssiDbm = -90;
    statusAddNeighbour(s, weak);
    statusAddNeighbour(s, strong);
    EXPECT_EQ(ledSignalFor(s), LedSignal::GOOD);
}

TEST(StatusLed, GatewayIsGoodOnlyWithWifiMqttAndAMesh) {
    EXPECT_EQ(ledSignalFor(healthyGateway()), LedSignal::GOOD);

    StatusSnapshot noWifi = healthyGateway();
    noWifi.wifiConnected = false;
    EXPECT_EQ(ledSignalFor(noWifi), LedSignal::NO_LINK);

    StatusSnapshot noMqtt = healthyGateway();
    noMqtt.mqttConnected = false;
    EXPECT_EQ(ledSignalFor(noMqtt), LedSignal::NO_LINK);

    StatusSnapshot fault = healthyGateway();
    fault.meshState = MeshState::FAULT_RECOVERY;
    EXPECT_EQ(ledSignalFor(fault), LedSignal::NO_LINK);
}

TEST(StatusLed, OneShortFlashPerStepOfTheVerdict) {
    unsigned flashes = 0;
    uint32_t longestMs = 0;
    measureCycle(LedSignal::POOR, flashes, longestMs);
    EXPECT_EQ(flashes, 1U);
    EXPECT_EQ(longestMs, LED_FLASH_ON_MS);
    measureCycle(LedSignal::FAIR, flashes, longestMs);
    EXPECT_EQ(flashes, 2U);
    EXPECT_EQ(longestMs, LED_FLASH_ON_MS);
    measureCycle(LedSignal::GOOD, flashes, longestMs);
    EXPECT_EQ(flashes, 3U);
    EXPECT_EQ(longestMs, LED_FLASH_ON_MS);
}

TEST(StatusLed, NoLinkIsOneLongFlash) {
    unsigned flashes = 0;
    uint32_t longestMs = 0;
    measureCycle(LedSignal::NO_LINK, flashes, longestMs);
    EXPECT_EQ(flashes, 1U);
    EXPECT_EQ(longestMs, LED_LONG_ON_MS);
    EXPECT_GT(LED_LONG_ON_MS, 3 * LED_FLASH_ON_MS);
}

TEST(StatusLed, EveryCycleEndsDark) {
    for (LedSignal signal :
         {LedSignal::NO_LINK, LedSignal::POOR, LedSignal::FAIR, LedSignal::GOOD}) {
        EXPECT_TRUE(ledLit(signal, 0));
        EXPECT_FALSE(ledLit(signal, LED_CYCLE_MS - 1));
        // The pattern repeats: a time past the cycle counts from its start again.
        EXPECT_TRUE(ledLit(signal, LED_CYCLE_MS));
        EXPECT_EQ(ledLit(signal, LED_CYCLE_MS + 200), ledLit(signal, 200));
    }
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
