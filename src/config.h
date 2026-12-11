#pragma once

// Board pins. The board is selected in platformio.ini.
#if defined(T_BEAM)
#include "boards/tbeam.h"
#elif defined(T3S3)
#include "boards/t3s3.h"
#elif defined(LORA32)
#include "boards/lora32.h"
#else
#error "Unsupported board: define T_BEAM, T3S3 or LORA32"
#endif

// Features
#define LORA_ENABLED
#define WIFI_ENABLED
#define MQTT_ENABLED
#define MQTT_MON_ENABLED
#define DISPLAY_ENABLED
// BME280 or BMP280 on the I2C bus. A board without the sensor works the same.
#define SENSOR_BME280_ENABLED

// Site settings (WiFi credentials, MQTT broker, mesh manager). They are kept out of git: copy
// config_local.example.h to config_local.h and fill it in. Empty values disable the feature.
#if __has_include("config_local.h")
#include "config_local.h"
#endif

#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
#endif

#ifndef MQTT_SERVER
#define MQTT_SERVER ""
#endif
#ifndef MQTT_PORT
#define MQTT_PORT 1883
#endif
#ifndef MQTT_USERNAME
#define MQTT_USERNAME ""
#endif
#ifndef MQTT_PASSWORD
#define MQTT_PASSWORD ""
#endif

// Address of the node that runs as LoRaMesher network manager; every other node joins it.
#ifndef LORA_MANAGER_ID
#define LORA_MANAGER_ID 0x006C
#endif

// WiFi
#define MAX_CONNECTION_TRY 10

// OTA server: the maintenance window downloads manifest.bin and firmware.bin from this folder
// over plain HTTP (the manifest is signed). Empty disables the update check.
#ifndef OTA_SERVER_URL
#define OTA_SERVER_URL "http://loramesher.com/fw/" BUILD_ENV_NAME "/"
#endif

// MQTT
#define MQTT_TOPIC_SUB "from-server/"
#define MQTT_TOPIC_OUT "to-server/"

// Display
#define DISPLAY_WIDTH 128
#define DISPLAY_HEIGHT 64
#define DISPLAY_ADDRESS 0x3C
// Time the display stays on after boot or after a short press of the power button
#define DISPLAY_AWAKE_MS 60000
// A node without a display shows its status with the user LED for this long, after boot and
// after a short press of the power button
#define STATUS_LED_AWAKE_MS 60000

// 1 makes the power key (PMU interrupt on the T-Beam, BOOT button on the T3-S3) end a light
// sleep, so a press lights the display at once. It needs a LoRaMesher that accounts for the time
// really slept when a light sleep ends early (fix/light-sleep-early-wake, cbabcda). With 0 a press
// made during a light sleep is served when the sleep run ends.
#define PMU_KEY_WAKES_LIGHT_SLEEP 1

// Monitor: routing table report to MQTT
#define MON_SENDING_EVERY 300000  // ms
// Define to report all valid routes (direct + multi-hop); by default only direct neighbours.
// #define MON_REPORT_ALL_ROUTES

// LoRa RF parameters
#define LORA_FREQUENCY 869.525F
// Test images may set another spreading factor with -D LORA_SPREADING_FACTOR=<n>U
#ifndef LORA_SPREADING_FACTOR
#define LORA_SPREADING_FACTOR 9U
#endif
#define LORA_BANDWIDTH 125.0
#define LORA_CODING_RATE 7U
#define LORA_POWER 17
#define LORA_SYNC_WORD 20U  // Network identifier (0-255)
#define LORA_CRC true
#define LORA_PREAMBLE_LENGTH 8U
// Share of the time the network manager may transmit: the limit of the 869.4 to 869.65 MHz
// band. The manager lengthens the superframe with SLEEP slots to stay under it.
#define LORA_DUTY_CYCLE 0.10f
#define LORA_MAX_PACKET_SIZE 255
// Max message bytes handed to LoRaMesher: packet size minus the 10-byte LoRaMesher DATA
// overhead (6-byte BaseHeader + 4-byte DataHeader).
#define MAX_MSG_SIZE 245
// Minimum share of the superframe the network sleeps; the network manager's stored
// /sleep.fraction overrides it.
#define LORA_MIN_SLEEP_FRACTION 0
// A node whose mesh stack has stopped for this long restarts. An update stops the mesh, so
// this is also the longest an update may take.
#define MESH_STOPPED_RESTART_S 600
// How often the node looks whether its mesh stack is still there. The check does not wake a
// sleeping node: one that was due during a sleep runs once at the wake-up.
#define MESH_STOPPED_CHECK_S 120
// How the MCU of a sensor sleeps through the SLEEP slots until /sleep.set stores another mode.
#define LORA_DEFAULT_SLEEP_MODE SleepMode::LIGHT
// Sensors in deep-sleep mode (/sleep.set deep): shortest run of SLEEP slots worth a deep
// sleep (a reboot), and the time from the wake-up to the mesh running again. A T-Beam resumes
// about 1.0 s after the reset with INFO logs (bench, 2026-10-13); 1500 ms leaves 50 % margin.
#define LORA_DEEP_SLEEP_MIN_MS 30000
#define LORA_DEEP_SLEEP_BOOT_MS 1500
// Data slots each node requests at join. More slots raise per-node throughput at the cost of
// a longer superframe. The network manager grants them from the pool of LORA_MAX_DATA_SLOTS
// and refuses a node once the pool is empty, so LORA_MAX_DATA_SLOTS / LORA_DEFAULT_DATA_SLOTS
// nodes can join.
#define LORA_DEFAULT_DATA_SLOTS 2
// Maximum number of nodes admitted to the network.
#define LORA_MAX_NETWORK_NODES 50
// Total data-slot pool shared by all nodes. 100 gives every one of the LORA_MAX_NETWORK_NODES
// its LORA_DEFAULT_DATA_SLOTS. It is also the library default.
#define LORA_MAX_DATA_SLOTS 100
