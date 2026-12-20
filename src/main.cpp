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
#include <Adafruit_ST7789.h>
#ifdef BOARD_CYD
#include "xpt2046.h"
#endif
#ifdef BOARD_CUSTOM
#include <DIYables_TFT_SPI.h>
#include <esp32-hal-psram.h>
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
#ifdef BOARD_CUSTOM
// Runtime-selected SPI panel (ILI9341 CYD or ILI9488 MKS TS35-R).
struct TftShim {
    DIYables_TFT_SPI* p = nullptr;
    int width() const { return p ? p->width() : 0; }
    int height() const { return p ? p->height() : 0; }
    void setRotation(uint8_t r) { if (p) p->setRotation(r); }
    void drawRGBBitmap(int16_t x, int16_t y, uint16_t* bmp, int16_t w, int16_t h) {
        if (p) p->drawRGBBitmap(x, y, bmp, w, h);
    }
    void fillScreen(uint16_t c) { if (p) p->fillScreen(c); }
    void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) { if (p) p->fillRect(x, y, w, h, c); }
    void drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) { if (p) p->drawRect(x, y, w, h, c); }
};
TftShim tft;
#elif defined(BOARD_CYD)
Adafruit_ST7789 tft(&SPI, TFT_CS, TFT_DC, TFT_RST);
SPIClass touchSpi(HSPI);
Xpt2046 touch(touchSpi, XPT_CS, XPT_IRQ);
#else
Adafruit_ST7789 tft(TFT_CS, TFT_DC, TFT_RST);
#endif
// SCREEN_W x SCREEN_H frame buffer on S2 (no flicker); on CYD the panel itself (no buffer fits)
Canvas* canvas = nullptr;
#ifdef BOARD_CUSTOM
uint16_t gMapRowBuf[512];            // row staging (up to 480 px wide)
uint16_t* gCustomBuffer = nullptr;   // PSRAM frame buffer when available
bool customBuffered = false;
#else
uint16_t gMapRowBuf[320];            // row staging for map/zoom drawing (see AlertsDisplay)
#endif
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
bool frameClear = true;                 // this frame was asked for by redrawNow: clear the whole screen first
bool forceAlerts = false;
bool forceWebhook = false;
bool webhookRegistered = false;
bool webhookUnsubscribed = false;
unsigned long webhookLastAttempt = 0;
unsigned long webhookLastOk = 0;
int webhookLastHttp = 0;
unsigned long webhookEvents = 0;
String webhookLastError = "";
unsigned long webhookFlashUntil = 0;   // 4th status dot glows green briefly on webhook receipt
bool webhookFlashOn() { return webhookFlashUntil && (long)(millis() - webhookFlashUntil) < 0; }
bool forceDdns = false;
bool ddnsOk = false;
bool ddnsTried = false;
int ddnsLastHttp = 0;
unsigned long ddnsLastAttempt = 0;
unsigned long ddnsLastOk = 0;
unsigned long ddnsEvents = 0;
String ddnsLastIp = "";
String ddnsLastError = "";
bool forceWeather = false;
bool forceOutages = false;
// Home alert simulation for testing the clock/info colour and sound from the web admin.
// Overrides the displayed home level for 60 s; real alert data is never modified.
int simLevel = 0;                 // 0 off, ALERT_YELLOW, ALERT_RED
unsigned long simUntil = 0;
constexpr unsigned long SIM_MS = 60000UL;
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
float ambientLight = NAN;        // 0..100: 0 dark, 100 bright (same scale on APDS and LDR)
int ldrRaw = -1;                 // CYD: last 12-bit LDR reading, -1 until read (diagnostics)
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
#ifdef BOARD_CUSTOM
    if (tft.p && cfg.tftBl >= 0) tft.p->setBacklight(v);
#else
    ledcWrite(BACKLIGHT_CH, v);
#endif
}

// Power off -> 0; auto: bright_min% in the dark .. bright_max% at >= 100 (APDS clear count)
void updateBacklight() {
    uint8_t v;
    if (!cfg.power) v = 0;
#ifdef BOARD_CUSTOM
    else if (cfg.autoBright && (cfg.sensorType == 1 || (cfg.sensorType == 2 && apdsOk)) && !isnan(ambientLight)) {
#else
    else if (cfg.autoBright && (!HAS_APDS || apdsOk) && !isnan(ambientLight)) {
#endif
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

uint16_t gClearColor = C_BLACK;      // background of the current frame (red/yellow at home)
inline bool onYellowBg() { return gClearColor == C_YELLOW_BG; }
#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
// Direct CYD/Custom drawing: each text is rendered into a RAM box pre-filled with the background,
// then pushed to the panel in one write. With a PSRAM buffer (Custom) aaText writes into the canvas.
bool gPreviewCapture = false;         // render into the admin preview canvas instead of the panel
uint32_t gPageKey = 0;                // state the current page last drew (0 = must draw); see pageNeedsDraw()
constexpr int TEXT_BOX_MAX_W = 320, TEXT_BOX_MAX_H = 80;
static uint16_t gTextBox[TEXT_BOX_MAX_W * TEXT_BOX_MAX_H];

// Downscaled RGB565 preview buffer with logical coordinates (fits in 160x120).
class PreviewCanvas : public Adafruit_GFX {
public:
    uint16_t* buf;
    int lw, lh, ow, oh;
    PreviewCanvas(uint16_t* b, int logicalW, int logicalH, int outW, int outH)
        : Adafruit_GFX(logicalW, logicalH), buf(b), lw(logicalW), lh(logicalH), ow(outW), oh(outH) {}
    void drawPixel(int16_t x, int16_t y, uint16_t color) override {
        if (x < 0 || y < 0 || x >= lw || y >= lh) return;
        int dx = min(ow - 1, (int)x * ow / lw), dy = min(oh - 1, (int)y * oh / lh);
        buf[dy * ow + dx] = color;
    }
    void writePixel(int16_t x, int16_t y, uint16_t color) override { drawPixel(x, y, color); }
    void fillScreen(uint16_t color) override { for (int i = 0; i < ow * oh; i++) buf[i] = color; }
    void writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override {
        int x0 = max(0, (int)x), y0 = max(0, (int)y);
        int x1 = min(lw, (int)x + w), y1 = min(lh, (int)y + h);
        if (x1 <= x0 || y1 <= y0) return;
        int dx0 = x0 * ow / lw, dx1 = max(dx0 + 1, x1 * ow / lw);
        int dy0 = y0 * oh / lh, dy1 = max(dy0 + 1, y1 * oh / lh);
        dx1 = min(dx1, ow); dy1 = min(dy1, oh);
        for (int yy = dy0; yy < dy1; yy++)
            for (int xx = dx0; xx < dx1; xx++) buf[yy * ow + xx] = color;
    }
    void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) override {
        writeFillRect(x, y, w, 1, color);
    }
    void drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) override {
        writeFillRect(x, y, w, 1, color);
    }
    void drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) override {
        writeFillRect(x, y, 1, h, color);
    }
};

