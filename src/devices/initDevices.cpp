#include "initDevices.h"
#include <Arduino.h>
#include "config.h"

#include "batteryLevel.h"

#include <functional>
#include <memory>
#include <mutex>

#include "driver/gpio.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#if defined(T_BEAM)
#include <XPowersLib.h>
#endif

#define PMU_WIRE_PORT Wire

static const char* ID_TAG = "InitDevices";

// A register access is two I2C transfers (address, then data), and a read leaves its bytes in
// the receive buffer that all users of Wire share. The mutex keeps one access together so
// another task cannot move the register address or replace the bytes in between.
static std::mutex busMutex;

std::mutex& InitDevices::i2cMutex() {
    return busMutex;
}

#if defined(HAS_PMU) || defined(USER_BUTTON_PIN)
static std::function<void()> powerKeyHandler;
#endif

#ifdef HAS_PMU
static std::unique_ptr<XPowersLibInterface> PMU;

static TaskHandle_t pmuIrqTaskHandle = nullptr;

// The charge LED follows the charger (on while charging, off when full, blinking on a charge
// fault) when a battery is fitted. Without one it stays off: there is nothing to charge.
static void applyChargeLed() {
    PMU->setChargingLedMode(PMU->isBatteryConnect() ? XPOWERS_CHG_LED_CTRL_CHG
                                                    : XPOWERS_CHG_LED_OFF);
}

// A charge fault (e.g. the safety timer) stays latched until VBUS is removed; switching the
// charger off and on clears it as well.
static void restartCharger() {
    constexpr uint32_t CHARGER_OFF_MS = 10;
    if (PMU->getChipModel() == XPOWERS_AXP2101) {
        auto* axp = static_cast<XPowersAXP2101*>(PMU.get());
        axp->disableCellbatteryCharge();
        delay(CHARGER_OFF_MS);
        axp->enableCellbatteryCharge();
    } else if (PMU->getChipModel() == XPOWERS_AXP192) {
        auto* axp = static_cast<XPowersAXP192*>(PMU.get());
        axp->disableCharge();
        delay(CHARGER_OFF_MS);
        axp->enableCharge();
    }
}

/**
 * @brief Probes one PMU model. The destructor of a failed probe ends the shared I2C bus, so the
 *        bus is started again for the next probe and for the display.
 */
template <typename Chip>
static std::unique_ptr<XPowersLibInterface> probePmu(const char* name) {
    auto chip = std::make_unique<Chip>(PMU_WIRE_PORT);
    if (chip->init()) {
        ESP_LOGI(ID_TAG, "Power chip %s found", name);
        return chip;
    }
    chip.reset();
    PMU_WIRE_PORT.begin((int)I2C_SDA, (int)I2C_SCL);
    return nullptr;
}

// Notification bits of the PMU interrupt task.
static constexpr uint32_t PMU_NOTIFY_IRQ = 1 << 0;
static constexpr uint32_t PMU_NOTIFY_CHECK = 1 << 1;
// The task also looks at the line this often: an edge is lost while the MCU sleeps.
static constexpr uint32_t PMU_IRQ_POLL_MS = 500;
// A line that stays low this long is reported, then again at every report period.
static constexpr int64_t PMU_IRQ_STUCK_US = 5LL * 1000 * 1000;
static constexpr int64_t PMU_IRQ_STUCK_REPORT_US = 60LL * 1000 * 1000;

static void onPmuIrq() {
#if PMU_KEY_WAKES_LIGHT_SLEEP
    // A level interrupt repeats while the line is low. It stays masked until the task has
    // cleared the PMU status and seen the line high.
    gpio_intr_disable(static_cast<gpio_num_t>(PMU_IRQ));
#endif
    BaseType_t woken = pdFALSE;
    xTaskNotifyFromISR(pmuIrqTaskHandle, PMU_NOTIFY_IRQ, eSetBits, &woken);
    if (woken) portYIELD_FROM_ISR();
}

// Lets the level interrupt fire again. Only called with the line high.
static void unmaskPmuIrq() {
#if PMU_KEY_WAKES_LIGHT_SLEEP
    gpio_intr_enable(static_cast<gpio_num_t>(PMU_IRQ));
#endif
}

