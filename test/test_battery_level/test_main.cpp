#include <gtest/gtest.h>

#include "batteryLevel.h"

TEST(BatteryLevel, EndsOfTheCurve) {
    EXPECT_EQ(batteryPercentFromMv(4200), 100);
    EXPECT_EQ(batteryPercentFromMv(4350), 100);
    EXPECT_EQ(batteryPercentFromMv(0xFFFFFFFF), 100);
    EXPECT_EQ(batteryPercentFromMv(3270), 0);
    EXPECT_EQ(batteryPercentFromMv(3269), 0);
    EXPECT_EQ(batteryPercentFromMv(0), 0);
}

TEST(BatteryLevel, PointsOfTheCurve) {
    EXPECT_EQ(batteryPercentFromMv(4110), 90);
    EXPECT_EQ(batteryPercentFromMv(3840), 50);
    EXPECT_EQ(batteryPercentFromMv(3690), 10);
    EXPECT_EQ(batteryPercentFromMv(3610), 5);
}

TEST(BatteryLevel, InterpolatesBetweenPoints) {
    EXPECT_EQ(batteryPercentFromMv(3980), 74);
    EXPECT_EQ(batteryPercentFromMv(4155), 95);
    EXPECT_EQ(batteryPercentFromMv(3440), 3);
}

TEST(BatteryLevel, NeverFallsAsTheVoltageRises) {
    uint8_t previous = 0;
    for (uint32_t mv = 3000; mv <= 4300; mv++) {
        uint8_t percent = batteryPercentFromMv(mv);
        EXPECT_GE(percent, previous) << mv;
        EXPECT_LE(percent, 100) << mv;
        previous = percent;
    }
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
