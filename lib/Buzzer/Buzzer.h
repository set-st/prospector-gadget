// Buzzer.h - non-blocking tune player for a passive buzzer on any free GPIO (LEDC PWM).
// Volume = PWM duty (a piezo gets louder up to 50 % duty). An active buzzer only beeps.
#pragma once
#include <Arduino.h>

// LEDC channels 0/1 share a timer (0 = backlight), so the buzzer takes channel 2
#define BUZZER_LEDC_CH 2

struct Note { uint16_t f1, f2, ms; };   // f1 -> f2 sweep; f1 == 0 is a pause

// ---- tunes (names in the same order as in the web admin) ----
static const Note TUNE_SIREN[] = {      // air-raid siren: three rise/fall cycles
    {500, 1400, 1100}, {1400, 500, 1100}, {500, 1400, 1100}, {1400, 500, 1100},
    {500, 1400, 1100}, {1400, 500, 1100}};
static const Note TUNE_BEEPS[] = {
    {1000, 1000, 250}, {0, 0, 150}, {1000, 1000, 250}, {0, 0, 150}, {1000, 1000, 250}, {0, 0, 600},
    {1000, 1000, 250}, {0, 0, 150}, {1000, 1000, 250}, {0, 0, 150}, {1000, 1000, 250}};
static const Note TUNE_BELL[] = {
    {880, 880, 160}, {660, 660, 160}, {880, 880, 160}, {660, 660, 160}, {880, 880, 160}, {660, 660, 160},
    {880, 880, 160}, {660, 660, 160}, {0, 0, 300}, {880, 880, 160}, {660, 660, 160}, {880, 880, 160}, {660, 660, 400}};
static const Note TUNE_CLEAR[] = {      // all clear: C-E-G-C
    {523, 523, 160}, {0, 0, 30}, {659, 659, 160}, {0, 0, 30}, {784, 784, 160}, {0, 0, 30}, {1047, 1047, 450}};
static const Note TUNE_TWO[] = {{784, 784, 220}, {0, 0, 60}, {1047, 1047, 350}};
static const Note TUNE_SHORT[] = {{1000, 1000, 150}};
static const Note TUNE_THREAT[] = {{1200, 1200, 90}, {0, 0, 90}, {1200, 1200, 90}};

struct Tune { const Note* notes; uint8_t n; };
#define TUNE(a) {a, sizeof(a) / sizeof(a[0])}
static const Tune ALARM_TUNES[] = {TUNE(TUNE_SIREN), TUNE(TUNE_BEEPS), TUNE(TUNE_BELL)};
static const Tune CLEAR_TUNES[] = {TUNE(TUNE_CLEAR), TUNE(TUNE_TWO), TUNE(TUNE_SHORT)};
static const Tune THREAT_TUNE = TUNE(TUNE_THREAT);
#define ALARM_TUNE_COUNT 3
#define CLEAR_TUNE_COUNT 3

class Buzzer {
public:
    // pin < 0 = no buzzer
    void begin(int newPin) {
        if (newPin == pin) return;
        stop();
        if (pin >= 0) ledcDetachPin(pin);
        pin = newPin;
        if (pin < 0) return;
        ledcSetup(BUZZER_LEDC_CH, 2000, 10);
        ledcAttachPin(pin, BUZZER_LEDC_CH);
        ledcWrite(BUZZER_LEDC_CH, 0);
    }

    void play(const Tune& t, int volumePct) {
        if (pin < 0 || volumePct <= 0) return;
        tune = t;
        // perceived loudness is far from linear in duty: square it, 100 % = 50 % duty (512 of 1023)
        duty = max(1, (int)(512L * volumePct * volumePct / 10000));
        idx = 0;
        startNote();
    }

    void stop() {
        playing = false;
        if (pin >= 0) ledcWrite(BUZZER_LEDC_CH, 0);
    }

    bool busy() const { return playing; }

    // call often (every loop)
    void update() {
        if (!playing) return;
        const Note& n = tune.notes[idx];
        unsigned long t = millis() - noteStart;
        if (t >= n.ms) {
            if (++idx >= tune.n) return stop();
            return startNote();
        }
        if (n.f1 && n.f1 != n.f2 && millis() - lastSweep >= 15) {   // sweep: retune every 15 ms
            lastSweep = millis();
            setFreq(n.f1 + (long)(n.f2 - n.f1) * (long)t / n.ms);
        }
    }

private:
    int pin = -1;
    Tune tune = {nullptr, 0};
    uint8_t idx = 0;
    int duty = 0;
    bool playing = false;
    unsigned long noteStart = 0, lastSweep = 0;

    void setFreq(uint32_t f) {
        ledcWriteTone(BUZZER_LEDC_CH, f);   // also resets duty to 50 %
        ledcWrite(BUZZER_LEDC_CH, duty);
    }

    void startNote() {
        playing = true;
        noteStart = lastSweep = millis();
        const Note& n = tune.notes[idx];
        if (n.f1) setFreq(n.f1);
        else ledcWrite(BUZZER_LEDC_CH, 0);
    }
};
