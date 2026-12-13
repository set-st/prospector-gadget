// Prospector - desk display: clock, sensors/network info, air-raid alert map by hromada.
// Boards: LOLIN S2 Mini (ST7789V 280x240, CST816 touch, APDS9960) or, with -DBOARD_CYD,
// ESP32-2432S028 "CYD" (ILI9341 320x240, XPT2046 resistive touch, LDR).

#include <Arduino.h>
#include <WiFi.h>
#include <SPI.h>
#include <Wire.h>
#include <time.h>
#include <esp_system.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <HTTPClient.h>
#include <Adafruit_GFX.h>
#ifdef BOARD_CYD
#include <Adafruit_ILI9341.h>
#include "xpt2046.h"
#else
#include <Adafruit_ST7789.h>
#endif

#include "config.h"
#include "secrets.h"
#include "aatext.h"
#include "canvas.h"
#include "log.h"
#include "settings.h"
#include "AlertsDisplay.h"
#include "Outages.h"
#include "Weather.h"
#include "Buzzer.h"
#include "AdminWebServer.h"

// ==================== GLOBALS ====================
#ifdef BOARD_CYD
Adafruit_ILI9341 tft(&SPI, TFT_DC, TFT_CS, TFT_RST);
SPIClass touchSpi(HSPI);
Xpt2046 touch(touchSpi, XPT_CS, XPT_IRQ);
#else
Adafruit_ST7789 tft(TFT_CS, TFT_DC, TFT_RST);
#endif
// SCREEN_W x SCREEN_H frame buffer on S2 (no flicker); on CYD the panel itself (no buffer fits)
Canvas* canvas = nullptr;
Settings cfg;
AlertsData alerts;
OutagesData outages;
WeatherData weather;
Buzzer buzzer;
AdminWebServer* webServer = nullptr;
bool rebootPending = false;      // network settings changed, need a restart

enum Page { PAGE_CLOCK, PAGE_INFO, PAGE_ALERTS, PAGE_WEATHER, PAGE_OUTAGES, PAGE_COUNT };
static_assert(PAGE_COUNT == NUM_PAGES, "settings.h NUM_PAGES");
static const char* PAGE_TITLES[PAGE_COUNT] = {"Годинник", "Інфо", "Тривоги", "Погода", "Відключення"};

int currentPage = PAGE_CLOCK;
unsigned long pageStarted = 0;
bool redrawNow = true;
bool forceAlerts = false;
bool forceWeather = false;
bool forceOutages = false;
int mapSel = -1;                 // hromada tapped on the map page
bool mapZoomed = false;          // map page shows the home area full screen
bool wxDetail = false;           // weather page shows the detailed forecast
unsigned long detailAt = 0;      // when the popup / detail view was opened
#define DETAIL_MS 20000
#define MAP_X0 ((canvas->width() - MAP_UA_W) / 2)
#define MAP_Y0 34

// Picture turns clockwise from the board's default orientation (cfg.rotation, degrees)
int quarterTurns() { return (cfg.rotation / 90) & 3; }
void applyRotation() { tft.setRotation((TFT_ROTATION + quarterTurns()) % 4); }

bool apMode = false;
bool apdsOk = false;
bool i2cOk = false;
bool otaActive = false;
float ambientLight = NAN;
float proximity = NAN;
uint8_t backlightLevel = 200;


volatile bool touchFlag = false;

// Survives a software reset: last step the loop was in, for crash diagnosis
RTC_NOINIT_ATTR uint32_t lastStep;
#define STEP(n) (lastStep = 0xC0DE0000u | (n))

// ==================== SMALL HELPERS ====================
int getCurrentPage() { return currentPage; }

void showPage(int page) {
    currentPage = (page % PAGE_COUNT + PAGE_COUNT) % PAGE_COUNT;
    mapSel = -1;
    wxDetail = false;
    mapZoomed = cfg.mapZoom;
    pageStarted = millis();
    redrawNow = true;
}

bool pageEnabled(int p) { return cfg.pages & (1 << p); }

// Next enabled page in that direction
void nextPage(int dir) {
    for (int i = 1; i <= PAGE_COUNT; i++) {
        int p = ((currentPage + dir * i) % PAGE_COUNT + PAGE_COUNT) % PAGE_COUNT;
        if (pageEnabled(p)) return showPage(p);
    }
    showPage(currentPage);
}

void applyBacklight(uint8_t v) {
    backlightLevel = v;
    ledcWrite(BACKLIGHT_CH, v);
}

// Power off -> 0; auto: bright_min% in the dark .. bright_max% at >= 100 (APDS clear count)
void updateBacklight() {
    uint8_t v;
    if (!cfg.power) v = 0;
    else if (cfg.autoBright && apdsOk && !isnan(ambientLight)) {
        float k = constrain(ambientLight / 100.0f, 0.0f, 1.0f);
        float pct = cfg.brightMin + (cfg.brightMax - cfg.brightMin) * k;
        v = (uint8_t)constrain(pct * 2.55f, 1.0f, 255.0f);
    } else v = cfg.brightness;
    applyBacklight(v);
}

void setPower(bool on) {
    if (cfg.power == on) return;
    cfg.power = on;
    cfg.save();
    updateBacklight();
}

bool alarmActive() { return alerts.homeAlarm; }

bool timeValid() { return time(nullptr) > 1700000000; }

String timeString(const char* fmt) {
    if (!timeValid()) return "--:--:--";
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    char buf[24];
    strftime(buf, sizeof(buf), fmt, &t);
    return buf;
}

void text(const String& str, int x, int y, const AAFont& f, uint16_t color, Align a = LEFT) {
    aaText(*canvas, str, x, y, f, color, a);
}

