// Pins and peripherals of the TTGO LoRa32 V1 (ESP32 with an SX1276 and an OLED display, no PMU).
#pragma once

// I2C bus of the OLED display and external sensors
#define I2C_SDA 4
#define I2C_SCL 15

// OLED display (SSD1306), on the I2C bus, with its own reset line
#define HAS_DISPLAY
#define DISPLAY_RST 16

// LoRa radio (SX1276)
#define LORA_RADIO_TYPE loramesher::RadioType::kSx1276
#define LORA_SCK 5
#define LORA_MISO 19
#define LORA_MOSI 27
#define LORA_CS 18
#define LORA_RST 14
#define LORA_IRQ 26
#define LORA_IO1 33

// User LED, lit when the pin is high
#define LED_PIN 2
#define LED_ON HIGH
#define LED_OFF LOW

// The board has no PMU and no battery measurement: it is taken as running from its USB supply,
// which is what an update needs to know. The PRG button takes the place of the power key.
#define POWER_ALWAYS_EXTERNAL
#define USER_BUTTON_PIN 0