// Fast row blit: preview buffer, PSRAM canvas, or the real panel.
void blitRGB(Canvas& c, int x, int y, uint16_t* row, int w, int h) {
    if (gPreviewCapture) {
        PreviewCanvas& pc = static_cast<PreviewCanvas&>(c);
        int x0 = max(0, x), y0 = max(0, y);
        int x1 = min(pc.lw, x + w), y1 = min(pc.lh, y + h);
        for (int yy = y0; yy < y1; yy++) {
            int dy = min(pc.oh - 1, yy * pc.oh / pc.lh);
            for (int xx = x0; xx < x1; xx++) {
                int dx = min(pc.ow - 1, xx * pc.ow / pc.lw);
                pc.buf[dy * pc.ow + dx] = row[(yy - y) * w + (xx - x)];
            }
        }
        return;
    }
#ifdef BOARD_CUSTOM
    if (customBuffered && gCustomBuffer) {
        int sw = canvas->width(), sh = canvas->height();
        int x0 = max(0, x), y0 = max(0, y);
        int x1 = min(sw, x + w), y1 = min(sh, y + h);
        for (int yy = y0; yy < y1; yy++)
            memcpy(&gCustomBuffer[yy * sw + x0], &row[(yy - y) * w + (x0 - x)], (x1 - x0) * sizeof(uint16_t));
        return;
    }
#endif
    tft.drawRGBBitmap(x, y, row, w, h);
}

void text(const String& str, int x, int y, const AAFont& f, uint16_t color, Align a = LEFT) {
#ifdef BOARD_CUSTOM
    if (customBuffered && !gPreviewCapture) {
        aaText(*static_cast<GFXcanvas16*>(canvas), str, x, y, f, color, a);
        return;
    }
#endif
    int tw = aaWidth(f, str.c_str());
    int x0 = a == LEFT ? x : (a == CENTER ? x - tw / 2 : x - tw);
    // the erase box, clipped to the screen and to the RAM box
    int bx = max(0, x0 - 2), by = max(0, y - f.ascent - 1);
    int bx2 = min((int)tft.width(), x0 - 2 + tw + 4), by2 = min((int)tft.height(), y - f.ascent - 1 + f.lineHeight + 2);
    bx2 = min(bx2, bx + TEXT_BOX_MAX_W);
    by2 = min(by2, by + TEXT_BOX_MAX_H);
    int bw = bx2 - bx, bh = by2 - by;
    if (bw <= 0 || bh <= 0) return;
    for (int i = 0; i < bw * bh; i++) gTextBox[i] = gClearColor;
    aaTextInto(gTextBox, bx, by, bw, bh, str.c_str(), x, y, f, color, a);
    if (gPreviewCapture) blitRGB(*canvas, bx, by, gTextBox, bw, bh);
    else tft.drawRGBBitmap(bx, by, gTextBox, bw, bh);
}
#else
void text(const String& str, int x, int y, const AAFont& f, uint16_t color, Align a = LEFT) {
    aaText(*canvas, str, x, y, f, color, a);
}
#endif

// Pushes the frame buffer to the panel (no-op when drawing goes straight to the panel).
void flushFrame() {
#ifdef BOARD_CUSTOM
    if (customBuffered && gCustomBuffer)
        tft.drawRGBBitmap(0, 0, gCustomBuffer, canvas->width(), canvas->height());
#elif !defined(BOARD_CYD)
    tft.drawRGBBitmap(0, 0, canvas->getBuffer(), canvas->width(), canvas->height());
#endif
}

// ==================== DISPLAY ====================
// Full ST7789V power/gamma init, same as ESPHome's ili9xxx "ST7789V" model.
// Adafruit's minimal sequence leaves some 240x280 panels blank.
#ifndef BOARD_CUSTOM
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

#endif

#ifdef BOARD_CUSTOM
// PSRAM-backed full frame buffer (GFXcanvas16 with buffer replaced by ps_malloc).
class BufferedCanvas : public GFXcanvas16 {
public:
    BufferedCanvas(uint16_t w, uint16_t h) : GFXcanvas16(w, h, false) {
        buffer = (uint16_t*)ps_malloc((size_t)w * h * sizeof(uint16_t));
        if (buffer) buffer_owned = true;
    }
};
#endif

