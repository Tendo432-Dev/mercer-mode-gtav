#include "mercer_controller.hpp"

// winsock2 (via bridge_client.hpp) must come before windows.h (main.h).
#include "bridge_client.hpp"

#include "clock.hpp"
#include "gta_util.hpp"
#include "input_capture.hpp"
#include "log.hpp"
#include "math.hpp"

#include "main.h"
#include "natives.h"

namespace bridge {

MercerController::MercerController(BridgeClient& client) : client_(client) {}

void MercerController::toggle() {
    if (enabled_) {
        exit();
    } else {
        enter();
    }
}

void MercerController::enter() {
    enabled_ = true;

    const Ped ped = PLAYER::PLAYER_PED_ID();
    const bool exists = ped != 0 && ENTITY::DOES_ENTITY_EXIST(ped) != 0;
    const bool playing = PLAYER::IS_PLAYER_PLAYING(PLAYER::PLAYER_ID()) != 0;
    BR_LOG_INFO("mercer: enter (forward-only) ped=%d exists=%d playing=%d",
                static_cast<int>(ped), static_cast<int>(exists), static_cast<int>(playing));

    movement_.reset();
    orientation_.reset(ped != 0 ? ENTITY::GET_ENTITY_HEADING(ped) : 0.0f);
    combat_.reset();
    effects_.reset();
    camera_.reset();
    // Legacy override: GTA keeps its own camera; Prototype's render camera is driven from
    // GTA's (handled on the guest side). Option B's scripted-cam Follow mode is disabled here.
    camera_.setMode(CameraController::Mode::Native);

    haveRemote_ = false;
    pendingEvents_.clear();

    // Forward-only mode: GTA keeps full control of the ped. We only forward the
    // host inputs/camera to Prototype and (for now) log the returned state. The
    // ped is never suppressed, re-positioned, or velocity-driven until
    // GTA->Prototype input injection is implemented.
    BR_LOG_INFO("mercer: mode ENABLED (forward-only; GTA controls remain active)");
    if (remote_.source != source::kPrototype) {
        BR_LOG_WARN("mercer: NOTE - state source is '%s', not live Prototype gameplay",
                    remote_.source.c_str());
    }
    notify("Mercer forward ~g~ON");
}

void MercerController::exit() {
    enabled_ = false;
    movement_.reset();
    haveRemote_ = false;
    pendingEvents_.clear();

    BR_LOG_INFO("mercer: mode DISABLED (forward-only)");
    notify("Mercer forward ~r~OFF");
}

void MercerController::onReconnect() {
    // A fresh link means any in-flight state is meaningless. Reset to a clean
    // slate; the next ServerFrame re-seeds position cleanly.
    haveRemote_ = false;
    pendingEvents_.clear();
    movement_.reset();
    combat_.reset();
    BR_LOG_INFO("mercer: link (re)connected - state reset");
}

void MercerController::onServerFrame(const ServerFrame& frame) {
    // Forward-only mode: only consume/telemetry while Mercer mode is enabled.
    if (!enabled_) return;

    remote_ = frame.mercer_state;
    haveRemote_ = true;
    for (int i = 0; i < 16; ++i) protoCam_[i] = frame.proto_camera_xform[i];
    protoFov_ = frame.proto_camera_fov;

    // [gta] telemetry: what the host is actually consuming, and from where.
    static std::uint64_t lastTelemetryMs = 0;
    const std::uint64_t now = nowMs();
    if (now - lastTelemetryMs >= 1000) {
        lastTelemetryMs = now;
        BR_LOG_INFO("[gta] recv source=%s pos=(%.1f,%.1f,%.1f) vel=(%.2f,%.2f,%.2f) "
                    "heading=%.1f anim=%s flags=0x%02X",
                    remote_.source.c_str(), remote_.position.x, remote_.position.y,
                    remote_.position.z, remote_.velocity.x, remote_.velocity.y,
                    remote_.velocity.z, remote_.heading, remote_.anim_id.c_str(), remote_.flags);
    }
}

void MercerController::tick() {
    const std::uint64_t now = nowMs();
    const float dt = lastTickMs_ != 0
                         ? clampf(static_cast<float>(now - lastTickMs_) * 0.001f, 0.0f, 0.1f)
                         : 0.016f;
    lastTickMs_ = now;

    const bool connected = client_.connected();
    if (connected && !wasConnected_) onReconnect();
    wasConnected_ = connected;

    // Auto-enable forward-only passthrough once Story Mode gameplay is detected
    // (the human no longer has to press F7). Still forward-only, not takeover;
    // F7 remains a manual toggle.
    if (!enabled_ && !autoEnabled_) {
        const Ped autoPed = PLAYER::PLAYER_PED_ID();
        const bool inGame = autoPed != 0 && ENTITY::DOES_ENTITY_EXIST(autoPed) != 0 &&
                            PLAYER::IS_PLAYER_PLAYING(PLAYER::PLAYER_ID()) != 0;
        if (inGame) {
            if (gameplaySinceMs_ == 0) {
                gameplaySinceMs_ = now;
            } else if (now - gameplaySinceMs_ >= 3000) {
                autoEnabled_ = true;
                BR_LOG_INFO("mercer: auto-enable (forward-only) - story mode detected");
                enter();
            }
        } else {
            gameplaySinceMs_ = 0;
        }
    }

    if (!enabled_) {
        // Not our mode: drop anything queued and let GTA's controls run.
        pendingEvents_.clear();
        effects_.update(dt);
        return;
    }

    // Forward-only mode: GTA keeps full control of the ped. We do not suppress
    // controls, re-position, or drive the ped; the remote state received in
    // onServerFrame() is used for telemetry only. Discrete events are dropped
    // until full takeover (GTA->Prototype input injection) is implemented.
    //
    // Keep GTA's native idle/cinematic camera from hijacking the view while
    // passthrough is active (GTA starts one after ~30s without input).
    CAM::_0xF4F2C0D4EE209E20();  // INVALIDATE_IDLE_CAM

    // Option B: drive GTA's camera (scripted) from Prototype's own camera each frame.
    camera_.update(PLAYER::PLAYER_PED_ID(), protoCam_, protoFov_, dt);

    pendingEvents_.clear();
    effects_.update(dt);
}

}  // namespace bridge
