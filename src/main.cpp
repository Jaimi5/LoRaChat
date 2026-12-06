#include <Arduino.h>

// Configuration
#include "config.h"

// Log
#include "esp32-hal-log.h"
#include "esp_log.h"
#include "esp_timer.h"

// Manager
#include "message/messageManager.h"

// LoRaMesh
#include "loramesh/loraMeshService.h"

// WiFi
#include "wifi/wifiServerService.h"

// Display
#include "display/displayService.h"

// Devices
#include "devices/initDevices.h"
#include "devices/statusIndicator.h"
#include "sensor/bme280.h"

// OTA boot guard
#include "ota/otaBootGuard.h"

// MQTT
#include "mqtt/mqttService.h"

// Monitor
#include "monitor/monService.h"

// Node role
#include "node/deferredRestart.h"
#include "node/nodeService.h"

// Commands
#include "commands/commandRouter.h"
#include "commands/serialConsole.h"

// Maintenance WiFi and OTA
#include "ota/maintWifi.h"
#include "ota/otaReporter.h"
#include "ota/otaService.h"
#include "ota/otaWifiPull.h"

static const char* TAG = "Main";

#if ARDUINO_USB_CDC_ON_BOOT
// Bytes of serial output kept while the host is slow to read them. Output over it is dropped.
static constexpr size_t USB_SERIAL_TX_BUFFER = 4096;
#endif

#pragma region Display
DisplayService& displayService = DisplayService::getInstance();
void initDisplay(bool gateway) {
    displayService.init(gateway);
}

/** Shows the node status on the display, or with the user LED on a node without one. */
void showStatus() {
    if (displayService.isReady()) {
        displayService.wake();
    } else {
        StatusIndicator::getInstance().show();
    }
}
#pragma endregion

#pragma region MQTT_MON
MonService& mon_mqttService = MonService::getInstance();
void init_mqtt_mon() {
    mon_mqttService.init();
}
#pragma endregion

#pragma region WiFi

WiFiServerService& wiFiService = WiFiServerService::getInstance();

void initWiFi() {
    wiFiService.initWiFi();
}

#pragma endregion

#pragma region LoRaMesher

LoRaMeshService& loraMeshService = LoRaMeshService::getInstance();
NodeService& nodeService = NodeService::getInstance();

void initLoRaMesher(bool networkManager) {
    loraMeshService.initLoraMesherService(networkManager, nodeService.sleepMode(),
                                          nodeService.sleepFractionPercent());
}

#pragma endregion


#pragma region MQTT

MqttService& mqttService = MqttService::getInstance();

void initMQTT() {
    mqttService.initMqtt(String(loraMeshService.getLocalAddress()));
}

#pragma endregion


#pragma region Manager

MessageManager& manager = MessageManager::getInstance();

void initManager(bool gateway) {
    manager.init();

    manager.addMessageService(&nodeService);
    manager.addMessageService(&OtaService::getInstance());
    manager.addMessageService(&CommandRouter::getInstance());
    manager.addMessageService(&loraMeshService);
#ifdef WIFI_ENABLED
    if (gateway) manager.addMessageService(&wiFiService);
#endif
#ifdef MQTT_ENABLED
    if (gateway) manager.addMessageService(&mqttService);
#endif
#ifdef MQTT_MON_ENABLED
    manager.addMessageService(&mon_mqttService);
#endif
#ifdef DISPLAY_ENABLED
    manager.addMessageService(&displayService);
#endif
}

#pragma endregion

#pragma region Wire

void initWire() {
    Wire.begin((int)I2C_SDA, (int)I2C_SCL);
}

#pragma endregion

#pragma region HeapReport

constexpr uint64_t HEAP_REPORT_PERIOD_US = 200ULL * 1000 * 1000;

void logHeap(void*) {
    ESP_LOGI(TAG, "FREE HEAP: %u", ESP.getFreeHeap());
    ESP_LOGI(TAG, "Min, Max: %u, %u", ESP.getMinFreeHeap(), ESP.getMaxAllocHeap());
}

void startHeapReport() {
    esp_timer_create_args_t args = {};
    args.callback = &logHeap;
    args.name = "heapReport";
    esp_timer_handle_t timer = nullptr;
    if (esp_timer_create(&args, &timer) != ESP_OK ||
        esp_timer_start_periodic(timer, HEAP_REPORT_PERIOD_US) != ESP_OK) {
        ESP_LOGE(TAG, "Heap report timer could not be started");
    }
}

#pragma endregion

#ifndef PIO_UNIT_TESTING

// Stops initArduino() from marking a PENDING_VERIFY image valid before the boot guard decides.
extern "C" bool verifyRollbackLater() {
    return true;
}

