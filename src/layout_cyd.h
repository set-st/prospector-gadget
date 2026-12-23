// Layout for the ESP32-2432S028 "CYD" (320x240 panel, no frame buffer, rotatable).
// Coordinates come from the canvas size, not from the S2 design (280x240).
// Portrait (240x320) is handled in layout_cyd_portrait.h.
#pragma once
#include "layout_home_status.h"
#include "layout_cyd_portrait.h"

static uint32_t gHeaderKey = 0;
void resetCydHeaderCache() { gHeaderKey = 0; }

void drawHeader(const char* title) {
    int w = canvas->width();
    // status dots, top left: Wi-Fi, alerts feed, outages feed, webhook flash
    uint16_t green = onYellowBg() ? 0x0320 : C_GREEN;
    uint16_t red = onYellowBg() ? 0x8000 : C_RED;
    uint16_t off = onYellowBg() ? C_ON_YELLOW_DIM : C_DGRAY;
    uint16_t dots[] = {
        (uint16_t)(WiFi.status() == WL_CONNECTED ? green : red),
        (uint16_t)(alerts.valid && millis() - alerts.updatedAt < 3000UL * cfg.alertsInterval ? green : red),
        (uint16_t)(outages.valid && millis() - outages.updatedAt < 3000UL * cfg.outagesInterval ? green : red),
        (uint16_t)(webhookFlashOn() ? green : off)};
    uint32_t key = 2166136261u;
    for (const char* p = title; p && *p; p++) key = hashMix(key, (uint8_t)*p);
    key = hashMix(key, (uint32_t)w);
    for (uint16_t d : dots) key = hashMix(key, d);
    if (key == gHeaderKey) return;
    gHeaderKey = key;
    text(title, w - 16, 26, roboto_bold_20, onYellowBg() ? C_ON_YELLOW : C_BLUE, RIGHT);
    // kept clear of the panel's rounded corners (~20 px radius)
    for (int i = 0; i < 4; i++) canvas->fillCircle(28 + i * 10, 16, 3, dots[i]);
}

void drawClockPage() {
    int w = canvas->width(), h = canvas->height();
    uint16_t fg = onYellowBg() ? C_ON_YELLOW : C_WHITE;
    uint16_t dim = onYellowBg() ? C_ON_YELLOW_DIM : C_GRAY;
    text(timeString("%H:%M:%S"), w / 2, h / 2 + 18, roboto_60, fg, CENTER);
    text(timeString("%d.%m.%Y"), w / 2, h / 2 + 52, roboto_25, dim, CENTER);
}

void drawInfoPage() {
    if (canvas->height() > canvas->width()) return drawInfoPortrait();
    const int left = 16, step = 36, w = canvas->width();
    uint16_t accent = onYellowBg() ? C_ON_YELLOW : C_BLUE;
    uint16_t fg = onYellowBg() ? C_ON_YELLOW : C_WHITE;
    uint16_t dim = onYellowBg() ? C_ON_YELLOW_DIM : C_GRAY;
    clearLineCyd(left, 46, w - left - 16, roboto_bold_20);
    text(timeString("%H:%M:%S"), left, 46, roboto_bold_20, accent);
    int y = 84;
    clearLineCyd(left, y, w - left - 16, roboto_25);
    text("Світло: " + (isnan(ambientLight) ? String("--") : String((int)ambientLight)), left, y, roboto_25, fg);
    y += step;
    clearLineCyd(left, y, w - left - 16, roboto_25);
#ifdef BOARD_CUSTOM
    String sensorLine = cfg.sensorType == 2
        ? "Близкість: " + (isnan(proximity) ? String("--") : String((int)proximity))
        : "LDR: " + (ldrRaw >= 0 ? String(ldrRaw) : String("--"));
#else
    String sensorLine = "LDR: " + (ldrRaw >= 0 ? String(ldrRaw) : String("--"));
#endif
    text(sensorLine, left, y, roboto_25, fg);
    y += step;
    clearLineCyd(left, y, w - left - 16, roboto_25);
    text("Wi-Fi: " + String(WiFi.RSSI()) + " dBm", left, y, roboto_25, fg);
    y += step;
    clearLineCyd(left, y, w - left - 16, roboto_25);
    String ip = apMode ? "AP " + WiFi.softAPIP().toString() : WiFi.localIP().toString();
    text("IP: " + ip, left, y, roboto_25, fg);
    y += step;
    clearLineCyd(left, y, w - left - 16, roboto_14);
    String age = alerts.valid ? String((millis() - alerts.updatedAt) / 1000) + " с тому" : String("ще немає");
    text("Тривоги оновлено: " + age, left, y, roboto_14, dim);
}