// Pushes the frame buffer to the panel (no-op when drawing goes straight to the panel).
void flushFrame() {
#ifndef BOARD_CYD
    tft.drawRGBBitmap(0, 0, canvas->getBuffer(), canvas->width(), canvas->height());
#endif
}

// ==================== DISPLAY ====================
// Full ST7789V power/gamma init, same as ESPHome's ili9xxx "ST7789V" model.
// Adafruit's minimal sequence leaves some 240x280 panels blank.
void st7789vInit() {
    struct Cmd { uint8_t cmd, n; uint8_t d[14]; uint16_t wait; };
    static const Cmd seq[] = {
        {0x11, 0, {}, 150},                                  // SLPOUT
        {0x3A, 1, {0x55}, 0},                                // 16-bit color
        {0xB2, 5, {0x0C, 0x0C, 0x00, 0x33, 0x33}, 0},        // porch
        {0xB7, 1, {0x35}, 0},                                // gate control
        {0xBB, 1, {0x28}, 0},                                // VCOM
        {0xC0, 1, {0x0C}, 0},                                // LCM control
        {0xC2, 2, {0x01, 0xFF}, 0},                          // VDV/VRH enable
        {0xC3, 1, {0x10}, 0},                                // VRH
        {0xC4, 1, {0x20}, 0},                                // VDV
        {0xC6, 1, {0x0F}, 0},                                // 60 Hz
        {0xD0, 2, {0xA4, 0xA1}, 0},                          // power control 1
        {0xE0, 14, {0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x32, 0x44, 0x42, 0x06, 0x0E, 0x12, 0x14, 0x17}, 0},
        {0xE1, 14, {0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x31, 0x54, 0x47, 0x0E, 0x1C, 0x17, 0x1B, 0x1E}, 0},
        {0x21, 0, {}, 0},                                    // INVON (invert_colors: true)
        {0x13, 0, {}, 10},                                   // NORON
        {0x29, 0, {}, 150},                                  // DISPON
    };
    for (auto& c : seq) {
        tft.sendCommand(c.cmd, c.d, c.n);
        if (c.wait) delay(c.wait);
    }
}

void setupDisplay() {
    if (STATUS_LED_PIN >= 0) {
        pinMode(STATUS_LED_PIN, OUTPUT);
        digitalWrite(STATUS_LED_PIN, LOW);
    }

    ledcSetup(BACKLIGHT_CH, 5000, 8);
    ledcAttachPin(BACKLIGHT_PIN, BACKLIGHT_CH);
    applyBacklight(200);

    // The panel is NOT on the default SPI pins of the S2 Mini (7/11):
    // bring the bus up on 34/36 before the driver calls SPI.begin().
#ifdef BOARD_CYD
    SPI.begin(TFT_SCK, TFT_MISO, TFT_MOSI, TFT_CS);
    tft.begin(TFT_SPI_HZ);
#else
    SPI.begin(TFT_SCK, -1, TFT_MOSI, -1);
    tft.init(240, 280, SPI_MODE3);       // also sets the 20 px row offset
    tft.setSPISpeed(TFT_SPI_HZ);
    st7789vInit();
#endif
    applyRotation();
#if DISPLAY_SELFTEST
    logln("[Selftest] red, green, blue");
    { uint16_t c[] = {0xF800, 0x07E0, 0x001F};
      for (auto x : c) { tft.fillScreen(x); delay(1500); } }
#endif
    applyRotation();
    tft.fillScreen(C_BLACK);

#ifdef BOARD_CYD
    canvas = &tft;
#else
    canvas = new GFXcanvas16(tft.width(), tft.height());
    if (!canvas || !canvas->getBuffer()) {
        logln("[Display] FATAL: no memory for frame buffer");
        tft.setCursor(10, 10);
        tft.setTextColor(C_RED);
        tft.print("No memory for frame buffer");
        while (true) delay(1000);
    }
#endif
    logf("[Display] %dx%d ok, free heap %u, psram %u\n", tft.width(), tft.height(),
                  ESP.getFreeHeap(), ESP.getFreePsram());

    canvas->fillScreen(C_BLACK);
    text("PROSPECTOR", tft.width() / 2, 110, roboto_bold_20, C_WHITE, CENTER);
    text("Підключення до Wi-Fi...", tft.width() / 2, 140, roboto_14, C_GRAY, CENTER);
    flushFrame();
}

void drawHeader(const char* title) {
    int w = canvas->width();
    text(title, w - 24, 26, roboto_bold_20, C_BLUE, RIGHT);

    // status dots, top left: Wi-Fi, alerts feed, outages feed
    uint16_t dots[] = {
        (uint16_t)(WiFi.status() == WL_CONNECTED ? C_GREEN : C_RED),
        (uint16_t)(alerts.valid && millis() - alerts.updatedAt < 3000UL * cfg.alertsInterval ? C_GREEN : C_RED),
        (uint16_t)(outages.valid && millis() - outages.updatedAt < 3000UL * cfg.outagesInterval ? C_GREEN : C_RED)};
    // kept clear of the panel's rounded corners (~20 px radius)
    for (int i = 0; i < 3; i++) canvas->fillCircle(28 + i * 10, 16, 3, dots[i]);
}

void drawClockPage() {
    int w = canvas->width(), h = canvas->height();
    text(timeString("%H:%M:%S"), w / 2, h / 2 + 18, roboto_60, C_WHITE, CENTER);
    text(timeString("%d.%m.%Y"), w / 2, h / 2 + 52, roboto_25, C_GRAY, CENTER);
}

