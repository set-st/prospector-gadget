// canvas.h - what the drawing code draws into.
// S2 (with a frame buffer): GFXcanvas16, pushed to the panel as one bitmap.
// CYD (no frame buffer fits): the panel itself, row runs go out with drawFastHLine.
// Prospector Custom: runtime panel (ILI9341/ILI9488) or a PSRAM-backed canvas if PSRAM is found.
#pragma once
#include <Adafruit_GFX.h>

#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
using Canvas = Adafruit_GFX;     // base class; panel and buffered canvas both derive from it
extern bool gPreviewCapture;     // true while rendering into the admin preview buffer
void blitRGB(Canvas& c, int x, int y, uint16_t* row, int w, int h = 1);
#ifdef BOARD_CUSTOM
extern uint16_t* gCustomBuffer;  // non-null when the PSRAM frame buffer is active
extern bool customBuffered;
#endif
#else
using Canvas = GFXcanvas16;
inline void blitRGB(Canvas& c, int x, int y, uint16_t* row, int w, int h = 1) {
    c.drawRGBBitmap(x, y, row, w, h);
}
#endif

// Pixel buffer of a frame-buffer canvas; nullptr when drawing goes straight to the panel.
inline uint16_t* frameBuffer(Canvas& c) {
#if defined(BOARD_CUSTOM)
    (void)c;
    return gCustomBuffer;
#elif defined(BOARD_CYD)
    (void)c;
    return nullptr;
#else
    return c.getBuffer();
#endif
}

// Horizontal run of one colour starting at (x, y).
inline void fillRun(Canvas& c, uint16_t* buf, int rowWidth, int x, int y, int len, uint16_t color) {
#if defined(BOARD_CUSTOM)
    if (gCustomBuffer) {
        uint16_t* p = gCustomBuffer + y * rowWidth + x;
        for (int i = 0; i < len; i++) p[i] = color;
    } else {
        (void)buf;
        (void)rowWidth;
        c.drawFastHLine(x, y, len, color);
    }
#elif defined(BOARD_CYD)
    (void)buf;
    (void)rowWidth;
    c.drawFastHLine(x, y, len, color);
#else
    uint16_t* p = buf + y * rowWidth + x;
    for (int i = 0; i < len; i++) p[i] = color;
#endif
}