// Boot splash icon: Prospector's own mark (dark panel #171717, amber stroke #f5a568, red dot #e80000).
void drawBootSplash() {
    const int w = canvas->width();
    const int h = canvas->height();
    const int iconW = 72, iconH = 56, radius = 16, gap = 14, titleAscent = 19, subGap = 30;
    const int blockH = iconH + gap + titleAscent + subGap + 4;
    const int top = max(6, (h - blockH) / 2);
    const int x = (w - iconW) / 2;
    const uint16_t fill = 0x10A2;    // #171717
    const uint16_t stroke = 0xF52D;  // #f5a568
    canvas->fillRoundRect(x, top, iconW, iconH, radius, fill);
    for (int i = 0; i < 3; i++)
        canvas->drawRoundRect(x + i, top + i, iconW - 2 * i, iconH - 2 * i, max(2, radius - i), stroke);
    int dotX = x + (int)lround((12.5f - 1.0f) / 18.0f * iconW);
    int dotY = top + (int)lround((9.0f - 3.0f) / 14.0f * iconH);
    canvas->fillCircle(dotX, dotY, 10, C_RED);
    int titleY = top + iconH + gap + titleAscent;
    text("PROSPECTOR", w / 2, titleY, roboto_bold_20, C_WHITE, CENTER);
    text("Підключення до Wi-Fi...", w / 2, titleY + subGap, roboto_14, C_GRAY, CENTER);
}

void setupDisplay() {
#ifdef BOARD_CUSTOM
    if (cfg.tftSck >= 0 && cfg.tftMosi >= 0 && cfg.tftCs >= 0)
        SPI.begin(cfg.tftSck, cfg.tftMiso, cfg.tftMosi, cfg.tftCs);
    if (cfg.displayType == 1)
        tft.p = new DIYables_ILI9488_SPI(320, 480, cfg.tftCs, cfg.tftDc, cfg.tftRst, &SPI);
    else if (cfg.displayType == 2)
        tft.p = new DIYables_ST7789_SPI(240, 320, cfg.tftCs, cfg.tftDc, cfg.tftRst, &SPI);
    else
        tft.p = new DIYables_ILI9341_SPI(240, 320, cfg.tftCs, cfg.tftDc, cfg.tftRst, &SPI);
    if (!tft.p) {
        logln("[Display] FATAL: unknown display type");
        while (true) delay(1000);
    }
    tft.p->begin();
    applyRotation();
    tft.p->fillScreen(C_BLACK);
    if (cfg.tftBl >= 0) {
        tft.p->initBacklight(cfg.tftBl);
        applyBacklight(200);
    }
    customBuffered = false;
    gCustomBuffer = nullptr;
    if (ESP.getPsramSize() > 0) {
        psramInit();
        BufferedCanvas* bc = new BufferedCanvas(tft.width(), tft.height());
        if (bc && bc->getBuffer()) {
            canvas = bc;
            gCustomBuffer = bc->getBuffer();
            customBuffered = true;
        } else {
            delete bc;
        }
    }
    if (!customBuffered) canvas = tft.p;
    logf("[Display] custom type=%d %dx%d buffer=%s psram=%u heap=%u\n",
         cfg.displayType, tft.width(), tft.height(), customBuffered ? "psram" : "direct",
         ESP.getFreePsram(), ESP.getFreeHeap());
    canvas->fillScreen(C_BLACK);
    drawBootSplash();
    flushFrame();
    return;
#else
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
    tft.init(240, 320, SPI_MODE0);       // ST7789 240x320 (this CYD: no row offset, RGB order)
    tft.setSPISpeed(TFT_SPI_HZ);
    tft.invertDisplay(false);            // ST7789 init may leave INVON: colours came out inverted (black=white, green=purple)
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
    drawBootSplash();
    flushFrame();
#endif
}

#ifdef BOARD_CYD
#include "touchcal.h"
#ifndef TOUCH_OFFSET_X
#define TOUCH_OFFSET_X 0
#endif
// ---- touch calibration (admin page "Калибровка тача"; see touchcal.h) ----
// The user taps five targets in turn; the raw readings are fitted to the target pixels.
constexpr int CAL_TARGET_X[TOUCHCAL_POINTS] = {24, 296, 296, 24, 160};   // default orientation, px
constexpr int CAL_TARGET_Y[TOUCHCAL_POINTS] = {24, 24, 216, 216, 120};
constexpr int CAL_IDLE = -1, CAL_RESULT = -2;   // calStep values besides 0..4 (waiting for that target)
int calStep = CAL_IDLE;
int calRawX[TOUCHCAL_POINTS], calRawY[TOUCHCAL_POINTS];
double calPending[6] = {0, 0, 0, 0, 0, 0};
bool calPendingOk = false;
double calRms = 0;

bool touchCalActive() { return calStep != CAL_IDLE; }

void touchCalStart() {
    calStep = 0;
    calPendingOk = false;
    redrawNow = true;
    logln("[TouchCal] started");
}

void touchCalCancel() {
    calStep = CAL_IDLE;
    redrawNow = true;
    logln("[TouchCal] cancelled");
}

// Stores one raw tap; after the fifth one the fit is computed and waits for "apply".
void touchCalAddRaw(int x, int y) {
    calRawX[calStep] = x;
    calRawY[calStep] = y;
    calStep++;
    if (calStep == TOUCHCAL_POINTS) {
        calPendingOk = touchCalFit(calRawX, calRawY, CAL_TARGET_X, CAL_TARGET_Y, calPending, &calRms);
        calStep = CAL_RESULT;
        logf("[TouchCal] fit rms %.2f px, %s\n", calRms, calPendingOk ? "ok" : "rejected");
    }
    redrawNow = true;
}

