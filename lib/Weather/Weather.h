// Weather.h - current weather + 4-day forecast from Open-Meteo (no API key) and the weather page.
#pragma once

#include <Arduino.h>
#include <Adafruit_GFX.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClient.h>
#include <time.h>
#include "aatext.h"
#include "log.h"

// WMO weather code -> Ukrainian text
static const char* wmoText(int c) {
    switch (c) {
        case 0: return "Ясно";
        case 1: return "Переважно ясно";
        case 2: return "Мінлива хмарність";
        case 3: return "Хмарно";
        case 45: case 48: return "Туман";
        case 51: case 53: case 55: return "Мряка";
        case 56: case 57: return "Крижана мряка";
        case 61: return "Невеликий дощ";
        case 63: return "Дощ";
        case 65: return "Сильний дощ";
        case 66: case 67: return "Крижаний дощ";
        case 71: return "Невеликий сніг";
        case 73: return "Сніг";
        case 75: return "Сильний сніг";
        case 77: return "Снігова крупа";
        case 80: return "Короткочасний дощ";
        case 81: return "Зливи";
        case 82: return "Сильні зливи";
        case 85: return "Короткочасний сніг";
        case 86: return "Сильний снігопад";
        case 95: return "Гроза";
        case 96: case 99: return "Гроза з градом";
    }
    return "—";
}

enum WxKind { WX_CLEAR, WX_PARTLY, WX_CLOUD, WX_FOG, WX_RAIN, WX_SNOW, WX_STORM };
static WxKind wxKind(int c) {
    if (c == 0) return WX_CLEAR;
    if (c <= 2) return WX_PARTLY;
    if (c == 3) return WX_CLOUD;
    if (c == 45 || c == 48) return WX_FOG;
    if ((c >= 71 && c <= 77) || c == 85 || c == 86) return WX_SNOW;
    if (c >= 95) return WX_STORM;
    return WX_RAIN;
}

class WeatherData {
public:
    static const int DAYS = 4;
    bool valid = false;
    int lastHttpCode = 0;
    unsigned long updatedAt = 0;
    float temp = NAN, feels = NAN, wind = NAN;
    int humidity = 0, code = -1;
    bool day = true;
    struct { int code; float tmax, tmin; int pop; } days[DAYS] = {};
    static const int HOURS = 12;
    struct { int hour, code, pop; float temp; bool day; } hours[HOURS] = {};
    char sunrise[6] = "", sunset[6] = "";
    float lat = NAN, lon = NAN;           // location of the last successful fetch

    bool fetch(float la, float lo) {
        char url[480];
        snprintf(url, sizeof(url),
                 "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
                 "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m,is_day"
                 "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset"
                 "&hourly=temperature_2m,weather_code,precipitation_probability,is_day&forecast_hours=12"
                 "&timezone=auto&forecast_days=%d&wind_speed_unit=ms", la, lo, DAYS);
        WiFiClient client;
        HTTPClient http;
        http.useHTTP10(true);
        http.setTimeout(10000);
        if (!http.begin(client, url)) return false;
        lastHttpCode = http.GET();
        if (lastHttpCode != HTTP_CODE_OK) {
            http.end();
            return false;
        }
        JsonDocument doc;   // ~2 KB response
        DeserializationError err = deserializeJson(doc, http.getStream());
        http.end();
        if (err) {
            logf("[Weather] JSON error: %s\n", err.c_str());
            return false;
        }
        JsonObject cur = doc["current"];
        if (cur.isNull()) return false;
        temp = cur["temperature_2m"] | NAN;
        feels = cur["apparent_temperature"] | NAN;
        wind = cur["wind_speed_10m"] | NAN;
        humidity = cur["relative_humidity_2m"] | 0;
        code = cur["weather_code"] | -1;
        day = (cur["is_day"] | 1) != 0;
        JsonObject d = doc["daily"];
        for (int i = 0; i < DAYS; i++) {
            days[i].code = d["weather_code"][i] | -1;
            days[i].tmax = d["temperature_2m_max"][i] | NAN;
            days[i].tmin = d["temperature_2m_min"][i] | NAN;
            days[i].pop = d["precipitation_probability_max"][i] | -1;
        }
        // "2026-12-11T07:58" -> "07:58"
        const char* sr = d["sunrise"][0] | "";
        const char* ss = d["sunset"][0] | "";
        strlcpy(sunrise, strlen(sr) >= 16 ? sr + 11 : "--:--", sizeof(sunrise));
        strlcpy(sunset, strlen(ss) >= 16 ? ss + 11 : "--:--", sizeof(sunset));
        JsonObject h = doc["hourly"];
        for (int i = 0; i < HOURS; i++) {
            const char* t = h["time"][i] | "";
            hours[i].hour = strlen(t) >= 13 ? atoi(t + 11) : -1;
            hours[i].temp = h["temperature_2m"][i] | NAN;
            hours[i].code = h["weather_code"][i] | -1;
            hours[i].pop = h["precipitation_probability"][i] | -1;
            hours[i].day = (h["is_day"][i] | 1) != 0;
        }
        lat = la;
        lon = lo;
        valid = true;
        updatedAt = millis();
        return true;
    }
};

