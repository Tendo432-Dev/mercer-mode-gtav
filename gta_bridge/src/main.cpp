/*
 * main.cpp
 * -----------------------------------------------------------------------------
 * ScriptHookV ASI entry point for the GTA V host side of the bridge.
 *
 * ScriptMain owns the game-thread tick loop:
 *   1. detect an F7 press (ScriptHookV keyboard handler + a GetAsyncKeyState
 *      fallback, both funneled through a debouncer so one press = one toggle),
 *   2. run the Mercer controller (apply continuous state, dispatch events),
 *   3. capture this frame's inputs/camera/world and send them,
 *   4. drain any ServerFrames,
 *   5. yield with scriptWait(0).
 *
 * All socket I/O runs on the AsyncWebSocket worker thread, so a stalled link
 * can never block the game.
 * -----------------------------------------------------------------------------
 */

// winsock2.h (via bridge_client.hpp) must precede windows.h (ScriptHookV).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "bridge_client.hpp"

#include "clock.hpp"
#include "controller/input_capture.hpp"
#include "controller/mercer_controller.hpp"
#include "log.hpp"
#include "placement.hpp"
#include "scene_light.hpp"

#include "main.h"
#include "natives.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

namespace {

constexpr uint16_t kBridgePort = 8080;
const char* kBridgeHost = "127.0.0.1";

// Minimum spacing between accepted F7 toggles. One physical press can produce
// several callbacks (auto-repeat, or handler + poll); this collapses them.
constexpr std::uint64_t kToggleDebounceMs = 300;

std::unique_ptr<bridge::BridgeClient> g_client;
std::unique_ptr<bridge::MercerController> g_controller;
std::atomic<bool> g_toggleRequested{false};
std::atomic<std::uint64_t> g_lastToggleMs{0};
std::atomic<bool> g_running{false};

// GTA's pause menu (the human, 12-02: "the gta button pausing stuff isnt working"): ScriptHookV's scripts do not run
// while it is open - SET_THIS_SCRIPT_CAN_BE_PAUSED(FALSE) covers the focus-loss pause only. Seen: 1.5 - 4.8 s with no
// tick and no `[menu] GTA's pause menu is up`, then "link silent for 2 s" and the takeover dropped. So a thread of our
// own watches the ticks: none for kStallMs = GTA is paused (its menu or a load). It then keeps sending Prototype the
// last frame with gta_paused (Prototype's simulation pauses, no menu of its own) and hides Prototype in the compositor;
// the next tick takes over again.
std::atomic<std::uint64_t> g_lastTickMs{0};
std::atomic<std::uint64_t> g_sequence{0};
std::mutex g_lastFrameMutex;
bridge::ClientFrame g_lastFrame;
bool g_haveLastFrame = false;
std::atomic<bool> g_watchRun{false};
constexpr std::uint64_t kStallMs = 400;

void PauseWatch() {
    bool stalled = false;
    while (g_watchRun.load()) {
        Sleep(100);
        const std::uint64_t now = GetTickCount64(), last = g_lastTickMs.load();
        const bool st = last != 0 && now - last > kStallMs;
        if (st != stalled) {
            stalled = st;
            BR_LOG_INFO("[menu] GTA's script %s: Prototype %s", st ? "stopped (GTA's pause menu or a load)" : "runs again",
                        st ? "paused with it and hidden" : "goes on");
        }
        if (!st) continue;
        bridge::ClientFrame frame;
        {
            std::lock_guard<std::mutex> lock(g_lastFrameMutex);
            if (!g_haveLastFrame) continue;
            frame = g_lastFrame;
        }
        if (!frame.active || frame.menu_open) continue;   // F7 off; the F5 menu pauses Prototype its own way
        bridge::scenelight::setHideGuest(true);
        frame.seq = g_sequence.fetch_add(1);
        frame.gta_paused = true;
        frame.inputs = bridge::InputState{};   // nothing held down while paused
        if (g_client) g_client->pushClientFrame(frame);
    }
}

// Latest Mercer world position/heading from the guest (for placement + T_align).
float g_mercerPos[3] = {0.0f, 0.0f, 0.0f};
float g_mercerHeading = 0.0f;
bool g_haveMercer = false;

// Whether to hide GTA's own player ped while Mercer mode is active, so Michael's
// model does not occlude the reprojected guest in the depth test. Gated by
// gta_hide_player.txt (runtime, re-read ~2 Hz). Default off.
// gta_hide_player.txt "2": the old way, SET_ENTITY_VISIBLE off as well (see the hide below).
bool g_hideOldWay = false;

bool HidePlayerWanted() {
    static std::uint64_t last = 0;
    static bool wanted = false;
    const std::uint64_t now = bridge::nowMs();
    if (now - last < 500) return wanted;
    last = now;
    FILE* f = std::fopen("gta_hide_player.txt", "r");
    if (f == nullptr) { wanted = false; return wanted; }
    char b[16] = {};
    if (std::fgets(b, sizeof(b), f) == nullptr) b[0] = '\0';
    std::fclose(f);
    for (char* p = b; *p; ++p)
        if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p + 32);
    wanted = !(b[0] == '\0' || b[0] == '0' || std::strstr(b, "off") != nullptr);
    g_hideOldWay = b[0] == '2';
    return wanted;
}