bool touchCalApplyPending() {
    if (!calPendingOk) return false;
    for (int i = 0; i < 6; i++) cfg.touchCal[i] = calPending[i];
    cfg.touchCalValid = true;
    cfg.save();
    calStep = CAL_IDLE;
    redrawNow = true;
    logln("[TouchCal] applied and saved");
    return true;
}

void touchCalClear() {
    cfg.touchCalValid = false;
    cfg.save();
    calStep = CAL_IDLE;
    redrawNow = true;
    logln("[TouchCal] calibration cleared");
}

// Status for the admin page
void touchCalFillStatus(JsonDocument& d) {
    d["step"] = calStep >= 0 ? calStep : (calStep == CAL_RESULT ? TOUCHCAL_POINTS : 0);
    d["total"] = TOUCHCAL_POINTS;
    d["state"] = calStep == CAL_IDLE ? "idle" : calStep == CAL_RESULT ? "result" : "waiting";
    d["saved"] = cfg.touchCalValid;
    if (calStep == CAL_RESULT) {
        d["ok"] = calPendingOk;
        d["rms"] = calRms;
        JsonArray c = d["coef"].to<JsonArray>();
        for (double v : calPending) c.add(v);
    }
}

// Default-orientation point -> point on the turned picture (the turn applied to taps in tapFromRaw)
void turnToDisplay(int& x, int& y, int w, int h, int quarter) {
    for (int q = quarter; q > 0; q--) {
        int nx = h - 1 - y;
        y = x;
        x = nx;
        int t = w; w = h; h = t;
    }
}

// Target page: the target is drawn where it appears on the turned picture
void drawTouchCalPage() {
    int w = canvas->width(), h = canvas->height();
    if (calStep == CAL_RESULT) {
        text("Калибровку выполнено", w / 2, 100, roboto_25, C_WHITE, CENTER);
        text(calPendingOk ? "Примените в админке" : "Точки не сошлись, повторите", w / 2, 140, roboto_14,
             calPendingOk ? C_GREEN : C_RED, CENTER);
        return;
    }
    int X = CAL_TARGET_X[calStep], Y = CAL_TARGET_Y[calStep];
    turnToDisplay(X, Y, SCREEN_W, SCREEN_H, quarterTurns());
    canvas->drawCircle(X, Y, 12, C_WHITE);
    canvas->drawFastHLine(X - 16, Y, 33, C_WHITE);
    canvas->drawFastVLine(X, Y - 16, 33, C_WHITE);
    text("Точка " + String(calStep + 1) + " из " + String(TOUCHCAL_POINTS), w / 2, 60, roboto_25, C_WHITE, CENTER);
    text("Нажмите в центр мишени", w / 2, 96, roboto_14, C_GRAY, CENTER);
}
#endif

#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
#include "layout_cyd.h"
#else
#include "layout_s2.h"
#endif

// "Назад" on the zoomed map: a button in the bottom-right corner that leaves the zoom.
constexpr int MAP_BACK_W = 96, MAP_BACK_H = 30;   // size, px
// margin from the screen edges: the S2 glass is rounded at the corners, so it needs more room
#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
constexpr int MAP_BACK_M = 6;
#else
constexpr int MAP_BACK_M = 16;
#endif

bool mapBackVisible() { return currentPage == PAGE_ALERTS && mapZoomed && alerts.valid; }

bool inMapBackButton(int x, int y) {
    int w = canvas->width(), h = canvas->height();
    return x >= w - MAP_BACK_W - MAP_BACK_M && y >= h - MAP_BACK_H - MAP_BACK_M;
}

void mapZoomOut() {
    mapZoomed = false;
    mapSel = -1;
    detailAt = millis();
    pageStarted = millis();
    redrawNow = true;
    logln("[Map] назад");
}

void drawMapBackButton() {
    int w = canvas->width(), h = canvas->height();
    int x0 = w - MAP_BACK_W - MAP_BACK_M, y0 = h - MAP_BACK_H - MAP_BACK_M;
    canvas->fillRoundRect(x0, y0, MAP_BACK_W, MAP_BACK_H, 8, 0x4208);
    canvas->drawRoundRect(x0, y0, MAP_BACK_W, MAP_BACK_H, 8, C_WHITE);
#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
    // the direct text box takes the background colour: match the button's fill
    uint16_t saved = gClearColor;
    gClearColor = 0x4208;
#endif
    // y is the baseline: put the middle of the line box (ascent..descent) on the button centre
    int baseY = y0 + MAP_BACK_H / 2 + roboto_14.ascent - roboto_14.lineHeight / 2;
    text("< Назад", x0 + MAP_BACK_W / 2, baseY, roboto_14, C_WHITE, CENTER);
#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
    gClearColor = saved;
#endif
}

// Outlines of the saved tap zones, shown for TAP_ZONES_SHOW_MS when the admin asks for them.
uint32_t tapZonesShowUntil = 0;

void showTapZones(uint32_t ms) {
    tapZonesShowUntil = millis() + ms;
    redrawNow = true;
}

const char* tapActionLabel(uint8_t action) {
    static const char* const LABELS[TAP_ACTION_COUNT] = {"", "<", ">", "Екран", "Деталі", "Авто", "Яскр+", "Яскр-"};
    return action < TAP_ACTION_COUNT ? LABELS[action] : "";
}

