/*
 * math.hpp
 * -----------------------------------------------------------------------------
 * Small vector/angle helpers shared by the controllers. Header-only and free of
 * any Windows/SDK dependency so it can be included anywhere.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cmath>

#include "protocol.hpp"

namespace bridge {

constexpr float kPi = 3.14159265358979f;
constexpr float kDeg2Rad = kPi / 180.0f;
constexpr float kRad2Deg = 180.0f / kPi;

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

// Frame-rate independent smoothing factor: fraction of the gap to close this
// frame for a given rate (1/s). Matches 1 - exp(-dt * rate).
inline float smoothFactor(float dt, float rate) { return 1.0f - std::exp(-dt * rate); }

inline float length2(const Vec3& v) { return std::sqrt(v.x * v.x + v.y * v.y); }
inline float length3(const Vec3& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

inline Vec3 normalized(const Vec3& v) {
    const float l = length3(v);
    return l > 1e-6f ? v * (1.0f / l) : Vec3{0.0f, 0.0f, 0.0f};
}

inline Vec3 horizontal(const Vec3& v) { return {v.x, v.y, 0.0f}; }

// Wraps to (-180, 180].
inline float wrapDegrees(float a) {
    a = std::fmod(a, 360.0f);
    if (a > 180.0f) a -= 360.0f;
    if (a <= -180.0f) a += 360.0f;
    return a;
}

// Shortest signed delta from `from` to `to` in degrees.
inline float shortestAngle(float from, float to) { return wrapDegrees(to - from); }

}  // namespace bridge
