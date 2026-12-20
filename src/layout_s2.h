// Layout for the LOLIN S2 Mini (280x240, frame buffer). Pages draw into `canvas`.
// Kept separate from layout_cyd.h on purpose: each board changes its own layout.
#pragma once
#include "layout_home_status.h"
void drawHeader(const char* title) {
    int w = canvas->width();
    uint16_t fg = onYellowBg() ? C_ON_YELLOW : C_BLUE;
    text(title, w - 24, 26, roboto_bold_20, fg, RIGHT);

    // status dots, top left: Wi-Fi, alerts feed, outages feed, webhook flash
    uint16_t green = onYellowBg() ? 0x0320 : C_GREEN;
    uint16_t red = onYellowBg() ? 0x8000 : C_RED;
    uint16_t off = onYellowBg() ? C_ON_YELLOW_DIM : C_DGRAY;
    uint16_t dots[] = {
        (uint16_t)(WiFi.status() == WL_CONNECTED ? green : red),
        (uint16_t)(alerts.valid && millis() - alerts.updatedAt < 3000UL * cfg.alertsInterval ? green : red),
        (uint16_t)(outages.valid && millis() - outages.updatedAt < 3000UL * cfg.outagesInterval ? green : red),
        (uint16_t)(webhookFlashOn() ? green : off)};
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
    uint16_t accent = onYellowBg() ? C_ON_YELLOW : C_BLUE;
    uint16_t fg = onYellowBg() ? C_ON_YELLOW : C_WHITE;
    uint16_t dim = onYellowBg() ? C_ON_YELLOW_DIM : C_GRAY;
    text(timeString("%H:%M:%S"), 15, 44, roboto_bold_20, accent);
    text("Світло: " + (isnan(ambientLight) ? String("--") : String((int)ambientLight)),
         15, 80, roboto_25, fg);
    text("Близкість: " + (isnan(proximity) ? String("--") : String((int)proximity)),
         15, 112, roboto_25, fg);
    text("Wi-Fi: " + String(WiFi.RSSI()) + " dBm", 15, 144, roboto_25, fg);
    String ip = apMode ? "AP " + WiFi.softAPIP().toString() : WiFi.localIP().toString();
    text("IP: " + ip, 15, 176, roboto_25, fg);
    String age = alerts.valid ? String((millis() - alerts.updatedAt) / 1000) + " с тому" : String("ще немає");
    text("Тривоги оновлено: " + age, 15, 204, roboto_14, dim);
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
    if (mapZoomed) alerts.drawZoom(*canvas, mapSel, cfg.homeColor565(), blink, cfg.showHromadas);
    else alerts.drawMap(*canvas, MAP_X0, MAP_Y0, mapSel, cfg.homeColor565(), blink, cfg.showHromadas);
    if (mapSel < 0) {
        if (mapZoomed) return;
        drawHomeRegionStatus(MAP_X0, MAP_Y0);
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
    uint16_t bg = canvas->getPixel(0, 0);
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