void drawTapZonesOverlay() {
    int w = canvas->width(), h = canvas->height();
    for (int i = 0; i < cfg.tapZoneCount; i++) {
        const TapZone& zone = cfg.tapZones[i];
        int x0, y0, x1, y1;
        tapZoneBounds(zone, w, h, x0, y0, x1, y1);
        canvas->drawRect(x0, y0, x1 - x0, y1 - y0, C_YELLOW);
        if (zone.action != TAP_NONE)
            text(tapActionLabel(zone.action), (x0 + x1) / 2, (y0 + y1) / 2, roboto_14, C_YELLOW, CENTER);
    }
}

void render() {
#if DISPLAY_EDGE_TEST
    drawEdgeTest();
    flushFrame();
    return;
#endif
    // Colour background while there is an alarm (red) or threat (yellow) at home,
    // on the clock and info pages only (the map/weather/outages keep their own colours).
    uint8_t homeLv = alerts.home >= 0 && alerts.home < MAP_UA_HROMADAS ? alerts.level[alerts.home] : 0;
    if (simLevel) homeLv = (uint8_t)simLevel;   // admin test override
    bool bgPage = currentPage == PAGE_CLOCK || currentPage == PAGE_INFO;
    bool red = cfg.alarmBg && homeLv == ALERT_RED && bgPage;
    bool yellow = cfg.alarmBg && homeLv == ALERT_YELLOW && bgPage;
    uint16_t bgColor = red ? C_RED : (yellow ? C_YELLOW_BG : C_BLACK);
    gClearColor = bgColor;
#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
    // Full clear only on real layout transitions, NOT on every data poll / redrawNow:
    // filling the panel over SPI is the visible periodic flash.
    static int lastPage = -1, lastW = 0, lastH = 0;
#ifdef BOARD_CYD
    static int lastCalStep = CAL_IDLE;
#endif
    static uint16_t lastBg = C_BLACK;
    static bool lastOverlay = false, lastZoomed = false;
    bool overlay = millis() < tapZonesShowUntil;
    bool calChanged = false;
#ifdef BOARD_CYD
    calChanged = calStep != lastCalStep;
#endif
    bool full = gPreviewCapture || currentPage != lastPage || bgColor != lastBg || overlay != lastOverlay ||
                canvas->width() != lastW || canvas->height() != lastH ||
                calChanged ||
                (currentPage == PAGE_ALERTS && mapZoomed != lastZoomed);
#ifdef BOARD_CUSTOM
    if (customBuffered) full = true;    // RAM buffer is cheap to clear; avoids text ghosting
#endif
    if (full) {
        canvas->fillScreen(gClearColor);
        gPageKey = 0;                       // the screen is blank: pages must draw again
        resetCydHeaderCache();
    }
    lastPage = currentPage;
    lastBg = bgColor;
    lastOverlay = overlay;
    lastZoomed = mapZoomed;
    lastW = canvas->width();
    lastH = canvas->height();
#ifdef BOARD_CYD
    lastCalStep = calStep;
#endif
#else
    canvas->fillScreen(gClearColor);
#endif
#ifdef BOARD_CYD
    if (touchCalActive()) {
        drawTouchCalPage();
        return;
    }
#endif
    switch (currentPage) {
        case PAGE_CLOCK:   drawClockPage(); break;
        case PAGE_INFO:    drawInfoPage(); break;
        case PAGE_ALERTS:  drawAlertsPage(); break;
        case PAGE_WEATHER: drawWeatherPage(); break;
        case PAGE_OUTAGES: drawOutagesPage(); break;
    }
    if (!(currentPage == PAGE_ALERTS && mapZoomed && alerts.valid))   // zoomed map: full screen
        drawHeader(PAGE_TITLES[currentPage]);
    if (mapBackVisible()) drawMapBackButton();
    if (millis() < tapZonesShowUntil) drawTapZonesOverlay();
    flushFrame();
}

#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
// Render the current page into a downscaled preview buffer (fits 160x120) for GET /api/screen.
bool captureCydPreview(uint16_t** out, int* outW, int* outH) {
    int lw = canvas->width(), lh = canvas->height();
    if (lw <= 0 || lh <= 0) return false;
    int ow = 160, oh = 120;
    if ((long)lw * oh > (long)lh * ow) oh = max(1, (int)((long)lh * ow / lw));
    else ow = max(1, (int)((long)lw * oh / lh));
    uint16_t* buf = (uint16_t*)malloc(160 * 120 * sizeof(uint16_t));
    if (!buf) return false;
    PreviewCanvas pc(buf, lw, lh, ow, oh);
    Canvas* oldCanvas = canvas;
    bool oldCapture = gPreviewCapture;
    canvas = &pc;
    gPreviewCapture = true;
    render();
    gPreviewCapture = oldCapture;
    canvas = oldCanvas;
    *out = buf;
    *outW = ow;
    *outH = oh;
    return true;
}
#endif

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
#ifdef BOARD_CUSTOM
    analogSetAttenuation(ADC_0db);
    if (cfg.touchType == 1 && tft.p) {
        tft.p->initTouchSPI(cfg.touchCs, cfg.touchIrq, &SPI);
        tft.p->setTouchCalibration(TOUCH_RAW_MIN, TOUCH_RAW_MAX, TOUCH_RAW_MIN, TOUCH_RAW_MAX);
        tft.p->setTouchInvert(TOUCH_INVERT_X, TOUCH_INVERT_Y);
        logf("[Touch] XPT2046 cs=%d irq=%d\n", cfg.touchCs, cfg.touchIrq);
    }
    if (cfg.sensorType == 1) {
        pinMode(cfg.ldrPin, INPUT);
        logf("[Sensor] LDR GPIO%d\n", cfg.ldrPin);
    } else if (cfg.sensorType == 2) {
        Wire.begin(cfg.i2cSda, cfg.i2cScl, 100000);
        Wire.setTimeOut(20);
        apdsOk = apdsBegin();
        logf("[Sensor] APDS9960 %s (SDA=%d SCL=%d)\n", apdsOk ? "ok" : "not found", cfg.i2cSda, cfg.i2cScl);
    }
    return;
