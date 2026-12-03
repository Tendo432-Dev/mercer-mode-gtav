/*
 * mercer_controller.hpp
 * -----------------------------------------------------------------------------
 * Master controller for Mercer mode.
 *
 * Owns the enable/disable lifecycle (F7), the per-frame application of remote
 * continuous state, and dispatch of discrete gameplay events. It is the single
 * place that decides whether Mercer owns the ped; the sub-controllers never
 * enable themselves.
 *
 * F7 is handled locally (keyboard callback -> atomic -> toggle()) so it works
 * whether or not the external engine is connected.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>
#include <vector>

#include "protocol.hpp"

#include "camera_controller.hpp"
#include "combat.hpp"
#include "effects.hpp"
#include "movement.hpp"
#include "orientation.hpp"

namespace bridge {

class BridgeClient;

class MercerController {
public:
    explicit MercerController(BridgeClient& client);

    // Flip Mercer mode. Safe to call from the script thread only.
    void toggle();
    bool enabled() const { return enabled_; }

    // Feed a ServerFrame received from the background engine.
    void onServerFrame(const ServerFrame& frame);

    // Run the per-frame update. Call once per ScriptHook tick.
    void tick();

private:
    void enter();
    void exit();
    void onReconnect();

    BridgeClient& client_;

    bool enabled_ = false;
    bool wasConnected_ = false;
    bool haveRemote_ = false;
    bool autoEnabled_ = false;
    std::uint64_t gameplaySinceMs_ = 0;

    MercerState remote_;
    std::vector<GameEvent> pendingEvents_;

    // Latest Prototype camera (option B) from the ServerFrame; drives GTA's scripted camera.
    float protoCam_[16] = {};
    float protoFov_ = 0.0f;

    MovementController movement_;
    OrientationController orientation_;
    CombatController combat_;
    EffectsController effects_;
    CameraController camera_;

    std::uint64_t lastTickMs_ = 0;
};

}  // namespace bridge
