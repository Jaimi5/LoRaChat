#include "statusIndicator.h"

#include <Arduino.h>

#include "config.h"
#include "initDevices.h"
#include "node/nodeStatus.h"
#include "statusLed.h"

#include "esp_log.h"

static const char* LED_TAG = "StatusLed";
static constexpr int64_t US_PER_MS = 1000;
/** The task looks at the pattern this often. */
static constexpr uint32_t LED_STEP_MS = 50;

void StatusIndicator::begin(bool gateway) {
    gateway_ = gateway;
#ifdef LED_PIN_LOCKED
    // The board cannot change its LED pin (see the board header): no task, so show() does nothing.
    ESP_LOGI(LED_TAG, "The LED pin of this board is locked: no status LED");
    return;
#endif
    if (xTaskCreate(ledTask, "StatusLed", 4096, this, 1, &taskHandle_) != pdPASS) {
        taskHandle_ = nullptr;
        ESP_LOGE(LED_TAG, "Status LED task creation failed");
    }
}

void StatusIndicator::show() {
    if (taskHandle_ == nullptr) return;
    offAtUs_ = esp_timer_get_time() + static_cast<int64_t>(STATUS_LED_AWAKE_MS) * US_PER_MS;
    xTaskNotifyGive(taskHandle_);
}

void StatusIndicator::ledTask(void* pvParameters) {
    static_cast<StatusIndicator*>(pvParameters)->runTask();
}

void StatusIndicator::runTask() {
    bool showing = false;
    int64_t cycleStartUs = 0;
    LedSignal signal = LedSignal::NO_LINK;
    for (;;) {
        int64_t nowUs = esp_timer_get_time();
        if (nowUs >= offAtUs_) {
            if (showing) {
                // An identify blink owns the LED while it runs and leaves it dark.
                if (!InitDevices::identifying()) digitalWrite(LED_PIN, LED_OFF);
                showing = false;
                ESP_LOGI(LED_TAG, "Status LED off");
            }
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }

        if (!showing || nowUs - cycleStartUs >= static_cast<int64_t>(LED_CYCLE_MS) * US_PER_MS) {
            cycleStartUs = nowUs;
            StatusSnapshot snapshot;
            fillNodeStatus(snapshot, gateway_);
            LedSignal read = ledSignalFor(snapshot);
            if (!showing || read != signal) {
                ESP_LOGI(LED_TAG, "Status LED shows %s", ledSignalName(read));
            }
            signal = read;
            showing = true;
        }

        if (!InitDevices::identifying()) {
            uint32_t cycleMs = static_cast<uint32_t>((nowUs - cycleStartUs) / US_PER_MS);
            digitalWrite(LED_PIN, ledLit(signal, cycleMs) ? LED_ON : LED_OFF);
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(LED_STEP_MS));
    }
}
