// config.h - hardware pins and default behaviour (secrets live in secrets.h).
// Most behaviour can be changed at runtime in the web admin (stored in NVS, see settings.h).
#pragma once

#define FW_VERSION "2.1.0"

// ---------- Defaults for the first boot / after "reset settings" (then: web admin) ----------
#define AP_IP       IPAddress(192, 168, 4, 1)
#define SUBNET_MASK IPAddress(255, 255, 255, 0)
#define HOSTNAME    "prospector"
#define TZ_KYIV     "EET-2EEST,M3.5.0/3,M10.5.0/4"

// ---------- Display: ST7789V 240x280 (real wiring, from the working ESPHome config) ----------
#define TFT_SCK   36
#define TFT_MOSI  35
#define TFT_CS    34
#define TFT_DC    33
#define TFT_RST   38
#define TFT_SPI_HZ 40000000
#define DISPLAY_SELFTEST 0
#define TFT_ROTATION 3           // landscape, 280x240 (= ESPHome rotation: 90 on this panel)
#define BACKLIGHT_PIN 39
#define BACKLIGHT_CH  0
#define STATUS_LED_PIN 15

// ---------- I2C: CST816 touch + APDS9960 ----------
#define I2C_SDA 8
#define I2C_SCL 9
#define TOUCH_INT_PIN 10
#define TOUCH_ADDR 0x15
// raw CST816 point -> screen (280x240) point; check with the [Touch] log lines
#define TOUCH_SWAP_XY 1          // calibrated: raw y = left->right, raw x = bottom->top
#define TOUCH_INVERT_X 0
#define TOUCH_INVERT_Y 1
#define TOUCH_EDGE 40            // left/right strip (px) that flips pages

// ---------- Alerts defaults ----------
#define ALERTS_API_URL "http://192.168.1.58:8099/api/alerts"
// Home alarm (red background on clock/info): red alert on this hromada
#define HOME_OBLAST   "UA-32"            // Kyiv oblast
#define HOME_HROMADA  "Феодосіївська"    // name as in include/map_ua.h

// ---------- Outages defaults (airmon aggregator) ----------
#define OUTAGES_API_URL "http://192.168.1.58:8099/api/outages?region=kyiv-region&group=GPV1.1"
#define OUTAGES_INTERVAL_MS 60000
// weather from the airmon cache: compact device format, and the list of cached points
#define WEATHER_API_URL "http://192.168.1.58:8099/api/weather/compact"
#define WEATHER_POINTS_API_URL "http://192.168.1.58:8099/api/v1/weather/points"

// ---------- Timing defaults ----------
// Anonymous tier of map.megainet.art: 300 requests/day. 300 s = 288/day.
#define ALERTS_INTERVAL_MS  60000
#define ALERTS_MIN_INTERVAL_S 60
#define PAGE_SECONDS        60
#define LIGHT_INTERVAL_MS   5000
