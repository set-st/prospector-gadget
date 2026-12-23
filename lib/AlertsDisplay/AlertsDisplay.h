// AlertsDisplay.h - air-raid alerts (map.megainet.art) down to hromada level,
// drawn on the hromada map from include/map_ua.h (tools/genmap.py).
#pragma once

#include <Arduino.h>
#include <Adafruit_GFX.h>
#include "canvas.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include "aatext.h"
#include "log.h"
#include "map_ua.h"
#include "map_zoom.h"

enum AlertLevel : uint8_t { ALERT_NONE = 0, ALERT_YELLOW = 1, ALERT_RED = 2 };

// RGB565
#define C_BLACK   0x0000
#define C_WHITE   0xFFFF
#define C_GRAY    0x8410
#define C_DGRAY   0x3186
#define C_RED     0xE800
#define C_GREEN   0x04A0
#define C_YELLOW  0xFE40
#define C_YELLOW_BG C_YELLOW
#define C_ON_YELLOW 0x18C3     // near-black ink, readable on C_YELLOW (~11:1)
#define C_ON_YELLOW_DIM 0x49E0 // muted dark amber for secondary lines (~7:1)
#define C_BLUE    0x32D3   // (51, 91, 156) like the old header title
#define C_BORDER  0x18E3   // oblast borders and country outline
#define C_NODATA  0x4A49   // Crimea, Sevastopol: not in the feed

#ifdef BOARD_CUSTOM
extern uint16_t gMapRowBuf[512];
#else
extern uint16_t gMapRowBuf[320];
#endif

// Rectangle in map pixels: [x0, x1) x [y0, y1)
struct MapBox {
    int x0, y0, x1, y1;
    MapBox() : x0(0), y0(0), x1(0), y1(0) {}
    MapBox(int ax0, int ay0, int ax1, int ay1) : x0(ax0), y0(ay0), x1(ax1), y1(ay1) {}
    bool empty() const { return x1 <= x0 || y1 <= y0; }
};

class AlertsData {
public:
    uint8_t level[MAP_UA_HROMADAS] = {};   // AlertLevel per hromada
    uint32_t since[MAP_UA_HROMADAS] = {};  // unix time the current level started (0 = unknown)
    bool homeAlarm = false;
    bool valid = false;
    unsigned long updatedAt = 0;
    int lastHttpCode = 0;
    unsigned long retryAfter = 0;           // seconds the server asked us to wait (HTTP 429)
    const char* retryHdr[1] = {"Retry-After"};
    int unmatched = 0;                      // API zones not found on the map
    int home = -1;                          // index of the home hromada
    float homeLat = NAN, homeLon = NAN;     // its centre (from the map pixels)
    int homePx = -1, homePy = -1;           // the same centre in map pixels
    MapBox homeBox;                         // bounds of the home hromada's pixels (empty if none)
    MapBox homeZoomBox;                     // the same bounds in the detailed (zoom) map
    static const int MAX_UNMATCHED = 8;
    String unmatchedNames[MAX_UNMATCHED];   // first few of them, for the web admin

    // Strongest alert level in the home oblast (not just the home hromada).
    uint8_t homeOblastLevel() const {
        if (home < 0) return 0;
        uint8_t o = MAP_UA_HROMADA[home].oblast;
        uint8_t mx = 0;
        for (int i = 0; i < MAP_UA_HROMADAS; i++)
            if (MAP_UA_HROMADA[i].oblast == o && level[i] > mx) mx = level[i];
        return mx;
    }

    // Strongest alert level per raion (used for the default raion-level map).
    void raionLevels(uint8_t* out) const {
        memset(out, 0, MAP_UA_RAION_ROWS);
        for (int i = 0; i < MAP_UA_HROMADAS; i++) {
            uint8_t r = MAP_UA_HROMADA[i].raion;
            if (r < MAP_UA_RAION_ROWS && level[i] > out[r]) out[r] = level[i];
        }
    }

