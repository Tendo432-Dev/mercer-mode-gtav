/*
 * camera_controller.hpp
 * -----------------------------------------------------------------------------
 * Camera ownership, deliberately separated from character state.
 *
 * Default behaviour leaves GTA's own camera (and therefore mouse look) in
 * charge, which is what we want for grounded locomotion. The hooks exist so a
 * later chase camera can take over for high-speed states (wall-run, flight)
 * without touching movement code.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include "protocol.hpp"

#include <cstdint>
#include <vector>

namespace bridge {

// The frame GTA's camera was last set from: his joints in it, its camera's place (Prototype's
// world), its publish counter, and when the camera was set (GetTickCount64). The disguise body is
// posed from these joints, so body and camera are one moment.
struct CameraFrame {
    std::vector<std::int32_t> skeleton;
    double cam[3] = {0.0, 0.0, 0.0};
    std::int64_t published = -1;
    std::uint64_t setMs = 0;
};
const CameraFrame& cameraFrame();

class CameraController {
public:
    enum class Mode {
        Native,   // GTA's camera owns the view (default)
        Follow,   // smoothed chase camera (reserved for high-speed movement)
    };

    void reset();
    void setMode(Mode mode) { mode_ = mode; }
    Mode mode() const { return mode_; }
    // Hands the view back to GTA's own camera (destroys the scripted camera).
    void release();

    // Called every frame after movement/orientation. In Follow mode (takeover), drives a GTA
    // scripted camera from Prototype's own camera - the camera of the latest published
    // Mercer frame, falling back to `protoCamXform` (ServerFrame) until one exists.
    // Native mode releases the scripted camera.
    void update(int ped, const float protoCamXform[16], float protoFovDeg, float dt);

private:
    // Follow mode falls back to GTA's camera while Prototype's camera is farther than this (m)
    // from Mercer.
    static constexpr float kMaxCameraDistance = 60.0f;
    Mode mode_ = Mode::Native;
    int cam_ = 0;  // scripted cam handle (Follow mode)
};

}  // namespace bridge
