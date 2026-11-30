#pragma once

// The output state every Smart Home Tools device is driven with: what the
// sequence's channels (or a command) ask a device to be. Small enough to pass
// from FPP's frame thread to a device's sender in one 32-bit atomic.

#include <cstdint>

namespace sh {

// A desired output state, small enough to pass between threads in one 32-bit
// atomic: kind in the top byte, then three value bytes.
struct State {
    enum class Kind : uint8_t {
        Off = 0,
        RGB = 1,    // a, b, c = red, green, blue (0-255)
        White = 2,  // a = brightness (0-255); the colour temperature is the device's setting
        On = 3,     // plug or light switched on without changing its colour
    };
    Kind kind = Kind::Off;
    uint8_t a = 0, b = 0, c = 0;

    static State off() { return State{}; }
    static State on() { State s; s.kind = Kind::On; return s; }
    static State rgb(uint8_t r, uint8_t g, uint8_t b);   // black is Off
    static State white(uint8_t level);                   // 0 is Off

    uint32_t pack() const {
        return (uint32_t(kind) << 24) | (uint32_t(a) << 16) | (uint32_t(b) << 8) | uint32_t(c);
    }
    static State unpack(uint32_t w) {
        State s;
        s.kind = Kind((w >> 24) & 0xFF);
        s.a = (w >> 16) & 0xFF;
        s.b = (w >> 8) & 0xFF;
        s.c = w & 0xFF;
        return s;
    }
    bool operator==(State const& o) const { return pack() == o.pack(); }
    bool operator!=(State const& o) const { return pack() != o.pack(); }
};


inline State State::rgb(uint8_t r, uint8_t g, uint8_t b) {
    if (r == 0 && g == 0 && b == 0) {
        return off();
    }
    State s;
    s.kind = Kind::RGB;
    s.a = r;
    s.b = g;
    s.c = b;
    return s;
}

inline State State::white(uint8_t level) {
    if (level == 0) {
        return off();
    }
    State s;
    s.kind = Kind::White;
    s.a = level;
    return s;
}

}  // namespace sh
