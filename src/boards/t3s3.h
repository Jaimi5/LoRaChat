// Pins and peripherals of the LilyGO T3-S3 V1.2 (ESP32-S3FH4R2 with an SX1262).
#pragma once

// I2C bus of the OLED display and external sensors
#define I2C_SDA 18
#define I2C_SCL 17

// OLED display (SSD1306), on the I2C bus. These boards work inside closed boxes, where nobody
// reads it: HAS_DISPLAY is left undefined, the panel is switched off at boot and the user LED
// shows the status in its place. Define HAS_DISPLAY for a board with a visible display.
#define DISPLAY_RST -1

// LoRa radio (SX1262). LoRaMesher takes DIO1 as the interrupt pin and BUSY as the second pin.
#define LORA_RADIO_TYPE loramesher::RadioType::kSx1262
#define LORA_SCK 5
#define LORA_MISO 3
#define LORA_MOSI 6
#define LORA_CS 7
#define LORA_RST 8
#define LORA_IRQ 33
#define LORA_IO1 34
// The radio's oscillator is a TCXO supplied from DIO3 at this voltage.
#define LORA_TCXO_VOLTAGE 1.8F

// User LED, lit when the pin is high. On the units tested (2026-12-06) the SX1262 resets and
// loses its configuration every time this pin goes from high to low while the radio is awake,
// with a fast or a slow edge. LED_PIN_LOCKED keeps the pin low from boot: no status LED and no
// identify blink on this board.
#define LED_PIN 37
#define LED_PIN_LOCKED
#define LED_ON HIGH
#define LED_OFF LOW

// The board has no PMU. The battery is read through a 1:2 divider on an ADC1 pin, and the BOOT
// button takes the place of the power key.
#define HAS_ADC_BATTERY
#define BATTERY_ADC_PIN 1
#define BATTERY_ADC_DIVIDER 2
#define USER_BUTTON_PIN 0