// Logs a PMU interrupt line that stays low: the node cannot sleep while it does.
static void reportStuckPmuIrq(bool low) {
    static int64_t lowSinceUs = 0;
    static int64_t nextReportUs = 0;
    int64_t nowUs = esp_timer_get_time();
    if (!low) {
        lowSinceUs = 0;
        return;
    }
    if (lowSinceUs == 0) {
        lowSinceUs = nowUs;
        nextReportUs = nowUs + PMU_IRQ_STUCK_US;
    }
    if (nowUs < nextReportUs) return;
    nextReportUs = nowUs + PMU_IRQ_STUCK_REPORT_US;
    ESP_LOGW(ID_TAG, "PMU interrupt line low for %u s, the MCU stays awake",
             static_cast<unsigned>((nowUs - lowSinceUs) / 1000000));
}

// The PMU holds its IRQ line low until the status is cleared over I2C, which cannot be done
// from the interrupt handler. The task serves an interrupt and also a line found low. A line
// that stays low after the status was cleared is looked at again at the poll period.
static void pmuIrqTask(void*) {
    for (;;) {
        uint32_t notified = 0;
        xTaskNotifyWait(0, UINT32_MAX, &notified, pdMS_TO_TICKS(PMU_IRQ_POLL_MS));
        if ((notified & PMU_NOTIFY_IRQ) == 0 && digitalRead(PMU_IRQ) != LOW) {
            unmaskPmuIrq();
            reportStuckPmuIrq(false);
            continue;
        }
        bool pressed = false;
        {
            std::lock_guard<std::mutex> lock(busMutex);
            PMU->getIrqStatus();
            pressed = PMU->isPekeyShortPressIrq();
            bool batteryChanged = PMU->isBatInsertIrq() || PMU->isBatRemoveIrq();
            PMU->clearIrqStatus();
            if (batteryChanged) applyChargeLed();
        }
        bool stillLow = digitalRead(PMU_IRQ) == LOW;
        if (!stillLow) unmaskPmuIrq();
        if (pressed && powerKeyHandler) powerKeyHandler();
        reportStuckPmuIrq(stillLow);
    }
}

void InitDevices::startPmuIrqTask() {
    if (xTaskCreate(pmuIrqTask, "PmuIrq", 3072, nullptr, 2, &pmuIrqTaskHandle) != pdPASS) {
        pmuIrqTaskHandle = nullptr;
        ESP_LOGE(ID_TAG, "PMU interrupt task creation failed");
        return;
    }
    pinMode(PMU_IRQ, INPUT);
#if PMU_KEY_WAKES_LIGHT_SLEEP
    // The wake-up source needs a level interrupt, which the pin interrupt then shares.
    attachInterrupt(PMU_IRQ, onPmuIrq, ONLOW);
    armPowerKeyWake(true);
#else
    attachInterrupt(PMU_IRQ, onPmuIrq, FALLING);
#endif
}
#endif

#ifdef USER_BUTTON_PIN
static TaskHandle_t buttonTaskHandle = nullptr;

// The task looks at the button this often: an edge is lost while the MCU sleeps.
static constexpr uint32_t BUTTON_POLL_MS = 500;
// While the button is held the task looks more often, to see the release soon.
static constexpr uint32_t BUTTON_HELD_POLL_MS = 50;
// A button that stays low this long is reported, then again at every report period.
static constexpr int64_t BUTTON_STUCK_US = 10LL * 1000 * 1000;
static constexpr int64_t BUTTON_STUCK_REPORT_US = 60LL * 1000 * 1000;

static void onButtonIrq() {
#if PMU_KEY_WAKES_LIGHT_SLEEP
    // A level interrupt repeats while the button is held. It stays masked until the task has
    // seen the button released.
    gpio_intr_disable(static_cast<gpio_num_t>(USER_BUTTON_PIN));
#endif
    BaseType_t woken = pdFALSE;
    xTaskNotifyFromISR(buttonTaskHandle, 1, eSetBits, &woken);
    if (woken) portYIELD_FROM_ISR();
}