#elif defined(BOARD_CYD)
    touchSpi.begin(XPT_CLK, XPT_MISO, XPT_MOSI, -1);   // CS is driven by the driver
    touch.begin();
    analogSetAttenuation(ADC_0db);   // more sensitivity on the LDR divider (as in the CYD reference repo)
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
#ifdef BOARD_CUSTOM
    if (cfg.sensorType == 1) {
        ldrRaw = analogRead(cfg.ldrPin);
        ambientLight = ldrRaw * 100.0f / 4095.0f;
        updateBacklight();
        return;
    }
    if (cfg.sensorType != 2) { ambientLight = NAN; return; }
#elif !HAS_APDS
    // LDR divider: 12-bit reading -> 0..100 like the APDS scale (100 = bright room)
    ldrRaw = analogRead(LDR_PIN);
    ambientLight = ldrRaw * 100.0f / 4095.0f;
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
#ifdef BOARD_CUSTOM
    if (cfg.sensorType != 2) return;
#endif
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
// The page's own tap: weather detail on the forecast, zoom and hromada card on the map.
void tapPageDetail(int x, int y) {
    if (currentPage == PAGE_ALERTS && alerts.valid) {
        // whole country: tap zooms to the home area. Zoomed: tap a hromada for its card,
        // tap it again to close the card, tap outside Ukraine to zoom out.
        if (!mapZoomed) {
            mapZoomed = true;
            mapSel = -1;
        } else {
            int k = alerts.hromadaAtZoom(x, y);
            if (!cfg.showHromadas && k != alerts.home) k = -1;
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

// Runs the action of a tap zone; the caller's redrawNow makes the screen follow.
void tapZoneDo(uint8_t action, int x, int y) {
    switch (action) {
        case TAP_PREV_PAGE:   return nextPage(-1);
        case TAP_NEXT_PAGE:   return nextPage(1);
        case TAP_POWER:       return setPower(!cfg.power);
        case TAP_DETAIL:      return tapPageDetail(x, y);
        case TAP_AUTO_ROTATE: cfg.autoRotate = !cfg.autoRotate; break;
        case TAP_BRIGHT_UP:
            cfg.autoBright = false;
            cfg.brightness = min(255, cfg.brightness + TAP_BRIGHT_STEP);
            updateBacklight();
            cfg.save();
            break;
        case TAP_BRIGHT_DOWN:
            cfg.autoBright = false;
            cfg.brightness = max(1, cfg.brightness - TAP_BRIGHT_STEP);
            updateBacklight();
            cfg.save();
            break;
        default: return;   // TAP_NONE: swallowed
    }
    redrawNow = true;
}

void tapAt(int x, int y) {
    if (!cfg.power) return setPower(true);   // tap wakes the screen
    if (mapBackVisible() && inMapBackButton(x, y)) return mapZoomOut();   // the button outranks zones and edges
    int zone = tapZoneFind(cfg.tapZones, cfg.tapZoneCount, x, y, canvas->width(), canvas->height());
    if (zone >= 0) return tapZoneDo(cfg.tapZones[zone].action, x, y);
    // no zone here: the screen edges turn pages, the rest is the page's own tap
    if (x < TOUCH_EDGE) return nextPage(-1);
    if (x >= canvas->width() - TOUCH_EDGE) return nextPage(1);
    tapPageDetail(x, y);
}

// Maps a raw touch point to screen pixels and applies the picture turn.
void tapFromRaw(uint16_t x, uint16_t y, const char* source) {
    int w = SCREEN_W, h = SCREEN_H;   // the panel's default orientation, where calibration applies
#ifdef BOARD_CYD
    if (touchCalActive()) {
        if (calStep >= 0) touchCalAddRaw(x, y);
        return;
    }
    int sx, sy;
    if (cfg.touchCalValid) {
        touchCalApply(cfg.touchCal, x, y, sx, sy);
    } else {
        // no calibration saved yet: the defaults from config.h
        long sxRaw = TOUCH_SWAP_XY ? y : x, syRaw = TOUCH_SWAP_XY ? x : y;
        sx = (int)((sxRaw - TOUCH_RAW_MIN) * (w - 1) / (TOUCH_RAW_MAX - TOUCH_RAW_MIN));
        sy = (int)((syRaw - TOUCH_RAW_MIN) * (h - 1) / (TOUCH_RAW_MAX - TOUCH_RAW_MIN));
        if (TOUCH_INVERT_X) sx = w - 1 - sx;
        if (TOUCH_INVERT_Y) sy = h - 1 - sy;
        sx += TOUCH_OFFSET_X;             // the fine tune until a calibration is saved
    }
    sx = constrain(sx, 0, w - 1);
    sy = constrain(sy, 0, h - 1);
#else
    // CST816 raw point -> screen; the inversions from config.h apply here too
    int sx = TOUCH_SWAP_XY ? y : x, sy = TOUCH_SWAP_XY ? x : y;
    if (TOUCH_INVERT_X) sx = w - 1 - sx;
    if (TOUCH_INVERT_Y) sy = h - 1 - sy;
    sx = constrain(sx, 0, w - 1);
    sy = constrain(sy, 0, h - 1);
#endif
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

#ifdef BOARD_CUSTOM
// XPT2046 through the DIYables panel driver; coordinates are already in current screen orientation.
void handleTouch() {
    static unsigned long lastTap = 0;
    static bool wasDown = false;
    if (!tft.p || cfg.touchType != 1) return;
    int rx, ry, rz;
    tft.p->readTouchRaw(rx, ry, rz);
    if (rz <= 400) { wasDown = false; return; }
    if (wasDown) return;
    wasDown = true;
    if (millis() - lastTap < 250) return;
    int x, y;
    if (!tft.p->getTouch(x, y)) return;
    lastTap = millis();
    tapAt(x, y);
}
#elif defined(BOARD_CYD)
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

void simulateAlert(int level) {
    if (level == 0) {
        simLevel = 0;
        simUntil = 0;
        buzzer.stop();
        logln("[Sim] off");
    } else if (level == ALERT_YELLOW || level == ALERT_RED) {
        simLevel = level;
        simUntil = millis() + SIM_MS;
        showPage(PAGE_CLOCK);                // make the colour change visible immediately
        logf("[Sim] %s for %lu s\n", level == ALERT_RED ? "red" : "yellow", SIM_MS / 1000UL);
        playSignal(level == ALERT_RED ? 0 : 2);
    }
    redrawNow = true;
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

// ==================== AIRMON WEBHOOKS ====================
// The device subscribes itself with its LAN callback URL; airmon sends a small
// HMAC-signed trigger when alert levels change in the subscribed regions.
String webhookBaseUrl() {
    String u = cfg.alertsUrl;
    int p = u.indexOf("/api/");
    if (p > 0) return u.substring(0, p);
    u = cfg.weatherUrl;
    while (u.endsWith("/")) u.remove(u.length() - 1);
    return u;
}

String webhookCallbackUrl() {
    if (cfg.webhookUrl.length()) return cfg.webhookUrl;
    if (WiFi.status() != WL_CONNECTED) return "";
    IPAddress ip = WiFi.localIP();
    if (ip[0] == 0) return "";
    return String("http://") + ip.toString() + "/api/airmon/webhook";
}

bool webhookHttpPost(const String& url, const String& payload, String& response, int& code) {
    WiFiClient plain;
    WiFiClientSecure tls;
    tls.setInsecure();
    tls.setTimeout(8);
    bool https = url.startsWith("https:");
    HTTPClient http;
    http.useHTTP10(true);
    http.setTimeout(8000);
    if (!(https ? http.begin(tls, url) : http.begin(plain, url))) {
        code = -1;
        return false;
    }
    http.addHeader("Content-Type", "application/json");
    if (cfg.alertsKey.length()) http.addHeader("X-API-Key", cfg.alertsKey);
    code = http.POST((uint8_t*)payload.c_str(), payload.length());
    if (code > 0) response = http.getString();
    http.end();
    return code >= 200 && code < 300;
}

void registerWebhook() {
    if (!cfg.webhookEnabled) {
        webhookRegistered = false;
        return;
    }
    webhookLastAttempt = millis();
    String base = webhookBaseUrl();
    String callback = webhookCallbackUrl();
    if (!base.length() || !callback.length()) {
        webhookRegistered = false;
        webhookLastError = "немає адреси airmon або мережі";
        return;
    }
    JsonDocument req;
    req["url"] = callback;
    req["name"] = cfg.hostname;
    req["firmware"] = FW_VERSION;
    req["regions"].to<JsonArray>();       // empty = all regions; airmon admin can narrow it
    String body;
    serializeJson(req, body);
    String response;
    int code = 0;
    if (webhookHttpPost(base + "/api/v1/prospector/webhook/subscribe", body, response, code)) {
        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, response);
        String secret = err ? String() : String(doc["secret"] | "");
        if (!err && doc["ok"] | false) {
            bool changed = cfg.webhookSecret != secret;
            cfg.webhookSecret = secret;
            if (changed) cfg.save();
            webhookRegistered = true;
            webhookLastHttp = code;
            webhookLastOk = millis();
            webhookLastError = "";
            webhookUnsubscribed = false;
            logf("[Webhook] subscribed %s (HTTP %d), id %d\n", callback.c_str(), code,
                 doc["id"] | 0);
            return;
        }
        webhookLastHttp = code;
        webhookLastError = "відповідь airmon без secret";
    } else {
        webhookLastHttp = code;
        webhookLastError = code > 0 ? String("HTTP ") + String(code) : "мережа";
    }
    webhookRegistered = false;
    logf("[Webhook] subscribe failed: %s\n", webhookLastError.c_str());
}

void unregisterWebhook() {
    if (!cfg.webhookSecret.length()) {
        webhookRegistered = false;
        webhookUnsubscribed = true;
        return;
    }
    String base = webhookBaseUrl();
    String callback = webhookCallbackUrl();
    if (!base.length() || !callback.length()) return;
    JsonDocument req;
    req["url"] = callback;
    String body;
    serializeJson(req, body);
    String response;
    int code = 0;
    if (webhookHttpPost(base + "/api/v1/prospector/webhook/unsubscribe", body, response, code)) {
        webhookUnsubscribed = true;
        logf("[Webhook] unsubscribed (HTTP %d)\n", code);
    } else {
        logf("[Webhook] unsubscribe failed: HTTP %d\n", code);
    }
    webhookRegistered = false;
    webhookLastError = "вимкнено";
}

// ==================== NO-IP DDNS ====================
// Updates cfg.ddnsHost via No-IP's standard API. The request omits myip, so
// No-IP uses the connection's public address (no separate IP lookup needed).
void ddnsUpdate() {
    ddnsLastAttempt = millis();
    ddnsTried = true;
    if (WiFi.status() != WL_CONNECTED) {
        ddnsOk = false;
        ddnsLastError = "немає мережі";
        return;
    }
    if (!cfg.ddnsHost.length() || !cfg.ddnsUser.length() || !cfg.ddnsPass.length()) {
        ddnsOk = false;
        ddnsLastError = "заповніть hostname, логін і пароль";
        return;
    }
    String url = String("https://dynupdate.no-ip.com/nic/update?hostname=") + cfg.ddnsHost;
    WiFiClientSecure tls;
    tls.setInsecure();
    tls.setTimeout(10);
    HTTPClient http;
    http.useHTTP10(true);
    http.setTimeout(10000);
    if (!http.begin(tls, url)) {
        ddnsLastHttp = -1;
        ddnsOk = false;
        ddnsLastError = "помилка HTTP-клієнта";
        return;
    }
    http.setAuthorization(cfg.ddnsUser.c_str(), cfg.ddnsPass.c_str());
    http.addHeader("User-Agent", String("Prospector/") + FW_VERSION + " " + cfg.hostname);
    int code = http.GET();
    ddnsLastHttp = code;
    String resp = code > 0 ? http.getString() : "";
    http.end();
    resp.trim();
    int nl = resp.indexOf('\n');
    String line = nl >= 0 ? resp.substring(0, nl) : resp;
    line.trim();
    if (code == 200 && (line.startsWith("good") || line.startsWith("nochg"))) {
        ddnsOk = true;
        ddnsLastOk = millis();
        ddnsEvents++;
        ddnsLastError = "";
        int sp = line.indexOf(' ');
        ddnsLastIp = sp > 0 ? line.substring(sp + 1) : "";
        ddnsLastIp.trim();
        logf("[DDNS] %s %s -> %s (HTTP %d)\n", cfg.ddnsHost.c_str(), line.c_str(),
             ddnsLastIp.c_str(), code);
    } else {
        ddnsOk = false;
        String reason = line.length() ? line.substring(0, 60) : "";
        ddnsLastError = code > 0 ? String("HTTP ") + code + (reason.length() ? ": " + reason : "")
                                 : "мережа";
        logf("[DDNS] %s failed: %s\n", cfg.ddnsHost.c_str(), ddnsLastError.c_str());
    }
}

// Called by the web admin after settings were saved
void applySettings(uint32_t ch) {
#ifdef BOARD_CUSTOM
    if (ch & CH_HW) rebootPending = true;      // display/touch/sensor pins need a reboot
    if (ch & CH_FLIP) rebootPending = true;     // panel rotation may change buffer size
#endif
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
    if (ch & (CH_ALERTS | CH_HOME | CH_NET | CH_WEBHOOK)) {
        forceWebhook = true;
        webhookRegistered = false;
        webhookLastAttempt = 0;
        if (ch & CH_WEBHOOK) webhookUnsubscribed = false;
    }
    if (ch & (CH_DDNS | CH_NET)) {
        forceDdns = true;
        ddnsLastAttempt = 0;
        ddnsTried = false;
    }
    redrawNow = true;
}

// ==================== SETUP / LOOP ====================
// Render timing, logged as an average every 10 frames (diagnostics for the CYD draw path)
static void perfRecord(uint32_t us) {
    static uint32_t sum = 0, maxUs = 0;
    static int frames = 0;
    sum += us;
    if (us > maxUs) maxUs = us;
    if (++frames == 10) {
        logf("[Perf] render avg %lu us, max %lu us, page %d\n", (unsigned long)(sum / 10), (unsigned long)maxUs, currentPage);
        sum = 0;
        maxUs = 0;
        frames = 0;
    }
}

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

    if (simLevel && (long)(millis() - simUntil) >= 0) {
        simLevel = 0;
        simUntil = 0;
        logln("[Sim] expired");
        redrawNow = true;
    }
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
    // No-IP DDNS: update on boot/changes and every ddns_interval minutes
    if (WiFi.status() == WL_CONNECTED) {
        if (cfg.ddnsEnabled) {
            unsigned long every = max(5UL, (unsigned long)cfg.ddnsInterval) * 60000UL;
            if (forceDdns || !ddnsTried || now - ddnsLastAttempt > every) {
                forceDdns = false;
                ddnsUpdate();
            }
        } else if (ddnsTried || ddnsOk) {
            ddnsTried = false;
            ddnsOk = false;
            ddnsLastAttempt = 0;
            ddnsLastError = "вимкнено";
        }
    }
    // airmon webhook subscription: register on boot/changes, retry every 5 min on failure
    if (WiFi.status() == WL_CONNECTED) {
        if (!cfg.webhookEnabled) {
            if (!webhookUnsubscribed && webhookLastAttempt == 0) {
                webhookLastAttempt = millis();
                unregisterWebhook();
            } else if (!webhookUnsubscribed && now - webhookLastAttempt > 300000UL) {
                webhookLastAttempt = now;
                unregisterWebhook();
            }
        } else {
            webhookUnsubscribed = false;
            if (forceWebhook || (!webhookRegistered && (webhookLastAttempt == 0 || now - webhookLastAttempt > 300000UL))) {
                forceWebhook = false;
                registerWebhook();
            }
        }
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

    if (tapZonesShowUntil && now >= tapZonesShowUntil) {   // hide the outlines: redraw without them
        tapZonesShowUntil = 0;
        redrawNow = true;
    }
    if (redrawNow || now - lastFrame >= 1000) {
        frameClear = redrawNow;             // read before the flag is cleared: render() needs it
        redrawNow = false;
        lastFrame = now;
        uint32_t renderStart = micros();
        STEP(17); render();
        perfRecord(micros() - renderStart);
    }
    delay(5);
}