// Single entry point for a toggle, regardless of how the key was detected.
void RequestToggle() {
    const std::uint64_t now = bridge::nowMs();
    const std::uint64_t last = g_lastToggleMs.load();
    if (now - last < kToggleDebounceMs) {
        BR_LOG_INFO("f7: debounced (%llu ms since last)", static_cast<unsigned long long>(now - last));
        return;
    }
    g_lastToggleMs.store(now);
    g_toggleRequested.store(true);
    BR_LOG_INFO("f7: toggle requested");
}

// A review, 11-29: GetAsyncKeyState sees every key on the desktop (F5 in a browser paused GTA), so the polled F5 / F7
// count only while a window of this process (GTA5.exe) has the focus. The ScriptHookV handler is focus-bound already.
bool GtaHasFocus() {
    const HWND window = GetForegroundWindow();
    if (window == nullptr) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid == GetCurrentProcessId();
}

}  // namespace

// ScriptHookV keyboard callback.
std::atomic<bool> g_menuRequested{false};

void OnKeyboardMessage(DWORD key, WORD repeats, BYTE /*scanCode*/, BOOL /*isExtended*/,
                       BOOL /*isWithAlt*/, BOOL wasDownBefore, BOOL isUpNow) {
    // F5: Prototype's pause menu (opened and closed by MercerController::menuTick).
    if (key == VK_F5) {
        if (!isUpNow && !wasDownBefore) g_menuRequested.store(true);
        return;
    }
    if (key != VK_F7) return;
    BR_LOG_INFO("f7: handler called repeats=%u wasDown=%d isUp=%d",
                static_cast<unsigned>(repeats), static_cast<int>(wasDownBefore),
                static_cast<int>(isUpNow));
    if (isUpNow || wasDownBefore || repeats > 1) return;
    RequestToggle();
}