void drawInfoPage() {
    text(timeString("%H:%M:%S"), 15, 44, roboto_bold_20, C_BLUE);
    text("Світло: " + (isnan(ambientLight) ? String("--") : String((int)ambientLight)),
         15, 80, roboto_25, C_WHITE);
    text("Близькість: " + (isnan(proximity) ? String("--") : String((int)proximity)),
         15, 112, roboto_25, C_WHITE);
    text("Wi-Fi: " + String(WiFi.RSSI()) + " dBm", 15, 144, roboto_25, C_WHITE);
    String ip = apMode ? "AP " + WiFi.softAPIP().toString() : WiFi.localIP().toString();
    text("IP: " + ip, 15, 176, roboto_25, C_WHITE);
    String age = alerts.valid ? String((millis() - alerts.updatedAt) / 1000) + " с тому" : String("ще немає");
    text("Тривоги оновлено: " + age, 15, 204, roboto_14, C_GRAY);
}

void drawAlertsPage() {
    int w = canvas->width();
    if (!alerts.valid) {
        text("Завантаження...", w / 2, 120, roboto_25, C_GRAY, CENTER);
        if (alerts.lastHttpCode != 0)
            text("HTTP " + String(alerts.lastHttpCode), w / 2, 150, roboto_14, C_GRAY, CENTER);
        return;
    }
    bool blink = (millis() / 1000) & 1;
    if (mapZoomed) alerts.drawZoom(*canvas, mapSel, cfg.homeColor565(), blink);
    else alerts.drawMap(*canvas, MAP_X0, MAP_Y0, mapSel, cfg.homeColor565(), blink);
    if (mapSel < 0) {
        if (mapZoomed) return;
        alerts.drawLegend(*canvas, w / 2, 226);   // short + centred: bottom corners are rounded
        return;
    }
    // card for the tapped hromada
    static const char* LV[] = {"Спокій", "Загроза", "Тривога"};
    static const uint16_t LC[] = {C_GREEN, C_YELLOW, C_RED};
    uint8_t lv = alerts.level[mapSel];
    canvas->fillRoundRect(22, 170, w - 44, 62, 10, 0x18C3);
    canvas->drawRoundRect(22, 170, w - 44, 62, 10, mapZoomed ? 0x8410 : 0x4208);
    canvas->fillCircle(38, 186, 5, LC[lv]);
    text(MAP_UA_HROMADA[mapSel].name, 50, 193, roboto_bold_20, C_WHITE);
    String ob = AlertsData::oblastName(MAP_UA_HROMADA[mapSel].oblast);
    String dur;
    time_t now = time(nullptr);
    if (lv && alerts.since[mapSel] && timeValid() && now > (time_t)alerts.since[mapSel]) {
        long m = (now - alerts.since[mapSel]) / 60;
        if (m >= 1440) dur = String(m / 1440) + " д " + String(m % 1440 / 60) + " год";
        else if (m >= 60) dur = String(m / 60) + " год " + String(m % 60) + " хв";
        else dur = String(m) + " хв";
    }
    // longest variant that fits the card (the dot already shows the level)
    String obShort = ob;
    obShort.replace(" обл.", "");
    String opts[] = {ob + " · " + LV[lv] + (dur.length() ? " " + dur : ""),
                     obShort + " · " + LV[lv] + (dur.length() ? " " + dur : ""),
                     obShort + (dur.length() ? " · " + dur : " · " + String(LV[lv])),
                     dur.length() ? dur : obShort};
    String l2 = opts[3];
    for (auto& o : opts)
        if (aaWidth(roboto_14, o.c_str()) <= w - 44 - 24) { l2 = o; break; }
    text(l2, 34, 220, roboto_14, C_GRAY);
}