    // Home hromada by oblast code + name (e.g. "UA-32", "Феодосіївська")
    // Bounds of hromada hi's fill in the detailed (zoom) map; empty if it has no pixels there.
    static MapBox zoomBoundsOf(int hi) {
        MapBox b{MAP_Z_W, MAP_Z_H, 0, 0};
        bool any = false;
        for (int y = 0; y < MAP_Z_H; y++) {
            const uint8_t* t = MAP_Z_RLE + 3 * MAP_Z_ROW[y];
            int x = 0;
            while (x < MAP_Z_W) {
                uint16_t v = t[0] | (t[1] << 8);
                int n = t[2];
                t += 3;
                if (n > 0 && v && (v & 0x0FFF) - 1 == hi && !(v & 0x8000)) {
                    b.x0 = min(b.x0, x); b.x1 = max(b.x1, x + n);
                    b.y0 = min(b.y0, y); b.y1 = max(b.y1, y + 1);
                    any = true;
                }
                x += n;
            }
        }
        return any ? b : MapBox();
    }

    void setHome(const char* oblastCode, const char* name) {
        int o = oblastIndex(oblastCode);
        home = -1;
        for (int i = 0; i < MAP_UA_HROMADAS; i++)
            if (MAP_UA_HROMADA[i].oblast == o && !strcmp(MAP_UA_HROMADA[i].name, name)) home = i;
        homeLat = homeLon = NAN;
        homePx = homePy = -1;
        homeBox = MapBox();
        homeZoomBox = MapBox();
        if (home >= 0) {
            homeZoomBox = zoomBoundsOf(home);
        }
        if (home >= 0) {                    // centroid of its map pixels -> lat/lon, and their bounds
            double sx = 0, sy = 0;
            long n = 0, p = 0;
            MapBox box{MAP_UA_W, MAP_UA_H, 0, 0};
            for (int i = 0; i < MAP_UA_RLE_LEN; i += 3) {
                uint16_t v = MAP_UA_RLE[i] | (MAP_UA_RLE[i + 1] << 8);
                int len = MAP_UA_RLE[i + 2];
                if (v && (v & 0x0FFF) - 1 == home)
                    for (int k = 0; k < len; k++) {
                        int px = (p + k) % MAP_UA_W, py = (p + k) / MAP_UA_W;
                        sx += px; sy += py; n++;
                        box.x0 = min(box.x0, px); box.y0 = min(box.y0, py);
                        box.x1 = max(box.x1, px + 1); box.y1 = max(box.y1, py + 1);
                    }
                p += len;
            }
            if (n) {
                homeBox = box;
                homePx = lround(sx / n);
                homePy = lround(sy / n);
                homeLon = MAP_UA_LON0 + (sx / n + 0.5) / MAP_UA_PX_LON;
                homeLat = MAP_UA_LAT1 - (sy / n + 0.5) / MAP_UA_PX_LAT;
            }
        }
        logf("[Alerts] home hromada %s %s: %s\n", oblastCode, name, home >= 0 ? "found" : "NOT FOUND");
        homeAlarm = home >= 0 && level[home] == ALERT_RED;
    }

    bool fetch(const char* url, const char* apiKey = "") {
        WiFiClientSecure tls;
        tls.setInsecure();                  // the old ESPHome config had verify_ssl: false
        tls.setTimeout(15);
        WiFiClient plain;
        bool https = !strncmp(url, "https:", 6);
        HTTPClient http;
        http.useHTTP10(true);               // no chunked encoding -> plain stream
        http.setTimeout(15000);
        if (!(https ? http.begin(tls, url) : http.begin(plain, url))) {
            lastHttpCode = -1;
            return false;
        }
        if (apiKey && *apiKey) http.addHeader("X-API-Key", apiKey);
        http.collectHeaders(retryHdr, 1);
        lastHttpCode = http.GET();
        retryAfter = lastHttpCode == 429 ? (unsigned long)atol(http.header("Retry-After").c_str()) : 0;
        if (lastHttpCode != HTTP_CODE_OK) {
            http.end();
            return false;
        }

        // ~140 KB response -> keep only what we need
        JsonDocument filter;
        JsonObject r = filter["regions"]["*"].to<JsonObject>();
        r["alert"] = true;
        r["alert_level"] = true;
        r["level_started_ts"] = true;
        JsonObject p = r["partial"][0].to<JsonObject>();
        p["name"] = true;
        p["region_type"] = true;
        p["alert_level"] = true;
        p["level_started_ts"] = true;

        JsonDocument doc;
        DeserializationError err = deserializeJson(
            doc, http.getStream(), DeserializationOption::Filter(filter));
        http.end();
        if (err) {
            logf("[Alerts] JSON error: %s\n", err.c_str());
            return false;
        }
        JsonObject regions = doc["regions"];
        if (regions.isNull()) return false;

        memset(level, 0, sizeof(level));
        memset(since, 0, sizeof(since));
        unmatched = 0;
        for (JsonPair kv : regions) {
            int o = oblastIndex(kv.key().c_str());
            if (o < 0) continue;
            JsonObject reg = kv.value();
            uint8_t lv = parseLevel(reg["alert_level"] | "none");
            JsonArray parts = reg["partial"];
            // whole oblast: official alert, or a level with no partial zones
            curTs = reg["level_started_ts"] | 0;
            if ((reg["alert"] | false) || (lv && parts.size() == 0))
                markOblast(o, lv ? lv : ALERT_RED);
            for (JsonObject part : parts) {
                curTs = part["level_started_ts"] | 0;
                if (!markZone(o, part["region_type"] | "", part["name"] | "",
                              parseLevel(part["alert_level"] | "none"))) {
                    const char* nm = part["name"] | "";
                    if (unmatched < MAX_UNMATCHED) unmatchedNames[unmatched] = String(kv.key().c_str()) + " " + nm;
                    unmatched++;
                    logf("[Alerts] not on map: %s %s\n", kv.key().c_str(), nm);
                }
            }
        }
        homeAlarm = home >= 0 && level[home] == ALERT_RED;
        valid = true;
        updatedAt = millis();
        return true;
    }

