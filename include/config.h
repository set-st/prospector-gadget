// config.h - hardware pins and default behaviour (secrets live in secrets.h).
// Most behaviour can be changed at runtime in the web admin (stored in NVS, see settings.h).
#pragma once

#define FW_VERSION "2.1.0"

// ---------- Defaults for the first boot / after "reset settings" (then: web admin) ----------
#define AP_IP       IPAddress(192, 168, 4, 1)
#define SUBNET_MASK IPAddress(255, 255, 255, 0)
#ifdef BOARD_CYD
#define BOARD_NAME  "cyd"              // read by the web admin to show board-specific options
#define HOSTNAME    "prospector-cyd"   // the S2 board already uses "prospector" on this network
#elif defined(BOARD_CUSTOM)
#define BOARD_NAME  "custom"
#define HOSTNAME    "prospector-custom"
#else
#define BOARD_NAME  "s2"
#define HOSTNAME    "prospector"
#endif
#define TZ_KYIV     "EET-2EEST,M3.5.0/3,M10.5.0/4"

#if defined(BOARD_CUSTOM)
// ---------- Prospector Custom: generic 30-pin ESP32 dev board ----------
// Defaults only: every pin below is overridable in the web admin (Settings → Hardware).
// Display: ILI9341 320x240 (CYD panel) or ILI9488 480x320 (MKS TS35-R).
#define SCREEN_W 320
#define SCREEN_H 240
#define TFT_MOSI 23
#define TFT_MISO 19
#define TFT_SCK  18
#define TFT_CS    5
#define TFT_DC   16
#define TFT_RST   4
#define TFT_BL   27
#define TFT_SPI_HZ 40000000
#define TFT_ROTATION 1
#define STATIC_IP_DEFAULT 0
#define DISPLAY_SELFTEST 0
#define DISPLAY_EDGE_TEST 0
#define BACKLIGHT_PIN TFT_BL
#define BACKLIGHT_CH 0
#define STATUS_LED_PIN -1
#define BUZZER_PIN_DEFAULT -1
#define XPT_CLK  25
#define XPT_MOSI 32
#define XPT_MISO 39
#define XPT_CS   33
#define XPT_IRQ  36
#define TOUCH_RAW_MIN 200
#define TOUCH_RAW_MAX 3900
#define TOUCH_SWAP_XY 1
#define TOUCH_INVERT_X 1
#define TOUCH_INVERT_Y 1
#define TOUCH_OFFSET_X 0
#define TOUCH_EDGE 40
#define LDR_PIN 34
#define I2C_SDA 21
#define I2C_SCL 22
#define HAS_APDS 1
#elif defined(BOARD_CYD)
// ---------- ESP32-2432S028 ("CYD"): ESP32-WROOM-32, ILI9341 2.8" 320x240, XPT2046 resistive touch ----------
#define SCREEN_W 320
#define SCREEN_H 240
#define TFT_MOSI  13
#define TFT_MISO  12
#define TFT_SCK   14
#define TFT_CS    15
#define TFT_DC     2
#define TFT_RST   -1             // tied to the ESP32 reset on this board
#define TFT_SPI_HZ 40000000
#define STATIC_IP_DEFAULT 0      // DHCP: the S2 board holds the static 192.168.1.244
#define TFT_ROTATION 1           // landscape 320x240; flip with the web admin if upside down
#define DISPLAY_SELFTEST 0
#define DISPLAY_EDGE_TEST 0     // 1: draw an edge frame and the panel size instead of pages (diagnostics)
#define BACKLIGHT_PIN 21
#define BACKLIGHT_CH  0
#define STATUS_LED_PIN -1        // the on-board RGB LED is not used for status
#define BUZZER_PIN_DEFAULT 26    // speaker (through the board's amplifier)

// Resistive touch: its own SPI bus (HSPI), raw 12-bit values mapped to the screen.
// Calibrate with the [Touch] log lines: tap the corners and set min/max to the raw extremes.
#define XPT_CLK  25
#define XPT_MOSI 32
#define XPT_MISO 39
#define XPT_CS   33
#define XPT_IRQ  36
#define TOUCH_RAW_MIN 200
#define TOUCH_RAW_MAX 3900
#define TOUCH_SWAP_XY 1
#define TOUCH_INVERT_X 1
#define TOUCH_INVERT_Y 1
#define TOUCH_OFFSET_X -5       // px, after mapping: taps landed ~10 px right of the target
#define TOUCH_EDGE 40            // left/right strip (px) that flips pages

// Ambient light: LDR divider on GPIO34 (no APDS9960 on this board, so no gestures)
#define LDR_PIN 34
#define HAS_APDS 0
#else
// ---------- Display: Waveshare 1.69inch Touch LCD Module (ST7789V2, 240x280 IPS, 4-wire SPI) ----------
// Product: https://www.waveshare.com/1.69inch-touch-lcd-module.htm
// Wiring below matches the working S2 Mini build (ESPHome config).
#define SCREEN_W 280
#define SCREEN_H 240
#define TFT_SCK   36
#define TFT_MOSI  35
#define TFT_CS    34
#define TFT_DC    33
#define TFT_RST   38
#define TFT_SPI_HZ 40000000
#define STATIC_IP_DEFAULT 1
#define DISPLAY_SELFTEST 0
#define TFT_ROTATION 3           // landscape, 280x240 (= ESPHome rotation: 90 on this panel)
#define BACKLIGHT_PIN 39
#define BACKLIGHT_CH  0
#define STATUS_LED_PIN 15
#define BUZZER_PIN_DEFAULT -1

// ---------- I2C: CST816S/D touch (Waveshare module, addr 0x15) + APDS9960 ----------
#define I2C_SDA 8
#define I2C_SCL 9
#define TOUCH_INT_PIN 10
#define TOUCH_ADDR 0x15
// raw CST816S/D point -> screen (280x240) point; check with the [Touch] log lines
#define TOUCH_SWAP_XY 1          // calibrated: raw y = left->right, raw x = bottom->top
#define TOUCH_INVERT_X 0
#define TOUCH_INVERT_Y 1
#define TOUCH_EDGE 40            // left/right strip (px) that flips pages
#define HAS_APDS 1
#endif

// ---------- Alerts defaults ----------
#define ALERTS_API_URL "http://192.168.1.58:8099/api/alerts"
// Home alarm (red background on clock/info): red alert on this hromada
#define HOME_OBLAST   "UA-32"            // Kyiv oblast
#define HOME_HROMADA  "Феодосіївська"    // name as in include/map_ua.h

// ---------- Outages defaults (airmon aggregator) ----------
#define OUTAGES_API_URL "http://192.168.1.58:8099/api/outages?region=kyiv-region&group=GPV1.1"
#define OUTAGES_INTERVAL_MS 60000
// weather from the airmon cache (base address; the paths are added by the firmware)
#define WEATHER_BASE_URL "http://192.168.1.58:8099"

// ---------- Timing defaults ----------
// Anonymous tier of map.megainet.art: 300 requests/day. 300 s = 288/day.
#define ALERTS_INTERVAL_MS  60000
#define ALERTS_MIN_INTERVAL_S 60
#define PAGE_SECONDS        60
#define LIGHT_INTERVAL_MS   5000