void drawOutagesPage() {
    int w = canvas->width();
    if (!outages.valid) {
        text("Завантаження...", w / 2, 120, roboto_25, C_GRAY, CENTER);
        if (outages.lastHttpCode != 0)
            text("HTTP " + String(outages.lastHttpCode), w / 2, 150, roboto_14, C_GRAY, CENTER);
        return;
    }
    String title = outages.group;
    if (outages.region.length()) title += " · " + outages.region;
    text(title, 14, 44, roboto_14, C_GRAY);
    text("Без світла: " + String(outages.outageHours, 1) + " год", 14, 62, roboto_14, C_WHITE);
    if (timeValid())
        text(timeString("%H:%M"), w - 14, 62, roboto_14, C_YELLOW, RIGHT);

    // Bar height is fixed (70 px) so the layout does not jump when tomorrow appears.
    const int left = 14, top = 88, width = w - 28, height = 70;
    int n = outages.slotCount > 0 ? outages.slotCount : 24;
    float bw = (float)width / n;
    for (int i = 0; i < n; i++) {
        uint16_t color = outages.status[i] == 2 ? C_RED : outages.status[i] == 1 ? C_GREEN : C_DGRAY;
        int x = left + (int)(i * bw);
        int x2 = left + (int)((i + 1) * bw) - 1;
        canvas->fillRect(x, top, max(1, x2 - x), height, color);
    }

    // Tomorrow as a thin strip under today's bar; drawn only when the source has published it.
    if (outages.tomorrowCount > 0) {
        const int stripTop = top + height + 4, stripH = 4;
        int m = outages.tomorrowCount;
        float tw = (float)width / m;
        for (int i = 0; i < m; i++) {
            uint16_t color = outages.tomorrowStatus[i] == 2 ? C_RED : outages.tomorrowStatus[i] == 1 ? C_GREEN : C_DGRAY;
            int x = left + (int)(i * tw);
            int x2 = left + (int)((i + 1) * tw) - 1;
            canvas->fillRect(x, stripTop, max(1, x2 - x), stripH, color);
        }
    }

    // 00 / 06 / 12 / 18 / 24 at the strip edges: first left-aligned, last right-aligned.
    int step = n >= 48 ? 12 : 6;
    for (int k = 0; k <= 4; k++) {
        int x = left + (k * width) / 4;
        String label;
        if (k == 4) label = "24:00";
        else {
            int idx = min(k * step, n - 1);
            label = outages.label[idx];
        }
        Align align = k == 0 ? LEFT : (k == 4 ? RIGHT : CENTER);
        // aaText takes the baseline: glyphs rise ~12 px above it, so keep them clear of the strip.
        text(label, x, top + height + 22, roboto_14, C_GRAY, align);
    }

    if (timeValid()) {
        time_t now = time(nullptr);
        struct tm t;
        localtime_r(&now, &t);
        int sec = t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
        int mx = left + (int)((float)sec / 86400.0f * width);
        mx = constrain(mx, left + 5, left + width - 5);
        canvas->fillTriangle(mx - 5, top - 10, mx + 5, top - 10, mx, top - 3, C_YELLOW);
    }

    String next = "Світло є";
    if (outages.nextStart.length()) {
        next = (outages.nextActive ? "Зараз " : "Наступне ") + outages.nextStart;
        if (outages.nextEnd.length()) next += "–" + outages.nextEnd;
    }
    text(next, 14, 198, roboto_14, outages.nextActive ? C_RED : C_WHITE);

    String upd;
    uint16_t updColor = C_GRAY;
    long age = outages.valid ? (long)((millis() - outages.updatedAt) / 60000) : -1;
    long stale = max(3L, (long)cfg.outagesInterval / 60L * 2L);
    if (!outages.valid) {
        upd = "Немає даних";
        updColor = C_RED;
    } else if (outages.updatedEpoch) {
        struct tm t;
        localtime_r(&outages.updatedEpoch, &t);
        char hhmm[6];
        strftime(hhmm, sizeof(hhmm), "%H:%M", &t);
        upd = "Оновлено " + String(hhmm);
        if (age > stale) {
            upd += " · застаріло";
            updColor = C_YELLOW;
        }
    } else {
        upd = age <= 0 ? "Оновлено щойно" : "Оновлено " + String(age) + " хв тому";
        if (age > stale) updColor = C_YELLOW;
    }
    text(upd, 14, 220, roboto_14, updColor);
}

// Detailed forecast: next 12 hours (every 2 h) + today summary, sun times, wind and humidity
void drawWeatherDetail(uint16_t bg) {
    int w = canvas->width();
    text("Наступні 12 годин", 30, 52, roboto_14, C_GRAY);
    for (int i = 0; i < WeatherData::HOURS; i++) {
        const auto& h = weather.hours[i];
        int cx = 46 + i * 38;
        text(h.hour >= 0 ? String(h.hour) : String("--"), cx, 74, roboto_14, C_WHITE, CENTER);
        drawWeatherIcon(*canvas, cx, 96, 13, h.code, h.day, bg);
        text(fmtDeg(h.temp), cx, 130, roboto_14, C_WHITE, CENTER);
        if (h.pop >= 0) text(String(h.pop) + "%", cx, 148, roboto_14, h.pop >= 50 ? 0x5D9F : C_GRAY, CENTER);
    }
    canvas->drawFastHLine(30, 160, w - 60, C_DGRAY);
    const auto& d = weather.days[0];
    text("Сьогодні " + fmtDeg(d.tmax) + " / " + fmtDeg(d.tmin) +
         (d.pop >= 0 ? "   опади " + String(d.pop) + "%" : String("")), 30, 184, roboto_14, C_WHITE);
    text("Схід " + String(weather.sunrise) + "     Захід " + String(weather.sunset), 30, 206, roboto_14, C_GRAY);
    text("Вітер " + String(weather.wind, 1) + " м/с   Вологість " + String(weather.humidity) + "%", 30, 226, roboto_14, C_GRAY);
}

void drawWeatherPage() {
    int w = canvas->width();
#ifdef BOARD_CYD
    uint16_t bg = C_BLACK;                    // the panel cannot be read back
#else
    uint16_t bg = canvas->getPixel(0, 0);
#endif
    if (!weather.valid) {
        text("Завантаження...", w / 2, 120, roboto_25, C_GRAY, CENTER);
        if (weather.lastHttpCode != 0)
            text("HTTP " + String(weather.lastHttpCode), w / 2, 150, roboto_14, C_GRAY, CENTER);
        return;
    }
    if (wxDetail) return drawWeatherDetail(bg);
    // now: icon, big temperature, condition, details
    drawWeatherIcon(*canvas, 74, 88, 36, weather.code, weather.day, bg);
    text(fmtDeg(weather.temp), 238, 112, roboto_60, C_WHITE, RIGHT);
    text(wmoText(weather.code), 30, 152, roboto_25, C_WHITE);
    String det = "Відчувається " + fmtDeg(weather.feels) + " · " + String(weather.humidity) + "% · " +
                 String(weather.wind, 1) + " м/с";
    text(det, 30, 174, roboto_14, C_GRAY);
    canvas->drawFastHLine(30, 186, w - 60, C_DGRAY);
    // next three days
    static const char* DOW[] = {"Нд", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};
    time_t now = time(nullptr);
    for (int i = 1; i < WeatherData::DAYS; i++) {
        int cx = 58 + (i - 1) * 82;
        time_t t = now + i * 86400L;
        struct tm tm;
        localtime_r(&t, &tm);
        drawWeatherIcon(*canvas, cx - 14, 208, 13, weather.days[i].code, true, bg);
        text(timeValid() ? DOW[tm.tm_wday] : "--", cx + 4, 204, roboto_14, C_WHITE);
        text(fmtDeg(weather.days[i].tmax) + " " + fmtDeg(weather.days[i].tmin), cx + 4, 222, roboto_14, C_GRAY);
    }
}