    // Map with its top-left corner at (x0, y0)
    // sel = hromada to highlight (tapped), -1 = none
    // homeColor: fill of the home hromada; blink = show its alert colour instead (alternate each second)
    // clip (CYD/custom only): repaint just that map rectangle instead of the whole map, so a
    // blink tick changes the home hromada's pixels and nothing else on the glass.
    void drawMap(Canvas& g, int x0, int y0, int sel = -1, uint16_t homeColor = C_BLUE,
                 bool blink = false, bool showHromadas = false, const MapBox* clip = nullptr) const {
        static const uint16_t fill[3] = {C_GREEN, C_YELLOW, C_RED};
        static const uint16_t line[3] = {0x0320, 0xB4A0, 0x9800};   // raion borders, darker
        int noData1 = oblastIndex("UA-40"), noData2 = oblastIndex("UA-43");
        uint8_t rlv[MAP_UA_RAION_ROWS];
        raionLevels(rlv);
#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
        // CYD/custom direct: stage each map row in a small RAM buffer and push one row bitmap.
        // (10k individual drawFastHLine calls took ~300 ms and were visibly slow.)
        uint16_t* row = gMapRowBuf;
        int x = 0, y = 0, curY = -1;
        auto flushRow = [&](int yy) {
            if (yy < 0 || yy >= MAP_UA_H) return;
            if (clip && (yy < clip->y0 || yy >= clip->y1)) return;
            int cx0 = clip ? clip->x0 : 0;
            int cw = clip ? clip->x1 - clip->x0 : MAP_UA_W;
            blitRGB(g, x0 + cx0, y0 + yy, row + cx0, cw, 1);
        };
        for (int i = 0; i < MAP_UA_RLE_LEN; i += 3) {
            uint16_t v = MAP_UA_RLE[i] | (MAP_UA_RLE[i + 1] << 8);
            int n = MAP_UA_RLE[i + 2];
            uint16_t c = 0;
            if (v) {
                int hi = (v & 0x0FFF) - 1;
                int ob = MAP_UA_HROMADA[hi].oblast;
                uint8_t lv = showHromadas ? level[hi] : rlv[MAP_UA_HROMADA[hi].raion];
                bool nd = (ob == noData1 || ob == noData2);
                if (v & 0x8000) c = C_BORDER;
                else if (v & 0x4000) c = nd ? 0x31A6 : line[lv];
                else c = nd ? C_NODATA : fill[lv];
                if (hi == home && !(v & 0x8000))
                    c = (blink && level[hi]) ? fill[level[hi]] : homeColor;
                if (hi == sel && !(v & 0x8000)) c = 0xFFFF;
            }
            while (n > 0) {
                int seg = min(n, MAP_UA_W - x);
                if (y != curY) {
                    if (curY >= 0) flushRow(curY);
                    for (int k = 0; k < MAP_UA_W; k++) row[k] = C_BLACK;
                    curY = y;
                }
                if (v) for (int k = 0; k < seg; k++) row[x + k] = c;
                x += seg;
                n -= seg;
                if (x == MAP_UA_W) { x = 0; y++; }
            }
        }
        flushRow(curY);
#else
        (void)clip;                         // the clip is only used by the CYD/custom direct path
        uint16_t* buf = frameBuffer(g);
        int cw = g.width(), ch = g.height();
        int x = 0, y = 0;
        for (int i = 0; i < MAP_UA_RLE_LEN; i += 3) {
            uint16_t v = MAP_UA_RLE[i] | (MAP_UA_RLE[i + 1] << 8);
            int n = MAP_UA_RLE[i + 2];
            uint16_t c = 0;
            if (v) {
                int hi = (v & 0x0FFF) - 1;
                int ob = MAP_UA_HROMADA[hi].oblast;
                uint8_t lv = showHromadas ? level[hi] : rlv[MAP_UA_HROMADA[hi].raion];
                bool nd = (ob == noData1 || ob == noData2);
                if (v & 0x8000) c = C_BORDER;
                else if (v & 0x4000) c = nd ? 0x31A6 : line[lv];
                else c = nd ? C_NODATA : fill[lv];
                if (hi == home && !(v & 0x8000))
                    c = (blink && level[hi]) ? fill[level[hi]] : homeColor;
                if (hi == sel && !(v & 0x8000)) c = 0xFFFF;
            }
            while (n > 0) {
                int seg = min(n, MAP_UA_W - x);              // stay within one map row
                if (v) {
                    int py = y0 + y;
                    int xa = max(x0 + x, 0), xb = min(x0 + x + seg, cw);
                    if (py >= 0 && py < ch && xb > xa) fillRun(g, buf, cw, xa, py, xb - xa, c);
                }
                x += seg;
                n -= seg;
                if (x == MAP_UA_W) { x = 0; y++; }
            }
        }
#endif
        // the home hromada is only a few pixels here: mark its centre
        if (homePx >= 0) {
            uint16_t mc = (blink && home >= 0 && level[home]) ? fill[level[home]] : homeColor;
            g.fillCircle(x0 + homePx, y0 + homePy, 5, C_BLACK);
            g.fillCircle(x0 + homePx, y0 + homePy, 3, mc);
        }
    }

