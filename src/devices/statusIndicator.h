#pragma once

#include <atomic>
#include <cstdint>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/**
 * @brief Shows the node status with the user LED, for a node whose display cannot be read.
 *
 * While it is on, the LED repeats the pattern of the link verdict (see ledLit()): three short
 * flashes for GOOD, two for FAIR, one for POOR and one long flash without a link. The verdict is
 * read again at every repetition, so the pattern follows the node while it is moved.
 */
class StatusIndicator {
public:
    static StatusIndicator& getInstance() {
        static StatusIndicator instance;
        return instance;
    }

    /**
     * @brief Starts the LED task. The LED stays dark until show(). On a board with
     *        LED_PIN_LOCKED it starts nothing: show() does nothing and isAwake() stays false.
     * @param gateway the node is a gateway.
     */
    void begin(bool gateway);

    /** Shows the status for STATUS_LED_AWAKE_MS from now. */
    void show();

    /** @return true while the status is being shown. */
    bool isAwake() const { return taskHandle_ != nullptr && esp_timer_get_time() < offAtUs_; }

private:
    StatusIndicator() = default;

    TaskHandle_t taskHandle_ = nullptr;
    /** esp_timer time at which the LED goes dark. */
    std::atomic<int64_t> offAtUs_{0};
    bool gateway_ = false;

    static void ledTask(void* pvParameters);
    void runTask();
};