void render() {
    // Red background while there is an alarm at home (like the ESPHome version),
    // except on the map page where red would hide the map.
    bool red = cfg.alarmBg && alarmActive() && currentPage != PAGE_ALERTS && currentPage != PAGE_OUTAGES;
    canvas->fillScreen(red ? C_RED : C_BLACK);
    switch (currentPage) {
        case PAGE_CLOCK:   drawClockPage(); break;
        case PAGE_INFO:    drawInfoPage(); break;
        case PAGE_ALERTS:  drawAlertsPage(); break;
        case PAGE_WEATHER: drawWeatherPage(); break;
        case PAGE_OUTAGES: drawOutagesPage(); break;
    }
    if (!(currentPage == PAGE_ALERTS && mapZoomed && alerts.valid))   // zoomed map: full screen
        drawHeader(PAGE_TITLES[currentPage]);
    flushFrame();
}

// ==================== WIFI ====================
void setupWiFi() {
    WiFi.persistent(false);
    WiFi.setHostname(cfg.hostname.c_str());
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.setSleep(false);              // modem sleep makes the web admin slow
    IPAddress ip, gw, mask, dns;
    if (cfg.staticIp && ip.fromString(cfg.ip) && gw.fromString(cfg.gateway) &&
        mask.fromString(cfg.subnet) && dns.fromString(cfg.dns)) {
        WiFi.config(ip, gw, mask, dns);
    } else if (cfg.staticIp) {
        logf("[WiFi] bad static IP settings, using DHCP\n");
    }
    WiFi.begin(cfg.wifiSsid.c_str(), cfg.wifiPass.c_str());
    logf("[WiFi] connecting to %s", cfg.wifiSsid.c_str());

    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
        delay(250);
        Serial.print('.');
    }
    if (WiFi.status() == WL_CONNECTED) {
        logf("\n[WiFi] connected, IP %s\n", WiFi.localIP().toString().c_str());
        return;
    }
    // Fallback hotspot, keep trying the home network in the background
    logln("\n[WiFi] failed, starting fallback AP");
    apMode = true;
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAPConfig(AP_IP, AP_IP, SUBNET_MASK);
    WiFi.softAP(cfg.apSsid.c_str(), cfg.apPass.length() >= 8 ? cfg.apPass.c_str() : nullptr);
    logf("[WiFi] AP \"%s\" at %s\n", cfg.apSsid.c_str(), WiFi.softAPIP().toString().c_str());
}

void maintainWiFi() {
    static unsigned long lastTry = 0;
    if (WiFi.status() == WL_CONNECTED) {
        if (apMode && millis() > 60000) {   // home network is back: drop the hotspot
            WiFi.softAPdisconnect(true);
            WiFi.mode(WIFI_STA);
            apMode = false;
            logln("[WiFi] reconnected, AP off");
        }
        return;
    }
    if (millis() - lastTry > 30000) {
        lastTry = millis();
        WiFi.begin(cfg.wifiSsid.c_str(), cfg.wifiPass.c_str());
    }
}

// ==================== OTA ====================
void setupOTA() {
    ArduinoOTA.setHostname(cfg.hostname.c_str());
    ArduinoOTA.setPassword(cfg.pass.c_str());   // same as the web admin password
    ArduinoOTA.onStart([]() {
        otaActive = true;
        logln("[OTA] start");
        canvas->fillScreen(C_BLACK);
        aaText(*canvas, "Оновлення прошивки", canvas->width() / 2, 110, roboto_bold_20, C_WHITE, CENTER);
        flushFrame();
        tft.drawRect(20, 130, 240, 20, C_WHITE);
    });
    ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
        tft.fillRect(22, 132, 236UL * done / total, 16, C_GREEN);
    });
    ArduinoOTA.onEnd([]() { logln("[OTA] done, rebooting"); });
    ArduinoOTA.onError([](ota_error_t e) {
        otaActive = false;
        redrawNow = true;
        logf("[OTA] error %u\n", e);
    });
    ArduinoOTA.begin();
}

// ==================== SENSORS ====================
// Minimal APDS9960 driver (the styropyr0 library calls Wire.begin() on the
// default pins 33/35 from a global constructor - 33 is the display CS).
#define APDS_ADDR 0x39
bool apdsWrite(uint8_t reg, uint8_t v) {
    Wire.beginTransmission(APDS_ADDR);
    Wire.write(reg);
    Wire.write(v);
    return Wire.endTransmission() == 0;
}
bool apdsRead(uint8_t reg, uint8_t* buf, uint8_t n) {
    Wire.beginTransmission(APDS_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((uint8_t)APDS_ADDR, n) != n) return false;
    for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
    return true;
}
bool apdsBegin() {
    uint8_t id = 0;
    if (!apdsRead(0x92, &id, 1)) return false;
    logf("[APDS9960] id 0x%02X\n", id);
    return apdsWrite(0x80, 0x00)             // power off while configuring
        && apdsWrite(0x81, 0xDB)             // ATIME: 37 cycles (~100 ms) -> proximity ~10x/s
        && apdsWrite(0x8E, 0x87)             // PPULSE: 16 us x 8
        && apdsWrite(0x8F, 0x0B)             // CONTROL: PGAIN 4x, AGAIN 64x
        && apdsWrite(0x80, 0x07);            // PON | AEN | PEN
}

