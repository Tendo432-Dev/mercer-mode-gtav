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

namespace bridge {

class CameraController {
public:
    enum class Mode {
        Native,   // GTA's camera owns the view (default)
        Follow,   // smoothed chase camera (reserved for high-speed movement)
    };

    void reset();
    void setMode(Mode mode) { mode_ = mode; }
    Mode mode() const { return mode_; }

    // Called every frame after movement/orientation. In Follow mode, drives a GTA scripted
    // camera from Prototype's own camera (option B: Prototype owns the look feel).
    void update(int ped, const float protoCamXform[16], float protoFovDeg, float dt);

private:
    Mode mode_ = Mode::Native;
    int cam_ = 0;  // scripted cam handle (Follow mode)
};

}  // namespace bridge