// A press calls the handler once. The node cannot sleep while the button is low, so a button
// that stays low is logged.
static void buttonTask(void*) {
    bool held = false;
    int64_t lowSinceUs = 0;
    int64_t nextReportUs = 0;
    for (;;) {
        uint32_t notified = 0;
        xTaskNotifyWait(0, UINT32_MAX, &notified,
                        pdMS_TO_TICKS(held ? BUTTON_HELD_POLL_MS : BUTTON_POLL_MS));
        int64_t nowUs = esp_timer_get_time();
        if (digitalRead(USER_BUTTON_PIN) != LOW) {
            held = false;
#if PMU_KEY_WAKES_LIGHT_SLEEP
            gpio_intr_enable(static_cast<gpio_num_t>(USER_BUTTON_PIN));
#endif
            continue;
        }
        if (!held) {
            held = true;
            lowSinceUs = nowUs;
            nextReportUs = nowUs + BUTTON_STUCK_US;
            if (powerKeyHandler) powerKeyHandler();
        } else if (nowUs >= nextReportUs) {
            nextReportUs = nowUs + BUTTON_STUCK_REPORT_US;
            ESP_LOGW(ID_TAG, "Button low for %u s, the MCU stays awake",
                     static_cast<unsigned>((nowUs - lowSinceUs) / 1000000));
        }
    }
}

static void startButtonTask() {
    if (xTaskCreate(buttonTask, "Button", 3072, nullptr, 2, &buttonTaskHandle) != pdPASS) {
        buttonTaskHandle = nullptr;
        ESP_LOGE(ID_TAG, "Button task creation failed");
        return;
    }
    pinMode(USER_BUTTON_PIN, INPUT_PULLUP);
#if PMU_KEY_WAKES_LIGHT_SLEEP
    // The wake-up source needs a level interrupt, which the pin interrupt then shares.
    attachInterrupt(USER_BUTTON_PIN, onButtonIrq, ONLOW);
    InitDevices::armPowerKeyWake(true);
#else
    attachInterrupt(USER_BUTTON_PIN, onButtonIrq, FALLING);
#endif
}
#endif

#ifdef HAS_ADC_BATTERY
// A voltage below this is the divider of an empty battery connector, not a cell.
static constexpr uint32_t BATTERY_PRESENT_MV = 2500;
static constexpr int BATTERY_SAMPLES = 8;
static std::mutex adcMutex;

/** @return the battery voltage in mV, the mean of a few ADC readings. */
static uint32_t readBatteryMv() {
    std::lock_guard<std::mutex> lock(adcMutex);
    uint32_t sum = 0;
    for (int i = 0; i < BATTERY_SAMPLES; i++) sum += analogReadMilliVolts(BATTERY_ADC_PIN);
    return sum * BATTERY_ADC_DIVIDER / BATTERY_SAMPLES;
}
#endif

void InitDevices::armPowerKeyWake(bool lightSleep) {
#if PMU_KEY_WAKES_LIGHT_SLEEP && (defined(HAS_PMU) || defined(USER_BUTTON_PIN))
#ifdef HAS_PMU
    if (pmuIrqTaskHandle == nullptr) return;
    constexpr gpio_num_t KEY_PIN = static_cast<gpio_num_t>(PMU_IRQ);
#else
    if (buttonTaskHandle == nullptr) return;
    constexpr gpio_num_t KEY_PIN = static_cast<gpio_num_t>(USER_BUTTON_PIN);
#endif
    // Left armed, the source would keep the RTC peripherals powered through a deep sleep and
    // let the key end it.
    if (lightSleep) {
        gpio_wakeup_enable(KEY_PIN, GPIO_INTR_LOW_LEVEL);
        esp_sleep_enable_gpio_wakeup();
    } else {
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
    }
#else
    (void)lightSleep;
#endif
}

void InitDevices::checkPowerKey() {
#if defined(HAS_PMU)
    if (pmuIrqTaskHandle) xTaskNotify(pmuIrqTaskHandle, PMU_NOTIFY_CHECK, eSetBits);
#elif defined(USER_BUTTON_PIN)
    if (buttonTaskHandle) xTaskNotify(buttonTaskHandle, 1, eSetBits);
#endif
}

bool InitDevices::powerKeyPending() {
#if defined(HAS_PMU)
    return pmuIrqTaskHandle != nullptr && digitalRead(PMU_IRQ) == LOW;
#elif defined(USER_BUTTON_PIN)
    return buttonTaskHandle != nullptr && digitalRead(USER_BUTTON_PIN) == LOW;
#else
    return false;
#endif
}