void ScriptMain() {
    bridge::Logger::instance().setMinLevel(bridge::LogLevel::Info);
    bridge::Logger::instance().setFile("gta_bridge.log");
    BR_LOG_INFO("gta_bridge: ScriptMain starting");

    g_client = std::make_unique<bridge::BridgeClient>(kBridgeHost, kBridgePort);
    g_client->start();
    g_controller = std::make_unique<bridge::MercerController>(*g_client);
    bridge::placement::initialize();
    bridge::scenelight::initialize();
    g_running.store(true);

    g_watchRun.store(true);
    std::thread pauseWatch(PauseWatch);
    bool f7PollWasDown = false;
    bool lastPedHidden = false;
    Ped hiddenPed = 0;   // the ped hidden last (to show it again when the player's ped changes)

    while (g_running.load()) {
        // Keep this script alive even when GTA is paused (e.g. it loses focus
        // while the human is in the other game). Without this the script thread
        // stops draining ServerFrames during the focus-loss pause and the bridge
        // silently stalls. Part of the GTA integration, not a hack.
        GAMEPLAY::SET_THIS_SCRIPT_CAN_BE_PAUSED(FALSE);
        g_lastTickMs.store(GetTickCount64());

        // F7 via the ScriptHookV handler.
        if (g_toggleRequested.exchange(false)) {
            BR_LOG_INFO("f7: processing toggle (enabled=%d)", static_cast<int>(g_controller->enabled()));
            g_controller->toggle();
        }

        // F7 via polling, as a fallback if the handler is not delivered.
        const bool focused = GtaHasFocus();
        const bool f7Down = focused && (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
        if (f7Down && !f7PollWasDown) {
            BR_LOG_INFO("f7: polled edge");
            RequestToggle();
        }
        f7PollWasDown = f7Down;
        // F5 via polling as well, when the handler is not delivered (as for F7); one press asks once.
        static bool f5PollWasDown = false;
        static std::uint64_t f5AskedMs = 0;
        const bool f5Down = focused && (GetAsyncKeyState(VK_F5) & 0x8000) != 0;
        const bool f5Edge = f5Down && !f5PollWasDown;
        f5PollWasDown = f5Down;
        const bool handlerAsked = g_menuRequested.exchange(false);
        if (handlerAsked || f5Edge) {
            const std::uint64_t t = GetTickCount64();
            if (t - f5AskedMs > 250) {   // the handler and the poll see the same press
                f5AskedMs = t;
                g_controller->requestMenu();
            }
        }

        g_controller->tick();

        // Hide GTA's player ped (Michael) while compositing, so his model does not
        // occlude the reprojected guest in the depth test. The game re-asserts the
        // ped's visibility each frame, so this must be re-applied every tick (the
        // reference example does the same). Toggle: gta_hide_player.txt. Only while Mercer is
        // actually live: with Prototype gone the player would otherwise walk around invisible.
        const Ped playerPed = PLAYER::PLAYER_PED_ID();
        const bool hidePed = g_controller->enabled() && g_controller->guestLive() && HidePlayerWanted();
        // Shown again: alpha, visibility and its gun (the locally-invisible calls last one frame).
        const auto showPed = [](Ped ped) {
            if (ped == 0 || !ENTITY::DOES_ENTITY_EXIST(ped)) return;
            ENTITY::SET_ENTITY_VISIBLE(ped, 1, 0);
            ENTITY::RESET_ENTITY_ALPHA(ped);
            const Entity pedGun = WEAPON::GET_CURRENT_PED_WEAPON_ENTITY_INDEX(ped);
            if (pedGun != 0 && ENTITY::DOES_ENTITY_EXIST(pedGun)) ENTITY::SET_ENTITY_VISIBLE(pedGun, 1, 0);
        };
        // A review, 11-29: the player's ped changed while hidden (a character switch): the old one is shown again.
        if (lastPedHidden && hiddenPed != playerPed) {
            showPed(hiddenPed);
            BR_LOG_INFO("hide_player: the player's ped changed (%d -> %d), the old one shown again", static_cast<int>(hiddenPed),
                        static_cast<int>(playerPed));
            hiddenPed = playerPed;
        }
        if (hidePed) {
            hiddenPed = playerPed;
            // Both: SET_ENTITY_VISIBLE skips the model, and SET_ENTITY_LOCALLY_INVISIBLE
            // removes it from the local view (incl. the depth prepass) - the latter is
            // needed or the ped still occludes the reprojected guest via depth.
            // But an entity that is not visible is not seen by GTA's AI either: officers lost him whenever he stood
            // still and only heard him moving (the human, 11-29: "they still dont really shoot if I ... just stand
            // there but they shoot when I start moving"). So he stays "visible" to the world, drawn with alpha 0 and
            // locally invisible; gta_hide_player.txt "2" is the old way.
            ENTITY::SET_ENTITY_VISIBLE(playerPed, g_hideOldWay ? 0 : 1, 0);
            if (!g_hideOldWay && ENTITY::GET_ENTITY_ALPHA(playerPed) != 0) ENTITY::SET_ENTITY_ALPHA(playerPed, 0, FALSE);
            // The gun GTA's ped carries (guns.cpp gives it him, and GTA fires it) is its own entity: alpha 0 on the ped
            // does not reach it, and it was drawn on Michael's hidden body, behind Mercer, pointing down (the human,
            // 11-29: "theres a copy of the gun behind his back pointing downward"). Not visible, as the whole ped was.
            const Entity pedGun = WEAPON::GET_CURRENT_PED_WEAPON_ENTITY_INDEX(playerPed);
            if (pedGun != 0 && ENTITY::DOES_ENTITY_EXIST(pedGun)) {
                ENTITY::SET_ENTITY_VISIBLE(pedGun, 0, 0);
                NETWORK::SET_ENTITY_LOCALLY_INVISIBLE(pedGun);
            }
            NETWORK::SET_ENTITY_LOCALLY_INVISIBLE(playerPed);
            NETWORK::SET_PLAYER_INVISIBLE_LOCALLY(PLAYER::PLAYER_ID(), 1);
            if (!lastPedHidden) {
                lastPedHidden = true;
                BR_LOG_INFO("hide_player: ON (%s)", g_hideOldWay ? "visible off + locally" : "alpha 0 + locally, seen by GTA's AI");
            }
        } else if (lastPedHidden) {
            lastPedHidden = false;
            showPed(playerPed);
            NETWORK::SET_ENTITY_LOCALLY_VISIBLE(playerPed);
            NETWORK::SET_PLAYER_INVISIBLE_LOCALLY(PLAYER::PLAYER_ID(), 0);
            BR_LOG_INFO("hide_player: OFF");
        }

        // Forward GTA state to the background engine only while Mercer mode is
        // on. With F7 off we stop forwarding entirely so GTA behaves normally
        // and the bridge has no effect.
        if (g_controller->enabled()) {
            bridge::ClientFrame frame = bridge::captureClientFrame(g_sequence.fetch_add(1), true);
            // Keep Prototype from walking Mercer into a Los Santos wall (camera yaw = rot.z).
            g_controller->filterMoveAgainstWall(frame.inputs.move_vector, frame.camera.rot[2]);
            static std::uint64_t wallSeq = 0;
            bridge::Vec3 wallPos;
            if (g_controller->takeWallCorrection(wallPos)) {
                frame.wall_correction = true;
                frame.wall_correction_pos = wallPos;
                frame.wall_correction_seq = ++wallSeq;
            }
            g_controller->fillWorldFeed(frame);
            frame.damage_taken = g_controller->damageTaken();
            g_controller->fillPeople(frame);
            g_controller->fillWater(frame);
            g_controller->fillLife(frame);
            // GTA's clock, for Prototype's own time of day (prototype_timeofday.txt on the guest).
            frame.clock_on = bridge::scenelight::clockHours(frame.clock_hours);
            if (g_controller->hostFollowsCamera()) {
                // Takeover: GTA's camera follows Prototype's; send no override.
                frame.host_follows_guest_camera = true;
            } else {
                // GTA camera world transform mapped into Prototype world, sent so the guest
                // renders Mercer from GTA's exact viewpoint.
                bridge::placement::cameraToProto(frame.camera_xform.data());
            }
            g_client->pushClientFrame(frame);
            std::lock_guard<std::mutex> lock(g_lastFrameMutex);
            g_lastFrame = frame;
            g_haveLastFrame = true;
        } else {
            std::lock_guard<std::mutex> lock(g_lastFrameMutex);
            g_haveLastFrame = false;
        }

        bridge::ServerFrame serverFrame;
        while (g_client->pollServerFrame(serverFrame)) {
            const bridge::Vec3& p = serverFrame.mercer_state.position;
            if (std::fabs(p.x) + std::fabs(p.y) + std::fabs(p.z) > 0.001f) {
                g_mercerPos[0] = p.x;
                g_mercerPos[1] = p.y;
                g_mercerPos[2] = p.z;
                g_mercerHeading = serverFrame.mercer_state.heading;
                g_haveMercer = true;
            }
            g_controller->onServerFrame(serverFrame);
        }

        bridge::placement::update(static_cast<std::int64_t>(g_sequence.load()), g_mercerPos,
                                  g_mercerHeading, g_haveMercer);
        // GTA's clock / weather / interior for the compositor's lighting passthrough (4 Hz).
        bridge::scenelight::update();

        scriptWait(0);
    }

    g_watchRun.store(false);
    if (pauseWatch.joinable()) pauseWatch.join();
    if (g_client) {
        g_client->stop();
        g_client.reset();
    }
    g_controller.reset();
    bridge::placement::shutdown();
    bridge::scenelight::shutdown();
    BR_LOG_INFO("gta_bridge: ScriptMain exiting");
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*reserved*/) {
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            scriptRegister(hModule, ScriptMain);
            keyboardHandlerRegister(OnKeyboardMessage);
            break;
        case DLL_PROCESS_DETACH:
            g_running.store(false);
            keyboardHandlerUnregister(OnKeyboardMessage);
            scriptUnregister(hModule);
            break;
        default:
            break;
    }
    return TRUE;
}
