/*
 * orientation.hpp
 * -----------------------------------------------------------------------------
 * Smoothed heading/pitch, kept separate from movement. Remote orientation
 * samples arrive unevenly, so they are low-pass filtered with a frame-rate
 * independent factor and applied as the ped's body heading.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include "protocol.hpp"

namespace bridge {

class OrientationController {
public:
    void reset(float heading);

    // Returns the smoothed heading after advancing toward the targets.
    float update(float targetHeading, float targetPitch, float dt);

    float heading() const { return heading_; }
    float pitch() const { return pitch_; }

private:
    static constexpr float kHeadingRate = 10.0f;  // 1/s
    static constexpr float kPitchRate = 8.0f;     // 1/s

    bool initialised_ = false;
    float heading_ = 0.0f;
    float pitch_ = 0.0f;
};

}  // namespace bridge
