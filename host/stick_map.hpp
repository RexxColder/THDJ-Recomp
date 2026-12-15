#pragma once

// A game controller's analog stick as the console's pad bytes. No SDL here, so a test can run it without a window.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace stick_map {

// The stick's two axes as SDL reports them (-32768..32767, 0 in the middle) become the two pad bytes (0..255, 0x80 in the middle).
//
// A modern pad's stick moves in a round gate: pushed all the way on a diagonal it reads about 0.71 on each axis. A console pad
// reads close to the corner of the square there. A game that tests each axis on its own (Harvest Moon: A Wonderful Life runs only
// on a full push) then never sees a full push on a diagonal. So the push is stretched from the circle to the square: the same
// direction, and the longer of the two axes takes the length of the whole push. A push along one axis is not changed, and a push
// that is already in a corner stays there. This is the default (PS2_PAD_DEADZONE unset or 0).
inline void to_bytes(int vx, int vy, std::uint8_t &x, std::uint8_t &y) {
    const int m = std::max(std::abs(vx), std::abs(vy));
    const double scale = m ? std::min(std::hypot(static_cast<double>(vx), static_cast<double>(vy)), 32768.0) / m : 1.0;
    const auto byte = [scale](int v) {
        const long s = std::clamp(std::lround(v * scale), -32768L, 32767L);
        return static_cast<std::uint8_t>((s + 32768) >> 8);
    };
    x = byte(vx);
    y = byte(vy);
}

// The same two axes as a vector that keeps its direction and its length: a full push in any direction reaches 127 (the radius of
// the byte's 0..255 square), so a diagonal is not 1.41 times a straight push. This is the response used when
// PS2_PAD_DEADZONE is above 0, together with apply_deadzone below.
inline void to_radial_bytes(int vx, int vy, std::uint8_t &x, std::uint8_t &y) {
    const double mag = std::hypot(static_cast<double>(vx), static_cast<double>(vy));
    if (mag < 1.0) {
        x = y = 0x80;
        return;
    }
    const double length = 127.0 * std::min(mag, 32768.0) / 32768.0;
    const auto byte = [](double v) {
        return static_cast<std::uint8_t>(std::clamp(std::lround(128.0 + v), 0L, 255L));
    };
    x = byte(static_cast<double>(vx) / mag * length);
    y = byte(static_cast<double>(vy) / mag * length);
}

// A radial deadzone in raw stick units (0.0 = off, 0.5 = half the travel): the edge of the deadzone becomes the centre and the
// rest of the travel is stretched back to full, so a full push still reaches the edge. It is applied to the vector before the
// shape (to_bytes or to_radial_bytes); a per-axis deadzone would bend the direction and is not used.
inline void apply_deadzone(int &vx, int &vy, double deadzone) {
    if (!(deadzone > 0.0)) return;
    const double threshold = std::clamp(deadzone, 0.0, 0.5) * 32768.0;
    const double mag = std::hypot(static_cast<double>(vx), static_cast<double>(vy));
    if (mag <= threshold) {
        vx = vy = 0;
        return;
    }
    const double scale = (mag - threshold) / (32768.0 - threshold);
    vx = static_cast<int>(std::lround(vx * scale));
    vy = static_cast<int>(std::lround(vy * scale));
}

// deadzone: 0.0 for the old square response; above 0 for a radial deadzone and a radial response (no 1.41x diagonal).
// square: true keeps the circle-to-square stretch (the default); false uses the radial response even with no deadzone.
inline void to_bytes(int vx, int vy, double deadzone, bool square, std::uint8_t &x, std::uint8_t &y) {
    apply_deadzone(vx, vy, deadzone);
    if (square) to_bytes(vx, vy, x, y);
    else to_radial_bytes(vx, vy, x, y);
}

}  // namespace stick_map
