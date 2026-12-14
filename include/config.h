#pragma once
#include <stdint.h>

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef XLIGHTBOX_AP_PASSWORD
#define XLIGHTBOX_AP_PASSWORD "12345678"
#endif

namespace config {
constexpr char kSsid[] = "Xlightbox";
constexpr char kPassword[] = XLIGHTBOX_AP_PASSWORD;
constexpr int8_t kWifiTxPowerQuarterDbm = 34; // 8.5 dBm; use a lower RF power ceiling.
constexpr uint8_t kLedPin = 4;  // Board silk: GPIO4 / 4, not physical pin #4.
constexpr uint16_t kLedCount = 72; // Customer variant: 72 LEDs (stock board is 8).
constexpr uint8_t kResetPin = 9;  // BOOT button, active LOW.
constexpr uint8_t kMaxOutput = 128; // 100% UI = 128/255 PWM; see hardware.md.
constexpr uint32_t kAutoSaveMs = 1000;
constexpr uint32_t kResetHoldMs = 3000;
static_assert(sizeof(kPassword) >= 9 && sizeof(kPassword) <= 64,
              "Wi-Fi password must contain 8..63 ASCII characters");
}