void InitDevices::onPowerKeyShortPress(std::function<void()> handler) {
#if defined(HAS_PMU) || defined(USER_BUTTON_PIN)
    powerKeyHandler = std::move(handler);
#else
    (void)handler;
#endif
}

void InitDevices::init(bool deepSleepWake) {
#ifdef RADIO_POWER_PIN
    // The level is set first, so the pin never drives low and the radio keeps its supply.
    gpio_set_level(static_cast<gpio_num_t>(RADIO_POWER_PIN), 1);
    gpio_set_direction(static_cast<gpio_num_t>(RADIO_POWER_PIN), GPIO_MODE_OUTPUT);
#endif
#if defined(T_BEAM)
    initTBeam(deepSleepWake);
#else
    (void)deepSleepWake;
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, LED_OFF);
#ifdef HAS_ADC_BATTERY
    analogSetPinAttenuation(BATTERY_ADC_PIN, ADC_11db);
#endif
#ifdef USER_BUTTON_PIN
    startButtonTask();
#endif
#endif
}

bool InitDevices::pmuResponds() {
#ifdef HAS_PMU
    if (!PMU) return false;
    std::lock_guard<std::mutex> lock(busMutex);
    PMU_WIRE_PORT.beginTransmission(AXP2101_SLAVE_ADDRESS);
    return PMU_WIRE_PORT.endTransmission() == 0;
#else
    return true;
#endif
}

bool InitDevices::readPower(PowerState& out) {
#ifdef HAS_PMU
    if (!PMU) return false;
    std::lock_guard<std::mutex> lock(busMutex);
    out.externalPower = PMU->isVbusIn();
    out.batteryPresent = PMU->isBatteryConnect();
    out.batteryMv = out.batteryPresent ? PMU->getBattVoltage() : 0;
    out.charging = PMU->isCharging();
    return true;
#elif defined(HAS_ADC_BATTERY)
    // The board cannot tell USB power or charging: both stay false.
    uint32_t batteryMv = readBatteryMv();
    out.batteryPresent = batteryMv >= BATTERY_PRESENT_MV;
    out.batteryMv = out.batteryPresent ? batteryMv : 0;
    out.externalPower = false;
    out.charging = false;
    return true;
#elif defined(POWER_ALWAYS_EXTERNAL)
    out.externalPower = true;
    out.batteryPresent = false;
    out.batteryMv = 0;
    out.charging = false;
    return true;
#else
    return false;
#endif
}

std::string InitDevices::powerReport() {
#ifdef HAS_PMU
    if (!PMU) return "pmu=none";
    std::lock_guard<std::mutex> lock(busMutex);
    char text[220];
    int length = snprintf(text, sizeof(text), "pmu=%s vbus=%s battery=%s %umV %d%% charging=%s",
                          PMU->getChipModel() == XPOWERS_AXP2101 ? "AXP2101" : "AXP192",
                          PMU->isVbusIn() ? "yes" : "no", PMU->isBatteryConnect() ? "yes" : "no",
                          PMU->getBattVoltage(), PMU->getBatteryPercent(),
                          PMU->isCharging() ? "yes" : "no");
    if (PMU->getChipModel() == XPOWERS_AXP2101) {
        static const char* STATES[] = {"TRICKLE", "PRE", "CC", "CV", "DONE", "STOP"};
        auto* axp = static_cast<XPowersAXP2101*>(PMU.get());
        size_t state = static_cast<size_t>(axp->getChargerStatus());
        snprintf(text + length, sizeof(text) - length,
                 " state=%s s1=%02x s2=%02x ts=%02x batdet=%02x led=%02x timer=%02x icc=%02x",
                 state < sizeof(STATES) / sizeof(STATES[0]) ? STATES[state] : "?",
                 axp->readRegister(XPOWERS_AXP2101_STATUS1),
                 axp->readRegister(XPOWERS_AXP2101_STATUS2),
                 axp->readRegister(XPOWERS_AXP2101_TS_PIN_CTRL),
                 axp->readRegister(XPOWERS_AXP2101_BAT_DET_CTRL),
                 axp->readRegister(XPOWERS_AXP2101_CHGLED_SET_CTRL),
                 axp->readRegister(XPOWERS_AXP2101_CHG_TIMEOUT_SET_CTRL),
                 axp->readRegister(XPOWERS_AXP2101_ICC_CHG_SET));
    } else if (PMU->getChipModel() == XPOWERS_AXP192) {
        auto* axp = static_cast<XPowersAXP192*>(PMU.get());
        snprintf(text + length, sizeof(text) - length, " status=%02x mode=%02x chgctl=%02x",
                 axp->readRegister(XPOWERS_AXP192_STATUS),
                 axp->readRegister(XPOWERS_AXP192_MODE_CHGSTATUS),
                 axp->readRegister(XPOWERS_AXP192_CHARGE1));
    }
    return text;
#elif defined(HAS_ADC_BATTERY)
    uint32_t batteryMv = readBatteryMv();
    char text[64];
    snprintf(text, sizeof(text), "pmu=adc battery=%s %umV %u%%",
             batteryMv >= BATTERY_PRESENT_MV ? "yes" : "no", static_cast<unsigned>(batteryMv),
             static_cast<unsigned>(batteryPercentFromMv(batteryMv)));
    return text;
#else
    return "pmu=none";
#endif
}