    // Scaled map for narrow screens (e.g. CYD portrait 240x160 from the 252x168 raster).
    // Only used for the unzoomed map: touch on that view only zooms the whole country.
    void drawMapFit(Canvas& g, int x0, int y0, int tw, int th, int sel = -1,
                    uint16_t homeColor = C_BLUE, bool blink = false, bool showHromadas = false) const {
        if (tw <= 0 || th <= 0) return;
        static const uint16_t fill[3] = {C_GREEN, C_YELLOW, C_RED};
        static const uint16_t line[3] = {0x0320, 0xB4A0, 0x9800};
        int noData1 = oblastIndex("UA-40"), noData2 = oblastIndex("UA-43");
        uint8_t rlv[MAP_UA_RAION_ROWS];
        raionLevels(rlv);
        uint16_t* row = gMapRowBuf;
        int x = 0, y = 0, curTy = -1;
        auto flushRow = [&](int ty) {
            if (ty >= 0 && ty < th) blitRGB(g, x0, y0 + ty, row, tw, 1);
        };
        for (int i = 0; i < MAP_UA_RLE_LEN; i += 3) {
            uint16_t v = MAP_UA_RLE[i] | (MAP_UA_RLE[i + 1] << 8);
            int n = MAP_UA_RLE[i + 2];
            uint16_t c = 0;
            if (v) {
                int hi = (v & 0x0FFF) - 1;
                int ob = MAP_UA_HROMADA[hi].oblast;
                uint8_t lv = showHromadas ? level[hi] : rlv[MAP_UA_HROMADA[hi].raion];
                bool nd = (ob == noData1 || ob == noData2);
                if (v & 0x8000) c = C_BORDER;
                else if (v & 0x4000) c = nd ? 0x31A6 : line[lv];
                else c = nd ? C_NODATA : fill[lv];
                if (hi == home && !(v & 0x8000))
                    c = (blink && level[hi]) ? fill[level[hi]] : homeColor;
                if (hi == sel && !(v & 0x8000)) c = 0xFFFF;
            }
            while (n > 0) {
                int seg = min(n, MAP_UA_W - x);
                int ty = y * th / MAP_UA_H;
                if (ty != curTy) {
                    if (curTy >= 0) flushRow(curTy);
                    for (int k = 0; k < tw; k++) row[k] = C_BLACK;
                    curTy = ty;
                }
                if (v) {
                    int tx0 = x * tw / MAP_UA_W;
                    int tx1 = (x + seg) * tw / MAP_UA_W;
                    if (tx1 <= tx0) tx1 = tx0 + 1;
                    tx1 = min(tx1, tw);
                    for (int k = tx0; k < tx1; k++) row[k] = c;
                }
                x += seg;
                n -= seg;
                if (x == MAP_UA_W) { x = 0; y++; }
            }
        }
        flushRow(curTy);
        if (homePx >= 0) {
            uint16_t mc = (blink && home >= 0 && level[home]) ? fill[level[home]] : homeColor;
            int hx = x0 + homePx * tw / MAP_UA_W;
            int hy = y0 + homePy * th / MAP_UA_H;
            g.fillCircle(hx, hy, 5, C_BLACK);
            g.fillCircle(hx, hy, 3, mc);
        }
    }