void setupSensors() {
#ifdef BOARD_CYD
    touchSpi.begin(XPT_CLK, XPT_MISO, XPT_MOSI, -1);   // CS is driven by the driver
    touch.begin();
    pinMode(LDR_PIN, INPUT);
    logln("[Touch] XPT2046 ok, LDR on GPIO34");
    return;                                   // no APDS9960 / CST816 on this board
#else
    // Bus check / recovery: a device stuck mid-transfer holds SDA low;
    // clocking SCL 9 times usually releases it.
    pinMode(I2C_SDA, INPUT_PULLUP);
    pinMode(I2C_SCL, INPUT_PULLUP);
    delay(2);
    if (digitalRead(I2C_SDA) == LOW) {
        logln("[I2C] SDA stuck low, trying bus recovery");
        pinMode(I2C_SCL, OUTPUT_OPEN_DRAIN);
        for (int i = 0; i < 9 && digitalRead(I2C_SDA) == LOW; i++) {
            digitalWrite(I2C_SCL, LOW);  delayMicroseconds(10);
            digitalWrite(I2C_SCL, HIGH); delayMicroseconds(10);
        }
        pinMode(I2C_SCL, INPUT_PULLUP);
        delay(2);
    }
    i2cOk = digitalRead(I2C_SDA) == HIGH && digitalRead(I2C_SCL) == HIGH;
    logf("[I2C] lines SDA=%d SCL=%d\n", digitalRead(I2C_SDA), digitalRead(I2C_SCL));
    if (!i2cOk) {
        logln("[I2C] bus is dead: touch and light sensor disabled");
        return;
    }
    Wire.begin(I2C_SDA, I2C_SCL, 100000);
    Wire.setTimeOut(20);
    for (uint8_t a = 0x08; a < 0x78; a++) {   // like ESPHome "scan: true"
        Wire.beginTransmission(a);
        if (Wire.endTransmission() == 0) logf("[I2C] device at 0x%02X\n", a);
    }
    apdsOk = apdsBegin();
    if (apdsOk) {
        logln("[APDS9960] ok");
    } else {
        logln("[APDS9960] not found, auto-brightness off");
    }

    pinMode(TOUCH_INT_PIN, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(TOUCH_INT_PIN), []() { touchFlag = true; }, FALLING);
#endif
}

void readLight() {
#if !HAS_APDS
    // LDR divider: a 12-bit reading, scaled to the APDS range the backlight curve uses
    ambientLight = analogRead(LDR_PIN) * 16;
    updateBacklight();
    return;
#endif
    if (!apdsOk) return;
    uint8_t b[2];
    if (!apdsRead(0x94, b, 2)) return;       // CDATAL/CDATAH
    ambientLight = (b[0] | (b[1] << 8)) * 2; // x2: same scale as the old 200 ms integration
    updateBacklight();
}

// Hand over the sensor: proximity jumps above wave_level -> next page (or wake the screen)
void readProximity() {
    static bool near = false;
    static unsigned long lastWave = 0;
    if (!apdsOk) return;
    uint8_t p;
    if (!apdsRead(0x9C, &p, 1)) return;
    proximity = p;
    if (!near && p >= cfg.waveLevel) {
        near = true;
        if (cfg.wave && millis() - lastWave > 700) {
            lastWave = millis();
            logf("[Wave] proximity %u\n", p);
            if (!cfg.power) setPower(true);
            else nextPage(1);
        }
    } else if (near && p < cfg.waveLevel * 2 / 3) {
        near = false;
    }
}

// A tap at screen point (x, y): edges flip pages, the middle is for the page itself.
// Also called by the web admin (click on the screen mirror).
void tapAt(int x, int y) {
    if (!cfg.power) return setPower(true);   // tap wakes the screen
    if (x < TOUCH_EDGE) return nextPage(-1);
    if (x >= canvas->width() - TOUCH_EDGE) return nextPage(1);
    if (currentPage == PAGE_ALERTS && alerts.valid) {
        // whole country: tap zooms to the home area. Zoomed: tap a hromada for its card,
        // tap it again to close the card, tap outside Ukraine to zoom out.
        if (!mapZoomed) {
            mapZoomed = true;
            mapSel = -1;
        } else {
            int k = alerts.hromadaAtZoom(x, y);
            if (k < 0 && mapSel < 0) mapZoomed = false;
            else mapSel = (k == mapSel) ? -1 : k;
            if (mapSel >= 0) logf("[Map] %s\n", MAP_UA_HROMADA[mapSel].name);
        }
    } else if (currentPage == PAGE_WEATHER && weather.valid) {
        wxDetail = !wxDetail;
    } else {
        return;
    }
    detailAt = millis();
    pageStarted = millis();                    // don't rotate away while looking
    redrawNow = true;
}

// Maps a raw touch point to screen pixels (calibration in config.h) and applies the picture turn.
void tapFromRaw(uint16_t x, uint16_t y, const char* source) {
    int w = SCREEN_W, h = SCREEN_H;   // the panel's default orientation, where calibration applies
#ifdef BOARD_CYD
    long sxRaw = TOUCH_SWAP_XY ? y : x, syRaw = TOUCH_SWAP_XY ? x : y;
    int sx = (int)((sxRaw - TOUCH_RAW_MIN) * (w - 1) / (TOUCH_RAW_MAX - TOUCH_RAW_MIN));
    int sy = (int)((syRaw - TOUCH_RAW_MIN) * (h - 1) / (TOUCH_RAW_MAX - TOUCH_RAW_MIN));
    sx = constrain(sx, 0, w - 1);
    sy = constrain(sy, 0, h - 1);
#else
    int sx = TOUCH_SWAP_XY ? y : x, sy = TOUCH_SWAP_XY ? x : y;
#endif
    if (TOUCH_INVERT_X) sx = w - 1 - sx;
    if (TOUCH_INVERT_Y) sy = h - 1 - sy;
    // turn the point clockwise as the picture is turned: (x, y) -> (h - 1 - y, x), size h x w
    for (int q = quarterTurns(); q > 0; q--) {
        int nx = h - 1 - sy;
        sy = sx;
        sx = nx;
        int t = w; w = h; h = t;
    }
    logf("[Touch] %s raw x=%u y=%u -> screen %d,%d\n", source, x, y, sx, sy);
    tapAt(sx, sy);
}