static TaskHandle_t identifyTaskHandle = nullptr;
static volatile int64_t identifyUntilUs = 0;

static void identifyTask(void*) {
    constexpr uint32_t BLINK_MS = 250;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#ifdef HAS_PMU
        if (PMU) {
            std::lock_guard<std::mutex> lock(busMutex);
            PMU->setChargingLedMode(XPOWERS_CHG_LED_BLINK_4HZ);
        }
#endif
        bool on = false;
        while (esp_timer_get_time() < identifyUntilUs) {
            on = !on;
            digitalWrite(LED_PIN, on ? LED_ON : LED_OFF);
            vTaskDelay(pdMS_TO_TICKS(BLINK_MS));
        }
        digitalWrite(LED_PIN, LED_OFF);
#ifdef HAS_PMU
        if (PMU) {
            std::lock_guard<std::mutex> lock(busMutex);
            applyChargeLed();
        }
#endif
    }
}

bool InitDevices::identifying() {
    return esp_timer_get_time() < identifyUntilUs;
}

std::string InitDevices::identify(uint32_t seconds) {
    identifyUntilUs = esp_timer_get_time() + static_cast<int64_t>(seconds) * 1000000;
    if (identifyTaskHandle == nullptr &&
        xTaskCreate(identifyTask, "Identify", 2048, nullptr, 1, &identifyTaskHandle) != pdPASS) {
        identifyTaskHandle = nullptr;
        return "Identify task creation failed";
    }
    xTaskNotifyGive(identifyTaskHandle);
    return "Blinking for " + std::to_string(seconds) + " s";
}

#ifdef HAS_PMU
void InitDevices::initTBeam(bool deepSleepWake) {
    // After reset the pin's pull-down lights the LED; drive it off.
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, LED_OFF);
    beginPower(deepSleepWake);
}