    // Legend centred on cx, baseline y
    void drawLegend(Canvas& g, int cx, int y) const {
        struct { uint16_t c; const char* t; } items[] = {
            {C_GREEN, "Спокій"}, {C_YELLOW, "Загроза"}, {C_RED, "Тривога"}};
        const int gap = 14, box = 9;
        int total = 0;
        for (auto& it : items) total += box + 5 + aaWidth(roboto_14, it.t) + gap;
        int x = cx - (total - gap) / 2;
        for (auto& it : items) {
            g.fillRect(x, y - box, box, box, it.c);
            x = aaText(g, it.t, x + box + 5, y, roboto_14, C_WHITE) + gap;
        }
    }

    // ---- zoomed view: detailed map (map_zoom.h) around the home hromada, filling the canvas ----
    int zoomX0 = 0, zoomY0 = 0;              // top-left of the window in detailed-map pixels

    static uint16_t shade(uint16_t c, int k256) {   // darken an RGB565 colour
        int r = (c >> 11) * k256 >> 8, g = ((c >> 5) & 63) * k256 >> 8, b = (c & 31) * k256 >> 8;
        return (r << 11) | (g << 5) | b;
    }

    // clip (CYD/custom only): in detailed-map pixels; only that part of the window is repainted.
    void drawZoom(Canvas& g, int sel, uint16_t homeColor, bool blink, bool showHromadas = false,
                  const MapBox* clip = nullptr) {
        static const uint16_t fill[3] = {C_GREEN, C_YELLOW, C_RED};
        uint8_t rlv[MAP_UA_RAION_ROWS];
        raionLevels(rlv);
        const int cw = g.width(), ch = g.height();
        int cx = homePx >= 0 ? homePx * MAP_Z_SCALE + MAP_Z_SCALE / 2 : MAP_Z_W / 2;
        int cy = homePy >= 0 ? homePy * MAP_Z_SCALE + MAP_Z_SCALE / 2 : MAP_Z_H / 2;
        zoomX0 = constrain(cx - cw / 2, 0, MAP_Z_W - cw);
        zoomY0 = constrain(cy - ch / 2, 0, MAP_Z_H - ch);
        int noData1 = oblastIndex("UA-40"), noData2 = oblastIndex("UA-43");
#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
        uint16_t* row = gMapRowBuf;
        // window rows and columns that the clip covers (all of them without a clip)
        int sy0 = 0, sy1 = ch, sx0 = 0, sx1 = cw;
        if (clip) {
            sy0 = max(0, clip->y0 - zoomY0);
            sy1 = min(ch, clip->y1 - zoomY0);
            sx0 = max(0, clip->x0 - zoomX0);
            sx1 = min(cw, clip->x1 - zoomX0);
            if (sy0 >= sy1 || sx0 >= sx1) return;
        }
        for (int sy = sy0; sy < sy1; sy++) {
            for (int k = 0; k < cw; k++) row[k] = C_BLACK;
            const uint8_t* t = MAP_Z_RLE + 3 * MAP_Z_ROW[zoomY0 + sy];
            int x = 0, x1 = zoomX0 + cw;
            while (x < x1) {
                uint16_t v = t[0] | (t[1] << 8);
                int n = t[2];
                t += 3;
                int a = max(x, zoomX0), b = min(x + n, x1);
                x += n;
                if (a >= b || !v) continue;
                int hi = (v & 0x0FFF) - 1;
                int ob = MAP_UA_HROMADA[hi].oblast;
                uint8_t lv = showHromadas ? level[hi] : rlv[MAP_UA_HROMADA[hi].raion];
                uint16_t c = (ob == noData1 || ob == noData2) ? C_NODATA : fill[lv];
                if (hi == home) c = (blink && level[hi]) ? fill[level[hi]] : homeColor;
                if (hi == sel) c = ((c >> 1) & 0x7BEF) + 0x7BEF;
                if (v & 0x8000) c = C_BLACK;
                else if (v & 0x4000) c = shade(c, 110);
                else if (showHromadas && (v & 0x2000)) c = shade(c, 175);
                for (int k = a - zoomX0; k < b - zoomX0; k++) row[k] = c;
            }
            blitRGB(g, sx0, sy, row + sx0, sx1 - sx0, 1);
        }
        return;
#else
        (void)clip;                         // the clip is only used by the CYD/custom direct path
        uint16_t* buf = frameBuffer(g);
        for (int sy = 0; sy < ch; sy++) {
            const uint8_t* t = MAP_Z_RLE + 3 * MAP_Z_ROW[zoomY0 + sy];
            int x = 0, x1 = zoomX0 + cw;
            while (x < x1) {
                uint16_t v = t[0] | (t[1] << 8);
                int n = t[2];
                t += 3;
                int a = max(x, zoomX0), b = min(x + n, x1);
                x += n;
                if (a >= b || !v) continue;
                int hi = (v & 0x0FFF) - 1;
                int ob = MAP_UA_HROMADA[hi].oblast;
                uint8_t lv = showHromadas ? level[hi] : rlv[MAP_UA_HROMADA[hi].raion];
                uint16_t c = (ob == noData1 || ob == noData2) ? C_NODATA : fill[lv];
                if (hi == home) c = (blink && level[hi]) ? fill[level[hi]] : homeColor;
                if (hi == sel) c = ((c >> 1) & 0x7BEF) + 0x7BEF;               // tapped: half way to white
                if (v & 0x8000) c = C_BLACK;                                    // oblast border
                else if (v & 0x4000) c = shade(c, 110);                         // raion border
                else if (showHromadas && (v & 0x2000)) c = shade(c, 175);       // hromada border
                fillRun(g, buf, cw, a - zoomX0, sy, b - a, c);
            }
        }
#endif
    }

