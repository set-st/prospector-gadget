// Portrait layout for the CYD: 240x320 when the picture is turned 90 or 270 degrees.
// Included by layout_cyd.h; each page function there hands over to this file in portrait.
#pragma once

// A page is redrawn only when its state changes (the picture stays on the glass otherwise), so the
// content does not stack up. Returns true when the page must be drawn again; remembers the state.
static bool pageNeedsDraw(uint32_t key) {
    if (key == gPageKey) return false;
    gPageKey = key;
    return true;
}

static uint32_t hashMix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }

// What the map needs this tick. The content key (levels, home, selection, zoom, home colour, card)
// lives in gPageKey as before; the blink phase is kept apart. A blink tick is DRAW_BLINK: the page
// repaints only the home hromada when it can (drawAlertsPage), never the card, status or legend.
// Do NOT key on alerts.updatedAt: a poll with unchanged levels must not redraw 300 ms of map.
enum MapDraw { DRAW_SKIP, DRAW_BLINK, DRAW_FULL };
static bool gMapBlinkOn = false;        // blink phase of the last map draw

static MapDraw mapDrawKind(bool blinkOn) {
    bool blinkMatters = alerts.home >= 0 && alerts.level[alerts.home] != 0;
    uint32_t key = 2166136261u;
    key = hashMix(key, alerts.valid ? 1u : 0u);
    if (!alerts.valid) key = hashMix(key, (uint32_t)alerts.lastHttpCode);
    for (int i = 0; i < MAP_UA_HROMADAS; i++)
        key = hashMix(key, (uint32_t)alerts.level[i] + 1u);
    key = hashMix(key, (uint32_t)(alerts.home + 1));
    key = hashMix(key, (uint32_t)cfg.homeColor565());
    key = hashMix(key, (uint32_t)(mapSel + 1));
    key = hashMix(key, mapZoomed ? 1u : 0u);
    key = hashMix(key, cfg.showHromadas ? 1u : 0u);
    if (mapSel >= 0) {
        key = hashMix(key, (uint32_t)(time(nullptr) / 60));   // card duration
        key = hashMix(key, (uint32_t)alerts.since[mapSel]);
    }
    if (key != gPageKey) {
        gPageKey = key;
        gMapBlinkOn = blinkOn;
        return DRAW_FULL;
    }
    if (blinkMatters && blinkOn != gMapBlinkOn) {
        gMapBlinkOn = blinkOn;
        return DRAW_BLINK;
    }
    return DRAW_SKIP;
}

// The forecast changes with the weather fetch, the detail switch and the day (weekday labels).
static bool weatherNeedsDraw() {
    uint32_t key = (uint32_t)weather.updatedAt * 2654435761u;
    key ^= (uint32_t)(time(nullptr) / 86400);
    key ^= (wxDetail ? 0x1u : 0u) | (weather.valid ? 0x2u : 0u);
    return pageNeedsDraw(key);
}

// Outages: redraw when schedule content or the minute marker changes, not on every render tick.
static bool outagesNeedsDraw() {
    uint32_t key = 2166136261u;
    key = hashMix(key, outages.valid ? 1u : 0u);
    key = hashMix(key, (uint32_t)outages.lastHttpCode);
    key = hashMix(key, (uint32_t)outages.slotCount);
    key = hashMix(key, (uint32_t)outages.tomorrowCount);
    key = hashMix(key, (uint32_t)outages.updatedEpoch);
    key = hashMix(key, (uint32_t)(time(nullptr) / 60));
    for (int i = 0; i < outages.slotCount && i < 48; i++)
        key = hashMix(key, (uint32_t)outages.status[i] + 1u);
    for (int i = 0; i < outages.tomorrowCount && i < 48; i++)
        key = hashMix(key, (uint32_t)outages.tomorrowStatus[i] + 1u);
    for (int i = 0; i < outages.slotCount && i < 48; i++) {
        key = hashMix(key, (uint32_t)outages.label[i].length());
        for (size_t k = 0; k < outages.label[i].length(); k++) key = hashMix(key, (uint8_t)outages.label[i][k]);
    }
    auto hashStr = [&](const String& v) {
        for (size_t i = 0; i < v.length(); i++) key = hashMix(key, (uint8_t)v[i]);
    };
    hashStr(outages.group);
    hashStr(outages.region);
    hashStr(outages.nextStart);
    hashStr(outages.nextEnd);
    key = hashMix(key, (uint32_t)(outages.outageHours * 10));
    key = hashMix(key, outages.nextActive ? 1u : 0u);
    return pageNeedsDraw(key);
}