OtaBootGuard& bootGuard = OtaBootGuard::getInstance();

void setup() {
    LoRaMeshService::releaseDeepSleepPadHold();

    // Initialize Serial Monitor
#if ARDUINO_USB_CDC_ON_BOOT
    // The USB serial port of the chip. A write must not wait when no host reads the port, and
    // the log lines are sent to it as well.
    Serial.setTxBufferSize(USB_SERIAL_TX_BUFFER);
    Serial.setTxTimeoutMs(0);
#endif
    Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
    Serial.setDebugOutput(true);
#endif

    // INFO level: each log line blocks on the UART (about 7 ms at 115200 baud).
    esp_log_level_set("*", ESP_LOG_INFO);

    bootGuard.begin();

    // A sensor in deep-sleep mode reboots at every wake-up and resumes its mesh slots: it skips
    // the display, the charger restart and the WiFi boot window.
    bool deepSleepWake = esp_reset_reason() == ESP_RST_DEEPSLEEP;

    ESP_LOGI(TAG, "Build environment name: %s", BUILD_ENV_NAME);

    // Initialize Wire
    initWire();

    // Initialize Devices
    InitDevices::onPowerKeyShortPress(showStatus);
    InitDevices::init(deepSleepWake);
    bootGuard.reportCheck(SelfTestCheck::PMU, InitDevices::pmuResponds());

    // The role decides which services run: a gateway runs WiFi, MQTT and the mesh manager
    nodeService.init(loraMeshService.getLocalAddress());
    bool gateway = nodeService.isGateway();

    initManager(gateway);

#ifdef WIFI_ENABLED
    if (gateway) initWiFi();
#endif

#ifdef MQTT_ENABLED
    if (gateway) initMQTT();
#endif

#ifdef DISPLAY_ENABLED
    // Initialize Display
    if (!deepSleepWake) initDisplay(gateway);
    ESP_LOGV(TAG, "Heap after initDisplay: %d", ESP.getFreeHeap());
#endif

    // Without a working display the LED shows the status, as the screen does after a boot.
    StatusIndicator::getInstance().begin(gateway);
    if (!deepSleepWake && !displayService.isReady()) StatusIndicator::getInstance().show();

    // The sensor rail has been on since InitDevices::init(), longer than the chip's start-up.
    Bme280Sensor::getInstance().begin();

    // Initialize LoRaMesh
    loraMeshService.setSleepBlockers([gateway] {
        SleepBlockers blockers;
        blockers.gateway = gateway;
        blockers.pendingVerify = bootGuard.isPendingVerify();
        blockers.maintenanceWindow = MaintenanceWifi::getInstance().isBusy();
        blockers.displayAwake =
            displayService.isAwake() || StatusIndicator::getInstance().isAwake();
        blockers.pmuIrqLow = InitDevices::powerKeyPending();
        blockers.restartPending = DeferredRestart::getInstance().isPending();
#ifdef MQTT_MON_ENABLED
        blockers.installMode = mon_mqttService.installActive();
#endif
        return blockers;
    });
    initLoRaMesher(gateway);
    ESP_LOGV(TAG, "Heap after initLoRaMesher: %d", ESP.getFreeHeap());
    bootGuard.reportCheck(SelfTestCheck::RADIO, loraMeshService.isRunning());

#ifdef WIFI_ENABLED
    // An IP address obtained before LoRaMesher started is announced to the mesh here. One that
    // arrives later is announced by the WiFi task.
    if (gateway && wiFiService.hasIp()) {
        ESP_LOGI(TAG, "WiFi already has an IP address at LoRaMesher init, announcing the gateway");
        loraMeshService.setGateway();
    }
#endif

#ifdef MQTT_MON_ENABLED
    // Initialize MQTT_MON
    init_mqtt_mon();
    ESP_LOGV(TAG, "Heap after init_mqtt_mon: %d", ESP.getFreeHeap());
#endif

    CommandRouter::getInstance().begin();
    SerialConsole::begin();

    MaintenanceWifi::getInstance().begin();
    MaintenanceWifi::getInstance().onConnected(OtaWifiPull::run);
    MaintenanceWifi::getInstance().startBootWindow(gateway, bootGuard.isPendingVerify(),
                                                   deepSleepWake);

    bootGuard.reportSetupDone();

    if (gateway) OtaReporter::sendVerdictWhenConnected();

    startHeapReport();

    ESP_LOGV(TAG, "Setup finished");
}

void loop() {
    // All work runs in service tasks; the Arduino loop task is not needed.
    vTaskDelete(nullptr);
}

#endif