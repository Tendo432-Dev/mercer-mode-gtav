#include "input_capture.hpp"

#include <cmath>

#include "clock.hpp"
#include "log.hpp"
#include "main.h"
#include "natives.h"
#include "../screen_aspect.hpp"

#include "math.hpp"
#include "world_query.hpp"

namespace bridge {
namespace {

// Control indices (see the INPUT_* enum in GTA's control list).
constexpr int kInputSprint = 21;
constexpr int kInputJump = 22;
constexpr int kInputAttack = 24;
constexpr int kInputMoveLR = 30;
constexpr int kInputMoveUD = 31;

// Controls Mercer owns. While active these are suppressed so GTA never acts on
// them; the values are still read for forwarding. Kept deliberately focused.
const int kOwnedControls[] = {
    // Combat / aim / melee
    24, 25, 257, 140, 141, 142, 143, 263, 264,
    // Weapon wheel, next / previous, slots
    14, 15, 16, 17, 37, 261, 262,
    157, 158, 159, 160, 161, 162, 163, 164, 165,
    // Cover, reload, detonate, throw
    44, 45, 47, 58,
    // Locomotion + sprint + jump: the background engine owns movement
    21, 22, 30, 31,
};

}  // namespace

void disableOwnedControls() {
    for (const int control : kOwnedControls) {
        CONTROLS::DISABLE_CONTROL_ACTION(0, control, TRUE);
    }
}

ClientFrame captureClientFrame(std::uint64_t seq, bool active) {
    ClientFrame frame;
    frame.seq = seq;
    frame.time_ms = nowMs();
    frame.active = active;

    // --- Camera -------------------------------------------------------------
    // FINAL RENDERED camera (matches placement.cpp / the guest projection match).
    const Vector3 camPos = CAM::_GET_GAMEPLAY_CAM_COORDS();
    const Vector3 camRot = CAM::_GET_GAMEPLAY_CAM_ROT(2);
    frame.camera.pos = {camPos.x, camPos.y, camPos.z};
    frame.camera.rot = {camRot.x, camRot.y, camRot.z};
    frame.camera.fov = invoke<float>(0x80EC114669DAEFF4);  // GET_FINAL_RENDERED_CAM_FOV
    frame.camera.aspect = bridge::gta::screenAspect();

    // --- Controlled ped -----------------------------------------------------
    const Ped ped = PLAYER::PLAYER_PED_ID();
    if (ped != 0 && ENTITY::DOES_ENTITY_EXIST(ped)) {
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
        frame.player_pos = {p.x, p.y, p.z};
        frame.player_heading = ENTITY::GET_ENTITY_HEADING(ped);
    }

    // --- Inputs -------------------------------------------------------------
    // Takeover disables GTA's own movement/action controls (disableOwnedControls), and
    // the plain accessors return nothing for a disabled control. The DISABLED_ accessors
    // return the raw input whether or not the control is disabled, so read through them
    // in both modes.
    //
    // Axis convention: GTA reports the left stick in screen space - INPUT_MOVE_UD
    // is NEGATIVE when the stick is pushed UP/FORWARD (verified live). The bridge
    // semantic convention is analog-native: +x = right, +y = forward. The
    // inversion is applied HERE, at exactly one layer; the Prototype side maps
    // semantic (+y) straight onto XInput sThumbLY (also + = forward).
    const float rawLR = CONTROLS::GET_DISABLED_CONTROL_NORMAL(0, kInputMoveLR);
    const float rawUD = CONTROLS::GET_DISABLED_CONTROL_NORMAL(0, kInputMoveUD);
    frame.inputs.sprint = CONTROLS::IS_DISABLED_CONTROL_PRESSED(0, kInputSprint) != 0 ||
                          CONTROLS::GET_DISABLED_CONTROL_NORMAL(0, kInputSprint) > 0.5f;
    frame.inputs.jump = CONTROLS::IS_DISABLED_CONTROL_PRESSED(0, kInputJump) != 0;
    frame.inputs.attack = CONTROLS::IS_DISABLED_CONTROL_PRESSED(0, kInputAttack) != 0;
    frame.inputs.move_vector.x = rawLR;   // + = right
    frame.inputs.move_vector.y = -rawUD;  // + = forward (GTA UD is -up)

    // Three-layer diagnostic: raw GTA axes -> semantic frame. The injected
    // Prototype pad state is logged on the other side ([inject]).
    static std::uint64_t lastInputLogMs = 0;
    if (frame.time_ms - lastInputLogMs >= 1000) {
        lastInputLogMs = frame.time_ms;
        BR_LOG_INFO("[input] gta raw LR=%.2f UD=%.2f -> sem=(%.2f,%.2f) "
                    "sprint=%d jump=%d attack=%d",
                    rawLR, rawUD, frame.inputs.move_vector.x, frame.inputs.move_vector.y,
                    frame.inputs.sprint ? 1 : 0, frame.inputs.jump ? 1 : 0,
                    frame.inputs.attack ? 1 : 0);
    }

    // --- Forward wall probe (from the rendered camera) ----------------------
    const float pitch = camRot.x * kDeg2Rad;
    const float yaw = camRot.z * kDeg2Rad;
    const Vec3 forward{-std::sin(yaw) * std::cos(pitch),
                       std::cos(yaw) * std::cos(pitch),
                       std::sin(pitch)};
    const Vec3 start = frame.camera.pos;
    const Vec3 end = start + forward * 10.0f;

    const RayHit hit = castRay(start, end, ped, -1);
    if (hit.hit) {
        frame.environment.wall_detected = true;
        frame.environment.wall_distance = length3(hit.position - start);
        frame.environment.wall_normal = hit.normal;
    }

    return frame;
}

}  // namespace bridge
