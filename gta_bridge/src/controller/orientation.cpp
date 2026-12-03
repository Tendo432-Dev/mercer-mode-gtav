#include "orientation.hpp"

#include "main.h"
#include "natives.h"

#include "math.hpp"

namespace bridge {

void OrientationController::reset(float heading) {
    heading_ = wrapDegrees(heading);
    pitch_ = 0.0f;
    initialised_ = true;
}

float OrientationController::update(float targetHeading, float targetPitch, float dt) {
    if (!initialised_) {
        heading_ = wrapDegrees(targetHeading);
        pitch_ = targetPitch;
        initialised_ = true;
    } else {
        const float kh = smoothFactor(dt, kHeadingRate);
        const float kp = smoothFactor(dt, kPitchRate);
        heading_ = wrapDegrees(heading_ + shortestAngle(heading_, targetHeading) * kh);
        pitch_ = lerpf(pitch_, targetPitch, kp);
    }

    ENTITY::SET_ENTITY_HEADING(PLAYER::PLAYER_PED_ID(), heading_);
    return heading_;
}

}  // namespace bridge
