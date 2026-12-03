#include "camera_controller.hpp"

#include "main.h"
#include "natives.h"

#include "math.hpp"
#include "placement.hpp"

namespace bridge {

void CameraController::reset() {
    mode_ = Mode::Native;
    cam_ = 0;
}

void CameraController::update(int /*ped*/, const float protoCam[16], float protoFovDeg,
                              float /*dt*/) {
    if (mode_ != Mode::Follow) {
        // GTA keeps the camera; nothing to do.
        return;
    }
    // Option B: GTA's camera follows Prototype's own camera (mapped into GTA world).
    float pos[3], rot[3];
    if (!placement::protoCameraToGta(protoCam, pos, rot)) return;
    if (cam_ == 0) {
        cam_ = CAM::CREATE_CAM(const_cast<char*>("DEFAULT_SCRIPTED_CAMERA"), false);
    }
    if (cam_ == 0) return;
    CAM::SET_CAM_COORD(cam_, pos[0], pos[1], pos[2]);
    CAM::SET_CAM_ROT(cam_, rot[0], rot[1], rot[2], 2);
    if (protoFovDeg > 1.0f && protoFovDeg < 170.0f) CAM::SET_CAM_FOV(cam_, protoFovDeg);
    CAM::SET_CAM_ACTIVE(cam_, true);
    CAM::RENDER_SCRIPT_CAMS(true, false, 0, true, false);
}

}  // namespace bridge