// "-3°" with no "-0"
static String fmtDeg(float t) {
    if (isnan(t)) return "--°";
    long v = lroundf(t);
    return String(v) + "°";
}

// ---------- vector icons (r = overall radius) ----------
static void wxSun(GFXcanvas16& g, int cx, int cy, int r) {
    const uint16_t c = 0xFE40;
    for (int i = 0; i < 8; i++) {
        float a = i * PI / 4;
        int x0 = cx + cosf(a) * r * 0.66f, y0 = cy + sinf(a) * r * 0.66f;
        int x1 = cx + cosf(a) * r * 0.95f, y1 = cy + sinf(a) * r * 0.95f;
        g.drawLine(x0, y0, x1, y1, c);
        if (r > 16) g.drawLine(x0 + 1, y0, x1 + 1, y1, c);
    }
    g.fillCircle(cx, cy, r * 0.48f, c);
}

static void wxMoon(GFXcanvas16& g, int cx, int cy, int r, uint16_t bg) {
    g.fillCircle(cx, cy, r * 0.55f, 0xE71C);
    g.fillCircle(cx + r * 0.3f, cy - r * 0.2f, r * 0.45f, bg);
}

static void wxCloud(GFXcanvas16& g, int cx, int cy, int r, uint16_t c) {
    g.fillCircle(cx - r * 0.38f, cy + r * 0.08f, r * 0.34f, c);
    g.fillCircle(cx + r * 0.02f, cy - r * 0.16f, r * 0.46f, c);
    g.fillCircle(cx + r * 0.46f, cy + r * 0.1f, r * 0.32f, c);
    g.fillRoundRect(cx - r * 0.72f, cy + r * 0.06f, r * 1.5f, r * 0.38f, r * 0.19f, c);
}

static void drawWeatherIcon(GFXcanvas16& g, int cx, int cy, int r, int code, bool isDay, uint16_t bg) {
    WxKind k = wxKind(code);
    if (k == WX_CLEAR) {
        isDay ? wxSun(g, cx, cy, r) : wxMoon(g, cx, cy, r, bg);
        return;
    }
    if (k == WX_PARTLY) {
        int sx = cx - r * 0.3f, sy = cy - r * 0.3f;
        isDay ? wxSun(g, sx, sy, r * 0.7f) : wxMoon(g, sx, sy, r * 0.75f, bg);
        wxCloud(g, cx + r * 0.15f, cy + r * 0.2f, r * 0.8f, 0xD69A);
        return;
    }
    bool dark = (k == WX_RAIN || k == WX_STORM);
    int ccy = (k == WX_CLOUD) ? cy : cy - r * 0.22f;
    wxCloud(g, cx, ccy, r, dark ? 0x9CF3 : 0xCE59);
    int top = ccy + r * 0.5f;
    if (k == WX_RAIN) {
        for (int i = -1; i <= 1; i++) {
            int x = cx + i * r * 0.4f;
            g.drawLine(x, top, x - r * 0.15f, top + r * 0.38f, 0x3D7F);
            if (r > 16) g.drawLine(x + 1, top, x + 1 - r * 0.15f, top + r * 0.38f, 0x3D7F);
        }
    } else if (k == WX_SNOW) {
        for (int i = -1; i <= 1; i++) {
            int x = cx + i * r * 0.4f, y = top + r * 0.2f + (i & 1) * r * 0.12f;
            int s = max(1, (int)(r * 0.09f));
            g.fillCircle(x, y, s, 0xFFFF);
        }
    } else if (k == WX_FOG) {
        for (int i = 0; i < 2; i++)
            g.fillRoundRect(cx - r * 0.7f, top + i * r * 0.22f, r * 1.4f, max(2, (int)(r * 0.1f)), 1, 0x9CF3);
    } else if (k == WX_STORM) {
        int x = cx, y = top - r * 0.05f;
        g.fillTriangle(x + r * 0.1f, y, x - r * 0.22f, y + r * 0.3f, x + r * 0.02f, y + r * 0.3f, 0xFE40);
        g.fillTriangle(x + r * 0.02f, y + r * 0.22f, x + r * 0.2f, y + r * 0.22f, x - r * 0.12f, y + r * 0.6f, 0xFE40);
    }
}
