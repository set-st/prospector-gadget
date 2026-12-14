// canvas.h - what the drawing code draws into.
// S2 (with a frame buffer): GFXcanvas16, pushed to the panel as one bitmap.
// CYD (no frame buffer fits): the panel itself, row runs go out with drawFastHLine.
#pragma once
#include <Adafruit_GFX.h>

#ifdef BOARD_CYD
extern bool gPreviewCapture;     // true while rendering into the CYD admin preview buffer
using Canvas = Adafruit_GFX;     // base class; real panel is Adafruit_SPITFT underneath
void blitRGB(Canvas& c, int x, int y, uint16_t* row, int w, int h = 1);
#else
using Canvas = GFXcanvas16;
inline void blitRGB(Canvas& c, int x, int y, uint16_t* row, int w, int h = 1) {
    c.drawRGBBitmap(x, y, row, w, h);
}
#endif

// Pixel buffer of a frame-buffer canvas; nullptr when drawing goes straight to the panel.
inline uint16_t* frameBuffer(Canvas& c) {
#ifdef BOARD_CYD
    (void)c;
    return nullptr;
#else
    return c.getBuffer();
#endif
}

// Horizontal run of one colour starting at (x, y).
inline void fillRun(Canvas& c, uint16_t* buf, int rowWidth, int x, int y, int len, uint16_t color) {
#ifdef BOARD_CYD
    (void)buf;
    (void)rowWidth;
    c.drawFastHLine(x, y, len, color);
#else
    uint16_t* p = buf + y * rowWidth + x;
    for (int i = 0; i < len; i++) p[i] = color;
#endif
}