#ifdef BOARD_CYD
// XPT2046: one tap per press; the panel stays "down" while the finger is held
void handleTouch() {
    static unsigned long lastTap = 0;
    static bool wasDown = false;
    if (!touch.pressed()) { wasDown = false; return; }
    if (wasDown) return;
    uint16_t x = 0, y = 0;
    if (!touch.read(x, y)) return;
    wasDown = true;
    if (millis() - lastTap < 250) return;
    lastTap = millis();
    tapFromRaw(x, y, "xpt");
}
#else
// CST816: reg 0x02 = finger count, 0x03..0x06 = X/Y (12 bit)
void handleTouch() {
    static unsigned long lastTap = 0;
    if (!touchFlag) return;
    touchFlag = false;
    if (!i2cOk) return;
    Wire.beginTransmission(TOUCH_ADDR);
    Wire.write(0x02);
    if (Wire.endTransmission(false) != 0) return;
    if (Wire.requestFrom(TOUCH_ADDR, 5) != 5) return;
    uint8_t fingers = Wire.read();
    uint16_t x = ((Wire.read() & 0x0F) << 8) | Wire.read();
    uint16_t y = ((Wire.read() & 0x0F) << 8) | Wire.read();
    // While a finger is down the chip reports every ~10-20 ms: only the first report after
    // a pause is a new tap, so a long press doesn't toggle things twice.
    static unsigned long lastEvent = 0;
    bool newTouch = millis() - lastEvent > 150;
    lastEvent = millis();
    if (fingers == 0 || !newTouch || millis() - lastTap < 250) return;
    lastTap = millis();
    tapFromRaw(x, y, "cst");
}
#endif

// ==================== DATA SOURCES ====================
bool quietNow() {
    if (!cfg.quiet || !timeValid()) return false;
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    int h = t.tm_hour, a = cfg.quietFrom, b = cfg.quietTo;
    return a <= b ? (h >= a && h < b) : (h >= a || h < b);
}

// what: 0 = alarm, 1 = all clear, 2 = threat; tune -1 = the one from settings
void playSignal(int what, int tune = -1) {
    if (what == 0) buzzer.play(ALARM_TUNES[tune >= 0 ? tune : cfg.alarmTune], cfg.buzzerVolume);
    else if (what == 1) buzzer.play(CLEAR_TUNES[tune >= 0 ? tune : cfg.clearTune], cfg.buzzerVolume);
    else buzzer.play(THREAT_TUNE, cfg.buzzerVolume);
}

// Quota block as a wall-clock epoch in RTC memory: survives reboots (and so does not cost requests),
// cleared by a power cycle.
RTC_NOINIT_ATTR uint32_t alertsBlockEpoch;
bool alertsBlocked() {
    if (!timeValid()) return alertsBlockEpoch != 0;        // wait for NTP before the first request
    uint32_t now = (uint32_t)time(nullptr);
    if (alertsBlockEpoch > now + 25UL * 3600UL + 60) alertsBlockEpoch = 0;   // garbage after power-on
    return alertsBlockEpoch > now;
}

void updateAlerts() {
    if (WiFi.status() != WL_CONNECTED) return;
    static int prevLevel = -1;               // -1: first fetch after boot, stay silent
    bool ok = alerts.fetch(cfg.alertsUrl.c_str(), cfg.alertsKey.c_str());
    if (alerts.lastHttpCode == 429) {
        // quota exhausted: wait as long as the server says (capped at 25 h), never hammer it
        unsigned long wait = constrain(alerts.retryAfter, 60UL, 25UL * 3600UL);
        if (timeValid()) alertsBlockEpoch = (uint32_t)time(nullptr) + wait;
        logf("[Alerts] quota: waiting %lu s\n", wait);
    }
    if (ok && alerts.home >= 0) {
        int lv = alerts.level[alerts.home];
        if (prevLevel >= 0 && lv != prevLevel) {
            logf("[Alerts] home level %d -> %d\n", prevLevel, lv);
            if (!quietNow()) {
                if (lv == ALERT_RED) playSignal(0);
                else if (prevLevel == ALERT_RED) playSignal(1);
                else if (lv == ALERT_YELLOW && cfg.buzzYellow) playSignal(2);
            }
        }
        prevLevel = lv;
    }
    logf("[Alerts] %s (HTTP %d), home alarm: %d, heap %u\n", ok ? "ok" : "FAILED",
         alerts.lastHttpCode, alerts.homeAlarm, ESP.getFreeHeap());
}

void updateOutages() {
    if (WiFi.status() != WL_CONNECTED) return;
    bool ok = outages.fetch(cfg.outagesUrl.c_str(), cfg.outagesKey.c_str());
    logf("[Outages] %s (HTTP %d), group %s, heap %u\n", ok ? "ok" : "FAILED",
         outages.lastHttpCode, outages.group.c_str(), ESP.getFreeHeap());
}

