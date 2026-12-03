/*
 * effects.hpp
 * -----------------------------------------------------------------------------
 * Host-side feedback for Mercer's actions, separate from gameplay logic.
 *
 * This mirrors the reference's "screen/camera effect" layer: gameplay code
 * reports what happened (an impact of some strength) and this layer decides how
 * to present it. Only a lightweight camera shake is wired up for now; speed
 * effects and Prototype-specific visuals slot in here later without touching
 * movement or combat.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include "protocol.hpp"

namespace bridge {

class EffectsController {
public:
    void reset();

    // Advance effect state (decay shake, fade speed lines, ...).
    void update(float dt);

    // A gameplay hit occurred at a world position. strength is 0..1.
    void impact(const Vec3& position, float strength);

    // Mercer came down hard at a GTA world position (the ground under him). strength is 0..1.
    void landing(const Vec3& ground, float strength);

    // Speed cue for high-speed movement (0..1). Reserved.
    void setSpeedFx(float speed01);

private:
    float shakePending_ = 0.0f;
    float shakeAmplitude_ = 0.0f;
};

}  // namespace bridge
