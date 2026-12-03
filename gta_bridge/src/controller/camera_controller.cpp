#include "camera_controller.hpp"

#include <cmath>

#include "main.h"
#include "natives.h"

#include "log.hpp"
#include "math.hpp"
#include "placement.hpp"
#include "proto_frame.hpp"

namespace bridge {
namespace {

// Rebuilds the camera of the latest published Mercer frame (Local\ProtoGtaFrame) as a
// Prototype-world transform (row-major rows right/up/fwd/pos) plus its vertical FOV. This
// is the exact camera the composited matte was rendered with, so following it keeps GTA's
// view and the overlay paired (the WebSocket copy runs a frame ahead of the deferred
// readback). Holds the last good camera across frames that are mid-write.
CameraFrame g_cameraFrame;   // the frame the camera was set from (see the header)

bool frameCamera(float out[16], float& vfovDeg) {
    static float last[16] = {};
    static float lastFov = 0.0f;
    static bool haveLast = false;
    // A Prototype that was closed or restarted leaves its frame memory behind: our view keeps
    // the old section alive and would hand out its last camera for ever (seen in the real
    // game: "Prototype's camera is 706 m from Mercer" after a Prototype-only restart, GTA's
    // camera took over and the stick directions no longer matched). So when the publish
    // counter stands still for two seconds, drop the view and the held camera; open() then
    // finds the mapping of the Prototype that is running now.
    static std::int64_t lastPublished = -1;
    static std::uint64_t lastAdvanceMs = 0;
    const std::uint64_t now = GetTickCount64();
    if (!protoframe::open()) {
        haveLast = false;
        return false;
    }
    const std::int64_t published = protoframe::published_counter();
    if (published != lastPublished || lastAdvanceMs == 0) {
        lastPublished = published;
        lastAdvanceMs = now;
    } else if (now - lastAdvanceMs > 2000) {
        if (haveLast) BR_LOG_INFO("camera: Prototype's frames stopped - reopening the frame memory");
        protoframe::close();
        lastPublished = -1;
        lastAdvanceMs = 0;
        haveLast = false;
        return false;
    }
    protoframe::Frame f;
    if (protoframe::latest(f, -1) && f.proj[5] > 1e-3f) {
        const float* v = f.view;  // world->camera: columns are the camera basis
        const float cam[16] = {v[0], v[4], v[8],  0.0f,
                               v[1], v[5], v[9],  0.0f,
                               v[2], v[6], v[10], 0.0f,
                               static_cast<float>(f.cam_x), static_cast<float>(f.cam_y),
                               static_cast<float>(f.cam_z), 1.0f};
        for (int i = 0; i < 16; ++i) last[i] = cam[i];
        lastFov = 2.0f * std::atan(1.0f / f.proj[5]) / kDeg2Rad;
        haveLast = true;
        g_cameraFrame.skeleton.assign(f.skeleton, f.skeleton + f.skeleton_count);
        g_cameraFrame.cam[0] = f.cam_x;
        g_cameraFrame.cam[1] = f.cam_y;
        g_cameraFrame.cam[2] = f.cam_z;
        g_cameraFrame.published = f.published;
    }
    if (!haveLast) return false;
    for (int i = 0; i < 16; ++i) out[i] = last[i];
    vfovDeg = lastFov;
    g_cameraFrame.setMs = now;
    return true;
}

}  // namespace

const CameraFrame& cameraFrame() { return g_cameraFrame; }

void CameraController::reset() {
    release();
    mode_ = Mode::Native;
}

void CameraController::release() {
    if (cam_ == 0) return;
    CAM::RENDER_SCRIPT_CAMS(false, false, 0, true, false);
    CAM::DESTROY_CAM(cam_, false);
    cam_ = 0;
    BR_LOG_INFO("camera: back to GTA's own camera");
}

void CameraController::update(int ped, const float protoCam[16], float protoFovDeg,
                              float /*dt*/) {
    if (mode_ != Mode::Follow) {
        release();  // GTA keeps the camera
        return;
    }
    // GTA's camera follows Prototype's own camera (mapped into GTA world).
    float frameCam[16];
    float fovDeg = protoFovDeg;
    const float* src = frameCamera(frameCam, fovDeg) ? frameCam : protoCam;
    float pos[3], rot[3];
    if (!placement::protoCameraToGta(src, pos, rot)) return;
    // Guard: a Prototype camera far from Mercer (intro fly-over, death/respawn cam, menu) would
    // leave the view floating somewhere else in Los Santos - use GTA's own camera until it's back.
    if (ped != 0 && ENTITY::DOES_ENTITY_EXIST(ped)) {
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
        const float dx = pos[0] - p.x, dy = pos[1] - p.y, dz = pos[2] - p.z;
        if (dx * dx + dy * dy + dz * dz > kMaxCameraDistance * kMaxCameraDistance) {
            static std::uint64_t lastWarn = 0;
            const std::uint64_t t = GetTickCount64();
            if (t - lastWarn > 2000) {
                lastWarn = t;
                BR_LOG_WARN("camera: Prototype's camera is %.0f m from Mercer - using GTA's camera",
                            std::sqrt(dx * dx + dy * dy + dz * dz));
            }
            release();
            return;
        }
    }
    if (cam_ == 0) {
        cam_ = CAM::CREATE_CAM(const_cast<char*>("DEFAULT_SCRIPTED_CAMERA"), false);
        if (cam_ == 0) return;
        CAM::SET_CAM_ACTIVE(cam_, true);
        CAM::RENDER_SCRIPT_CAMS(true, false, 0, true, false);
        BR_LOG_INFO("camera: GTA follows Prototype's camera (scripted cam %d)", cam_);
    }
    // How late GTA shows a camera set here: the camera it rendered last (read now) against the
    // ones set in the ticks before - for the disguise body, posed in the same tick (the human:
    // "running forward and having to be pulled back").
    {
        static float set[4][3] = {};
        static int haveSet = 0;
        static double err[4] = {};
        static std::uint32_t samples = 0;
        static std::uint64_t saidMs = 0;
        const Vector3 shown = CAM::_GET_GAMEPLAY_CAM_COORDS();   // GET_FINAL_RENDERED_CAM_COORD
        if (haveSet >= 4) {
            for (int k = 0; k < 4; ++k) {
                const float dx = shown.x - set[k][0], dy = shown.y - set[k][1], dz = shown.z - set[k][2];
                err[k] += std::sqrt(dx * dx + dy * dy + dz * dz);
            }
            ++samples;
        }
        for (int k = 3; k > 0; --k)
            for (int c = 0; c < 3; ++c) set[k][c] = set[k - 1][c];
        set[0][0] = pos[0];
        set[0][1] = pos[1];
        set[0][2] = pos[2];
        if (haveSet < 4) ++haveSet;
        const std::uint64_t t = GetTickCount64();
        if (samples > 0 && t - saidMs >= 3000) {
            // set[0] at the time of reading was the one set the tick before, and so on.
            BR_LOG_INFO("[camera] the rendered camera against the one set 1 / 2 / 3 / 4 ticks before: %.3f / %.3f / %.3f / %.3f m (%u ticks)",
                        err[0] / samples, err[1] / samples, err[2] / samples, err[3] / samples, samples);
            saidMs = t;
            samples = 0;
            for (double& e : err) e = 0.0;
        }
    }
    CAM::SET_CAM_COORD(cam_, pos[0], pos[1], pos[2]);
    CAM::SET_CAM_ROT(cam_, rot[0], rot[1], rot[2], 2);
    if (fovDeg > 1.0f && fovDeg < 170.0f) CAM::SET_CAM_FOV(cam_, fovDeg);
}

}  // namespace bridge
