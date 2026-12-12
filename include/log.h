// log.h - Serial logging mirrored into a ring buffer for the web "Журнал" tab.
#pragma once
#include <Arduino.h>
#include <time.h>
#include <stdarg.h>

#define LOG_SIZE 8192
static char logRing[LOG_SIZE];
static uint32_t logPos = 0;          // total bytes ever written
static bool logLineStart = true;

static void logPut(const char* s) {
    Serial.print(s);
    for (; *s; s++) {
        if (logLineStart) {
            char ts[16];
            time_t now = time(nullptr);
            if (now > 1700000000) {
                struct tm t;
                localtime_r(&now, &t);
                strftime(ts, sizeof(ts), "%H:%M:%S ", &t);
            } else {
                snprintf(ts, sizeof(ts), "%7.1f ", millis() / 1000.0);
            }
            for (char* p = ts; *p; p++) logRing[logPos++ % LOG_SIZE] = *p;
            logLineStart = false;
        }
        logRing[logPos++ % LOG_SIZE] = *s;
        if (*s == '\n') logLineStart = true;
    }
}

static void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    logPut(buf);
}

static void logln(const char* s) { logPut(s); logPut("\n"); }
static void logln(const String& s) { logln(s.c_str()); }