static void clearLineCyd(int x, int y, int w, const AAFont& f) {
    canvas->fillRect(x, y - f.ascent - 1, w, f.lineHeight + 2, gClearColor);
}

void drawInfoPortrait() {
    int w = canvas->width();
    uint16_t accent = onYellowBg() ? C_ON_YELLOW : C_BLUE;
    uint16_t fg = onYellowBg() ? C_ON_YELLOW : C_WHITE;
    uint16_t dim = onYellowBg() ? C_ON_YELLOW_DIM : C_GRAY;
    clearLineCyd(16, 48, w - 32, roboto_bold_20);
    text(timeString("%H:%M:%S"), 16, 48, roboto_bold_20, accent);
    const int step = 46;
    int y = 92;
    clearLineCyd(16, y, w - 32, roboto_25);
    text("Світло: " + (isnan(ambientLight) ? String("--") : String((int)ambientLight)), 16, y, roboto_25, fg);
    y += step;
    clearLineCyd(16, y, w - 32, roboto_25);
#ifdef BOARD_CUSTOM
    String sensorLine = cfg.sensorType == 2
        ? "Близкість: " + (isnan(proximity) ? String("--") : String((int)proximity))
        : "LDR: " + (ldrRaw >= 0 ? String(ldrRaw) : String("--"));
#else
    String sensorLine = "LDR: " + (ldrRaw >= 0 ? String(ldrRaw) : String("--"));
#endif
    text(sensorLine, 16, y, roboto_25, fg);
    y += step;
    clearLineCyd(16, y, w - 32, roboto_25);
    text("Wi-Fi: " + String(WiFi.RSSI()) + " dBm", 16, y, roboto_25, fg);
    y += step;
    clearLineCyd(16, y, w - 32, roboto_25);
    String ip = apMode ? "AP " + WiFi.softAPIP().toString() : WiFi.localIP().toString();
    text("IP: " + ip, 16, y, roboto_25, fg);
    y += step;
    clearLineCyd(16, y, w - 32, roboto_14);
    String age = alerts.valid ? String((millis() - alerts.updatedAt) / 1000) + " с тому" : String("ще немає");
    text("Тривоги оновлено: " + age, 16, y, roboto_14, dim);
}

void drawOutagesPortrait() {
    int w = canvas->width();
    if (!outagesNeedsDraw()) return;
    if (!outages.valid) {
        text("Завантаження...", w / 2, 160, roboto_25, C_GRAY, CENTER);
        if (outages.lastHttpCode != 0)
            text("HTTP " + String(outages.lastHttpCode), w / 2, 190, roboto_14, C_GRAY, CENTER);
        return;
    }
    String title = outages.group;
    if (outages.region.length()) title += " · " + outages.region;
    clearLineCyd(14, 48, w - 28, roboto_14);
    text(title, 14, 48, roboto_14, C_GRAY);
    clearLineCyd(14, 68, w - 28, roboto_14);
    text("Без світла: " + String(outages.outageHours, 1) + " год", 14, 68, roboto_14, C_WHITE);
    if (timeValid()) text(timeString("%H:%M"), w - 14, 68, roboto_14, C_YELLOW, RIGHT);

    // taller bars: the portrait panel has the room
    const int left = 14, top = 100, width = w - 28, height = 120;
    int n = outages.slotCount > 0 ? outages.slotCount : 24;
    float bw = (float)width / n;
    for (int i = 0; i < n; i++) {
        uint16_t color = outages.status[i] == 2 ? C_RED : outages.status[i] == 1 ? C_GREEN : C_DGRAY;
        int x = left + (int)(i * bw);
        int x2 = left + (int)((i + 1) * bw) - 1;
        canvas->fillRect(x, top, max(1, x2 - x), height, color);
    }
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
    int step = n >= 48 ? 12 : 6;
    for (int k = 0; k <= 4; k++) {
        int x = left + (k * width) / 4;
        String label;
        if (k == 4) label = "24:00";
        else label = outages.label[min(k * step, n - 1)];
        Align align = k == 0 ? LEFT : (k == 4 ? RIGHT : CENTER);
        text(label, x, top + height + 22, roboto_14, C_GRAY, align);
    }
    // the marker sits above the bars and moves: erase its strip first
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
    clearLineCyd(14, 270, w - 28, roboto_14);
    text(next, 14, 270, roboto_14, outages.nextActive ? C_RED : C_WHITE);

    String upd;
    uint16_t updColor = C_GRAY;
    long age = outages.valid ? (long)((millis() - outages.updatedAt) / 60000) : -1;
    long stale = max(3L, (long)cfg.outagesInterval / 60L * 2L);
    if (outages.updatedEpoch) {
        struct tm t;
        localtime_r(&outages.updatedEpoch, &t);
        char hhmm[6];
        strftime(hhmm, sizeof(hhmm), "%H:%M", &t);
        upd = "Оновлено " + String(hhmm);
        if (age > stale) { upd += " · застаріло"; updColor = C_YELLOW; }
    } else {
        upd = age <= 0 ? "Оновлено щойно" : "Оновлено " + String(age) + " хв тому";
        if (age > stale) updColor = C_YELLOW;
    }
    clearLineCyd(14, 296, w - 28, roboto_14);
    text(upd, 14, 296, roboto_14, updColor);
}

