#pragma once
// ===== Panel / board facts (V7.3 adapter, do not change casually) =====
#define PANEL_W        172
#define PANEL_H        86
#define SCAN_ROWS      43          // 1/43 scan, upper+lower half in parallel
#define CHAIN_LEN      176         // 11 chips x 16ch per colour per half
#define DUMMY_HEAD     0           // TODO calibrate: dummy positions head vs tail (4 total)
#define DUMMY_TAIL     4           // CHAIN_LEN - PANEL_W = 4
// HUB75 via 74HCT245
#define PIN_R1 4
#define PIN_G1 5
#define PIN_B1 6
#define PIN_R2 7
#define PIN_G2 15
#define PIN_B2 16
#define PIN_ROW_CLK 17   // A: row shift clock
#define PIN_ROW_EN  18   // B: row enable / BK
#define PIN_ROW_DAT 8    // C: row serial data
#define PIN_CLK 13
#define PIN_LAT 11
#define PIN_OE  12       // GCLK for S-PWM
#define PIN_EN245 14     // EN -> Q8 -> 245 /OE, default LOW, raise LAST
#define ROW_EN_ACTIVE_LOW 1  // TODO calibrate B polarity
// Peripherals (hand-soldered parts may be absent; probe before use)
#define PIN_I2C_SDA 1
#define PIN_I2C_SCL 2
#define PIN_SD_MOSI 42
#define PIN_SD_MISO 41
#define PIN_SD_SCK  40
#define PIN_SD_CS   39
#define PIN_BUZZER 10    // PWM only, never DC high
#define PIN_PIR 9
#define PIN_IR 21
// Refresh
#define GRAY_BITS 8      // bit-planes sent per frame (tune after init works)
#define TARGET_FPS 40
#define BRIGHTNESS_DEFAULT 64   // 0-255, start low: first light-up current limit ~1A
// WiFi: fill in or use serial command 'wifi ssid pass' (stored in NVS)
#define WIFI_SSID_DEFAULT ""
#define WIFI_PASS_DEFAULT ""
#define OTA_HOSTNAME "p186-panel"
#define FW_VERSION "2.0.0"
#define FW_VERSION_CODE 200        // manifest version_code must exceed this to update
// Pull-OTA manifest on the public repo's latest GitHub Release.
// Release assets: manifest.json + firmware.bin (see tools/make_manifest.py).
#define OTA_MANIFEST_URL \
  "https://github.com/sunxuadmin/esp32-p186-led/releases/latest/download/manifest.json"
#define OTA_CHECK_FIRST_MS  (5UL * 60UL * 1000UL)        // first check 5 min after boot
#define OTA_CHECK_PERIOD_MS (6UL * 60UL * 60UL * 1000UL)  // then every 6 h