    // Hromada under canvas point (x, y) of the zoomed view, -1 if none
    int hromadaAtZoom(int x, int y) const {
        int zx = zoomX0 + x, zy = zoomY0 + y;
        if (zx < 0 || zy < 0 || zx >= MAP_Z_W || zy >= MAP_Z_H) return -1;
        const uint8_t* t = MAP_Z_RLE + 3 * MAP_Z_ROW[zy];
        for (int p = 0;; t += 3) {
            p += t[2];
            if (p > zx) {
                uint16_t v = t[0] | (t[1] << 8);
                return v ? (v & 0x0FFF) - 1 : -1;
            }
        }
    }

    // Hromada under map pixel (x, y), -1 if none
    static int hromadaAt(int x, int y) {
        if (x < 0 || y < 0 || x >= MAP_UA_W || y >= MAP_UA_H) return -1;
        long target = (long)y * MAP_UA_W + x, p = 0;
        for (int i = 0; i < MAP_UA_RLE_LEN; i += 3) {
            p += MAP_UA_RLE[i + 2];
            if (p > target) {
                uint16_t v = MAP_UA_RLE[i] | (MAP_UA_RLE[i + 1] << 8);
                return v ? (v & 0x0FFF) - 1 : -1;
            }
        }
        return -1;
    }

