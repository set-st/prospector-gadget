// aatext.h - anti-aliased UTF-8 text on a GFXcanvas16 (fonts from tools/genfont.py)
#pragma once

#include <Adafruit_GFX.h>
#include "fonts_aa.h"

enum Align { LEFT, CENTER, RIGHT };

// Next code point from a UTF-8 string (advances p). Returns 0 at end.
inline uint32_t utf8Next(const char*& p) {
    uint8_t c = *p;
    if (!c) return 0;
    p++;
    if (c < 0x80) return c;
    int extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : 1;
    uint32_t cp = c & (0x3F >> extra);
    while (extra-- && (*p & 0xC0) == 0x80) cp = (cp << 6) | (*p++ & 0x3F);
    return cp;
}

inline const AAGlyph* aaGlyph(const AAFont& f, uint32_t cp) {
    int lo = 0, hi = f.count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint16_t c = f.glyphs[mid].cp;
        if (c == cp) return &f.glyphs[mid];
        if (c < cp) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}

inline int aaWidth(const AAFont& f, const char* s) {
    int w = 0;
    while (uint32_t cp = utf8Next(s)) {
        const AAGlyph* g = aaGlyph(f, cp);
        w += g ? g->adv : f.lineHeight / 3;
    }
    return w;
}

inline uint16_t blend565(uint16_t fg, uint16_t bg, uint8_t a /*0..15*/) {
    if (a >= 15) return fg;
    if (a == 0) return bg;
    uint8_t ia = 15 - a;
    uint16_t r = (((fg >> 11) & 0x1F) * a + ((bg >> 11) & 0x1F) * ia) / 15;
    uint16_t g = (((fg >> 5) & 0x3F) * a + ((bg >> 5) & 0x3F) * ia) / 15;
    uint16_t b = ((fg & 0x1F) * a + (bg & 0x1F) * ia) / 15;
    return (r << 11) | (g << 5) | b;
}

// Blends the glyphs of s (baseline at y) into buf, which holds the screen rectangle (bx, by, bw, bh).
// Pixels outside that rectangle are clipped. Returns the x after the last glyph.
inline int aaTextInto(uint16_t* buf, int bx, int by, int bw, int bh, const char* s, int x, int y,
                      const AAFont& f, uint16_t color, Align align) {
    if (align != LEFT) {
        int w = aaWidth(f, s);
        x -= (align == CENTER) ? w / 2 : w;
    }
    while (uint32_t cp = utf8Next(s)) {
        const AAGlyph* g = aaGlyph(f, cp);
        if (!g) { x += f.lineHeight / 3; continue; }
        const uint8_t* bits = f.bits + g->off;
        for (int j = 0; j < g->h; j++) {
            int py = y + g->yo + j - by;
            if (py < 0 || py >= bh) continue;
            for (int i = 0; i < g->w; i++) {
                int px = x + g->xo + i - bx;
                if (px < 0 || px >= bw) continue;
                int idx = j * g->w + i;
                uint8_t a = (idx & 1) ? (bits[idx >> 1] & 0x0F) : (bits[idx >> 1] >> 4);
                if (!a) continue;
                uint16_t& d = buf[py * bw + px];
                d = blend565(color, d, a);
            }
        }
        x += g->adv;
    }
    return x;
}

// Draws text with its baseline at y on a frame buffer canvas. Returns the x after the last glyph.
inline int aaText(GFXcanvas16& c, const char* s, int x, int y, const AAFont& f,
                  uint16_t color, Align align = LEFT) {
    return aaTextInto(c.getBuffer(), 0, 0, c.width(), c.height(), s, x, y, f, color, align);
}

inline int aaText(GFXcanvas16& c, const String& s, int x, int y, const AAFont& f,
                  uint16_t color, Align align = LEFT) {
    return aaText(c, s.c_str(), x, y, f, color, align);
}

// Background the direct path blends against: text() erases its box with this colour first.
static uint16_t aaBackground = 0x0000;

// Direct drawing (no buffer to read back): each glyph pixel is blended with aaBackground by its coverage.
inline int aaText(Adafruit_GFX& c, const char* s, int x, int y, const AAFont& f,
                  uint16_t color, Align align = LEFT) {
    if (align != LEFT) {
        int w = aaWidth(f, s);
        x -= (align == CENTER) ? w / 2 : w;
    }
    while (uint32_t cp = utf8Next(s)) {
        const AAGlyph* g = aaGlyph(f, cp);
        if (!g) { x += f.lineHeight / 3; continue; }
        const uint8_t* bits = f.bits + g->off;
        for (int j = 0; j < g->h; j++) {
            for (int i = 0; i < g->w; i++) {
                int idx = j * g->w + i;
                uint8_t a = (idx & 1) ? (bits[idx >> 1] & 0x0F) : (bits[idx >> 1] >> 4);
                if (a) c.drawPixel(x + g->xo + i, y + g->yo + j, blend565(color, aaBackground, a));
            }
        }
        x += g->adv;
    }
    return x;
}

inline int aaText(Adafruit_GFX& c, const String& s, int x, int y, const AAFont& f,
                  uint16_t color, Align align = LEFT) {
    return aaText(c, s.c_str(), x, y, f, color, align);
}