// The home status block (drawHomeRegionStatus) sits over the lower left of the map. Same rectangle
// in map pixels: x = mapX0 + 2, y = mapY0 + 103, 80 x 57. Keep in step with drawHomeRegionStatus.
static MapBox homeStatusBox() { return MapBox{2, 103, 82, 160}; }

// A blink tick repaints only the home hromada when no card is shown. Overview: and the hromada
// (with the marker's radius) must not reach the status block. Zoom: the window covers the whole
// screen and the hromada is at its centre, away from the back button in the corner.
// Otherwise the full page.
static bool homeBlinkOnly() {
    const int PAD = 6;                    // marker radius 5 plus a pixel
    if (mapSel >= 0) return false;
    if (mapZoomed) return !alerts.homeZoomBox.empty();
    const MapBox& b = alerts.homeBox;
    if (b.empty()) return false;
    const MapBox s = homeStatusBox();
    return b.x1 + PAD <= s.x0 || b.x0 - PAD >= s.x1 || b.y1 + PAD <= s.y0 || b.y0 - PAD >= s.y1;
}

void drawAlertsPage() {
    if (canvas->height() > canvas->width()) return drawAlertsPortrait();
    bool blink = (millis() / 1000) & 1;
    MapDraw what = mapDrawKind(blink);
    if (what == DRAW_SKIP) return;        // the picture on the glass is still right
    int w = canvas->width();
    if (!alerts.valid) {
        text("Завантаження...", w / 2, 120, roboto_25, C_GRAY, CENTER);
        if (alerts.lastHttpCode != 0)
            text("HTTP " + String(alerts.lastHttpCode), w / 2, 150, roboto_14, C_GRAY, CENTER);
        return;
    }
    if (what == DRAW_BLINK && homeBlinkOnly()) {
        if (mapZoomed) alerts.drawZoom(*canvas, -1, cfg.homeColor565(), blink, cfg.showHromadas, &alerts.homeZoomBox);
        else alerts.drawMap(*canvas, MAP_X0, MAP_Y0, -1, cfg.homeColor565(), blink, cfg.showHromadas, &alerts.homeBox);
        return;
    }
    // The zoom window covers the whole screen, so the card's rectangle needs no clearing there:
    // clearing it showed as a flash over the lower part of the map.
    if (mapSel < 0 && !mapZoomed) canvas->fillRect(22, 170, w - 44, 62, gClearColor);
    if (mapZoomed) alerts.drawZoom(*canvas, mapSel, cfg.homeColor565(), blink, cfg.showHromadas);
    else alerts.drawMap(*canvas, MAP_X0, MAP_Y0, mapSel, cfg.homeColor565(), blink, cfg.showHromadas);
    if (mapSel < 0) {
        if (mapZoomed) return;
        // the card lives below the map: clear it, the map does not cover those rows
        canvas->fillRect(0, MAP_Y0 + MAP_UA_H, w, canvas->height() - (MAP_Y0 + MAP_UA_H), gClearColor);
        drawHomeRegionStatus(MAP_X0, MAP_Y0);
        alerts.drawLegend(*canvas, w / 2, 226);
        return;
    }
    // card for the tapped hromada, centred under the map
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
    if (canvas->height() > canvas->width()) return drawOutagesPortrait();
    int w = canvas->width();
    if (!outagesNeedsDraw()) return;
    if (!outages.valid) {
        text("Завантаження...", w / 2, 120, roboto_25, C_GRAY, CENTER);
        if (outages.lastHttpCode != 0)
            text("HTTP " + String(outages.lastHttpCode), w / 2, 150, roboto_14, C_GRAY, CENTER);
        return;
    }
    String title = outages.group;
    if (outages.region.length()) title += " · " + outages.region;
    clearLineCyd(14, 44, w - 28, roboto_14);
    text(title, 14, 44, roboto_14, C_GRAY);
    clearLineCyd(14, 62, w - 28, roboto_14);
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
    canvas->fillRect(left, top + height + 4, width, 4, gClearColor);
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
        else label = outages.label[min(k * step, n - 1)];
        Align align = k == 0 ? LEFT : (k == 4 ? RIGHT : CENTER);
        text(label, x, top + height + 22, roboto_14, C_GRAY, align);
    }

    // the marker sits above the bars and moves: erase its strip first, or old triangles stay on screen
    canvas->fillRect(left, top - 12, width, 10, gClearColor);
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
    clearLineCyd(14, 198, w - 28, roboto_14);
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
    clearLineCyd(14, 220, w - 28, roboto_14);
    text(upd, 14, 220, roboto_14, updColor);
}