void drawAlertsPortrait() {
    int w = canvas->width(), h = canvas->height();
    bool blink = (millis() / 1000) & 1;
    if (mapDrawKind(blink) == DRAW_SKIP) return;   // the picture on the glass is still right
    if (!alerts.valid) {
        text("Завантаження...", w / 2, h / 2, roboto_25, C_GRAY, CENTER);
        if (alerts.lastHttpCode != 0)
            text("HTTP " + String(alerts.lastHttpCode), w / 2, h / 2 + 30, roboto_14, C_GRAY, CENTER);
        return;
    }
    // Portrait keeps the full redraw on a blink tick: its status box sits over the map.
    const int mapH = max(1, (int)w * MAP_UA_H / MAP_UA_W);
    const int cardTop = MAP_Y0 + mapH + 12;
    if (mapSel < 0) canvas->fillRect(12, cardTop, w - 24, 62, gClearColor);
    if (mapZoomed) alerts.drawZoom(*canvas, mapSel, cfg.homeColor565(), blink, cfg.showHromadas);
    else alerts.drawMapFit(*canvas, 0, MAP_Y0, w, mapH, mapSel, cfg.homeColor565(), blink, cfg.showHromadas);
    if (mapSel < 0) {
        if (mapZoomed) return;
        // the card lives below the map: clear it, the map does not cover those rows
        const int mapBottom = MAP_Y0 + (mapZoomed ? MAP_UA_H : mapH);
        canvas->fillRect(0, mapBottom, w, h - mapBottom, gClearColor);
        drawHomeRegionStatus(0, MAP_Y0);
        alerts.drawLegend(*canvas, w / 2, h - 24);
        return;
    }
    // card under the map for the tapped hromada
    static const char* LV[] = {"Спокій", "Загроза", "Тривога"};
    static const uint16_t LC[] = {C_GREEN, C_YELLOW, C_RED};
    uint8_t lv = alerts.level[mapSel];
    const int cardW = w - 24;
    canvas->fillRoundRect(12, cardTop, cardW, 62, 10, 0x18C3);
    canvas->drawRoundRect(12, cardTop, cardW, 62, 10, mapZoomed ? 0x8410 : 0x4208);
    canvas->fillCircle(26, cardTop + 16, 5, LC[lv]);
    text(MAP_UA_HROMADA[mapSel].name, 38, cardTop + 23, roboto_bold_20, C_WHITE);
    String ob = AlertsData::oblastName(MAP_UA_HROMADA[mapSel].oblast);
    String dur;
    time_t now = time(nullptr);
    if (lv && alerts.since[mapSel] && timeValid() && now > (time_t)alerts.since[mapSel]) {
        long m = (now - alerts.since[mapSel]) / 60;
        if (m >= 1440) dur = String(m / 1440) + " д " + String(m % 1440 / 60) + " год";
        else if (m >= 60) dur = String(m / 60) + " год " + String(m % 60) + " хв";
        else dur = String(m) + " хв";
    }
    String obShort = ob;
    obShort.replace(" обл.", "");
    String opts[] = {ob + " · " + LV[lv] + (dur.length() ? " " + dur : ""),
                     obShort + " · " + LV[lv] + (dur.length() ? " " + dur : ""),
                     obShort + (dur.length() ? " · " + dur : " · " + String(LV[lv])),
                     dur.length() ? dur : obShort};
    String l2 = opts[3];
    for (auto& o : opts)
        if (aaWidth(roboto_14, o.c_str()) <= cardW - 24) { l2 = o; break; }
    text(l2, 26, cardTop + 48, roboto_14, C_GRAY);
}

