// xpt2046.h - resistive touch (XPT2046) on its own SPI bus, used by the ESP32-2432S028 "CYD" board.
// Raw values are 12-bit; mapping to screen pixels is done by the caller (calibration in config.h).
#pragma once
#include <Arduino.h>
#include <SPI.h>

class Xpt2046 {
public:
    Xpt2046(SPIClass& bus, uint8_t csPin, uint8_t irqPin) : bus_(bus), cs_(csPin), irq_(irqPin) {}

    void begin() {
        pinMode(cs_, OUTPUT);
        digitalWrite(cs_, HIGH);
        pinMode(irq_, INPUT);            // IRQ is low while the panel is pressed
    }

    bool pressed() const { return digitalRead(irq_) == LOW; }

    // Averaged raw point while pressed; false if the panel is not touched.
    bool read(uint16_t& x, uint16_t& y) {
        if (!pressed()) return false;
        uint32_t sumX = 0, sumY = 0;
        for (int i = 0; i < kSamples; i++) {
            sumX += sample(kCmdX);
            sumY += sample(kCmdY);
        }
        x = sumX / kSamples;
        y = sumY / kSamples;
        return true;
    }

private:
    static constexpr uint8_t kCmdX = 0xD0;   // start | X position | 12-bit | differential off
    static constexpr uint8_t kCmdY = 0x90;   // start | Y position | 12-bit | differential off
    static constexpr int kSamples = 4;

    uint16_t sample(uint8_t cmd) {
        bus_.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
        digitalWrite(cs_, LOW);
        bus_.transfer(cmd);
        uint16_t value = (uint16_t)bus_.transfer(0) << 8;
        value |= bus_.transfer(0);
        digitalWrite(cs_, HIGH);
        bus_.endTransaction();
        return (value >> 3) & 0x0FFF;        // 12 bits sit in bits 15..3
    }

    SPIClass& bus_;
    uint8_t cs_;
    uint8_t irq_;
};