bool InitDevices::beginPower(bool deepSleepWake) {
    ESP_LOGV(ID_TAG, "beginPower");

    if (!PMU) PMU = probePmu<XPowersAXP2101>("AXP2101");
    if (!PMU) PMU = probePmu<XPowersAXP192>("AXP192");
    if (!PMU) {
        ESP_LOGE(ID_TAG, "No power chip (AXP192 or AXP2101) answers on I2C: battery, charger "
                         "and radio supply are not managed");
        return false;
    }


    if (PMU->getChipModel() == XPOWERS_AXP192) {
        // ESP32
        PMU->setProtectedChannel(XPOWERS_DCDC3);
        // OLED and the 3.3 V header pins
        PMU->setPowerChannelVoltage(XPOWERS_DCDC1, 3300);
        PMU->setProtectedChannel(XPOWERS_DCDC1);
        PMU->enablePowerOutput(XPOWERS_DCDC1);
        // LoRa radio
        PMU->setPowerChannelVoltage(XPOWERS_LDO2, 3300);
        PMU->enablePowerOutput(XPOWERS_LDO2);
        // GPS (not used) and the unused DCDC2
        PMU->disablePowerOutput(XPOWERS_LDO3);
        PMU->disablePowerOutput(XPOWERS_DCDC2);

        PMU->setChargeTargetVoltage(XPOWERS_AXP192_CHG_VOL_4V2);

        PMU->disableIRQ(XPOWERS_AXP192_ALL_IRQ);
        PMU->enableIRQ(XPOWERS_AXP192_PKEY_SHORT_IRQ | XPOWERS_AXP192_BAT_INSERT_IRQ |
                       XPOWERS_AXP192_BAT_REMOVE_IRQ);
    } else if (PMU->getChipModel() == XPOWERS_AXP2101) {
        // Unused channels
        PMU->disablePowerOutput(XPOWERS_DCDC2);
        PMU->disablePowerOutput(XPOWERS_DCDC3);
        PMU->disablePowerOutput(XPOWERS_DCDC4);
        PMU->disablePowerOutput(XPOWERS_DCDC5);
        PMU->disablePowerOutput(XPOWERS_ALDO1);
        PMU->disablePowerOutput(XPOWERS_ALDO4);
        PMU->disablePowerOutput(XPOWERS_BLDO1);
        PMU->disablePowerOutput(XPOWERS_BLDO2);
        PMU->disablePowerOutput(XPOWERS_DLDO1);
        PMU->disablePowerOutput(XPOWERS_DLDO2);
        // GPS (not used) and its backup supply
        PMU->disablePowerOutput(XPOWERS_ALDO3);
        PMU->disablePowerOutput(XPOWERS_VBACKUP);

        // ESP32, OLED and the 3.3 V header pins
        PMU->setProtectedChannel(XPOWERS_DCDC1);
        // LoRa radio
        PMU->setPowerChannelVoltage(XPOWERS_ALDO2, 3300);
        PMU->enablePowerOutput(XPOWERS_ALDO2);

        // The T-Beam has no thermistor on the TS pin; with the measurement on, the PMU can
        // treat the battery as out of temperature range and stop charging.
        PMU->disableTSPinMeasure();
        PMU->setChargeTargetVoltage(XPOWERS_AXP2101_CHG_VOL_4V2);

        PMU->disableIRQ(XPOWERS_AXP2101_ALL_IRQ);
        PMU->enableIRQ(XPOWERS_AXP2101_PKEY_SHORT_IRQ | XPOWERS_AXP2101_BAT_INSERT_IRQ |
                       XPOWERS_AXP2101_BAT_REMOVE_IRQ);
    }
    if (!deepSleepWake) restartCharger();
    applyChargeLed();
    PMU->clearIrqStatus();
    startPmuIrqTask();

    PMU->enableSystemVoltageMeasure();
    PMU->enableVbusVoltageMeasure();
    PMU->enableBattVoltageMeasure();

    static const struct {
        uint8_t channel;
        const char* name;
    } RAILS[] = {{XPOWERS_DCDC1, "DC1"}, {XPOWERS_DCDC2, "DC2"},   {XPOWERS_DCDC3, "DC3"},
                 {XPOWERS_DCDC4, "DC4"}, {XPOWERS_DCDC5, "DC5"},   {XPOWERS_LDO2, "LDO2"},
                 {XPOWERS_LDO3, "LDO3"}, {XPOWERS_ALDO1, "ALDO1"}, {XPOWERS_ALDO2, "ALDO2"},
                 {XPOWERS_ALDO3, "ALDO3"}, {XPOWERS_ALDO4, "ALDO4"}, {XPOWERS_BLDO1, "BLDO1"},
                 {XPOWERS_BLDO2, "BLDO2"}};
    std::string rails;
    for (const auto& rail : RAILS) {
        if (!PMU->isChannelAvailable(rail.channel) || !PMU->isPowerChannelEnable(rail.channel)) {
            continue;
        }
        rails += std::string(" ") + rail.name + "=" +
                 std::to_string(PMU->getPowerChannelVoltage(rail.channel));
    }
    ESP_LOGI(ID_TAG, "PMU rails on (mV):%s", rails.c_str());

    PMU->setPowerKeyPressOffTime(XPOWERS_POWEROFF_4S);
    return true;
}
#endif