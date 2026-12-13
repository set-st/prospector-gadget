// Weather.h - current weather and 4-day forecast from the airmon weather cache (compact format),
// the list of cached points for the web admin, and the weather icons.
#pragma once

#include <Arduino.h>
#include <Adafruit_GFX.h>
#include "canvas.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClient.h>
#include <time.h>
#include "aatext.h"
#include "config.h"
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

// Data of one point as sent by airmon /api/weather/compact:
// {"p":id,"n":name,"a":age,"t":temp,"fl":feels,"h":humidity,"w":wind,"c":code,"d":is_day,
//  "f":[[date,code,tmax,tmin,pop], ...4 days]}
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
    static const int HOURS = 6;   // every second hour of the next 12
    struct { int hour, code, pop; float temp; bool day; } hours[HOURS] = {};
    char sunrise[6] = "--:--", sunset[6] = "--:--";
    String name;                  // point name on airmon, empty for unnamed points
    int point = 0;                // point the data belongs to (0 = airmon's home point)

    // pointId > 0: that cached point. pointId 0: the given home coordinates (NaN = no home set).
    // The key goes out as X-Api-Key when set.
    bool fetch(const String& base, int pointId, float homeLat, float homeLon, const char* key) {
        String url = base;
        if (pointId > 0) {
            url += "/api/weather/compact?point=" + String(pointId);
        } else {
            if (isnan(homeLat) || isnan(homeLon)) {
                lastHttpCode = 0;
                return false;
            }
            url += "/api/weather/compact?lat=" + String(homeLat, 4) + "&lon=" + String(homeLon, 4);
        }
        WiFiClient client;
        HTTPClient http;
        http.useHTTP10(true);
        http.setTimeout(10000);
        if (!http.begin(client, url)) return false;
        if (key && *key) http.addHeader("X-Api-Key", key);
        lastHttpCode = http.GET();
        if (lastHttpCode != HTTP_CODE_OK) {
            http.end();
            return false;
        }
        JsonDocument doc;   // ~250 bytes response
        DeserializationError err = deserializeJson(doc, http.getStream());
        http.end();
        if (err) {
            logf("[Weather] JSON error: %s\n", err.c_str());
            return false;
        }
        if (!doc["f"].is<JsonArray>()) return false;
        temp = doc["t"] | NAN;
        feels = doc["fl"] | NAN;
        wind = doc["w"] | NAN;
        humidity = doc["h"] | 0;
        code = doc["c"] | -1;
        day = (doc["d"] | 1) != 0;
        name = doc["n"] | "";
        int i = 0;
        for (JsonArray row : doc["f"].as<JsonArray>()) {
            if (i >= DAYS) break;
            days[i].code = row[1] | -1;
            days[i].tmax = row[2] | NAN;
            days[i].tmin = row[3] | NAN;
            days[i].pop = row[4] | -1;
            i++;
        }
        strlcpy(sunrise, doc["sr"] | "--:--", sizeof(sunrise));
        strlcpy(sunset, doc["ss"] | "--:--", sizeof(sunset));
        int hourIndex = 0;
        for (JsonArray row : doc["hh"].as<JsonArray>()) {
            if (hourIndex >= HOURS) break;
            hours[hourIndex].hour = row[0] | -1;
            hours[hourIndex].code = row[1] | -1;
            hours[hourIndex].temp = row[2] | NAN;
            hours[hourIndex].pop = row[3] | -1;
            hours[hourIndex].day = (row[4] | 1) != 0;
            hourIndex++;
        }
        point = pointId;
        valid = true;
        updatedAt = millis();
        return true;
    }
};

// Body of airmon's list of cached points (for the web admin); empty string on failure.
static String fetchWeatherPoints(const String& base, const char* key, int& httpCode) {
    WiFiClient client;
    HTTPClient http;
    http.useHTTP10(true);
    http.setTimeout(10000);
    if (!http.begin(client, base + "/api/v1/weather/points")) return "";
    if (key && *key) http.addHeader("X-Api-Key", key);
    httpCode = http.GET();
    String body = httpCode == HTTP_CODE_OK ? http.getString() : "";
    http.end();
    return body;
}

// "-3°" with no "-0"
static String fmtDeg(float t) {
    if (isnan(t)) return "--°";
    long v = lroundf(t);
    return String(v) + "°";
}

// ---------- vector icons (r = overall radius) ----------
static void wxSun(Canvas& g, int cx, int cy, int r) {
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

static void wxMoon(Canvas& g, int cx, int cy, int r, uint16_t bg) {
    g.fillCircle(cx, cy, r * 0.55f, 0xE71C);
    g.fillCircle(cx + r * 0.3f, cy - r * 0.2f, r * 0.45f, bg);
}

static void wxCloud(Canvas& g, int cx, int cy, int r, uint16_t c) {
    g.fillCircle(cx - r * 0.38f, cy + r * 0.08f, r * 0.34f, c);
    g.fillCircle(cx + r * 0.02f, cy - r * 0.16f, r * 0.46f, c);
    g.fillCircle(cx + r * 0.46f, cy + r * 0.1f, r * 0.32f, c);
    g.fillRoundRect(cx - r * 0.72f, cy + r * 0.06f, r * 1.5f, r * 0.38f, r * 0.19f, c);
}

static void drawWeatherIcon(Canvas& g, int cx, int cy, int r, int code, bool isDay, uint16_t bg) {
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
