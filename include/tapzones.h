// tapzones.h - tap zones: rectangles on the displayed screen, each with one action.
// Coordinates are permille (0..1000) of the displayed width/height, so the same zone
// keeps its place on 320x240, 280x240 and the portrait turns. Pure logic, no Arduino.
#pragma once
#include <stdint.h>

constexpr int TAP_ZONE_MAX = 12;
constexpr int TAP_PERMILLE = 1000;
constexpr uint32_t TAP_ZONES_SHOW_MS = 8000;   // how long the outlines stay on the screen
constexpr int TAP_BRIGHT_STEP = 32;            // backlight change per brightness tap, of 255

enum TapAction : uint8_t {
    TAP_NONE = 0,         // the zone swallows the tap
    TAP_PREV_PAGE,
    TAP_NEXT_PAGE,
    TAP_POWER,            // screen on / off
    TAP_DETAIL,           // the page's own tap: weather detail, map zoom
    TAP_AUTO_ROTATE,      // automatic page rotation on / off
    TAP_BRIGHT_UP,
    TAP_BRIGHT_DOWN,
    TAP_ACTION_COUNT
};

struct TapZone {
    uint16_t x, y, w, h;  // left, top, width, height in permille of the displayed size
    uint8_t action;       // TapAction
};

// Pixel bounds of a zone on a w x h display: [x0, x1) x [y0, y1).
inline void tapZoneBounds(const TapZone& z, int w, int h, int& x0, int& y0, int& x1, int& y1) {
    x0 = (int)((long)z.x * w / TAP_PERMILLE);
    y0 = (int)((long)z.y * h / TAP_PERMILLE);
    x1 = (int)((long)(z.x + z.w) * w / TAP_PERMILLE);
    y1 = (int)((long)(z.y + z.h) * h / TAP_PERMILLE);
}

// Index of the first zone that contains the point, or -1.
inline int tapZoneFind(const TapZone* zones, int count, int x, int y, int w, int h) {
    for (int i = 0; i < count; i++) {
        int x0, y0, x1, y1;
        tapZoneBounds(zones[i], w, h, x0, y0, x1, y1);
        if (x >= x0 && x < x1 && y >= y0 && y < y1) return i;
    }
    return -1;
}

// Brings a zone from untrusted input into range: inside the panel, at least 1 permille, known action.
inline TapZone tapZoneClamp(TapZone z) {
    if (z.x > TAP_PERMILLE - 1) z.x = TAP_PERMILLE - 1;
    if (z.y > TAP_PERMILLE - 1) z.y = TAP_PERMILLE - 1;
    if (z.w < 1) z.w = 1;
    if (z.h < 1) z.h = 1;
    if (z.x + z.w > TAP_PERMILLE) z.w = TAP_PERMILLE - z.x;
    if (z.y + z.h > TAP_PERMILLE) z.h = TAP_PERMILLE - z.y;
    if (z.action >= TAP_ACTION_COUNT) z.action = TAP_NONE;
    return z;
}
