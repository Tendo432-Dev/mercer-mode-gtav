#include "effects.hpp"

#include "main.h"
#include "natives.h"

#include "log.hpp"
#include "math.hpp"

namespace bridge {

void EffectsController::reset() {
    shakePending_ = 0.0f;
    shakeAmplitude_ = 0.0f;
}

void EffectsController::update(float /*dt*/) {
    if (shakePending_ <= 0.0f) return;
    // A short, localised camera shake. Gameplay never calls SHAKE directly; it
    // reports an impact and this layer owns presentation.
    const float intensity = clampf(shakePending_, 0.0f, 1.0f) * 0.35f;
    CAM::SHAKE_GAMEPLAY_CAM(const_cast<char*>("SMALL_EXPLOSION_SHAKE"), intensity);
    // In takeover the view is a script camera, which the gameplay shake does not reach:
    // SHAKE_SCRIPT_GLOBAL shakes whichever script camera is rendering.
    CAM::_0xF4C8CF9E353AFECA(const_cast<char*>("SMALL_EXPLOSION_SHAKE"), intensity);
    shakePending_ = 0.0f;
    shakeAmplitude_ = intensity;
}

void EffectsController::impact(const Vec3& /*position*/, float strength) {
    // Keep the strongest impact of the frame; the position is reserved for
    // positional effects (decals, particles) later.
    if (strength > shakePending_) shakePending_ = strength;
}

void EffectsController::landing(const Vec3& ground, float strength) {
    // The dust and debris of a landing are Prototype's own now: they arrive in the frame with
    // Mercer. GTA adds only the shake.
    impact(ground, strength);
}

void EffectsController::setSpeedFx(float /*speed01*/) {
    // Reserved: speed lines / FOV stretch for sprint, wall-run and flight.
}

}  // namespace bridge