// Detailed forecast: every second hour across the width (six columns) + today summary
void drawWeatherDetail(uint16_t bg) {
    int w = canvas->width();
    text("Наступні 12 годин", 30, 52, roboto_14, C_GRAY);
    const int cols = 6, span = w - 60, colStep = span / (cols - 1);
    for (int i = 0; i < cols; i++) {
        const auto& h = weather.hours[i];
        int cx = 30 + i * colStep;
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
    if (canvas->height() > canvas->width()) return drawWeatherPortrait(C_BLACK);
    if (!weatherNeedsDraw()) return;
    int w = canvas->width();
    canvas->fillRect(0, WX_TOP, w, canvas->height() - WX_TOP, gClearColor);   // icons do not erase: clear first
    uint16_t bg = gClearColor;                // panel cannot be read back; use the frame background
    if (!weather.valid) {
        text("Завантаження...", w / 2, 120, roboto_25, C_GRAY, CENTER);
        if (weather.lastHttpCode != 0)
            text("HTTP " + String(weather.lastHttpCode), w / 2, 150, roboto_14, C_GRAY, CENTER);
        return;
    }
    if (wxDetail) return drawWeatherDetail(bg);
    // now: icon on the left, big temperature on the right
    drawWeatherIcon(*canvas, 80, 88, 36, weather.code, weather.day, bg);
    text(fmtDeg(weather.temp), w - 16, 112, roboto_60, C_WHITE, RIGHT);
    text(wmoText(weather.code), 30, 152, roboto_25, C_WHITE);
    String det = "Відчувається " + fmtDeg(weather.feels) + " · " + String(weather.humidity) + "% · " +
                 String(weather.wind, 1) + " м/с";
    text(det, 30, 174, roboto_14, C_GRAY);
    canvas->drawFastHLine(30, 186, w - 60, C_DGRAY);
    // next three days, centred in three equal columns
    static const char* DOW[] = {"Нд", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};
    time_t now = time(nullptr);
    for (int i = 1; i < WeatherData::DAYS; i++) {
        int cx = i * w / 4;
        time_t t = now + i * 86400L;
        struct tm tm;
        localtime_r(&t, &tm);
        drawWeatherIcon(*canvas, cx - 14, 208, 13, weather.days[i].code, true, bg);
        text(timeValid() ? DOW[tm.tm_wday] : "--", cx + 4, 204, roboto_14, C_WHITE);
        text(fmtDeg(weather.days[i].tmax) + " " + fmtDeg(weather.days[i].tmin), cx + 4, 222, roboto_14, C_GRAY);
    }
}

// Diagnostics: a frame on the outermost pixels, corner marks and the panel size.
// If the bezel hides part of the panel, the frame or marks will be cut off in a photo.
void drawEdgeTest() {
    int w = canvas->width(), h = canvas->height();
    canvas->fillScreen(C_BLACK);
    canvas->drawRect(0, 0, w, h, C_RED);
    canvas->drawRect(1, 1, w - 2, h - 2, C_RED);
    const int mark = 12;
    canvas->fillRect(0, 0, mark, mark, C_GREEN);
    canvas->fillRect(w - mark, 0, mark, mark, C_GREEN);
    canvas->fillRect(0, h - mark, mark, mark, C_GREEN);
    canvas->fillRect(w - mark, h - mark, mark, mark, C_GREEN);
    text("W " + String(w), w / 2, h / 2 - 10, roboto_25, C_WHITE, CENTER);
    text("H " + String(h), w / 2, h / 2 + 30, roboto_25, C_WHITE, CENTER);
}