    static const char* oblastName(int o) {
        static const char* const codes[] = {"UA-05", "UA-07", "UA-09", "UA-12", "UA-14", "UA-18", "UA-21",
            "UA-23", "UA-26", "UA-30", "UA-32", "UA-35", "UA-40", "UA-43", "UA-46", "UA-48", "UA-51", "UA-53",
            "UA-56", "UA-59", "UA-61", "UA-63", "UA-65", "UA-68", "UA-71", "UA-74", "UA-77"};
        static const char* const names[] = {"Вінницька обл.", "Волинська обл.", "Луганська обл.",
            "Дніпропетровська обл.", "Донецька обл.", "Житомирська обл.", "Закарпатська обл.",
            "Запорізька обл.", "Івано-Франківська обл.", "м. Київ", "Київська обл.", "Кіровоградська обл.",
            "м. Севастополь", "АР Крим", "Львівська обл.", "Миколаївська обл.", "Одеська обл.",
            "Полтавська обл.", "Рівненська обл.", "Сумська обл.", "Тернопільська обл.", "Харківська обл.",
            "Херсонська обл.", "Хмельницька обл.", "Черкаська обл.", "Чернівецька обл.", "Чернігівська обл."};
        if (o < 0 || o >= MAP_UA_OBLASTS) return "";
        for (int i = 0; i < 27; i++)
            if (!strcmp(codes[i], MAP_UA_OBLAST_CODES[o])) return names[i];
        return MAP_UA_OBLAST_CODES[o];
    }

    static int oblastIndex(const char* code) {
        for (int i = 0; i < MAP_UA_OBLASTS; i++)
            if (!strcmp(MAP_UA_OBLAST_CODES[i], code)) return i;
        return -1;
    }

private:
    static uint8_t parseLevel(const char* s) {
        return !strcmp(s, "red") ? ALERT_RED : !strcmp(s, "yellow") ? ALERT_YELLOW : ALERT_NONE;
    }

    uint32_t curTs = 0;   // start time of the zone being marked

    void mark(int i, uint8_t lv) {
        if (lv > level[i]) { level[i] = lv; since[i] = curTs; }
        else if (lv && lv == level[i] && curTs && (!since[i] || curTs < since[i])) since[i] = curTs;
    }

    void markOblast(int o, uint8_t lv) {
        for (int i = 0; i < MAP_UA_HROMADAS; i++)
            if (MAP_UA_HROMADA[i].oblast == o) mark(i, lv);
    }

    // Strip apostrophes (', ’, ʼ) like tools/genmap.py norm()
    static void normalize(const char* src, char* dst, size_t size) {
        size_t n = 0;
        while (*src && n + 1 < size) {
            if (*src == '\'') { src++; continue; }
            if ((uint8_t)src[0] == 0xE2 && (uint8_t)src[1] == 0x80 && (uint8_t)src[2] == 0x99) { src += 3; continue; }
            if ((uint8_t)src[0] == 0xCA && (uint8_t)src[1] == 0xBC) { src += 2; continue; }
            dst[n++] = *src++;
        }
        dst[n] = 0;
    }

    static void stripSuffix(char* s, const char* suffix) {
        size_t a = strlen(s), b = strlen(suffix);
        if (a >= b && !strcmp(s + a - b, suffix)) s[a - b] = 0;
    }

    // One API zone (District / Community / State) -> hromadas. Same rules as genmap.py zone_key().
    bool markZone(int o, const char* type, const char* name, uint8_t lv) {
        char buf[160];
        normalize(name, buf, sizeof(buf));
        bool hit = false;
        if (!strcmp(type, "District")) {
            stripSuffix(buf, " район");
            for (int r = 0; r < MAP_UA_RAION_ROWS; r++) {
                if (MAP_UA_RAION[r].oblast != o || strcmp(MAP_UA_RAION[r].name, buf)) continue;
                uint8_t raion = MAP_UA_RAION[r].raion;
                for (int i = 0; i < MAP_UA_HROMADAS; i++)
                    if (MAP_UA_HROMADA[i].raion == raion) { mark(i, lv); hit = true; }
            }
            return hit;
        }
        char* t = strstr(buf, " та ");            // "м. Харків та Харківська територіальна громада"
        char* n = t ? t + strlen(" та ") : buf;
        stripSuffix(n, " територіальна громада");
        for (int i = 0; i < MAP_UA_HROMADAS; i++)
            if (MAP_UA_HROMADA[i].oblast == o && !strcmp(MAP_UA_HROMADA[i].name, n)) { mark(i, lv); hit = true; }
        return hit;
    }
};