bool updateWeather() {
    if (WiFi.status() != WL_CONNECTED) return false;
    bool ok = weather.fetch(cfg.weatherUrl, cfg.weatherPoint, alerts.homeLat, alerts.homeLon,
                            cfg.outagesKey.c_str());
    logf("[Weather] %s (HTTP %d) point %d: %.1f C, code %d\n", ok ? "ok" : "FAILED",
         weather.lastHttpCode, cfg.weatherPoint, weather.temp, weather.code);
    return ok;
}

// Called by the web admin after settings were saved
void applySettings(uint32_t ch) {
    if (ch & CH_LIGHT) updateBacklight();
    if (ch & CH_FLIP) applyRotation();
    if (ch & CH_TIME) configTzTime(cfg.tz.c_str(), cfg.ntp.c_str(), "pool.ntp.org");
    if (ch & CH_HOME) {
        alerts.setHome(cfg.homeOblast.c_str(), cfg.homeHromada.c_str());
        if (cfg.weatherPoint == 0) forceWeather = true;   // weather follows the home hromada
    }
    if (ch & CH_WEATHER) forceWeather = true;
    if (ch & CH_BUZZER) buzzer.begin(cfg.buzzerPin);
    if (ch & CH_NET) rebootPending = true;
    if (ch & CH_ALERTS) {
        forceAlerts = true;
        alertsBlockEpoch = 0;                // new key / source: the old quota block no longer applies
    }
    if (ch & CH_OUTAGES) forceOutages = true;
    redrawNow = true;
}

// ==================== SETUP / LOOP ====================
void setup() {
#if CONFIG_IDF_TARGET_ESP32S2
    Serial.enableReboot(false);   // don't jump to the bootloader when a PC app opens the port at 1200 baud
#endif
    Serial.begin(115200);
    delay(300);
    cfg.load();
    setenv("TZ", cfg.tz.c_str(), 1);   // RTC time survives a soft reset: log local time right away
    tzset();
    logln("\n===== PROSPECTOR =====");
    logf("[Boot] reset reason %d, last step %s%u\n", (int)esp_reset_reason(),
                  (lastStep >> 16) == 0xC0DE ? "" : "? ", (unsigned)(lastStep & 0xFFFF));
    STEP(1);

    setupDisplay();
    logln("[Boot] sensors");
    setupSensors();
    logln("[Boot] wifi");
    setupWiFi();
    configTzTime(cfg.tz.c_str(), cfg.ntp.c_str(), "pool.ntp.org");
    setupOTA();
    if (MDNS.begin(cfg.hostname.c_str())) MDNS.addService("http", "tcp", 80);


    webServer = new AdminWebServer(80);
    webServer->begin();

    alerts.setHome(cfg.homeOblast.c_str(), cfg.homeHromada.c_str());
    buzzer.begin(cfg.buzzerPin);
    updateBacklight();
    showPage(pageEnabled(cfg.defaultPage) ? cfg.defaultPage : PAGE_CLOCK);
    logln("===== READY =====");
}

void loop() {
    ArduinoOTA.handle();
    if (otaActive) return;

    unsigned long now = millis();
    static unsigned long lastAlerts = 0, lastLight = 0, lastProx = 0, lastFrame = 0, lastWeather = 0, lastOutages = 0;
    static bool weatherOk = false;
    static bool first = true;

    buzzer.update();
    STEP(10); webServer->handleClient();
    STEP(11); handleTouch();
    STEP(12); maintainWiFi();

    if (now - lastProx > 50) {
        lastProx = now;
        STEP(13); readProximity();
    }
    if (now - lastLight > LIGHT_INTERVAL_MS) {
        lastLight = now;
        STEP(14); readLight();
    }
    unsigned long alertsEvery = max((unsigned long)cfg.alertsInterval, 30UL);
    if ((first || forceAlerts || now - lastAlerts > 1000UL * alertsEvery) && !alertsBlocked()) {
        lastAlerts = now;
        forceAlerts = false;
        STEP(15); updateAlerts();
        redrawNow = true;
    }
    if ((first || forceOutages || now - lastOutages > 1000UL * cfg.outagesInterval)) {
        lastOutages = now;
        forceOutages = false;
        STEP(17); updateOutages();
        redrawNow = true;
    }
    // weather: every weather_interval minutes, retry after a minute on failure
    unsigned long wxEvery = weatherOk ? 60000UL * cfg.weatherInterval : 60000UL;
    if (!first && (forceWeather || lastWeather == 0 || now - lastWeather > wxEvery)) {
        lastWeather = now;
        forceWeather = false;
        STEP(16); weatherOk = updateWeather();
        redrawNow = true;
    }
    first = false;

    // Tapped card / detailed forecast closes by itself
    if ((mapSel >= 0 || wxDetail) && millis() - detailAt > DETAIL_MS) {
        mapSel = -1;
        wxDetail = false;
        redrawNow = true;
    }
    if (mapZoomed != cfg.mapZoom && mapSel < 0 && millis() - detailAt > 3 * DETAIL_MS) {
        mapZoomed = cfg.mapZoom;                 // back to the configured map view after a minute
        redrawNow = true;
    }
    // Page rotation; with it off, manual flips go back to the default page after page_seconds
    if (!pageEnabled(currentPage)) nextPage(1);
    if (millis() - pageStarted >= cfg.pageTime[currentPage] * 1000UL) {   // fresh millis(): pageStarted may be newer than now
        if (cfg.autoRotate) nextPage(1);
        else if (currentPage != cfg.defaultPage && pageEnabled(cfg.defaultPage)) showPage(cfg.defaultPage);
        else pageStarted = now;
    }

    if (redrawNow || now - lastFrame >= 1000) {
        redrawNow = false;
        lastFrame = now;
        STEP(17); render();
    }
    delay(5);
}