// Top of the weather content: the header line above it is not cleared
constexpr int WX_TOP = 40;

// Detailed forecast in portrait: every second hour (six columns fit 240 px)
void drawWeatherDetailPortrait(uint16_t bg) {
    int w = canvas->width();
    text("Наступні 12 годин", 16, 50, roboto_14, C_GRAY);
    for (int i = 0; i < 6; i++) {
        const auto& h = weather.hours[i];
        int cx = 20 + i * 40;
        text(h.hour >= 0 ? String(h.hour) : String("--"), cx, 80, roboto_14, C_WHITE, CENTER);
        drawWeatherIcon(*canvas, cx, 102, 13, h.code, h.day, bg);
        text(fmtDeg(h.temp), cx, 136, roboto_14, C_WHITE, CENTER);
        if (h.pop >= 0) text(String(h.pop) + "%", cx, 154, roboto_14, h.pop >= 50 ? 0x5D9F : C_GRAY, CENTER);
    }
    canvas->drawFastHLine(16, 172, w - 32, C_DGRAY);
    const auto& d = weather.days[0];
    text("Сьогодні " + fmtDeg(d.tmax) + " / " + fmtDeg(d.tmin), 16, 196, roboto_14, C_WHITE);
    if (d.pop >= 0) text("опади " + String(d.pop) + "%", 16, 216, roboto_14, C_WHITE);
    text("Схід " + String(weather.sunrise) + "  Захід " + String(weather.sunset), 16, 244, roboto_14, C_GRAY);
    text("Вітер " + String(weather.wind, 1) + " м/с", 16, 268, roboto_14, C_GRAY);
    text("Вологість " + String(weather.humidity) + "%", 16, 290, roboto_14, C_GRAY);
}

void drawWeatherPortrait(uint16_t bg) {
    if (!weatherNeedsDraw()) return;
    int w = canvas->width();
    canvas->fillRect(0, WX_TOP, w, canvas->height() - WX_TOP, gClearColor);   // icons do not erase: clear first
    if (!weather.valid) {
        text("Завантаження...", w / 2, 160, roboto_25, C_GRAY, CENTER);
        if (weather.lastHttpCode != 0)
            text("HTTP " + String(weather.lastHttpCode), w / 2, 190, roboto_14, C_GRAY, CENTER);
        return;
    }
    if (wxDetail) return drawWeatherDetailPortrait(bg);
    drawWeatherIcon(*canvas, 62, 92, 40, weather.code, weather.day, bg);
    text(fmtDeg(weather.temp), w - 16, 116, roboto_60, C_WHITE, RIGHT);
    text(wmoText(weather.code), 16, 168, roboto_25, C_WHITE);
    text("Відчувається " + fmtDeg(weather.feels), 16, 196, roboto_14, C_GRAY);
    text(String(weather.humidity) + "% · " + String(weather.wind, 1) + " м/с", 16, 216, roboto_14, C_GRAY);
    canvas->drawFastHLine(16, 232, w - 32, C_DGRAY);
    // next three days in three columns
    static const char* DOW[] = {"Нд", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};
    time_t now = time(nullptr);
    for (int i = 1; i < WeatherData::DAYS; i++) {
        int cx = 40 + (i - 1) * 80;
        time_t t = now + i * 86400L;
        struct tm tm;
        localtime_r(&t, &tm);
        drawWeatherIcon(*canvas, cx, 256, 12, weather.days[i].code, true, bg);
        text(timeValid() ? DOW[tm.tm_wday] : "--", cx, 286, roboto_14, C_WHITE, CENTER);
        text(fmtDeg(weather.days[i].tmax) + " " + fmtDeg(weather.days[i].tmin), cx, 304, roboto_14, C_GRAY, CENTER);
    }
}
