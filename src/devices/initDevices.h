// Board power, the power key and the LEDs. A T-Beam has a PMU (AXP192 or AXP2101, detected at
// runtime). A T3-S3 has none: its battery is read with the ADC and its BOOT button is the key.
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

/** Battery and supply as read from the PMU or the ADC. */
struct PowerState {
    /** Battery voltage, 0 without a battery. */
    uint32_t batteryMv = 0;
    /** USB or the solar charger feeds the board. Always false on a board without a PMU. */
    bool externalPower = false;
    /** The charger is charging the battery. Always false on a board without a PMU. */
    bool charging = false;
    /** A battery is fitted. */
    bool batteryPresent = false;
};

class InitDevices {
public:
    /**
     * @brief Powers the board's rails through the PMU and starts the power key.
     * @param deepSleepWake the node woke from deep sleep: the charger keeps running as it was.
     */
    static void init(bool deepSleepWake);

    /**
     * @brief Sets the function called when the power key is pressed briefly.
     *
     * Call it before init(). The handler runs in a task, not in the interrupt.
     */
    static void onPowerKeyShortPress(std::function<void()> handler);

    /**
     * @brief Makes the power key task look at the PMU interrupt line now. The line gives no
     *        interrupt for an event that happened while the MCU slept.
     */
    static void checkPowerKey();

    /**
     * @brief Arms the power key as a wake-up source before a light sleep, or disarms it
     *        before a deep sleep, which the key must not end. Does nothing when
     *        PMU_KEY_WAKES_LIGHT_SLEEP is 0.
     */
    static void armPowerKeyWake(bool lightSleep);

    /**
     * @return true while the PMU holds its interrupt line low (an event waits to be read) or
     *         while the button is pressed.
     */
    static bool powerKeyPending();

    /**
     * @return the mutex that every task holds while it reads a register of a chip on the I2C
     *         bus. The display only writes and does not need it.
     */
    static std::mutex& i2cMutex();

    /** @return true if the PMU answers on I2C, or if the board has no PMU. */
    static bool pmuResponds();

    /**
     * Reads battery and supply from the PMU or the ADC. Any task may call it.
     * @return false if the board cannot read them.
     */
    static bool readPower(PowerState& out);

    /**
     * @return supply, battery and charger state as one line; on the AXP2101 also the raw
     *         status, TS, battery detection, charge LED and charge timer registers. A board
     *         that reads the battery with the ADC reports "pmu=adc".
     */
    static std::string powerReport();

    /**
     * @brief Blinks the user LED and the charge LED for @p seconds so the board can be found.
     *        A second call while blinking sets a new end time.
     * @return the reply for the command.
     */
    static std::string identify(uint32_t seconds);

    /** @return true while identify() blinks the user LED. */
    static bool identifying();

private:
    // T-Beam only.
    static void initTBeam(bool deepSleepWake);
    static bool beginPower(bool deepSleepWake);
    static void startPmuIrqTask();
};