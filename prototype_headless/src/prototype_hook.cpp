#include "prototype_hook.hpp"
#include "prototype_d3d9.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "frame_export.hpp"
#include "hooks.hpp"
#include "log.hpp"
#include "protocol.hpp"

namespace bridge {
namespace hook {

// Captures Prototype's OWN camera world transform (engine xform arg) before substitution.
// issed from the naked view-push hook; defined outside the anonymous namespace below.
extern "C" void __cdecl noteEngineCamera(const float* m);

// Defined after the anonymous namespace; issued from the per-frame resolver.
void maybeBootstrap();

namespace {

constexpr std::uintptr_t kGhidraBase = 0x10000000u;
constexpr std::uintptr_t kFnWorldMatrix = 0x107ED9B0u;    // 0x107ED9B0
constexpr std::uintptr_t kPlayerArray = 0x1130D31Cu;      // 0x1130D31C (PoiManager array)
constexpr std::uintptr_t kPlayerCount = 0x1130D318u;      // 0x1130D318 (sMaxPlayers)
constexpr std::uintptr_t kHandleTable = 0x1128348Cu;      // 0x1128348C
constexpr std::uintptr_t kDrawableAttrName = 0x112834C8u; // core::Name key (8 bytes)
constexpr std::uintptr_t kMatrixAttrName = 0x11283510u;   // core::Name key (8 bytes)
constexpr std::uintptr_t kChaseCameraVtable = 0x10DF29A4u; // proto::ChaseCamera
constexpr std::uintptr_t kGameCameraVtable = 0x10DF3F24u;  // proto::GameCamera
constexpr std::uintptr_t kPure3DCameraVtable = 0x10E54E94u; // pure3d::Camera (render camera)
constexpr std::uintptr_t kCameraFocusOffset = 0xE4u;       // Vec3 follow target
constexpr std::uintptr_t kCameraFollowHandle = 0x20u;      // followed GameObject handle
constexpr std::uintptr_t kMatrixAttrVtable = 0x10DE25C4u;  // engine::Attribute<math::Matrix>
// engine::SimulationDriver singleton (holds the local player's controlled handle
// at +0x20 and its PoiManager player index at +0x10); see 0x10896E40.
constexpr std::uintptr_t kSimDriverA = 0x1130DFE4u;       // 0x1130DFE4
constexpr std::uintptr_t kSimDriverB = 0x1130DFE0u;       // 0x1130DFE0
constexpr std::size_t kPatchLen = 6;                      // push esi; sub esp,40; mov eax,esp
constexpr std::size_t kRecordStride = 0xE0;

std::uintptr_t g_base = 0;
std::uintptr_t g_target = 0;
std::uint8_t* g_trampoline = nullptr;
std::atomic<bool> g_installed{false};
std::atomic<bool> g_moverLogging{false};

typedef void(__thiscall* TargetFn)(void*, void*);
TargetFn g_orig = nullptr;

// Second hook: engine::SimulationDriver / camera per-frame resolver
// (0x10896E40) receives the authoritative owner in ECX. Capturing it removes
// all guessing about which global holds the controlled object.
constexpr std::uintptr_t kFnResolveOwner = 0x10896E40u;   // 0x10896E40
typedef void(__fastcall* ResolveOwnerFn)(void*);
ResolveOwnerFn g_origResolve = nullptr;
std::atomic<std::uint32_t> g_ownerFromHook{0};
constexpr std::size_t kPatchLenResolve = 7;  // sub esp,50; push esi; push edi; mov edi,ecx

// --- Gameplay bootstrap recon (logging only) --------------------------------
// GameFlow state machine: 0x10838B40(id,a,b) requests a state; 0x10838340()
// commits it and sets the current state id global 0x111C6494. Read-only logging
// to learn the exact state id behind "Load Game -> Game 2" and its caller.
constexpr std::uintptr_t kFnStateRequest = 0x10838B40u;   // 0x10838B40(id,a,b)
constexpr std::uintptr_t kFnStateCommit = 0x10838340u;    // 0x10838340()
constexpr std::uintptr_t kGlobalCurState = 0x111C6494u;   // 0x111C6494
constexpr std::size_t kPatchLenStateRequest = 5;  // push esi; mov esi,[esp+8]
constexpr std::size_t kPatchLenStateCommit = 7;   // push esi; mov esi,[0x1130dfb8]
// GameFlow per-frame yield (main thread) - safe point to issue the bootstrap request.
constexpr std::uintptr_t kFnGameFlowFrame = 0x108366F0u;  // 0x108366F0
constexpr std::size_t kPatchLenGameFlowFrame = 6;          // mov eax,[..]; push eax
// SaveGameManager::LoadGame (the sgm_LoadGame script handler); ECX = singleton.
constexpr std::uintptr_t kFnLoadGame = 0x1047FD20u;        // 0x1047FD20
constexpr std::size_t kPatchLenLoadGame = 7;               // push esi; mov esi,ecx; cmp [esi+4],0
constexpr std::uintptr_t kGlobalSaveMgr = 0x1126B474u;     // 0x1126B474 (singleton)
constexpr std::uintptr_t kBuildTypeStr = 0x10E0F3ACu;      // "RAD_FINAL" (build-type string)
constexpr std::uint32_t kStateFrontEnd = 4;                // proto::FrontEndState
constexpr std::uint32_t kStateInGame = 2;                  // proto::InGameState
std::atomic<std::uint32_t> g_curState{0};
std::atomic<bool> g_seenFrontend{false};
std::atomic<std::uint64_t> g_frontendFirstMs{0};
std::atomic<bool> g_bootstrapDone{false};

std::atomic<std::uint32_t> g_playerDrawable{0};

// Seqlock-protected latest player world position (written on the render thread).
std::atomic<std::uint32_t> g_posSeq{0};
float g_pos[3] = {0.0f, 0.0f, 0.0f};
std::atomic<bool> g_posValid{false};

// Active proto::ChaseCamera instance and its follow target (player focus).
std::atomic<std::uint32_t> g_camera{0};
std::atomic<std::uint32_t> g_camSeq{0};
std::atomic<bool> g_camValid{false};
float g_camPos[3] = {0.0f, 0.0f, 0.0f};
std::uint64_t g_lastCamScanMs = 0;
// A review, 11-29: the scan reads the whole process, and it ran every second for as long as no active camera
// was found (menus, loads), stalling the bridge thread each time. It now backs off 5 s, doubling to 60 s.
std::uint64_t g_camScanIntervalMs = 1000;

// Followed GameObject transform, read via the ChaseCamera's +0x20 handle ->
// handle table (engine gen rule) -> GameObject+0x1C -> Attribute<Matrix>.
// Position matches the camera focus (verified); the matrix also carries heading.
std::atomic<std::uint32_t> g_followSeq{0};
std::atomic<bool> g_followValid{false};
float g_followPos[3] = {0.0f, 0.0f, 0.0f};
float g_followHeading = 0.0f;
// Ground-truth player identity: the followed GameObject* and its raw handle.
// Read-only ground truth for the render path (D3D9 mesh element matching).
std::atomic<std::uint32_t> g_followObject{0};
std::atomic<std::uint32_t> g_followHandle{0};
// Address of the followed player's 4x4 world matrix (Attribute<Matrix> data), used to
// slave the guest body yaw to GTA's camera (see slaveGuestHeading).
std::atomic<std::uint32_t> g_playerMatrix{0};

// Velocity derived from successive position samples (with timestamps). The engine
// does not expose a trustworthy velocity here, so this is the documented fallback.
std::atomic<std::uint32_t> g_velSeq{0};
std::atomic<bool> g_velValid{false};
float g_velocity[3] = {0.0f, 0.0f, 0.0f};
float g_prevSamplePos[3] = {0.0f, 0.0f, 0.0f};
std::uint64_t g_prevSampleMs = 0;
bool g_havePrevSample = false;

// --- XInput injection (gamepad) ------------------------------------------
constexpr std::uintptr_t kXInputGetStateIat = 0x11332378u;  // engine IAT (ordinal 2)
struct XGamepad { std::uint16_t buttons; std::uint8_t lt, rt; std::int16_t lx, ly, rx, ry; };
struct XState { std::uint32_t packet; XGamepad pad; };
static_assert(sizeof(XState) == 16, "XINPUT_STATE layout");

typedef std::uint32_t(WINAPI* XInputGetStateFn)(std::uint32_t, void*);
XInputGetStateFn g_xinputOrig = nullptr;
// The pad poll (0x10649D90) asks XInputGetCapabilities first and reads the state only when that
// answers; with no pad plugged in it never reads pad 0 at all (seen: `xinput calls=0` for a whole
// session), so neither the host's forwarded input nor a lab script reached him. Pad 0 is then
// reported as a plugged-in gamepad once either wants it, and stays so for the session (a pad that
// goes away mid-game is Prototype's "controller disconnected").
constexpr std::uintptr_t kXInputGetCapsIat = 0x1133237Cu;   // engine IAT (ordinal 4)
typedef std::uint32_t(WINAPI* XInputGetCapsFn)(std::uint32_t, std::uint32_t, void*);
XInputGetCapsFn g_xinputCapsOrig = nullptr;
std::atomic<bool> g_virtualPad{false};
std::atomic<bool> g_padActive{false};
std::atomic<int> g_padLX{0};
std::atomic<int> g_padLY{0};
std::atomic<bool> g_padJump{false};
std::atomic<std::uint32_t> g_xinputCalls{0};

// Input-gate localization: capture the call chain + thread at XInputGetState, plus
// the engine focus state, so we can see who drives the poll and whether the gameplay
// input call is absent while unfocused. Diagnostic - remove before shipping.
std::atomic<std::uint32_t> g_xinStack[12];
std::atomic<std::uint32_t> g_xinThread{0};
std::atomic<std::uint32_t> g_xinFocus{0};
constexpr std::uintptr_t kFocusState = 0x1131558Cu;  // 0x1131558C: 3=focused,1=unfocused

// XInput button bits (XINPUT_GAMEPAD_*). Kept local so the header does not leak.
constexpr std::uint16_t kBtnDpadUp = 0x0001, kBtnDpadDown = 0x0002;
constexpr std::uint16_t kBtnDpadLeft = 0x0004, kBtnDpadRight = 0x0008;
constexpr std::uint16_t kBtnStart = 0x0010, kBtnBack = 0x0020;
constexpr std::uint16_t kBtnLeftThumb = 0x0040, kBtnRightThumb = 0x0080;
constexpr std::uint16_t kBtnLeftShoulder = 0x0100, kBtnRightShoulder = 0x0200;
constexpr std::uint16_t kBtnA = 0x1000, kBtnB = 0x2000, kBtnX = 0x4000, kBtnY = 0x8000;
constexpr std::uint16_t kAllButtons =
    kBtnDpadUp | kBtnDpadDown | kBtnDpadLeft | kBtnDpadRight | kBtnStart | kBtnBack |
    kBtnLeftThumb | kBtnRightThumb | kBtnLeftShoulder | kBtnRightShoulder |
    kBtnA | kBtnB | kBtnX | kBtnY;

// Which XInput button drives Prototype's normal jump. Discovered empirically
// (probe) - default A, overridable at runtime via the probe file.
std::atomic<std::uint16_t> g_jumpButton{kBtnA};

// Diagnostic button probe: a file next to the game lets the tooling force one
// button at a time to discover Prototype's real bindings without re-injecting.
// Delete/blank the file to disable. Temporary - remove once bindings are mapped.
std::atomic<std::uint16_t> g_forcedButtons{0};
std::atomic<std::uint8_t> g_forcedLT{0};
std::atomic<std::uint8_t> g_forcedRT{0};
std::atomic<bool> g_forceButtons{false};
std::atomic<std::uint16_t> g_loggedForced{0};

// --- Lab pad: a script instead of a hand on the controller ----------------------------------------
// So a mechanic of Prototype's can be tried with nobody at the pad and without GTA: while a
// script runs, pad 0 is what the script says (the real pad is ignored), and the pad counts as
// driven the way it does under the host, so the unfocused game reads it.
// prototype_labpad.txt, written while the game runs = one run of its lines, each
//   <start ms> <length ms> <buttons> [<stick x> <stick y> [<look x> <look y>]]
// with the buttons joined by '+' (A B X Y LB RB LT RT LS RS UP DOWN LEFT RIGHT START BACK) or
// '-' for none, and the sticks from -1 to 1 (look = the right stick: his camera, so where he
// runs). A file left from an earlier run does nothing.
struct LabStep {
    std::uint32_t startMs, lengthMs;
    std::uint16_t buttons;
    std::uint8_t lt, rt;
    bool stick, look;
    std::int16_t lx, ly, rx, ry;
};
struct LabPadNow {
    std::uint16_t buttons;
    std::uint8_t lt, rt;
    bool stick, look;
    std::int16_t lx, ly, rx, ry;
};
std::mutex g_labMutex;
std::vector<LabStep> g_labSteps;      // guarded by g_labMutex
std::uint64_t g_labStartMs = 0;       // guarded by g_labMutex
std::uint32_t g_labEndMs = 0;         // guarded by g_labMutex
std::atomic<bool> g_labLoaded{false};

// Lab steering: prototype_labgo.txt, written while the game runs = one run of
//   at <x> <z> <ms>     towards a point of Prototype's world, pushing on past it (into a wall: he runs up it)
//   person <ms>         towards the nearest free living stand-in, stopping 1.4 m from it
//   car <ms>            the same for the nearest car stand-in
//   stop
// The left stick is worked out every pad read from where he is and where Prototype's camera looks;
// the buttons are whatever prototype_labpad.txt's script holds at the time (sprint: RT). So a test
// gets him to a wall, a person or a car without wandering.
struct LabGo {
    int mode = 0;  // 0 off, 1 at, 2 person, 3 car
    float x = 0.0f, z = 0.0f;
    std::uint64_t untilMs = 0;
};
LabGo g_labGo;                         // guarded by g_labMutex
std::atomic<bool> g_labGoOn{false};
bool labGoTarget(int mode, float& x, float& z, std::int32_t& id);  // the nearest stand-in of the kind (game thread)

void pollLabGo() {
    static bool first = true;
    static FILETIME seen{};
    WIN32_FILE_ATTRIBUTE_DATA info{};
    const bool have = GetFileAttributesExA("prototype_labgo.txt", GetFileExInfoStandard, &info) != 0;
    const FILETIME stamp = have ? info.ftLastWriteTime : FILETIME{};
    const bool changed = stamp.dwLowDateTime != seen.dwLowDateTime || stamp.dwHighDateTime != seen.dwHighDateTime;
    seen = stamp;
    if (first) {
        first = false;
        return;
    }
    if (!have || !changed) return;
    LabGo go;
    char word[16] = {};
    float a = 0.0f, b = 0.0f, c = 0.0f;
    int got = 0;
    if (FILE* f = std::fopen("prototype_labgo.txt", "rb"); f != nullptr) {
        got = std::fscanf(f, "%15s %f %f %f", word, &a, &b, &c);
        std::fclose(f);
    }
    const std::string what(word);
    std::uint32_t ms = 0;
    if (what == "at" && got >= 4) {
        go.mode = 1;
        go.x = a;
        go.z = b;
        ms = static_cast<std::uint32_t>(c);
    } else if ((what == "person" || what == "car" || what == "prop") && got >= 2) {
        go.mode = what == "person" ? 2 : what == "car" ? 3 : 4;
        ms = static_cast<std::uint32_t>(a);
    }
    go.untilMs = GetTickCount64() + ms;
    BR_LOG_INFO("[labgo] %s for %u ms", go.mode == 0 ? "stop" : word, ms);
    std::lock_guard<std::mutex> lock(g_labMutex);
    g_labGo = go;
    g_labGoOn.store(go.mode != 0, std::memory_order_relaxed);
}

// Game thread, each read of pad 0 while steering: the stick towards the target, camera-relative.
bool labGoStick(std::int16_t& lx, std::int16_t& ly) {
    LabGo go;
    {
        std::lock_guard<std::mutex> lock(g_labMutex);
        go = g_labGo;
    }
    const std::uint64_t now = GetTickCount64();
    if (go.mode == 0 || now >= go.untilMs) {
        if (go.mode != 0) {
            std::lock_guard<std::mutex> lock(g_labMutex);
            g_labGo.mode = 0;
            g_labGoOn.store(false, std::memory_order_relaxed);
            BR_LOG_INFO("[labgo] over");
        }
        return false;
    }
    Vec3 me{};
    float cam[16];
    if (!playerPosition(me) || !protoCameraXform(cam)) return false;
    float tx = go.x, tz = go.z;
    std::int32_t id = 0;
    if (go.mode != 1 && !labGoTarget(go.mode, tx, tz, id)) {
        lx = ly = 0;
        return true;  // nobody of the kind near: stand still
    }
    float dx = tx - me.x, dz = tz - me.z;
    const float dist = std::sqrt(dx * dx + dz * dz);
    static std::uint64_t saidMs = 0;
    if (now - saidMs >= 1000) {
        saidMs = now;
        BR_LOG_INFO("[labgo] at (%.1f, %.1f), target %d (%.1f, %.1f), %.1f m", me.x, me.z, static_cast<int>(id), tx, tz, dist);
    }
    if (go.mode != 1 && dist < 1.4f) {
        lx = ly = 0;
        return true;
    }
    if (dist < 0.01f) return false;
    dx /= dist;
    dz /= dist;
    // The camera's rows: right, up, forward (row-major, row-vector), on the ground plane.
    float fx = cam[8], fz = cam[10], rx = cam[0], rz = cam[2];
    const float fl = std::sqrt(fx * fx + fz * fz), rl = std::sqrt(rx * rx + rz * rz);
    if (fl < 1e-3f || rl < 1e-3f) return false;
    fx /= fl; fz /= fl; rx /= rl; rz /= rl;
    const float sx = dx * rx + dz * rz, sy = dx * fx + dz * fz;
    lx = static_cast<std::int16_t>((std::max)(-1.0f, (std::min)(1.0f, sx)) * 32767.0f);
    ly = static_cast<std::int16_t>((std::max)(-1.0f, (std::min)(1.0f, sy)) * 32767.0f);
    return true;
}

// Bridge thread, once a second.
void pollLabPad() {
    pollLabGo();
    static bool first = true;
    static FILETIME seen{};
    WIN32_FILE_ATTRIBUTE_DATA info{};
    const bool have = GetFileAttributesExA("prototype_labpad.txt", GetFileExInfoStandard, &info) != 0;
    const FILETIME stamp = have ? info.ftLastWriteTime : FILETIME{};
    const bool changed = stamp.dwLowDateTime != seen.dwLowDateTime || stamp.dwHighDateTime != seen.dwHighDateTime;
    seen = stamp;
    if (first) {
        first = false;
        return;
    }
    if (!have || !changed) return;
    std::vector<LabStep> steps;
    std::uint32_t end = 0;
    if (FILE* f = std::fopen("prototype_labpad.txt", "rb"); f != nullptr) {
        char line[160];
        while (std::fgets(line, sizeof(line), f) != nullptr && steps.size() < 64) {
            unsigned start = 0, length = 0;
            char names[96] = {};
            float x = 0.0f, y = 0.0f, u = 0.0f, v = 0.0f;
            const int got = std::sscanf(line, "%u %u %95s %f %f %f %f", &start, &length, names, &x, &y, &u, &v);
            if (got < 3 || length == 0) continue;
            LabStep step{start, length, 0, 0, 0, got >= 5, got >= 7, 0, 0, 0, 0};
            const auto axis = [](float a) { return static_cast<std::int16_t>((std::max)(-1.0f, (std::min)(1.0f, a)) * 32767.0f); };
            if (step.stick) {
                step.lx = axis(x);
                step.ly = axis(y);
            }
            if (step.look) {
                step.rx = axis(u);
                step.ry = axis(v);
            }
            for (char* token = std::strtok(names, "+"); token != nullptr; token = std::strtok(nullptr, "+")) {
                for (char* c = token; *c; ++c) *c = static_cast<char>(std::toupper(static_cast<unsigned char>(*c)));
                const std::string name(token);
                if (name == "A") step.buttons |= kBtnA;
                else if (name == "B") step.buttons |= kBtnB;
                else if (name == "X") step.buttons |= kBtnX;
                else if (name == "Y") step.buttons |= kBtnY;
                else if (name == "LB") step.buttons |= kBtnLeftShoulder;
                else if (name == "RB") step.buttons |= kBtnRightShoulder;
                else if (name == "LS") step.buttons |= kBtnLeftThumb;
                else if (name == "RS") step.buttons |= kBtnRightThumb;
                else if (name == "UP") step.buttons |= kBtnDpadUp;
                else if (name == "DOWN") step.buttons |= kBtnDpadDown;
                else if (name == "LEFT") step.buttons |= kBtnDpadLeft;
                else if (name == "RIGHT") step.buttons |= kBtnDpadRight;
                else if (name == "START") step.buttons |= kBtnStart;
                else if (name == "BACK") step.buttons |= kBtnBack;
                else if (name == "LT") step.lt = 255;
                else if (name == "RT") step.rt = 255;
            }
            end = (std::max)(end, start + length);
            steps.push_back(step);
        }
        std::fclose(f);
    }
    BR_LOG_INFO("[labpad] script of %u steps over %u ms%s", static_cast<unsigned>(steps.size()), end,
                steps.empty() ? " - nothing to run" : "");
    std::lock_guard<std::mutex> lock(g_labMutex);
    g_labSteps = std::move(steps);
    g_labStartMs = GetTickCount64();
    g_labEndMs = end + 200;   // the pad stays the script's (all up) a moment past its last step
    g_labLoaded.store(!g_labSteps.empty(), std::memory_order_relaxed);
}

// Game thread, each read of pad 0: true while a script runs, with what the pad holds now.
bool labPadScript(LabPadNow& out);
bool labPadSample(LabPadNow& out) {
    out = LabPadNow{};
    const bool script = g_labLoaded.load(std::memory_order_relaxed) && labPadScript(out);
    std::int16_t lx = 0, ly = 0;
    if (g_labGoOn.load(std::memory_order_relaxed) && labGoStick(lx, ly)) {
        out.stick = true;
        out.lx = lx;
        out.ly = ly;
        return true;
    }
    return script;
}

bool labPadScript(LabPadNow& out) {
    static std::uint16_t saidButtons = 0xFFFF;
    std::lock_guard<std::mutex> lock(g_labMutex);
    const std::uint64_t elapsed = GetTickCount64() - g_labStartMs;
    if (elapsed >= g_labEndMs) {
        g_labLoaded.store(false, std::memory_order_relaxed);
        saidButtons = 0xFFFF;
        BR_LOG_INFO("[labpad] script over");
        return false;
    }
    for (const LabStep& step : g_labSteps) {
        if (elapsed < step.startMs || elapsed >= step.startMs + step.lengthMs) continue;
        out.buttons |= step.buttons;
        out.lt = (std::max)(out.lt, step.lt);
        out.rt = (std::max)(out.rt, step.rt);
        if (step.stick) {
            out.stick = true;
            out.lx = step.lx;
            out.ly = step.ly;
        }
        if (step.look) {
            out.look = true;
            out.rx = step.rx;
            out.ry = step.ry;
        }
    }
    const std::uint16_t key = static_cast<std::uint16_t>(out.buttons ^ (out.lt ? 1 : 0) ^ (out.rt ? 2 : 0) ^ (out.stick ? 4 : 0));
    if (key != saidButtons) {
        saidButtons = key;
        BR_LOG_INFO("[labpad] %u ms: buttons 0x%04X lt %u rt %u stick (%.2f, %.2f)", static_cast<unsigned>(elapsed), out.buttons,
                    static_cast<unsigned>(out.lt), static_cast<unsigned>(out.rt), out.lx / 32767.0f, out.ly / 32767.0f);
    }
    return true;
}

// --- Focus-gate diagnostic: InputSystem per-frame update (vtable[1] of
// engine::controller::InputSystem, 0x107DF960). If this runs while Prototype is
// unfocused, the gate is downstream (mapped input -> player intent); if it does not,
// the gate is upstream. Prologue is two whole instructions (7 bytes), safe to detour.
constexpr std::uintptr_t kFnInputUpdate = 0x107DF960u;
constexpr std::size_t kPatchLenInputUpdate = 7;  // add [ecx+0x38],1 ; mov ecx,[ecx+0x44]
typedef void(__fastcall* InputUpdateFn)(void*, void*);
InputUpdateFn g_origInputUpdate = nullptr;
std::atomic<std::uint32_t> g_inputUpdateCalls{0};

// Option-1 focus unblock: while injection is active, keep the engine's focus state
// set by dropping the exe's EngineWindowFocus(0) notification (engine function hook,
// not OS focus stealing). Needed because the exe re-asserts unfocused continuously.
constexpr std::uintptr_t kFnWindowFocus = 0x1085E6D0u;
constexpr std::size_t kPatchLenFocus = 5;  // push ebx; mov ebx,[esp+8]
typedef void(__cdecl* EngineFocusFn)(int);
EngineFocusFn g_origFocus = nullptr;
std::atomic<bool> g_focusForced{false};

// --- Background pad input: the unfocused-input gate --------------------------------
// The pad manager's update (0x10649EC0) calls 0x10649D90(pad, active) for each of
// the 4 pads, with `active` = the manager's +0x100 byte (when +0x101 is set; getter
// 0x10648790), which is 0 while Prototype is not the active window. 0x10649D90 always
// reads XInput, but with active == 0 it feeds an all-zero pad to every control
// (0x10649C90) instead of the real state - so Mercer ignored GTA's stick (and the pad)
// whenever GTA had focus, even though the device was polled. While the bridge drives the
// pad we force `active` to 1. 0x10649D90 is __thiscall(pad, byte active), ret 4; the
// caller pushes all of EAX but only AL is set, so test/set the BYTE.
// prototype_bgpad.txt "0" disables (default on).
constexpr std::uintptr_t kFnPadUpdate = 0x10649D90u;
constexpr std::size_t kPatchLenPadUpdate = 5;  // sub esp,0x24 ; push esi ; push edi
const std::uint8_t kPadUpdatePrologue[kPatchLenPadUpdate] = {0x83, 0xEC, 0x24, 0x56, 0x57};
void* g_origPadUpdate = nullptr;
volatile long g_forcePadActive = 0;  // plain longs: read/written from the naked hook
volatile long g_padForcedCount = 0;



// What VirtualQuery said of a region, remembered by each thread for one timer tick (~16 ms). Seen 11-28 (the
// game thread sampled 4000 times in a fight, the human: "orititypes fps does drops still sometimes"): 88% of the
// samples in ntdll - every safeRead asked the kernel first, thousands of times a run. A read inside a region
// asked about this tick is a plain copy, guarded in case the memory went meanwhile.
struct ReadRegion {
    std::uintptr_t begin, end;
    bool readable;
};
thread_local ReadRegion t_readRegions[32];
thread_local unsigned t_readRegionCount = 0, t_readRegionNext = 0;
thread_local std::uint64_t t_readRegionTick = 0;

bool guardedCopy(void* out, std::uintptr_t address, std::size_t size) {
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool safeRead(std::uintptr_t address, void* out, std::size_t size) {
    if (address == 0) return false;
    const std::uint64_t tick = GetTickCount64();
    if (tick != t_readRegionTick) {   // the timer moved on: ask the kernel afresh
        t_readRegionTick = tick;
        t_readRegionCount = 0;
        t_readRegionNext = 0;
    }
    for (unsigned i = 0; i < t_readRegionCount; ++i) {
        const ReadRegion& r = t_readRegions[i];
        if (address >= r.begin && address < r.end) {
            if (!r.readable || address + size > r.end) return false;
            return guardedCopy(out, address, size);
        }
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == 0) return false;
    ReadRegion& r = t_readRegions[t_readRegionNext];
    t_readRegionNext = (t_readRegionNext + 1) % 32;
    if (t_readRegionCount < 32) ++t_readRegionCount;
    r.begin = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
    r.end = r.begin + mbi.RegionSize;
    r.readable = mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0;
    if (!r.readable || address + size > r.end) return false;
    // A review, 11-29: this first read was a bare memcpy; the region can go between VirtualQuery and the copy too.
    return guardedCopy(out, address, size);
}

bool safeWrite(std::uintptr_t address, const void* src, std::size_t size) {
    if (address == 0) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    const DWORD prot = mbi.Protect & 0xFFu;
    if (prot != PAGE_READWRITE && prot != PAGE_WRITECOPY && prot != PAGE_EXECUTE_READWRITE &&
        prot != PAGE_EXECUTE_WRITECOPY) {
        return false;
    }
    const std::uintptr_t end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (address + size > end) return false;
    __try {
        std::memcpy(reinterpret_cast<void*>(address), src, size);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

std::uint32_t readU32(std::uintptr_t address) {
    std::uint32_t value = 0;
    safeRead(address, &value, sizeof(value));
    return value;
}

std::uint16_t readU16(std::uintptr_t address) {
    std::uint16_t value = 0;
    safeRead(address, &value, sizeof(value));
    return value;
}

// Engine handle validity rule (0x100B77B0 / 0x10896E40 / 0x10826330):
//   handle = (generation << 16) | index
//   valid  = index != 0xFFFF
//            && handleTable[index].generation == generation
//            && handleTable[index].object != 0
// The engine enforces this everywhere, so a generation mismatch means the object
// is genuinely stale - it must NOT be used (no index-only fallback).
bool resolveHandle(std::uint32_t table, std::uint32_t handle, std::uint32_t& outObject) {
    const std::uint16_t index = static_cast<std::uint16_t>(handle & 0xFFFFu);
    const std::uint16_t generation = static_cast<std::uint16_t>(handle >> 16);
    if (index == 0xFFFFu) return false;

    const std::uint32_t entry = table + static_cast<std::uint32_t>(index) * 8u;
    if (readU16(entry + 4) != generation) return false;
    const std::uint32_t object = readU32(entry);
    if (object < 0x10000) return false;
    outObject = object;
    return true;
}

// Mercer's GameObject through playerHandle(). A review, 11-29: before a player is tracked playerHandle()
// is 0, which the rule above reads as slot 0 / generation 0 - some other object - so 0 is "no Mercer".
bool resolvePlayer(std::uint32_t table, std::uint32_t& outObject) {
    const std::uint32_t handle = playerHandle();
    return handle != 0 && resolveHandle(table, handle, outObject);
}

// Resolve the controlled object owned by `owner` exactly as the engine does in
// 0x10896E40:
//   1. owner's active handle at +0x20 (validated);
//   2. else the ControlledObjectStack top of PoiManager record `owner+0x10`
//      (count at record+0x10, slots 0..3 at record+0x00).
// `via` reports which step matched ("handle", "stack", "none").
std::uint32_t resolveFromOwner(std::uint32_t owner, std::uint32_t table, const char** via) {
    *via = "none";
    if (owner < 0x10000) return 0;

    std::uint32_t object = 0;
    const std::uint32_t handle = readU32(owner + 0x20);
    if (resolveHandle(table, handle, object)) {
        *via = "handle";
        return object;
    }

    const std::uint32_t base = readU32(g_base + (kPlayerArray - kGhidraBase));
    const std::uint32_t count = readU32(g_base + (kPlayerCount - kGhidraBase));
    const std::uint32_t index = readU32(owner + 0x10);
    if (base < 0x10000 || count == 0 || count > 8 || index >= count) return 0;

    const std::uint32_t record = base + index * kRecordStride;
    const std::uint32_t stackCount = readU32(record + 0x10);
    if (stackCount >= 1 && stackCount <= 4) {
        const std::uint32_t stackHandle = readU32(record + (stackCount - 1) * 4);
        if (resolveHandle(table, stackHandle, object)) {
            *via = "stack";
            return object;
        }
    }
    return 0;
}

// Re-resolve the currently controlled GameObject. Candidate owners, in priority
// order: the object captured from 0x10896E40 (authoritative), then the
// SimulationDriver singletons. Never cached; re-read every call.
std::uint32_t resolveControlledGameObject() {
    if (g_base == 0) return 0;
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    if (table < 0x10000) return 0;

    const std::uint32_t hookOwner = g_ownerFromHook.load(std::memory_order_relaxed);
    const std::uint32_t ownerActive = readU32(g_base + (kSimDriverB - kGhidraBase));
    const std::uint32_t ownerDefault = readU32(g_base + (kSimDriverA - kGhidraBase));

    std::uint32_t owners[3] = {0, 0, 0};
    int ownerCount = 0;
    auto addOwner = [&](std::uint32_t candidate) {
        if (candidate < 0x10000 || ownerCount >= 3) return;
        for (int i = 0; i < ownerCount; ++i) {
            if (owners[i] == candidate) return;
        }
        owners[ownerCount++] = candidate;
    };
    addOwner(hookOwner);
    addOwner(ownerActive);
    addOwner(ownerDefault);

    std::uint32_t object = 0;
    std::uint32_t owner = 0;
    const char* via = "none";

    // Pass 1: a validated direct +0x20 handle on any owner.
    for (int i = 0; i < ownerCount && object == 0; ++i) {
        std::uint32_t found = 0;
        if (resolveHandle(table, readU32(owners[i] + 0x20), found)) {
            object = found;
            owner = owners[i];
            via = "handle";
        }
    }
    // Pass 2: engine 0x10896E40 stack fallback.
    for (int i = 0; i < ownerCount && object == 0; ++i) {
        const char* candidateVia = "none";
        const std::uint32_t found = resolveFromOwner(owners[i], table, &candidateVia);
        if (found != 0) {
            object = found;
            owner = owners[i];
            via = candidateVia;
        }
    }

    const auto handleFor = [&](std::uint32_t o) {
        return (o >= 0x10000) ? readU32(o + 0x20) : 0;
    };

    static std::uint32_t lastHook = 0, lastActive = 0, lastDefault = 0, lastObject = 0;
    static std::uint64_t lastLog = 0;
    const std::uint64_t now = GetTickCount64();
    if (hookOwner != lastHook || ownerActive != lastActive || ownerDefault != lastDefault ||
        object != lastObject || now - lastLog >= 5000) {
        lastHook = hookOwner;
        lastActive = ownerActive;
        lastDefault = ownerDefault;
        lastObject = object;
        lastLog = now;
        BR_LOG_INFO("[hook] owner hook=0x%08X (h=0x%08X) active=0x%08X (h=0x%08X) "
                    "default=0x%08X (h=0x%08X) -> obj=0x%08X via=%s",
                    hookOwner, handleFor(hookOwner), ownerActive, handleFor(ownerActive),
                    ownerDefault, handleFor(ownerDefault), object, via);
    }
    return object;
}

// The player's render actor does NOT carry an Attribute<Drawable> (verified: the
// controlled GameObject and all GameObjects near the camera report drawableAttr=0),
// so the Drawable link cannot identify the player. The active proto::ChaseCamera
// does track the player, and its follow target (+0xE4) is a usable world position.
// The camera is a unique instance; locate it by its vtable and cache the address.
bool validCamera(std::uint32_t cam) {
    if (cam < 0x10000) return false;
    const std::uint32_t vtable =
        static_cast<std::uint32_t>(g_base + (kChaseCameraVtable - kGhidraBase));
    if (readU32(cam) != vtable) return false;
    float p[3];
    if (!safeRead(cam + kCameraFocusOffset, p, sizeof(p))) return false;
    for (float value : p) {
        if (!std::isfinite(value) || std::fabs(value) > 100000.0f) return false;
    }
    return true;
}

// True if this camera's followed GameObject handle resolves (engine gen rule) to a
// GameObject carrying a valid Attribute<Matrix>. This selects the ACTIVE chase
// camera among any instances that merely share the vtable.
bool cameraFollowValid(std::uint32_t cam) {
    if (g_base == 0 || cam < 0x10000) return false;
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    if (table < 0x10000) return false;
    const std::uint32_t handle = readU32(cam + kCameraFollowHandle);
    const std::uint32_t index = handle & 0xFFFFu;
    if (index == 0xFFFFu) return false;
    const std::uint32_t entry = table + index * 8u;
    if (readU16(entry + 4) != static_cast<std::uint16_t>(handle >> 16)) return false;
    const std::uint32_t go = readU32(entry);
    if (go < 0x10000) return false;
    const std::uint32_t attr = readU32(go + 0x1C);
    const std::uint32_t matrixVt =
        static_cast<std::uint32_t>(g_base + (kMatrixAttrVtable - kGhidraBase));
    return attr >= 0x10000 && readU32(attr) == matrixVt;
}

std::uint32_t scanForChaseCamera() {
    if (g_base == 0) return 0;
    const std::uint32_t vtable =
        static_cast<std::uint32_t>(g_base + (kChaseCameraVtable - kGhidraBase));
    const std::uintptr_t engineLo = g_base;
    const std::uintptr_t engineHi = g_base + 0x1424000;

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(si.lpMinimumApplicationAddress);
    const std::uintptr_t maxAddr = reinterpret_cast<std::uintptr_t>(si.lpMaximumApplicationAddress);
    std::vector<std::uint8_t> buffer(1u << 20);
    std::uint32_t fallback = 0;

    while (addr < maxAddr) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
        const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const std::uintptr_t size = mbi.RegionSize;
        const bool readable = mbi.State == MEM_COMMIT &&
                              !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                              (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE |
                                              PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE));
        const bool inEngine = base < engineHi && (base + size) > engineLo;
        if (readable && mbi.Type == MEM_PRIVATE && !inEngine) {
            for (std::uintptr_t off = 0; off < size; off += buffer.size()) {
                const std::size_t chunk = static_cast<std::size_t>(
                    (size - off) < buffer.size() ? (size - off) : buffer.size());
                // Not memcpy: this is the bridge thread, and the game frees memory while it loads
                // (seen twice with both games: a read fault in this copy, Prototype gone). The
                // OS' own copy fails instead of faulting.
                SIZE_T got = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(base + off), buffer.data(), chunk, &got) ||
                    got != chunk) {
                    continue;
                }
                for (std::size_t i = 0; i + 4 <= chunk; i += 4) {
                    if (std::memcmp(buffer.data() + i, &vtable, 4) != 0) continue;
                    const std::uint32_t candidate = static_cast<std::uint32_t>(base + off + i);
                    if (validCamera(candidate)) {
                        if (cameraFollowValid(candidate)) return candidate;  // active camera
                        if (fallback == 0) fallback = candidate;
                    }
                }
            }
        }
        const std::uintptr_t next = base + size;
        if (next <= addr) break;
        addr = next;
    }
    return fallback;
}

// One-shot: locate proto::GameCamera instances (vtable 0x10DF3F24) and dump the
// first few, to find the render camera's view/projection for reprojection.
void dumpGameCamerasOnce() {
    static bool done = false;
    if (done || g_base == 0) return;
    done = true;
    const std::uint32_t vtable =
        static_cast<std::uint32_t>(g_base + (kGameCameraVtable - kGhidraBase));
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(si.lpMinimumApplicationAddress);
    const std::uintptr_t maxAddr = reinterpret_cast<std::uintptr_t>(si.lpMaximumApplicationAddress);
    const std::uintptr_t engineLo = g_base;
    const std::uintptr_t engineHi = g_base + 0x1424000;
    std::vector<std::uint8_t> buffer(1u << 20);
    int found = 0;
    while (addr < maxAddr && found < 4) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
        const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const std::uintptr_t size = mbi.RegionSize;
        const bool readable = mbi.State == MEM_COMMIT &&
                              !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                              (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE |
                                              PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE));
        const bool inEngine = base < engineHi && (base + size) > engineLo;
        if (readable && mbi.Type == MEM_PRIVATE && !inEngine) {
            for (std::uintptr_t off = 0; off < size; off += buffer.size()) {
                const std::size_t chunk = static_cast<std::size_t>(
                    (size - off) < buffer.size() ? (size - off) : buffer.size());
                // Not memcpy: this is the bridge thread, and the game frees memory while it loads
                // (seen twice with both games: a read fault in this copy, Prototype gone). The
                // OS' own copy fails instead of faulting.
                SIZE_T got = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(base + off), buffer.data(), chunk, &got) ||
                    got != chunk) {
                    continue;
                }
                for (std::size_t i = 0; i + 4 <= chunk; i += 4) {
                    if (std::memcmp(buffer.data() + i, &vtable, 4) != 0) continue;
                    const std::uint32_t obj = static_cast<std::uint32_t>(base + off + i);
                    BR_LOG_INFO("[camdump2] GameCamera 0x%08X:", obj);
                    for (std::uint32_t o = 0; o < 0x120; o += 0x30) {
                        BR_LOG_INFO("[camdump2] +%03X: %08X %08X %08X %08X %08X %08X %08X %08X "
                                    "%08X %08X %08X %08X",
                                    o, readU32(obj + o + 0), readU32(obj + o + 4),
                                    readU32(obj + o + 8), readU32(obj + o + 12),
                                    readU32(obj + o + 16), readU32(obj + o + 20),
                                    readU32(obj + o + 24), readU32(obj + o + 28),
                                    readU32(obj + o + 32), readU32(obj + o + 36),
                                    readU32(obj + o + 40), readU32(obj + o + 44));
                    }
                    if (++found >= 4) return;
                }
            }
        }
        const std::uintptr_t next = base + size;
        if (next <= addr) break;
        addr = next;
    }
}


// One-shot: dump the render-view object the Ghidra pass located (global at engine
// RVA 0x11bb9e0). Two 4x4 matrices are expected at +0x00 and +0x90, FOV at
// +0x14/+0x18/+0x1c, aspect-scaled FOV at +0x28/+0x2c, frustum block at +0x30..0x4c.
void dumpRenderViewOnce() {
    static bool done = false;
    if (done || g_base == 0) return;
    done = true;
    const std::uint32_t global = static_cast<std::uint32_t>(g_base + (0x10DEB1C0u - 0x10000000u));
    const std::uint32_t asPointer = readU32(global);
    BR_LOG_INFO("[rv] global 0x%08X value=0x%08X", global, asPointer);

    auto dump = [](const char* tag, std::uint32_t obj) {
        BR_LOG_INFO("[rv] %s obj 0x%08X:", tag, obj);
        for (std::uint32_t off = 0; off < 0x120; off += 0x30) {
            BR_LOG_INFO("[rv]   +%03X: %08X %08X %08X %08X %08X %08X %08X %08X "
                        "%08X %08X %08X %08X",
                        off, readU32(obj + off + 0), readU32(obj + off + 4),
                        readU32(obj + off + 8), readU32(obj + off + 12),
                        readU32(obj + off + 16), readU32(obj + off + 20),
                        readU32(obj + off + 24), readU32(obj + off + 28),
                        readU32(obj + off + 32), readU32(obj + off + 36),
                        readU32(obj + off + 40), readU32(obj + off + 44));
        }
    };
    // The object may be embedded at the global, or the global may hold a pointer.
    dump("global", global);
    if (asPointer >= 0x10000 && asPointer < 0x7FFF0000u && asPointer != global) {
        dump("deref", asPointer);
    }
}

// One-shot: locate the active pure3d::Camera (the render camera found by the
// Ghidra pass) and dump its two 4x4 matrices (+0x00, +0x90) and FOV fields.
void dumpPure3DCameraOnce() {
    static bool done = false;
    if (done || g_base == 0) return;
    // Wait for gameplay so we dump the LIVE render camera, not a default/menu one.
    Vec3 pp{};
    if (!playerPosition(pp)) return;
    done = true;
    const std::uint32_t vtable =
        static_cast<std::uint32_t>(g_base + (kPure3DCameraVtable - kGhidraBase));
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(si.lpMinimumApplicationAddress);
    const std::uintptr_t maxAddr = reinterpret_cast<std::uintptr_t>(si.lpMaximumApplicationAddress);
    const std::uintptr_t engineLo = g_base;
    const std::uintptr_t engineHi = g_base + 0x1424000;
    std::vector<std::uint8_t> buffer(1u << 20);
    int found = 0;
    while (addr < maxAddr && found < 3) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
        const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const std::uintptr_t size = mbi.RegionSize;
        const bool readable = mbi.State == MEM_COMMIT &&
                              !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                              (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE |
                                              PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE));
        const bool inEngine = base < engineHi && (base + size) > engineLo;
        if (readable && mbi.Type == MEM_PRIVATE && !inEngine) {
            for (std::uintptr_t off = 0; off < size; off += buffer.size()) {
                const std::size_t chunk = static_cast<std::size_t>(
                    (size - off) < buffer.size() ? (size - off) : buffer.size());
                // Not memcpy: this is the bridge thread, and the game frees memory while it loads
                // (seen twice with both games: a read fault in this copy, Prototype gone). The
                // OS' own copy fails instead of faulting.
                SIZE_T got = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(base + off), buffer.data(), chunk, &got) ||
                    got != chunk) {
                    continue;
                }
                for (std::size_t i = 0; i + 4 <= chunk; i += 4) {
                    if (std::memcmp(buffer.data() + i, &vtable, 4) != 0) continue;
                    const std::uint32_t obj = static_cast<std::uint32_t>(base + off + i);
                    BR_LOG_INFO("[p3d] pure3d::Camera 0x%08X:", obj);
                    // fov/scalar fields
                    BR_LOG_INFO("[p3d] +10=%08X +14=%08X +18=%08X +1C=%08X +20=%08X +24=%08X "
                                "+28=%08X +2C=%08X",
                                readU32(obj + 0x10), readU32(obj + 0x14), readU32(obj + 0x18),
                                readU32(obj + 0x1C), readU32(obj + 0x20), readU32(obj + 0x24),
                                readU32(obj + 0x28), readU32(obj + 0x2C));
                    // matrix at +0
                    for (std::uint32_t r = 0; r < 4; ++r) {
                        BR_LOG_INFO("[p3d] m0[%u] %08X %08X %08X %08X", r,
                                    readU32(obj + r * 16 + 0), readU32(obj + r * 16 + 4),
                                    readU32(obj + r * 16 + 8), readU32(obj + r * 16 + 12));
                    }
                    // matrix at +0x90
                    for (std::uint32_t r = 0; r < 4; ++r) {
                        BR_LOG_INFO("[p3d] m90[%u] %08X %08X %08X %08X", r,
                                    readU32(obj + 0x90 + r * 16 + 0),
                                    readU32(obj + 0x90 + r * 16 + 4),
                                    readU32(obj + 0x90 + r * 16 + 8),
                                    readU32(obj + 0x90 + r * 16 + 12));
                    }
                    if (++found >= 3) return;
                }
            }
        }
        const std::uintptr_t next = base + size;
        if (next <= addr) break;
        addr = next;
    }
}

extern std::atomic<std::uint32_t> g_viewThis;  // defined below (render-view capture)

// Dump the live render-view object captured by HookedViewPush (with the player position for
// same-frame correlation). A review, 11-29: it logged 9 lines every 2 s for the whole session; now
// once per new view object.
void dumpViewOnce() {
    static std::uint32_t lastObj = 0;
    const std::uint32_t obj = g_viewThis.load(std::memory_order_relaxed);
    if (obj < 0x10000 || obj == lastObj) return;
    lastObj = obj;
    Vec3 pp{};
    const bool haveP = playerPosition(pp);
    BR_LOG_INFO("[view] render-view object 0x%08X player=(%.2f,%.2f,%.2f) haveP=%d:",
                obj, pp.x, pp.y, pp.z, haveP ? 1 : 0);
    for (std::uint32_t r = 0; r < 4; ++r) {
        BR_LOG_INFO("[view] m0[%u] %08X %08X %08X %08X", r,
                    readU32(obj + r * 16), readU32(obj + r * 16 + 4),
                    readU32(obj + r * 16 + 8), readU32(obj + r * 16 + 12));
    }
    for (std::uint32_t r = 0; r < 4; ++r) {
        BR_LOG_INFO("[view] m90[%u] %08X %08X %08X %08X", r,
                    readU32(obj + 0x90 + r * 16), readU32(obj + 0x90 + r * 16 + 4),
                    readU32(obj + 0x90 + r * 16 + 8), readU32(obj + 0x90 + r * 16 + 12));
    }
    BR_LOG_INFO("[view] +14=%08X +18=%08X +1C=%08X +20=%08X +24=%08X +28=%08X +2C=%08X",
                readU32(obj + 0x14), readU32(obj + 0x18), readU32(obj + 0x1C),
                readU32(obj + 0x20), readU32(obj + 0x24), readU32(obj + 0x28),
                readU32(obj + 0x2C));
}

std::uint32_t findAttribute(std::uint32_t go, std::uintptr_t nameAddr) {
    if (g_base == 0 || go < 0x10000) return 0;
    const std::uint32_t k0 = readU32(nameAddr);
    const std::uint32_t k1 = readU32(nameAddr + 4);
    if (k0 == 0 && k1 == 0) return 0;

    auto scan = [&](std::uint32_t begin, std::uint32_t end) -> std::uint32_t {
        if (begin < 0x10000 || end < begin || (end - begin) > 0x4000) return 0;
        for (std::uint32_t e = begin; e + 0x10 <= end; e += 0x10) {
            if (readU32(e) == k0 && readU32(e + 4) == k1) return readU32(e + 8);
        }
        return 0;
    };

    std::uint32_t result = scan(readU32(go + 0x08), readU32(go + 0x0C));
    if (result != 0) return result;

    const std::uint32_t list = readU32(go + 0x18);
    if (list >= 0x10000) {
        result = scan(readU32(list), readU32(list + 4));
    }
    return result;
}

// Controlled GameObject -> Attribute<engine::render::Drawable> -> Drawable*.
std::uint32_t resolvePlayerDrawable() {
    const std::uint32_t go = resolveControlledGameObject();
    if (go == 0) return 0;

    const std::uint32_t matrixAttr =
        findAttribute(go, g_base + (kMatrixAttrName - kGhidraBase));
    const std::uint32_t drawableAttr =
        findAttribute(go, g_base + (kDrawableAttrName - kGhidraBase));
    const std::uint32_t drawable = (drawableAttr >= 0x10000) ? readU32(drawableAttr + 0x04) : 0;
    const std::uint32_t drawableVt = (drawable >= 0x10000) ? readU32(drawable) : 0;

    static std::uint32_t lastGo = 0;
    if (go != lastGo) {
        lastGo = go;
        BR_LOG_INFO("[hook] probe go=0x%08X matrixViaLookup=0x%08X matrixField=0x%08X "
                    "drawableAttr=0x%08X drawable=0x%08X vt=0x%08X",
                    go, matrixAttr, readU32(go + 0x1C), drawableAttr, drawable, drawableVt);
    }

    if (drawableAttr < 0x10000) return 0;
    if (drawable < 0x10000) return 0;
    // A review, 11-29: these image bounds were absolute (preferred base); rebased like the rest of the file.
    if (drawableVt < g_base || drawableVt > g_base + (0x11424000u - kGhidraBase)) return 0;
    return drawable;
}

// --- Thread survey + sim-thread jobs (GTA world collision, step 1) --------------------
// Engine script bindings (go_*) are plain cdecl functions that deliver a message to a
// GameObject synchronously (0x107E0810 calls the object's handler on the spot), so they
// must run on the thread that simulates objects. The world-matrix broadcast hook is the
// candidate; the survey logs which thread each hook runs on so that can be confirmed before
// any job is enabled.
std::atomic<std::uint32_t> g_tidWorldMatrix{0};
std::atomic<std::uint32_t> g_tidViewPush{0};

// go_EnableBuildingCollision(handle, enable): handler 0x10286C60 (binding thunk 0x1004D167).
constexpr std::uintptr_t kFnEnableBuildingCollision = 0x10286C60u;
typedef void(__cdecl* EnableBuildingCollisionFn)(std::uint32_t handle, int enable);
// prototype_buildingcollision.txt: "0" = Mercer ignores Prototype's buildings, "1" = normal.
// Absent = no call at all (the default, until the survey confirms the thread).
std::atomic<int> g_buildingCollisionWanted{-1};
int g_buildingCollisionApplied = -1;               // sim-job thread only
std::uint32_t g_buildingCollisionAppliedHandle = 0;
// Mercer's handle in the form the go_* bindings take (verified, see bindingHandleForPlayer).
std::atomic<std::uint32_t> g_bindingHandle{0};

// The bindings' handle (0x107EF210) puts the handle-table INDEX in the HIGH 16 bits and the
// generation in the low 16. The tracked follow handle may be stored the other way round, so
// try both halves and keep the one whose table entry holds Mercer's own GameObject (the
// table at [0x1128348C] is 8-byte entries {GameObject*, u16 gen}, end pointer at +0xC000).
std::uint32_t bindingHandleForPlayer() {
    const std::uint32_t h = g_followHandle.load(std::memory_order_relaxed);
    const std::uint32_t go = g_followObject.load(std::memory_order_relaxed);
    if (h == 0 || go < 0x10000u) return 0;
    const std::uint32_t table = readU32(g_base + (0x1128348Cu - kGhidraBase));
    if (table < 0x10000u) return 0;
    const std::uint32_t tableEnd = readU32(table + 0xC000u);
    const std::uint32_t count = (tableEnd > table) ? (tableEnd - table) / 8u : 0u;
    const std::uint32_t candidates[2] = {h, (h << 16) | (h >> 16)};
    for (const std::uint32_t c : candidates) {
        const std::uint32_t index = c >> 16;
        if (index == 0xFFFFu || index >= count) continue;
        const std::uintptr_t entry = table + index * 8u;
        if (readU32(entry) == go && readU16(entry + 4) == static_cast<std::uint16_t>(c & 0xFFFFu)) {
            return c;
        }
    }
    return 0;
}

bool callEnableBuildingCollision(std::uint32_t handle, int enable) {
    __try {
        reinterpret_cast<EnableBuildingCollisionFn>(
            g_base + (kFnEnableBuildingCollision - kGhidraBase))(handle, enable);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// go_Teleport(handle, x, y, z, dx, dy, dz): handler 0x1086A8A0. Posts a new transform built
// from the position and a look-at of the direction; a zero direction logs "Must have
// non-zero direction vector." and resets the rotation, so always pass Mercer's facing.
constexpr std::uintptr_t kFnTeleport = 0x1086A8A0u;
typedef void(__cdecl* TeleportFn)(std::uint32_t handle, float x, float y, float z, float dx,
                                  float dy, float dz);
// A review, 11-29: x, z and seq were three separate atomics, so the sim thread could pair a new seq with
// the previous x/z. They are now written and read together under one small lock.
std::mutex g_wallMutex;
std::uint64_t g_wallSeq = 0;  // under g_wallMutex
float g_wallX = 0.0f;
float g_wallZ = 0.0f;
std::uint64_t g_wallAppliedSeq = 0;  // sim-job thread only

bool callTeleport(std::uint32_t handle, float x, float y, float z, float dx, float dy, float dz) {
    __try {
        reinterpret_cast<TeleportFn>(g_base + (kFnTeleport - kGhidraBase))(handle, x, y, z, dx,
                                                                         dy, dz);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Applies the latest wall correction: new x/z, Mercer's current height and facing.
void runWallJob() {
    std::uint64_t seq = 0;
    float x = 0.0f, z = 0.0f;
    {
        std::lock_guard<std::mutex> lock(g_wallMutex);
        seq = g_wallSeq;
        x = g_wallX;
        z = g_wallZ;
    }
    if (seq == 0 || seq == g_wallAppliedSeq) return;
    // The applied seq is set only once the teleport was called (a review, 11-29: it was set first, so a
    // correction that met no handle or matrix yet was dropped for good). A faulted call is not retried.
    const std::uint32_t handle = g_bindingHandle.load(std::memory_order_relaxed);
    const std::uint32_t pm = g_playerMatrix.load(std::memory_order_relaxed);
    float m[16];
    if (handle == 0 || pm < 0x10000u || !safeRead(pm, m, sizeof(m))) return;
    // Facing: row 0 is the forward axis under the heading convention atan2(m[2], m[0]).
    static int s_dirSign = 0;
    if (s_dirSign == 0) {
        s_dirSign = 1;
        if (FILE* f = std::fopen("prototype_teleportdir.txt", "rb"); f != nullptr) {
            if (std::fgetc(f) == '-') s_dirSign = -1;
            std::fclose(f);
        }
    }
    float dx = m[0] * s_dirSign, dz = m[2] * s_dirSign;
    const float len = std::sqrt(dx * dx + dz * dz);
    if (len < 1e-4f) return;
    dx /= len;
    dz /= len;
    const bool ok = callTeleport(handle, x, m[13], z, dx, 0.0f, dz);
    g_wallAppliedSeq = seq;
    static std::uint64_t lastLog = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - lastLog >= 500 || !ok) {
        lastLog = now;
        BR_LOG_INFO("[walls] teleport seq=%llu from (%.2f,%.2f) to (%.2f,%.2f) y=%.2f "
                    "heading=%.1f -> %s", static_cast<unsigned long long>(seq), m[12], m[14], x, z,
                    m[13], std::atan2(m[2], m[0]) * 57.29578f, ok ? "ok" : "FAULTED (caught)");
    }
}

// LAB: prototype_goto.txt (Prototype folder), written while the bridge runs = "x z" or "x y z" (Prototype
// space, as `[backend] source=PROTOTYPE pos=` prints it): Mercer is put there once, facing as he faces, so a test
// can reach a place in Prototype's world (e.g. past its map edge) without the trip. A file left from an earlier
// run does nothing. GTA's movement re-anchors on a jump that big ("[follow] Prototype position jumped"), so in
// Los Santos he stays where he is; only his Prototype-space position moves.
void runLabGotoJob() {
    static std::uint64_t last = 0;
    static bool first = true;
    static FILETIME seen{};
    const std::uint64_t now = GetTickCount64();
    if (now - last < 1000) return;
    last = now;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    const bool have = GetFileAttributesExA("prototype_goto.txt", GetFileExInfoStandard, &info) != 0;
    const FILETIME stamp = have ? info.ftLastWriteTime : FILETIME{};
    const bool changed = stamp.dwLowDateTime != seen.dwLowDateTime || stamp.dwHighDateTime != seen.dwHighDateTime;
    seen = stamp;
    if (first) {
        first = false;
        return;
    }
    if (!have || !changed) return;
    float v[3] = {};
    int got = 0;
    if (FILE* f = std::fopen("prototype_goto.txt", "r"); f != nullptr) {
        got = std::fscanf(f, "%f %f %f", &v[0], &v[1], &v[2]);
        std::fclose(f);
    }
    const std::uint32_t handle = g_bindingHandle.load(std::memory_order_relaxed);
    const std::uint32_t pm = g_playerMatrix.load(std::memory_order_relaxed);
    float m[16];
    if (handle == 0 || pm < 0x10000u || !safeRead(pm, m, sizeof(m))) {
        BR_LOG_WARN("[goto] prototype_goto.txt: Mercer not bound yet");
        return;
    }
    float x = 0.0f, y = m[13], z = 0.0f;
    if (got == 3) {
        x = v[0];
        y = v[1];
        z = v[2];
    } else if (got == 2) {
        x = v[0];
        z = v[1];
    } else {
        BR_LOG_WARN("[goto] prototype_goto.txt: want \"x z\" or \"x y z\"");
        return;
    }
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || std::fabs(x) > 20000.0f || std::fabs(y) > 5000.0f ||
        std::fabs(z) > 20000.0f) {
        BR_LOG_WARN("[goto] prototype_goto.txt: (%f, %f, %f) is out of range", x, y, z);
        return;
    }
    float dx = m[0], dz = m[2];
    const float len = std::sqrt(dx * dx + dz * dz);
    if (len < 1e-4f) {
        dx = 1.0f;
        dz = 0.0f;
    } else {
        dx /= len;
        dz /= len;
    }
    const bool ok = callTeleport(handle, x, y, z, dx, 0.0f, dz);
    BR_LOG_INFO("[goto] Mercer put at Prototype (%.1f, %.1f, %.1f) from (%.1f, %.1f, %.1f) -> %s", x, y, z, m[12], m[13], m[14],
                ok ? "ok" : "FAULTED (caught)");
}

// --- Obstacle survey (feature 3): what Mercer's wall sensor sees --------------------------
// ObstacleColliderTypeCondition::evaluate (0x100F97B0, thiscall, ret 0x10) gets the wall-sensor
// context (type 0x21007) as its 3rd stack arg: obstacle GameObject handle at +0x0C (internal
// (gen << 16) | index), collider-type mask at +0x88 (bit 16 = Building). The detour logs each
// distinct obstacle once (read-only), so a wall-run on a Manhattan building yields the handle
// of a real Building game object. Prologue: push esi; mov esi,[esp+10h] (5 bytes).
constexpr std::uintptr_t kFnObstacleTypeEval = 0x100F97B0u;
const std::uint8_t kObstacleEvalPrologue[5] = {0x56, 0x8B, 0x74, 0x24, 0x10};
void* g_origObstacleEval = nullptr;

volatile long g_obstacleEvalCalls = 0;
volatile long g_obstacleCtorCalls = 0;

extern "C" void __cdecl noteObstacleContext(std::uint32_t ctx) {
    InterlockedIncrement(&g_obstacleEvalCalls);
    if (ctx < 0x10000u || readU32(ctx + 8) != 0x21007u) return;
    const std::uint32_t handle = readU32(ctx + 0x0C);
    const std::uint32_t mask = readU32(ctx + 0x88);
    // +0x0C turned out to be the sensing character (Mercer's own handle); the per-obstacle data
    // is the mask, so log each distinct (handle, mask) pair once, with a few context fields.
    static std::uint64_t seen[128] = {};
    static int seenCount = 0;
    const std::uint64_t key = (static_cast<std::uint64_t>(handle) << 32) | mask;
    for (int i = 0; i < seenCount; ++i) {
        if (seen[i] == key) return;
    }
    // A review, 11-29: once the table filled, every new pair logged on every call (a hot path); stop instead.
    if (seenCount >= 128) return;
    seen[seenCount++] = key;
    float hit[6] = {};
    safeRead(ctx + 0x18, hit, sizeof(hit));
    BR_LOG_INFO("[obstacle] ctx +18..+2C = (%.2f,%.2f,%.2f) (%.2f,%.2f,%.2f) +10=0x%08X +14=0x%08X "
                "+8C=0x%08X", hit[0], hit[1], hit[2], hit[3], hit[4], hit[5], readU32(ctx + 0x10),
                readU32(ctx + 0x14), readU32(ctx + 0x8C));
    const std::uint32_t table = readU32(g_base + (0x1128348Cu - kGhidraBase));
    const std::uint32_t go = (table >= 0x10000u) ? readU32(table + (handle & 0xFFFFu) * 8u) : 0;
    BR_LOG_INFO("[obstacle] handle=0x%08X go=0x%08X mask=0x%08X%s%s", handle, go, mask,
                (mask & 0x10000u) ? " BUILDING" : "", (mask & 0x400000u) ? " WORLD" : "");
}

// The context constructor (0x100F85B0, thiscall) runs for EVERY wall-sensor result, whichever
// conditions later look at it. At entry the object is still empty, so remember it and read the
// previous one (constructed by now; same thread). Prologue: push esi; push edi; push 0x21007.
constexpr std::uintptr_t kFnObstacleCtxCtor = 0x100F85B0u;
const std::uint8_t kObstacleCtorPrologue[7] = {0x56, 0x57, 0x68, 0x07, 0x10, 0x02, 0x00};
void* g_origObstacleCtor = nullptr;
std::uint32_t g_lastObstacleCtx = 0;

extern "C" void __cdecl noteObstacleCtor(std::uint32_t thisPtr) {
    InterlockedIncrement(&g_obstacleCtorCalls);
    const std::uint32_t prev = g_lastObstacleCtx;
    g_lastObstacleCtx = thisPtr;
    if (prev != 0) noteObstacleContext(prev);
}

__declspec(naked) void HookedObstacleCtor() {
    __asm {
        pushad
        push ecx                              // this
        call noteObstacleCtor
        add  esp, 4
        popad
        jmp  dword ptr [g_origObstacleCtor]
    }
}

// --- Wall-cache survey: GetCachedWallCollisionMessage (type 0x1D, vtable 0x10D9D190) ------------
// The engine queries Mercer's character for its cached wall and reads the answer back through
// small getters; 0x100A5D00 copies the vector at +0x18 (prologue mov eax,[esp+4]; fld [ecx+18h]
// = 7 relocatable bytes). At entry ECX is the answered message: +0x0C u32, +0x10 byte (valid?),
// +0x18 vec3, +0x30 vec3. Log each distinct +0x0C (and decode it as a collider mask, or describe
// it if it is a pointer).
constexpr std::uintptr_t kFnWallMsgVecGetter = 0x100A5D00u;
const std::uint8_t kWallGetterPrologue[7] = {0x8B, 0x44, 0x24, 0x04, 0xD9, 0x41, 0x18};
void* g_origWallGetter = nullptr;
volatile long g_wallGetterCalls = 0;

std::string rttiName(std::uint32_t obj) {
    const std::uint32_t vt = readU32(obj);
    const std::uint32_t col = readU32(vt - 4);
    const std::uint32_t td = readU32(col + 12);
    if (td < g_base || td > g_base + (0x12000000u - kGhidraBase)) return "?";
    char name[96] = {};
    if (!safeRead(td + 8, name, sizeof(name) - 1)) return "?";
    return name;
}

extern "C" void __cdecl noteWallMessage(std::uint32_t msg) {
    InterlockedIncrement(&g_wallGetterCalls);
    if (msg < 0x10000u) return;
    const std::uint32_t v = readU32(msg + 0x0C);
    static std::uint32_t seen[96] = {};
    static int seenCount = 0;
    for (int i = 0; i < seenCount; ++i) {
        if (seen[i] == v) return;
    }
    if (seenCount >= 96) return;  // table full: stop logging rather than log every call (a review, 11-29)
    seen[seenCount++] = v;
    float a[3] = {}, b[3] = {};
    safeRead(msg + 0x18, a, sizeof(a));
    safeRead(msg + 0x30, b, sizeof(b));
    const unsigned valid = readU32(msg + 0x10) & 0xFFu;
    if (v >= 0x10000u && v < 0x7FFF0000u && readU32(v) >= g_base &&
        readU32(v) < g_base + (0x11424000u - kGhidraBase)) {
        std::uint32_t raw[8] = {};
        safeRead(v, raw, sizeof(raw));
        BR_LOG_INFO("[wallcache] +0C=0x%08X (%s) valid=%u +18=(%.2f,%.2f,%.2f) +30=(%.2f,%.2f,%.2f) "
                    "obj: %08X %08X %08X %08X %08X %08X %08X %08X", v, rttiName(v).c_str(), valid,
                    a[0], a[1], a[2], b[0], b[1], b[2], raw[0], raw[1], raw[2], raw[3], raw[4],
                    raw[5], raw[6], raw[7]);
    } else {
        BR_LOG_INFO("[wallcache] +0C=0x%08X%s valid=%u +18=(%.2f,%.2f,%.2f) +30=(%.2f,%.2f,%.2f)",
                    v, (v & 0x10000u) ? " (BUILDING bit)" : "", valid, a[0], a[1], a[2], b[0],
                    b[1], b[2]);
    }
}

__declspec(naked) void HookedWallGetter() {
    __asm {
        pushad
        push ecx                              // the answered GetCachedWallCollisionMessage
        call noteWallMessage
        add  esp, 4
        popad
        jmp  dword ptr [g_origWallGetter]
    }
}

// origOut (optional) receives the trampoline BEFORE the jump is written, so a thread entering the
// hook during installation never jumps through a still-null "original" pointer.
void* installInlineHook(std::uintptr_t target, std::size_t patchLen, void* hookFn,
                        void** origOut = nullptr);

// --- Movement-collision preset survey (feature 2/3: a "ghost" Mercer) -------------------------
// go_SetMovementCollisionProperties(GOH, name) (handler 0x10287D70, cdecl) hashes `name` and
// sends message 0x26 to the object. The preset names only exist in the packed data as hashes, so
// log every name the game's own scripts pass (prologue mov eax,[esp+4]; sub esp,24h = 7 bytes).
constexpr std::uintptr_t kFnSetMovementCollisionProps = 0x10287D70u;
const std::uint8_t kMoveCollPrologue[7] = {0x8B, 0x44, 0x24, 0x04, 0x83, 0xEC, 0x24};
void* g_origMoveColl = nullptr;

extern "C" void __cdecl noteMovementCollision(std::uint32_t goh, std::uint32_t name) {
    char text[80] = {};
    bool printable = false;
    if (name >= 0x10000u && safeRead(name, text, sizeof(text) - 1)) {
        printable = text[0] != 0;
        for (int i = 0; i < 79 && text[i] != 0; ++i) {
            if (text[i] < 0x20 || text[i] > 0x7E) { printable = false; break; }
        }
    }
    const bool mercer = goh == g_bindingHandle.load(std::memory_order_relaxed);
    if (printable) {
        BR_LOG_INFO("[movecoll] go_SetMovementCollisionProperties(0x%08X%s, \"%s\")", goh,
                    mercer ? " = Mercer" : "", text);
    } else {
        std::uint32_t raw[4] = {};
        safeRead(name, raw, sizeof(raw));
        BR_LOG_INFO("[movecoll] go_SetMovementCollisionProperties(0x%08X%s, 0x%08X) raw %08X %08X "
                    "%08X %08X", goh, mercer ? " = Mercer" : "", name, raw[0], raw[1], raw[2],
                    raw[3]);
    }
}

__declspec(naked) void HookedMovementCollision() {
    __asm {
        pushad
        push dword ptr [esp + 0x20 + 0x08]   // name
        push dword ptr [esp + 0x24 + 0x04]   // GOH
        call noteMovementCollision
        add  esp, 8
        popad
        jmp  dword ptr [g_origMoveColl]
    }
}

// Prototype's own moves switch presets through fight-item tracks (SetIntersectionPropertiesTrack),
// not the script binding, so also tap the engine's send-to-GameObject (0x107E0810, thiscall
// (GO*, Message*); prologue push esi; push edi; mov edi,[esp+0Ch]; mov esi,ecx = 8 bytes) and log
// each distinct SetIntersectionPropertiesMovementMessage (vtable 0x10DCD918) payload.
constexpr std::uintptr_t kFnSendMessage = 0x107E0810u;
constexpr std::uint32_t kVtSetIntersectionMoveMsg = 0x10DCD918u;
const std::uint8_t kSendMessagePrologue[8] = {0x56, 0x57, 0x8B, 0x7C, 0x24, 0x0C, 0x8B, 0xF1};
void* g_origSendMessage = nullptr;
std::uint32_t g_vtIntersectionMsg = 0;  // rebased at install

std::uint32_t mercerGameObject() {
    const std::uint32_t bh = g_bindingHandle.load(std::memory_order_relaxed);
    if (bh == 0) return 0;
    const std::uint32_t table = readU32(g_base + (0x1128348Cu - kGhidraBase));
    return table >= 0x10000u ? readU32(table + (bh >> 16) * 8u) : 0;
}

extern "C" void __cdecl noteIntersectionMessage(std::uint32_t go, std::uint32_t msg) {
    std::uint32_t raw[12] = {};
    if (!safeRead(msg, raw, sizeof(raw))) return;
    const bool mercer = go != 0 && go == mercerGameObject();
    struct Seen { std::uint32_t a, b, c; bool mercer; };
    static Seen seen[128];
    static int seenCount = 0;
    static volatile long lock = 0;
    if (InterlockedExchange(&lock, 1) != 0) return;  // drop concurrent duplicates
    bool fresh = true;
    for (int i = 0; i < seenCount; ++i) {
        if (seen[i].a == raw[5] && seen[i].b == raw[6] && seen[i].c == raw[3] &&
            seen[i].mercer == mercer) { fresh = false; break; }
    }
    if (fresh && seenCount < 128) seen[seenCount++] = {raw[5], raw[6], raw[3], mercer};
    InterlockedExchange(&lock, 0);
    if (!fresh) return;
    BR_LOG_INFO("[intersect] to GO 0x%08X%s (%s) msg: %08X %08X %08X %08X %08X %08X %08X %08X "
                "%08X %08X %08X %08X", go, mercer ? " = MERCER" : "", rttiName(go).c_str(), raw[0],
                raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7], raw[8], raw[9], raw[10],
                raw[11]);
}

__declspec(naked) void HookedSendMessage() {
    __asm {
        mov  eax, [esp + 4]                   // Message*
        test eax, eax
        jz   pass
        mov  eax, [eax]                       // its vtable
        cmp  eax, dword ptr [g_vtIntersectionMsg]
        jne  pass
        pushad
        push dword ptr [esp + 0x20 + 0x04]   // Message*
        push ecx                              // GameObject*
        call noteIntersectionMessage
        add  esp, 8
        popad
    pass:
        jmp  dword ptr [g_origSendMessage]
    }
}

// --- Obstacle condition survey (feature 3: what makes Mercer vault a car) ----------------------
// The parkour sensor (ObstacleTestAction, 0x100FDD70) boxes what lies ahead of Mercer into one
// ObstacleHitParams context (type 0x21007): +0x18 his position, +0x24 his up plane (n, d), +0x34
// the obstacle's origin, +0x40 its three axes, +0x64 / +0x68 / +0x6C its half width, top and half
// length, +0x70 its velocity, +0x7C / +0x80 the rise and run of its face, +0x84 the top of that
// face, +0x88 the collider types of everything in it OR-ed together, +0x8C the closing speed,
// +0x90..+0xAC the track's own settings. The motion tree tests it with ten condition classes
// whose evaluators are thiscall (condition, a, b, context); a condition keeps its value at +0x0C
// and its comparison at +0x10 (0 <, 1 <=, 2 ==, 3 !=, 4 >=, 5 >; 0x1009E120). Every condition
// is logged once with its threshold; with prototype_obstacle_survey.txt = "1" each change of its
// verdict is logged with what was measured, which shows the test a host car fails. Read-only.
enum ObstacleCond {
    kCondDistance, kCondVelocity, kCondTimeTo, kCondHeight, kCondLength, kCondWidth,
    kCondFaceHeight, kCondSlope, kCondFaceHeightSlope, kCondType, kCondCount
};
const char* const kObstacleCondNames[kCondCount] = {
    "distance", "velocity", "timeToObstacle", "height", "length", "width",
    "faceHeight", "slope", "faceHeightSlope", "colliderType"};
std::atomic<bool> g_obstacleVerbose{false};

struct ObstacleSeen {
    float height, faceHeight, length, width, slope;  // as the conditions compute them (m, rad)
    float speed;                                     // closing speed (m/s)
    std::uint32_t mask;
};

bool measureObstacle(std::uint32_t ctx, ObstacleSeen& out) {
    float f[38] = {};  // context +0x18 .. +0xB0
    if (ctx < 0x10000u || readU32(ctx + 8) != 0x21007u || !safeRead(ctx + 0x18, f, sizeof(f))) return false;
    const auto at = [&](std::uint32_t offset) { return f[(offset - 0x18u) / 4u]; };
    const std::uint32_t handle = readU32(ctx + 0x0C);
    const std::uint32_t table = readU32(g_base + (0x1128348Cu - kGhidraBase));
    const std::uint32_t go = table >= 0x10000u ? readU32(table + (handle & 0xFFFFu) * 8u) : 0;
    const std::uint32_t body = go >= 0x10000u ? readU32(go + 0x1Cu) : 0;
    float pos[3] = {};
    if (body < 0x10000u || !safeRead(body + 0x34u, pos, sizeof(pos))) return false;
    // Along his up direction, from his origin to the obstacle's origin; half his height is added.
    const float base = at(0x24) * (at(0x34) - pos[0]) + at(0x28) * (at(0x38) - pos[1]) +
                       at(0x2C) * (at(0x3C) - pos[2]) + at(0x94) * 0.5f;
    out.height = base + at(0x68);
    out.faceHeight = base + at(0x84);
    out.length = at(0x6C) * 2.0f;
    out.width = at(0x64) * 2.0f;
    out.slope = std::atan2(at(0x7C), at(0x80));
    out.speed = at(0x8C);
    std::memcpy(&out.mask, &f[(0x88u - 0x18u) / 4u], sizeof(out.mask));
    return true;
}

// 1 = passes, 0 = fails, -1 = not worked out here.
int obstacleVerdict(std::uint32_t op, float measured, float value) {
    switch (op) {
        case 0: return measured < value ? 1 : 0;
        case 1: return measured <= value ? 1 : 0;
        case 4: return measured >= value ? 1 : 0;
        case 5: return measured > value ? 1 : 0;
        default: return -1;
    }
}

extern "C" void __cdecl noteObstacleCondition(int kind, std::uint32_t cond, std::uint32_t ctx) {
    if (kind == kCondType) noteObstacleContext(ctx);
    if (kind < 0 || kind >= kCondCount || cond < 0x10000u) return;
    std::uint32_t raw[3] = {};  // condition +0x0C, +0x10, +0x14
    if (!safeRead(cond + 0x0Cu, raw, sizeof(raw))) return;
    float value[3];
    std::memcpy(value, raw, sizeof(value));
    static const char* const kOps[6] = {"<", "<=", "==", "!=", ">=", ">"};
    struct Entry {
        std::uint32_t cond, raw[3], mask;
        int kind, verdict;
    };
    static Entry entries[192];
    static int count = 0;
    Entry* entry = nullptr;
    for (int i = 0; i < count; ++i) {
        if (entries[i].cond == cond && entries[i].kind == kind && std::memcmp(entries[i].raw, raw, sizeof(raw)) == 0) {
            entry = &entries[i];
            break;
        }
    }
    if (entry == nullptr) {
        if (count >= 192) return;
        entry = &entries[count++];
        *entry = Entry{cond, {raw[0], raw[1], raw[2]}, 0xFFFFFFFFu, kind, -2};
        if (kind == kCondType) {
            BR_LOG_INFO("[obstacle] condition #%d colliderType: %s of 0x%08X", count - 1,
                        raw[0] == 0 ? "any" : (raw[0] == 1 ? "none" : "?"), raw[1]);
        } else if (kind == kCondFaceHeightSlope) {
            BR_LOG_INFO("[obstacle] condition #%d faceHeightSlope: faceHeightMin %.3f heightMax %.3f slopeMax %.3f",
                        count - 1, value[0], value[1], value[2]);
        } else if (kind == kCondVelocity) {
            BR_LOG_INFO("[obstacle] condition #%d velocity: %.3f, 0x%08X, 0x%08X", count - 1, value[0], raw[1],
                        raw[2]);
        } else {
            BR_LOG_INFO("[obstacle] condition #%d %s %s %.3f", count - 1, kObstacleCondNames[kind],
                        raw[1] < 6 ? kOps[raw[1]] : "?", value[0]);
        }
    }
    if (!g_obstacleVerbose.load(std::memory_order_relaxed)) return;
    ObstacleSeen seen{};
    if (!measureObstacle(ctx, seen)) return;
    float measured = 0.0f;
    int verdict = -1;
    switch (kind) {
        case kCondHeight: measured = seen.height; break;
        case kCondLength: measured = seen.length; break;
        case kCondWidth: measured = seen.width; break;
        case kCondFaceHeight: measured = seen.faceHeight; break;
        case kCondSlope: measured = seen.slope; break;
        default: break;
    }
    if (kind == kCondType) {
        const bool any = (seen.mask & raw[1]) != 0;
        verdict = raw[0] == 0 ? (any ? 1 : 0) : (raw[0] == 1 ? (any ? 0 : 1) : -1);
    } else if (kind == kCondFaceHeightSlope) {
        // 0x100F95A0: a face of at least faceHeightMin that tops out by heightMax, or a low
        // face under a top by heightMax that is steep enough.
        const bool faceIn = value[0] < seen.faceHeight && seen.faceHeight <= value[1];
        verdict = ((faceIn && (seen.height <= value[1] || seen.slope < value[2])) ||
                   (seen.faceHeight <= value[0] && seen.height <= value[1] && value[2] <= seen.slope)) ? 1 : 0;
    } else if (kind >= kCondHeight && kind <= kCondSlope) {
        verdict = obstacleVerdict(raw[1], measured, value[0]);
    }
    if (verdict == entry->verdict && seen.mask == entry->mask) return;
    entry->verdict = verdict;
    entry->mask = seen.mask;
    // At most 60 lines a second, whatever the motion tree does.
    static ULONGLONG windowStart = 0;
    static int windowLines = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - windowStart >= 1000) {
        windowStart = now;
        windowLines = 0;
    }
    if (++windowLines > 60) return;
    BR_LOG_INFO("[obstacle] #%d %s -> %s | mask 0x%08X height %.2f face %.2f length %.2f width %.2f "
                "slope %.0f deg closing %.1f", static_cast<int>(entry - entries), kObstacleCondNames[kind],
                verdict == 1 ? "PASS" : (verdict == 0 ? "fail" : "n/a"), seen.mask, seen.height, seen.faceHeight,
                seen.length, seen.width, seen.slope * 57.29578f, seen.speed);
}

// One detour per evaluator: the condition is in ECX, the context is the third stack argument.
#define BR_OBSTACLE_COND_HOOK(name, kind)                                \
    void* g_orig##name = nullptr;                                         \
    __declspec(naked) void Hooked##name() {                               \
        __asm pushad                                                      \
        __asm push dword ptr [esp + 0x20 + 0x0C]                          \
        __asm push ecx                                                    \
        __asm push kind                                                   \
        __asm call noteObstacleCondition                                  \
        __asm add esp, 12                                                 \
        __asm popad                                                       \
        __asm jmp dword ptr [g_orig##name]                                \
    }
BR_OBSTACLE_COND_HOOK(CondDistance, 0)
BR_OBSTACLE_COND_HOOK(CondVelocity, 1)
BR_OBSTACLE_COND_HOOK(CondTimeTo, 2)
BR_OBSTACLE_COND_HOOK(CondHeight, 3)
BR_OBSTACLE_COND_HOOK(CondLength, 4)
BR_OBSTACLE_COND_HOOK(CondWidth, 5)
BR_OBSTACLE_COND_HOOK(CondFaceHeight, 6)
BR_OBSTACLE_COND_HOOK(CondSlope, 7)
BR_OBSTACLE_COND_HOOK(CondFaceHeightSlope, 8)
#undef BR_OBSTACLE_COND_HOOK

__declspec(naked) void HookedObstacleEval() {
    __asm {
        pushad
        push dword ptr [esp + 0x20 + 0x0C]   // 3rd stack arg (after pushad's 0x20 bytes)
        push ecx                              // the ObstacleColliderTypeCondition
        push 9                                // kCondType
        call noteObstacleCondition
        add  esp, 12
        popad
        jmp  dword ptr [g_origObstacleEval]
    }
}

// --- Mercer's attacks as Prototype runs them (feature 2, slice 2) ------------------------------
// A melee move does not hit when the button goes down. The motion tree runs a
// proto::fightitems::motion::CollisionHitAction (HitWeaponAction when he swings something) for
// the part of the animation that hurts, and that action carries a sphere on the striking limb.
// Read from the pinned build (addresses only):
//   vtable 0x10D9D5EC (HitWeaponAction 0x10DA2074): slot 5 start(this, a, b) -> bool, slot 6
//   end(this), slot 7 update(this, a, b) -> bool; thiscall, start and update take two stack
//   words. this+0x1C owner handle, +0x8C sphere centre (world; written by start and at the end
//   of every update), +0x98 radius, +0x9C the attack's data (CollisionHitTrack / HitWeaponTrack):
//   +0xBC and +0xB8 are its damage numbers (the hit code blends from the first to the second
//   by a 0..1 value it asks the owner for), +0xE4 the radius. Both zero = a volume that only
//   feels for something (a grab, a pick-up), not a blow.
// While one runs, its sphere goes to GTA as MELEE_VOLUME events (position = centre in
// Prototype's world, radius, damage, target = a number for this swing), so what is hit there
// is what the limb passes through, when it passes, as hard as Prototype says.
// Not every such volume is a blow: a sprint carries one ahead of him all the time (1 m, damage
// 100; seen in the real game shoving every car he ran at), his feet have small ones. A volume
// that starts with no attack button (X, Y, B) down in the last kAttackButtonMs is sent as
// `body`, which GTA lets pass through vehicles.
// The other damage actions are logged as `[fight] ...`; what they do to the world goes to GTA
// ray by ray (see "World damage" below).
constexpr std::uintptr_t kVtCollisionHitAction = 0x10D9D5ECu;
constexpr std::uintptr_t kVtHitWeaponAction = 0x10DA2074u;
constexpr std::uintptr_t kFnHitStartThunk = 0x1003C5E7u;       // slot 5 of both
constexpr std::uintptr_t kFnHitUpdateThunk = 0x1002F03Bu;      // slot 7 of both
constexpr std::uintptr_t kFnHitEndThunk = 0x10018E49u;         // slot 6, CollisionHitAction
constexpr std::uintptr_t kFnWeaponHitEndThunk = 0x1004B27Cu;   // slot 6, HitWeaponAction
constexpr float kHitMaxFromPlayer = 60.0f;                     // the whipfist reaches 30 m (seen)
constexpr std::uint64_t kAttackButtonMs = 2500;                // press or hold -> the blow it starts
constexpr float kHitMaxRadius = 40.0f;                         // the largest track radius seen is 30 m
constexpr std::uint64_t kHitSendEveryMs = 20;

using HitStepFn = bool(__thiscall*)(void*, std::uint32_t, std::uint32_t);
using HitEndFn = void(__thiscall*)(void*);
HitStepFn g_origHitStart = nullptr;
HitStepFn g_origHitUpdate = nullptr;
HitEndFn g_origHitEnd = nullptr;
HitEndFn g_origWeaponHitEnd = nullptr;
std::atomic<bool> g_fightHooked{false};
std::atomic<std::uint64_t> g_attackButtonMs{0};   // an attack button was last down (pad 0)
std::atomic<std::uint64_t> g_fireButtonMs{0};     // X (his gun's fire) was last down (pad 0)
std::atomic<bool> g_padSeen{false};               // pad 0 has had a button down at all

struct HitWindow {
    void* action = nullptr;
    std::uint32_t id = 0;
    std::uint64_t startMs = 0, lastMs = 0;
    std::uint32_t sent = 0;
    bool blow = true;   // an attack button led to it
};
std::mutex g_hitMutex;
HitWindow g_hitWindows[8];
std::uint32_t g_hitWindowSeq = 0;

HitWindow* hitWindow(void* action, bool create, std::uint64_t now) {
    HitWindow* spare = nullptr;
    for (HitWindow& w : g_hitWindows) {
        if (w.action == action) return &w;
        if (w.action != nullptr && now - w.lastMs > 2000) w.action = nullptr;  // never ended
        if (w.action == nullptr && spare == nullptr) spare = &w;
    }
    if (!create) return nullptr;
    if (spare == nullptr) spare = &g_hitWindows[0];
    *spare = HitWindow{};
    spare->action = action;
    spare->id = ++g_hitWindowSeq;
    spare->startMs = spare->lastMs = now;
    return spare;
}

// The two words the hit update asks its action for (vtable slots +0x28, +0x2C; thiscall, no
// arguments) - false if the slots are not code of this build or the call faults.
bool hitActionMasks(void* action, std::uint32_t out[2]) {
    using WordFn = std::uint32_t(__thiscall*)(void*);
    __try {
        const std::uintptr_t vt = *reinterpret_cast<std::uintptr_t*>(action);
        const std::uintptr_t lo = g_base + 0x1000, hi = g_base + (0x10D00000u - kGhidraBase);
        const std::uintptr_t f0 = *reinterpret_cast<std::uintptr_t*>(vt + 0x28);
        const std::uintptr_t f1 = *reinterpret_cast<std::uintptr_t*>(vt + 0x2C);
        if (f0 < lo || f0 >= hi || f1 < lo || f1 >= hi) return false;
        out[0] = reinterpret_cast<WordFn>(f0)(action);
        out[1] = reinterpret_cast<WordFn>(f1)(action);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// After start / update: read the action's sphere and send it.
void noteHitVolume(void* action, bool starting) {
    const std::uintptr_t at = reinterpret_cast<std::uintptr_t>(action);
    float c[3] = {};
    float radius = 0.0f;
    std::uint32_t owner = 0, vtable = 0, track = 0;
    if (!safeRead(at + 0x8C, c, sizeof(c)) || !safeRead(at + 0x98, &radius, 4) || !safeRead(at + 0x1C, &owner, 4) ||
        !safeRead(at, &vtable, 4) || !safeRead(at + 0x9C, &track, 4)) {
        return;
    }
    if (!std::isfinite(c[0]) || !std::isfinite(c[1]) || !std::isfinite(c[2]) ||
        !(radius > 0.01f && radius < kHitMaxRadius)) {
        return;
    }
    const std::uint32_t player = playerHandle();
    // Somebody else's blow. A review, 11-29: with no player handle yet (0) every NPC's blow went through as
    // Mercer's; no handle now means no volume.
    if (player == 0 || owner != player) return;
    float hurt[2] = {};                          // +0xB8, +0xBC
    if (track < 0x10000 || !safeRead(track + 0xB8, hurt, sizeof(hurt))) return;
    if (!std::isfinite(hurt[0]) || !std::isfinite(hurt[1])) return;
    const float damage = 0.5f * (hurt[0] + hurt[1]);
    Vec3 p{};
    if (!playerPosition(p)) return;
    const float dx = c[0] - p.x, dy = c[1] - p.y, dz = c[2] - p.z;
    const float away = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (away > kHitMaxFromPlayer) return;
    const std::uint64_t now = GetTickCount64();
    std::uint32_t id = 0;
    bool blow = true;
    {
        std::lock_guard<std::mutex> lock(g_hitMutex);
        HitWindow* w = hitWindow(action, true, now);
        const bool fresh = w->sent == 0;
        if (!fresh && !starting && now - w->lastMs < kHitSendEveryMs) return;
        w->lastMs = now;
        ++w->sent;
        id = w->id;
        if (fresh) {
            // Without a pad in use there is nothing to tell by: everything is a blow.
            w->blow = !g_padSeen.load(std::memory_order_relaxed) ||
                      now - g_attackButtonMs.load(std::memory_order_relaxed) < kAttackButtonMs;
            // What the sphere may touch: the update asks the action (slots +0x28 and +0x2C) for
            // two words before its sweep and drops bit 0 of the second for a large sphere - the
            // collider-type bits it hits, by the look of it. Logged to tell why his sprint's
            // volume leaves the mirror's people alone while his fists do not.
            std::uint32_t masks[2] = {0, 0};
            const bool haveMasks = hitActionMasks(action, masks);
            BR_LOG_INFO("[fight] swing #%u: sphere radius %.2f m, %.2f m from Mercer (%.2f, %.2f, %.2f), damage %.0f "
                        "(track 0x%08X: %.0f to %.0f)%s%s; asks 0x%08X / 0x%08X%s",
                        id, radius, away, dx, dy, dz, damage, track, hurt[1], hurt[0],
                        w->blow ? "" : ", no attack button: his body", damage > 0.0f ? "" : " - feels only, not sent",
                        masks[0], masks[1], haveMasks ? "" : " (not read)");
        }
        blow = w->blow;
    }
    if (!(damage > 0.0f)) return;
    GameEvent e;
    e.type = "MELEE_VOLUME";
    e.attack = !blow ? "body" : vtable == g_base + (kVtHitWeaponAction - kGhidraBase) ? "weapon" : "limb";
    e.position = Vec3{c[0], c[1], c[2]};
    e.has_position = true;
    e.radius = radius;
    e.damage = damage;
    e.target = id;
    hooks::pushGameEvent(e);
}

void noteHitEnd(void* action) {
    const std::uint64_t now = GetTickCount64();
    std::lock_guard<std::mutex> lock(g_hitMutex);
    HitWindow* w = hitWindow(action, false, now);
    if (w == nullptr) return;
    BR_LOG_INFO("[fight] swing #%u over: %llu ms, %u spheres sent", w->id,
                static_cast<unsigned long long>(now - w->startMs), w->sent);
    w->action = nullptr;
}

bool __fastcall HookedHitStart(void* self, void* /*edx*/, std::uint32_t a, std::uint32_t b) {
    const bool started = g_origHitStart(self, a, b);
    if (started) noteHitVolume(self, true);
    return started;
}

bool __fastcall HookedHitUpdate(void* self, void* /*edx*/, std::uint32_t a, std::uint32_t b) {
    const bool result = g_origHitUpdate(self, a, b);
    noteHitVolume(self, false);
    return result;
}

void __fastcall HookedHitEnd(void* self, void* /*edx*/) {
    noteHitEnd(self);
    g_origHitEnd(self);
}

void __fastcall HookedWeaponHitEnd(void* self, void* /*edx*/) {
    noteHitEnd(self);
    g_origWeaponHitEnd(self);
}

// The other damage actions: what runs, when, and what its track holds.
const char* const kFightSurveyNames[9] = {"WorldDamage",        "WorldConeDamage",     "CauseDamage",
                                          "FootstepDamage",     "FlyingAttack",        "FlyingGroundAttack",
                                          "DevastatorTargetHit", "GroundSpikeSpawnCluster", "Spawn"};

// The last time each kind fired, and its +1C word (the owner handle for CauseDamage): to tell what
// hurt a stand-in nobody was near (the human: "I suspect the shockwave might be killing the npcs").
std::atomic<std::uint64_t> g_fightLastMs[9] = {};
std::atomic<std::uint32_t> g_fightLastWord[9] = {};

// prototype_spiketarget.txt: absent / "1" = a Groundspike with no target is given the stand-in on its
// spot (see below); "0" = Prototype's answer as it is.
std::atomic<bool> g_spikeTarget{true};
std::atomic<bool> g_spikeField{true};   // prototype_spikefield.txt "0" = off: untargeted clusters left empty
// prototype_spiketrace.txt: "1" = log Groundspike's conditions, the conditions inside its groups and
// every condition list of its graph (below); absent / "0" = the hooks only pass through.
std::atomic<bool> g_spikeTrace{false};
constexpr float kSpikeTargetReach = 2.0f;   // m, along the ground from the master spike
std::uint32_t standinNear(const float at[3], float reach, float& gap);   // a free, living person's handle
constexpr float kSpikeMasterDepth = 4.5f;   // m under the target's ground (Manhattan: contact 15.0, master 10.5)
bool sinkSpikeMaster(std::uint32_t master, std::uint32_t target, const float at[3], float& ground);
// The ground the last master was buried under (sinkSpikeMaster): the spike ground probe's answer below.
std::atomic<float> g_spikeGroundY{0.0f};
std::atomic<std::uint64_t> g_spikeGroundMs{0};

extern "C" void __cdecl noteFightAction(int kind, std::uint32_t self, std::uint32_t a1, std::uint32_t a2) {
    if (kind < 0 || kind >= 11) return;
    const std::uint64_t now = GetTickCount64();
    if (kind == 9 || kind == 10) {
        // A soldier's fight tree runs one of the two actions that call a strike team (slot 5,
        // 0x1026C810: the one its own target picks; 0x1026C970: the nearest - both end in
        // 0x1037EB70). At most one line a second.
        static std::uint64_t saidMs = 0;
        if (now - saidMs < 1000) return;
        saidMs = now;
        BR_LOG_INFO("[strike] a soldier runs %s (this=0x%08X)", rttiName(self).c_str(), self);
        return;
    }
    if (kind == 8) {
        // fight::SpawnAction starts (slot 5, 0x105B1BC0): a move that makes an object - is it what
        // makes his Groundspike's master spike, and with what? +0x1C its owner's handle (passed to the
        // spawn), +0x28 the spawner it needs, +0x34 / +0x38 what it hands the spawner.
        std::uint32_t w[8] = {};
        float f[8] = {};
        if (!safeRead(self + 0x1C, w, sizeof(w))) return;
        safeRead(self + 0x38, f, sizeof(f));
        static std::uint64_t windowStart = 0;
        static int inWindow = 0;
        if (now - windowStart >= 1000) {
            windowStart = now;
            inWindow = 0;
        }
        if (++inWindow > 8) return;
        BR_LOG_INFO("[fight] Spawn this=0x%08X a=(0x%08X, 0x%08X) +1C: %08X %08X %08X %08X %08X %08X %08X %08X | +38: %.3g %.3g "
                    "%.3g %.3g %.3g %.3g %.3g %.3g",
                    self, a1, a2, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7]);
        return;
    }
    if (kind == 7) {
        // Groundspike's cluster starts (GroundSpikeSpawnClusterAction slot 5, 0x100D0B90): +0x1C its
        // track, +0x28 a handle it needs alive, +0x2C the handle its spikes are spawned around
        // (0x100CFF30). Seen: his Groundspike hurt no stand-in and drew no spike - does it get here,
        // and around what?
        std::uint32_t w[5] = {};
        if (!safeRead(self + 0x1C, w, sizeof(w))) return;
        const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
        const auto where = [&](std::uint32_t handle, float out[3]) {
            std::uint32_t object = 0;
            out[0] = out[1] = out[2] = 0.0f;
            // 0: no player yet (playerHandle()), not slot 0 (a review, 11-29)
            if (table < 0x10000 || handle == 0 || (handle & 0xFFFF) == 0xFFFF || !resolveHandle(table, handle, object))
                return false;
            const std::uint32_t matrix = readU32(object + 0x1C);
            return matrix >= 0x10000 && safeRead(matrix + 0x34, out, 12);
        };
        float p28[3], p2c[3];
        const bool h28 = where(w[3], p28);
        // On Manhattan's own ground the cluster starts with the target in +2C (seen: the stand-in
        // under it) and its spikes kill; on our floor and boxes Prototype's ground probe finds
        // nothing, +2C stays empty and no spike comes up (seen with a plane, a ground box and
        // material 4). The master is still put on the right spot: the stand-in standing there is
        // the target Prototype would have given it.
        if ((w[4] & 0xFFFF) == 0xFFFF && h28 && g_spikeTarget.load(std::memory_order_relaxed)) {
            float gap = 0.0f;
            // A master already under the ground (Prototype's own, or sunk by sinkNewMaster) looks for
            // people at his height.
            float probe[3] = {p28[0], p28[1], p28[2]}, him[3];
            if (where(playerHandle(), him) && probe[1] < him[1] - 2.0f) probe[1] = him[1];
            const std::uint32_t best = standinNear(probe, kSpikeTargetReach, gap);
            if (best != 0xFFFFFFFFu) {
                *reinterpret_cast<std::uint32_t*>(self + 0x2C) = best;
                w[4] = best;
                // ...and the depth: the master's cones (17 m, ~20 deg, along the vertical) only reach a
                // person above it from under the ground - 4.5 m under the street in Manhattan (seen);
                // at the person's own height they miss someone 0.8 m to the side (seen).
                float ground = 0.0f;
                const bool sunk = sinkSpikeMaster(w[3], best, p28, ground);
                BR_LOG_INFO("[fight] GroundSpikeSpawnCluster: no target from Prototype's ground probe - given the stand-in "
                            "%.1f m from the master, handle %08X; master %s",
                            gap, best, sunk ? "put 4.5 m under its ground" : "NOT moved (no ground under the stand-in)");
                if (sunk) p28[1] = ground - kSpikeMasterDepth;
            }
        }
        // No one within 2 m, but someone within kSpikeFieldReach: the field's cluster goes to them - its master
        // under their feet, them its target - as Prototype's own probe aims the field at people (the human,
        // 11-28: "sometimes the cars get hit though but not the people"; seen: 26 of 150 clusters had a
        // person within 2 m, 106 none). At most 2 clusters a person a second, so the field still spreads.
        if ((w[4] & 0xFFFF) == 0xFFFF && h28 && g_spikeTarget.load(std::memory_order_relaxed) && g_spikeField.load(std::memory_order_relaxed)) {
            constexpr float kSpikeFieldReach = 8.0f;
            static std::map<std::uint32_t, std::pair<std::uint64_t, int>> aimed;   // person -> second started, clusters
            float probe[3] = {p28[0], p28[1], p28[2]}, him[3];
            if (where(playerHandle(), him) && probe[1] < him[1] - 2.0f) probe[1] = him[1];
            float gap = 0.0f;
            const std::uint32_t best = standinNear(probe, kSpikeFieldReach, gap);
            float tp[3];
            if (best != 0xFFFFFFFFu && where(best, tp)) {
                auto& count = aimed[best];
                if (now - count.first >= 1000) count = {now, 0};
                if (count.second < 2) {
                    ++count.second;
                    float ground = 0.0f;
                    const bool sunk = sinkSpikeMaster(w[3], best, tp, ground);
                    *reinterpret_cast<std::uint32_t*>(self + 0x2C) = best;
                    w[4] = best;
                    if (sunk) {
                        p28[0] = tp[0];
                        p28[1] = ground - kSpikeMasterDepth;
                        p28[2] = tp[2];
                    }
                    BR_LOG_INFO("[fight] GroundSpikeSpawnCluster: the field's cluster aimed at the stand-in %.1f m off (%08X), master %s", gap,
                                best, sunk ? "put 4.5 m under its feet" : "NOT moved");
                }
            }
            if (aimed.size() > 64) aimed.clear();
        }
        // Still no target: the critical-mass Groundspike's field - clusters scattered all round him, most of
        // them with nobody near (the human, 11-28: "most the time I just dont see the spikes ... I figured
        // theyd be everywhere"). READ (0x100CFF30): a cluster's spikes are spawned round its +0x2C; on
        // Manhattan Prototype's ground probe fills it, here it stays empty and the cluster makes nothing (seen:
        // the export and Prototype's own picture held no spike over 6 such moves). So the cluster is given its
        // own master, put kSpikeMasterDepth under his ground as Prototype buries one on its own ground.
        // prototype_spikefield.txt "0" = off.
        if ((w[4] & 0xFFFF) == 0xFFFF && h28 && g_spikeTarget.load(std::memory_order_relaxed) && g_spikeField.load(std::memory_order_relaxed)) {
            float ground = 0.0f;
            const bool sunk = sinkSpikeMaster(w[3], playerHandle(), p28, ground);
            *reinterpret_cast<std::uint32_t*>(self + 0x2C) = w[3];
            w[4] = w[3];
            if (sunk) p28[1] = ground - kSpikeMasterDepth;
            static std::uint64_t fieldSaidMs = 0;
            static unsigned fieldCount = 0;
            ++fieldCount;
            if (now - fieldSaidMs >= 1000) {
                fieldSaidMs = now;
                BR_LOG_INFO("[fight] GroundSpikeSpawnCluster with no target: given its own master (%u in the last second), master %s",
                            fieldCount, sunk ? "put 4.5 m under his ground" : "NOT moved (he is not on the ground)");
                fieldCount = 0;
            }
        }
        d3d9hook::askDrawCensus();   // lab: what Prototype draws over the next 3 s ("[census]")
        const bool h2c = where(w[4], p2c);
        BR_LOG_INFO("[fight] GroundSpikeSpawnCluster this=0x%08X a=(0x%08X, 0x%08X) track 0x%08X; +28 %08X %s(%.1f, %.1f, %.1f); "
                    "+2C %08X %s(%.1f, %.1f, %.1f)",
                    self, a1, a2, w[0], w[3], h28 ? "" : "(none) ", p28[0], p28[1], p28[2], w[4], h2c ? "" : "(none) ", p2c[0],
                    p2c[1], p2c[2]);
        return;
    }
    // World and cone damage fire in the call whose first argument is 0 (the others return at once).
    const bool damageCall = kind > 1 || a1 == 0;
    std::uint32_t words[5] = {};
    if (!safeRead(self + 0x1C, words, sizeof(words))) return;
    if (!damageCall) return;
    g_fightLastMs[kind].store(now, std::memory_order_relaxed);
    g_fightLastWord[kind].store(words[0], std::memory_order_relaxed);
    static std::uint64_t windowStart = 0;
    static int inWindow = 0;
    if (now - windowStart >= 1000) {
        windowStart = now;
        inWindow = 0;
    }
    if (++inWindow > 6) return;
    BR_LOG_INFO("[fight] %s this=0x%08X a=(0x%08X, 0x%08X) +1C: %08X %08X %08X %08X %08X", kFightSurveyNames[kind], self,
                a1, a2, words[0], words[1], words[2], words[3], words[4]);
    // The track's numbers, three different tracks per kind.
    static std::uint32_t seen[9][3] = {};
    for (const std::uint32_t track : {words[0], words[2]}) {
        if (track < 0x10000) continue;
        float f[24] = {};
        if (!safeRead(track + 0x10, f, sizeof(f))) continue;
        bool known = false;
        int free = -1;
        for (int i = 0; i < 3; ++i) {
            if (seen[kind][i] == track) known = true;
            if (seen[kind][i] == 0 && free < 0) free = i;
        }
        if (known || free < 0) continue;
        seen[kind][free] = track;
        BR_LOG_INFO("[fight]   track 0x%08X +10: %.3g %.3g %.3g %.3g | +20: %.3g %.3g %.3g %.3g | +30: %.3g %.3g %.3g "
                    "%.3g | +40: %.3g %.3g %.3g %.3g | +50: %.3g %.3g %.3g %.3g | +60: %.3g %.3g %.3g %.3g",
                    track, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11], f[12], f[13], f[14],
                    f[15], f[16], f[17], f[18], f[19], f[20], f[21], f[22], f[23]);
    }
}

// One pass-through per surveyed slot: the action is in ECX, two stack words follow the return address.
#define BR_FIGHT_SURVEY_HOOK(name, kind)                                  \
    void* g_origFight##name = nullptr;                                    \
    __declspec(naked) void HookedFight##name() {                          \
        __asm pushad                                                      \
        __asm push dword ptr [esp + 0x20 + 0x08]                          \
        __asm push dword ptr [esp + 0x20 + 0x08]                          \
        __asm push ecx                                                    \
        __asm push kind                                                   \
        __asm call noteFightAction                                        \
        __asm add esp, 16                                                 \
        __asm popad                                                       \
        __asm jmp dword ptr [g_origFight##name]                           \
    }
BR_FIGHT_SURVEY_HOOK(WorldDamage, 0)
BR_FIGHT_SURVEY_HOOK(WorldConeDamage, 1)
BR_FIGHT_SURVEY_HOOK(CauseDamage, 2)
BR_FIGHT_SURVEY_HOOK(FootstepDamage, 3)
BR_FIGHT_SURVEY_HOOK(FlyingAttack, 4)
BR_FIGHT_SURVEY_HOOK(FlyingGroundAttack, 5)
BR_FIGHT_SURVEY_HOOK(DevastatorTargetHit, 6)
BR_FIGHT_SURVEY_HOOK(GroundSpikeSpawnCluster, 7)
BR_FIGHT_SURVEY_HOOK(Spawn, 8)
BR_FIGHT_SURVEY_HOOK(CallStrikeTeamTargeted, 9)
BR_FIGHT_SURVEY_HOOK(CallStrikeTeamNearest, 10)
#undef BR_FIGHT_SURVEY_HOOK

// proto::fightitems::alert::ShouldCallStrikeTeamCondition (slot 9, 0x1026B620): may a strike team
// be called on the soldier's target (0x1037C860 - the meter, a free team, the target inside one
// of the alert areas). Thiscall, four stack words. Its answer, when it changes.
using StrikeCondFn = bool(__thiscall*)(void*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
StrikeCondFn g_origShouldCallStrikeTeam = nullptr;
bool __fastcall HookedShouldCallStrikeTeam(void* self, void* /*edx*/, std::uint32_t a, std::uint32_t b, std::uint32_t c,
                                           std::uint32_t d) {
    // Strike teams are Prototype's vehicles, left out: a call always fails (no team, no place), and the soldiers
    // called again and again (the human, 11-29: "stop the strike team spam"). The condition never holds: its
    // answer is matched against the value the fight tree expects (+0xC, seen: YES with 1, no with 0), so it is
    // true only where the tree expects "no".
    std::uint8_t wanted = 0;
    safeRead(reinterpret_cast<std::uintptr_t>(self) + 0xC, &wanted, 1);
    const bool asked = g_origShouldCallStrikeTeam(self, a, b, c, d);
    const bool result = wanted == 0;
    static std::uint32_t refused = 0;
    static std::uint64_t saidMs = 0;
    if (asked && wanted != 0) ++refused;
    const std::uint64_t now = GetTickCount64();
    if (refused > 0 && now - saidMs >= 30000) {
        saidMs = now;
        BR_LOG_INFO("[strike] %u strike-team call(s) refused so far (strike teams are left out)", refused);
    }
    return result;
}

// The master spike's own moves (its cluster, radii, descent) wait on two conditions of Groundspike's:
// GroundSpikeTestStateCondition (slot 9, 0x100CF4A0: asks the spike for its shard list / shard
// movement / descending, by the state at +0xC) and GroundSpikeParentConditionGroupCondition (slot 9,
// 0x100CF6D0: asks the spike for its parent - him - and tests its child conditions on him). Seen in
// GTA: the master appears, no cluster starts. Which of them says no, logged when its answer changes.
// Both: thiscall, four stack words (ret 0x10).
using SpikeCondFn = bool(__thiscall*)(void*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
SpikeCondFn g_origSpikeTestState = nullptr;
SpikeCondFn g_origSpikeParentGroup = nullptr;

// Every condition list of the Groundspike graph (0x105A7BF0: thiscall on the list's head, four
// stack words - the third is the context, its +0xC the handle tested), with its answer when it
// changes: run in the void and in GTA, the first list that answers differently is what stops the
// cluster in GTA. Only lists whose first condition lies in the graph's memory (found by the dump
// below at the first Groundspike condition) are logged.
std::atomic<std::uint32_t> g_spikeGraphLo{0};
std::atomic<std::uint32_t> g_spikeGraphHi{0};
constexpr std::uintptr_t kFnCondList = 0x105A7BF0u;
constexpr std::uint8_t kCondListPrologue[5] = {0x53, 0x55, 0x56, 0x8B, 0x31};   // push ebx/ebp/esi; mov esi,[ecx]
void* g_origCondList = nullptr;
using CondListFn = bool(__thiscall*)(void*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);

void noteCondList(void* list, std::uint32_t c, bool result) {
    const std::uint32_t head = readU32(reinterpret_cast<std::uint32_t>(list));
    if (head < g_spikeGraphLo.load(std::memory_order_relaxed) || head >= g_spikeGraphHi.load(std::memory_order_relaxed)) return;
    struct Last {
        std::uint32_t head;
        bool result;
        std::uint64_t ms;
    };
    static Last last[64] = {};
    static int next = 0;
    const std::uint64_t now = GetTickCount64();
    int slot = -1;
    for (int i = 0; i < 64; ++i) {
        if (last[i].head == head) {
            const bool fresh = now - last[i].ms < 3000;
            last[i].ms = now;
            if (fresh && last[i].result == result) return;
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        slot = next;
        next = (next + 1) % 64;
        last[slot].head = head;
        last[slot].ms = now;
    }
    last[slot].result = result;
    static std::uint64_t windowStart = 0;
    static int inWindow = 0;
    if (now - windowStart >= 1000) {
        windowStart = now;
        inWindow = 0;
    }
    if (++inWindow > 40) return;
    const std::uint32_t subject = c >= 0x10000 ? readU32(c + 0xC) : 0;
    std::string names;
    int n = 0;
    for (std::uint32_t cond = head; cond >= 0x10000 && n < 4; cond = readU32(cond + 4), ++n) {
        std::string type = rttiName(cond);
        const std::size_t at = type.find("@");
        if (type.rfind(".?AV", 0) == 0) type = type.substr(4, at == std::string::npos ? std::string::npos : at - 4);
        if (!names.empty()) names += readU32(cond + 8) == 1 ? " | " : readU32(cond + 8) == 2 ? " !" : " & ";
        char word[16];
        std::snprintf(word, sizeof(word), "(%08X)", readU32(cond + 0x10));
        names += type + word;
    }
    BR_LOG_INFO("[fight] spike list %08X [%s] on %08X%s: %s", head, names.c_str(), subject, subject == playerHandle() ? " (Mercer)" : "",
                result ? "yes" : "NO");
}

bool __fastcall HookedCondList(void* list, void* /*edx*/, std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
    const bool result = reinterpret_cast<CondListFn>(g_origCondList)(list, a, b, c, d);
    if (g_spikeGraphHi.load(std::memory_order_relaxed) != 0 && g_spikeTrace.load(std::memory_order_relaxed))
        noteCondList(list, c, result);
    return result;
}

// The conditions inside those groups, hooked as they are found (their slot 9, same signature): which
// of them says no, and to what. At most four classes.
constexpr int kChildHooks = 4;
SpikeCondFn g_origChild[kChildHooks] = {};
std::uint32_t g_childVt[kChildHooks] = {};
char g_childName[kChildHooks][64] = {};
void noteChildCondition(int i, void* self, std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d, bool result) {
    const std::uint64_t now = GetTickCount64();
    static std::uint64_t windowStart = 0;
    static int inWindow = 0;
    if (now - windowStart >= 1000) {
        windowStart = now;
        inWindow = 0;
    }
    if (++inWindow > 16) return;
    std::uint32_t w[4] = {};
    safeRead(reinterpret_cast<std::uint32_t>(self) + 0xC, w, sizeof(w));
    // The subject: the context's handle (c, as the group passes it), and what that is.
    std::uint32_t subject = 0, object = 0;
    safeRead(c + 0xC, &subject, sizeof(subject));
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    const bool known = table >= 0x10000 && (subject & 0xFFFF) != 0xFFFF && resolveHandle(table, subject, object);
    BR_LOG_INFO("[fight]     %s this=0x%08X +0C %08X %08X %08X %08X on %08X (%s%s): %s", g_childName[i],
                reinterpret_cast<std::uint32_t>(self), w[0], w[1], w[2], w[3], subject, known ? "" : "not a live handle ",
                subject == playerHandle() ? "= MERCER" : known ? rttiName(object).c_str() : "", result ? "yes" : "NO");
}
#define BR_CHILD_COND_HOOK(i)                                                                                \
    bool __fastcall HookedChildCond##i(void* self, void*, std::uint32_t a, std::uint32_t b, std::uint32_t c, \
                                       std::uint32_t d) {                                                    \
        const bool result = g_origChild[i](self, a, b, c, d);                                                 \
        if (g_spikeTrace.load(std::memory_order_relaxed)) noteChildCondition(i, self, a, b, c, d, result);   \
        return result;                                                                                        \
    }
BR_CHILD_COND_HOOK(0)
BR_CHILD_COND_HOOK(1)
BR_CHILD_COND_HOOK(2)
BR_CHILD_COND_HOOK(3)
#undef BR_CHILD_COND_HOOK
void hookChildCondition(std::uint32_t vt, const char* name) {
    if (vt < 0x10000 || std::strstr(name, "Group") != nullptr || std::strstr(name, "OrCondition") != nullptr) return;
    void* const hooks[kChildHooks] = {reinterpret_cast<void*>(&HookedChildCond0), reinterpret_cast<void*>(&HookedChildCond1),
                                      reinterpret_cast<void*>(&HookedChildCond2), reinterpret_cast<void*>(&HookedChildCond3)};
    for (int i = 0; i < kChildHooks; ++i) {
        if (g_childVt[i] == vt) return;
        if (g_childVt[i] != 0) continue;
        void** at = reinterpret_cast<void**>(vt + 9 * 4);
        void* orig = nullptr;
        DWORD old = 0;
        if (!safeRead(reinterpret_cast<std::uint32_t>(at), &orig, sizeof(orig)) || orig == nullptr ||
            !VirtualProtect(at, sizeof(void*), PAGE_READWRITE, &old))
            return;
        g_origChild[i] = reinterpret_cast<SpikeCondFn>(orig);
        std::snprintf(g_childName[i], sizeof(g_childName[i]), "%s", name);
        g_childVt[i] = vt;
        *at = hooks[i];
        VirtualProtect(at, sizeof(void*), old, &old);
        BR_LOG_INFO("[fight] hooked %s's test (vt %08X slot 9 = %p) to see its answers", name, vt, orig);
        return;
    }
}

void noteSpikeCondition(const char* name, void* self, std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d,
                        bool result) {
    struct Last {
        void* self;
        bool result;
        std::uint64_t ms;
    };
    static Last last[16] = {};
    const std::uint64_t now = GetTickCount64();
    static std::uint64_t windowStart = 0;
    static int inWindow = 0;
    int slot = -1;
    for (int i = 0; i < 16; ++i) {
        if (last[i].self == self) {
            const bool fresh = now - last[i].ms < 3000;
            last[i].ms = now;
            if (fresh && last[i].result == result) return;   // said already (a new press says it again)
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        static int next = 0;
        slot = next;
        next = (next + 1) % 16;
        last[slot].self = self;
        last[slot].ms = now;
    }
    last[slot].result = result;
    if (now - windowStart >= 1000) {
        windowStart = now;
        inWindow = 0;
    }
    if (++inWindow > 12) return;
    std::uint32_t state = 0;
    safeRead(reinterpret_cast<std::uint32_t>(self) + 0xC, &state, sizeof(state));
    BR_LOG_INFO("[fight] %s this=0x%08X (+0C %u) args (0x%08X, 0x%08X, 0x%08X, 0x%08X): %s", name,
                reinterpret_cast<std::uint32_t>(self), state, a, b, c, d, result ? "yes" : "NO");
    // Once per run: the memory around the first group seen, every word that is an object named by
    // its RTTI - the master's transitions and the conditions next to these groups (which one stops
    // the cluster's branch in GTA before its group is even asked).
    static bool dumped = false;
    if (!dumped) {
        dumped = true;
        const std::uint32_t from = (reinterpret_cast<std::uint32_t>(self) & ~0xFu) - 0x800;
        g_spikeGraphLo.store(from - 0x4000, std::memory_order_relaxed);
        g_spikeGraphHi.store(from + 0x8000, std::memory_order_relaxed);
        for (std::uint32_t at = from; at < from + 0x2C00; at += 4) {
            const std::uint32_t word = readU32(at);
            if (word < 0x10000) continue;
            const std::uint32_t vt = readU32(word);
            // the engine's vtables (rebased, a review 11-29: these were absolute addresses)
            if (vt < g_base + (0x10D00000u - kGhidraBase) || vt > g_base + (0x10F00000u - kGhidraBase)) continue;
            const std::string type = rttiName(word);
            if (type == "?") continue;
            BR_LOG_INFO("[fight] near the groups: [%08X] = %08X %s (+4 %08X +8 %08X +C %08X +10 %08X)", at, word, type.c_str(),
                        readU32(word + 4), readU32(word + 8), readU32(word + 0xC), readU32(word + 0x10));
        }
        for (std::uint32_t at = from; at < from + 0x2C00; at += 8) {
            const std::uint32_t vt = readU32(at);
            if (vt < g_base + (0x10D00000u - kGhidraBase) || vt > g_base + (0x10F00000u - kGhidraBase)) continue;
            const std::string type = rttiName(at);
            if (type == "?") continue;
            BR_LOG_INFO("[fight] object at %08X: %s +4 %08X +8 %08X +C %08X +10 %08X +14 %08X", at, type.c_str(), readU32(at + 4),
                        readU32(at + 8), readU32(at + 0xC), readU32(at + 0x10), readU32(at + 0x14));
        }
    }
    // The group's own conditions, tested on the parent (0x105A7BF0): a list from +0x0C, each a
    // condition with its next at +4 and how it joins at +8 (0 and, 1 or, 2 not); groups inside
    // groups the same way. Once per group object.
    if (result || std::strstr(name, "Group") == nullptr) return;
    static std::uint32_t listed[8] = {};
    static int listedNext = 0;
    const std::uint32_t group = reinterpret_cast<std::uint32_t>(self);
    for (const std::uint32_t g : listed) {
        if (g == group) return;
    }
    listed[listedNext] = group;
    listedNext = (listedNext + 1) % 8;
    const auto list = [](auto&& self_, std::uint32_t head, int depth) -> void {
        int n = 0;
        for (std::uint32_t cond = head; cond >= 0x10000 && n < 12; cond = readU32(cond + 4), ++n) {
            std::uint32_t w[8] = {};
            safeRead(cond + 8, w, sizeof(w));
            float f[6] = {};
            std::memcpy(f, &w[1], sizeof(f));
            const std::string type = rttiName(cond);
            BR_LOG_INFO("[fight] %*s- %s (joins %u, vt %08X) +0C: %08X %08X %08X %08X %08X %08X = %.3g %.3g %.3g %.3g %.3g %.3g",
                        depth * 2, "", type.c_str(), w[0], readU32(cond), w[1], w[2], w[3], w[4], w[5], w[6], f[0], f[1], f[2], f[3],
                        f[4], f[5]);
            hookChildCondition(readU32(cond), type.c_str());
            if (depth < 2 && type.find("Group") != std::string::npos) self_(self_, readU32(cond + 0xC), depth + 1);
        }
    };
    list(list, readU32(group + 0xC), 1);
}

bool __fastcall HookedSpikeTestState(void* self, void* /*edx*/, std::uint32_t a, std::uint32_t b, std::uint32_t c,
                        std::uint32_t d) {
    const bool result = g_origSpikeTestState(self, a, b, c, d);
    if (g_spikeTrace.load(std::memory_order_relaxed)) noteSpikeCondition("GroundSpikeTestState", self, a, b, c, d, result);
    return result;
}

bool __fastcall HookedSpikeParentGroup(void* self, void* /*edx*/, std::uint32_t a, std::uint32_t b, std::uint32_t c,
                        std::uint32_t d) {
    const bool result = g_origSpikeParentGroup(self, a, b, c, d);
    if (g_spikeTrace.load(std::memory_order_relaxed))
        noteSpikeCondition("GroundSpikeParentConditionGroup", self, a, b, c, d, result);
    return result;
}

// Seen: when Groundspike works the master spike appears at the locked-on person, when it fails ~3 m
// ahead of him with the lock-on still held. Something on targets picks between the two; the master
// itself makes itself his auto target from its first update (0x1006F300, SetAutoTargetMessage).
// The four target tests of the fight data, on whoever they are asked about, for 2.5 s after each Y:
//   ai::TargetingCondition (vt 0x10DD9E68, 0x102158F0: GetTargetMessage, +0xC = else the auto
//     target, +0xD = wanted), ai::AutoTargetingCondition (0x10DD9ED0, 0x10215C30, +0xC wanted),
//   TargetDistanceCondition (0x10DC3E0C, 0x1011E660: the subject's target's distance against
//     +0x10 / +0x14, +0xC how), TargetAngleCondition (0x10DC3CFC, 0x1011E0B0: +0xC angle,
//     +0x10 width, +0x14 mode).
// All four thiscall, four stack words (ret 0x10), the third the context.
std::atomic<std::uint64_t> g_yPressMs{0};
constexpr int kTargetConds = 4;
const char* const kTargetCondNames[kTargetConds] = {"TargetingCondition", "AutoTargetingCondition", "TargetDistanceCondition",
                                                    "TargetAngleCondition"};
SpikeCondFn g_origTargetCond[kTargetConds] = {};

bool handleAt(std::uint32_t handle, float out[3]) {
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    std::uint32_t object = 0;
    out[0] = out[1] = out[2] = 0.0f;
    // 0 is playerHandle() with no player yet, not slot 0 (a review, 11-29)
    if (table < 0x10000 || handle == 0 || (handle & 0xFFFF) == 0xFFFF || !resolveHandle(table, handle, object)) return false;
    const std::uint32_t matrix = readU32(object + 0x1C);
    return matrix >= 0x10000 && safeRead(matrix + 0x34, out, 12);
}

void noteTargetCondition(int kind, void* self, std::uint32_t c, bool result) {
    const std::uint64_t now = GetTickCount64();
    const std::uint64_t press = g_yPressMs.load(std::memory_order_relaxed);
    if (press == 0 || now - press > 2500) return;
    // Once per instance and answer for each press.
    struct Last {
        void* self;
        std::uint32_t subject;
        bool result;
        std::uint64_t press;
    };
    static Last last[48] = {};
    static int next = 0;
    std::uint32_t subject = 0;
    if (c >= 0x10000) safeRead(c + 0xC, &subject, sizeof(subject));
    for (Last& l : last) {
        if (l.self == self && l.subject == subject && l.press == press && l.result == result) return;
    }
    last[next] = {self, subject, result, press};
    next = (next + 1) % 48;
    static std::uint64_t windowStart = 0;
    static int inWindow = 0;
    if (now - windowStart >= 1000) {
        windowStart = now;
        inWindow = 0;
    }
    if (++inWindow > 40) return;
    std::uint32_t w[4] = {};
    safeRead(reinterpret_cast<std::uint32_t>(self) + 0xC, w, sizeof(w));
    float f[4];
    std::memcpy(f, w, sizeof(f));
    float at[3], him[3];
    const bool known = handleAt(subject, at);
    const bool mercer = subject != 0 && subject == playerHandle();
    handleAt(playerHandle(), him);
    const float dx = at[0] - him[0], dz = at[2] - him[2];
    float gap = 0.0f;
    const std::uint32_t person = known ? standinNear(at, 30.0f, gap) : 0xFFFFFFFFu;
    BR_LOG_INFO("[fight] target check %s this=0x%08X +0C %08X %08X %08X %08X (%.3g %.3g %.3g) on %08X%s %.1f m from him, "
                "nearest person %s%.1f m, %u ms after Y: %s",
                kTargetCondNames[kind], reinterpret_cast<std::uint32_t>(self), w[0], w[1], w[2], w[3], f[1], f[2], f[3], subject,
                mercer ? " (Mercer)" : known ? "" : " (not live)", std::sqrt(dx * dx + dz * dz), person == 0xFFFFFFFFu ? "none " : "",
                gap, static_cast<unsigned>(now - press), result ? "yes" : "NO");
}
#define BR_TARGET_COND_HOOK(i)                                                                                 \
    bool __fastcall HookedTargetCond##i(void* self, void*, std::uint32_t a, std::uint32_t b, std::uint32_t c,  \
                                        std::uint32_t d) {                                                     \
        const bool result = g_origTargetCond[i](self, a, b, c, d);                                             \
        if (g_spikeTrace.load(std::memory_order_relaxed)) noteTargetCondition(i, self, c, result);            \
        return result;                                                                                          \
    }
BR_TARGET_COND_HOOK(0)
BR_TARGET_COND_HOOK(1)
BR_TARGET_COND_HOOK(2)
BR_TARGET_COND_HOOK(3)
#undef BR_TARGET_COND_HOOK

// --- World damage: what Mercer stands on, lands on or slams ------------------------------------
// Every world-damage action (WorldDamageAction, WorldConeDamageAction, FootstepDamageAction and
// two more callers) ends in 0x104F4AD0(start, end, ..., owner handle, strength, force,
// params, ...), called through the thunk at 0x100242D0: a ray through the physics world, and
// where it lands the engine queues the damage (a crushed car roof, cracked ground). Read from
// the pinned build:
//   WorldDamageAction::update (0x10502860): start = owner transform * track+0x34, direction
//   from the angles at track+0x28 (straight down in every track seen), length track+0x40 (4 to
//   8 m); params[0] = track+0x44 (1 to 2: how wide); the strengths are track+0x50 / +0x54 times
//   two numbers of the owner (0.4 / 0.5 for a sprint step, about 1 for a blow, 4 for a slam).
//   WorldConeDamageAction::update (0x10502EE0) shoots a random handful of such rays in a cone.
// The thunk's jump goes through here, so each ray of Mercer's goes to GTA as WORLD_DAMAGE
// (the ray in Prototype's world, width, the two strengths); GTA dents the car it passes through.
constexpr std::uintptr_t kWorldRayThunk = 0x100242D0u;   // E9 rel32 -> 0x104F4AD0
constexpr std::uintptr_t kWorldRayFn = 0x104F4AD0u;
constexpr float kWorldRayPerSecond = 30.0f;              // sent at most; a cone is a burst of them
constexpr float kWorldRayBurst = 12.0f;
void* g_worldRayOrig = nullptr;

// Game thread. args = the callee's stack arguments.
extern "C" void __cdecl noteWorldRay(const std::uint32_t* args) {
    float a[3] = {}, b[3] = {};
    if (!safeRead(args[0], a, sizeof(a)) || !safeRead(args[1], b, sizeof(b))) return;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(a[i]) || !std::isfinite(b[i]) || std::fabs(b[i] - a[i]) > 200.0f) return;
    }
    float strength = 0.0f, force = 0.0f, wide = 1.0f;
    std::memcpy(&strength, &args[10], 4);
    std::memcpy(&force, &args[11], 4);
    if (!std::isfinite(strength) || !std::isfinite(force)) return;
    if (args[12] < 0x10000 || !safeRead(args[12], &wide, 4) || !(wide > 0.05f && wide < 20.0f)) wide = 1.0f;
    const std::uint32_t player = playerHandle();
    const bool his = player != 0 && args[9] == player;
    Vec3 p{};
    if (!playerPosition(p)) return;
    const float dx = a[0] - p.x, dy = a[1] - p.y, dz = a[2] - p.z;
    if (!his && dx * dx + dy * dy + dz * dz > 6.0f * 6.0f) return;  // somebody else's

    const std::uint64_t now = GetTickCount64();
    static std::uint64_t lastMs = 0, logMs = 0;
    static float tokens = kWorldRayBurst;
    static std::uint32_t seen = 0, sent = 0;
    tokens = (std::min)(kWorldRayBurst, tokens + static_cast<float>(now - lastMs) * (kWorldRayPerSecond / 1000.0f));
    lastMs = now;
    ++seen;
    const bool send = tokens >= 1.0f && (strength > 0.0f || force > 0.0f);
    if (send) {
        tokens -= 1.0f;
        ++sent;
        GameEvent e;
        e.type = "WORLD_DAMAGE";
        e.position = Vec3{a[0], a[1], a[2]};
        e.has_position = true;
        e.to = Vec3{b[0], b[1], b[2]};
        e.has_to = true;
        e.radius = wide;
        e.damage = strength;
        e.force = force;
        hooks::pushGameEvent(e);
    }
    if (now - logMs >= 2000) {
        BR_LOG_INFO("[fight] world ray: from (%.2f, %.2f, %.2f) of Mercer, (%.2f, %.2f, %.2f) long, %.1f m wide, strength "
                    "%.2f / %.2f, owner %s | %u rays since the last line, %u sent",
                    dx, dy, dz, b[0] - a[0], b[1] - a[1], b[2] - a[2], wide, strength, force, his ? "Mercer" : "near him",
                    seen, sent);
        logMs = now;
        seen = sent = 0;
    }
}

__declspec(naked) void HookedWorldRay() {
    __asm {
        pushad
        lea eax, [esp + 0x24]   // past pushad and the return address: the arguments
        push eax
        call noteWorldRay
        add esp, 4
        popad
        jmp dword ptr [g_worldRayOrig]
    }
}

// Sends the thunk's jump through HookedWorldRay, if it is the jump this build has.
bool installWorldRayHook() {
    std::uint8_t* jump = reinterpret_cast<std::uint8_t*>(g_base + (kWorldRayThunk - kGhidraBase));
    const std::uintptr_t fn = g_base + (kWorldRayFn - kGhidraBase);
    std::uint8_t op = 0;
    std::int32_t rel = 0;
    if (!safeRead(reinterpret_cast<std::uintptr_t>(jump), &op, 1) || op != 0xE9u ||
        !safeRead(reinterpret_cast<std::uintptr_t>(jump) + 1, &rel, 4) ||
        reinterpret_cast<std::uintptr_t>(jump) + 5 + rel != fn) {
        return false;
    }
    g_worldRayOrig = reinterpret_cast<void*>(fn);
    DWORD old = 0;
    if (!VirtualProtect(jump + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    rel = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(&HookedWorldRay) -
                                    (reinterpret_cast<std::uintptr_t>(jump) + 5));
    std::memcpy(jump + 1, &rel, 4);
    VirtualProtect(jump + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), jump, 5);
    return true;
}

// --- What Los Santos does to him (feature 2, slice 3) ------------------------------------------
// GTA adds up the health points its ped loses (ClientFrame.damage_taken); the difference comes
// out of Mercer's own health here, through the engine's own damage path. Read from the pinned
// build: engine::HealthBehaviour (vtable 0x10E706CC; the player's class derives from it and
// keeps its getters) has +0x0C health, +0x14 max, +0x18 min, +0x1C damage scale, +0x20
// invulnerable count. It is reached by a message to the GameObject, {descriptor, id 0x14, word
// sub, word 0, payload}:
//   0x107E0850 (queries), sub 1 = GetHealth: descriptor 0x10D9D810, out health, out max;
//   0x107E0810 (commands), sub 0xB = ApplyDamage (built by 0x1007E520): descriptor
//   0x10D97C18, in amount, out applied. The handler (0x108481C0) honours the scale and the
//   invulnerable count, never goes below the minimum, and broadcasts DamageApplied - what the
//   HUD and the hit reactions listen to.
// prototype_damage.txt: how much of his full health 100 GTA points cost, in percent (default 4:
// a pistol round, 25 points, is 1%; an explosion a fifth of the bar). "0" = GTA cannot hurt him.
// He is never taken below kHurtFloor of his full health: dying reloads a Prototype checkpoint,
// and the void world does not survive that. It lies under his adrenaline surge (from 300 of 2700
// he is set to 200 and is undamageable for 1.8 s - PrototypeHealthBehaviour, read 10-19f), so
// after a surge Los Santos hurts him again as Prototype's own fire would (at 10% it could not).
constexpr std::uintptr_t kFnObjectQuery = 0x107E0850u;
constexpr std::uintptr_t kFnObjectCommand = 0x107E0810u;
constexpr std::uintptr_t kDescGetHealth = 0x10D9D810u;
constexpr std::uintptr_t kDescApplyDamage = 0x10D97C18u;
constexpr float kHurtFloor = 0.01f;
constexpr float kHurtPercentDefault = 4.0f;
std::atomic<float> g_hostDamageTotal{-1.0f};          // bridge thread: the newest ClientFrame.damage_taken
std::atomic<float> g_hurtPercent{kHurtPercentDefault};

struct ObjectMessage {
    std::uint32_t descriptor, id;
    std::uint16_t sub, zero;
    float a, b;
    std::uint32_t room[6];   // a derived handler may read past the engine's two floats
};

// Plain call into the engine: 1 = a behaviour took the message, 0 = none did, -1 = it faulted
// (caught here).
int sendObjectMessage(std::uintptr_t fn, std::uint32_t object, ObjectMessage* message) {
    using SendFn = bool(__thiscall*)(void*, void*);
    __try {
        return reinterpret_cast<SendFn>(fn)(reinterpret_cast<void*>(object), message) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// Bridge thread, once a second.
void pollDamageSetting() {
    float percent = kHurtPercentDefault;
    if (FILE* f = std::fopen("prototype_damage.txt", "rb"); f != nullptr) {
        if (std::fscanf(f, "%f", &percent) != 1 || !(percent >= 0.0f && percent <= 1000.0f)) percent = kHurtPercentDefault;
        std::fclose(f);
    }
    if (g_hurtPercent.exchange(percent) != percent) {
        BR_LOG_INFO("[hurt] 100 GTA points cost Mercer %.1f%% of his full health%s", percent,
                    percent > 0.0f ? "" : " - GTA cannot hurt him");
    }
}

// Game thread.
void runDamageJob() {
    static float seenTotal = -1.0f, owed = 0.0f, logTaken = 0.0f, logApplied = 0.0f;
    static std::uint64_t lastMs = 0, logMs = 0;
    static bool faulted = false;
    const float total = g_hostDamageTotal.load(std::memory_order_relaxed);
    if (total < 0.0f || faulted) return;
    if (seenTotal < 0.0f || total < seenTotal) seenTotal = total;  // a new takeover: count from here
    owed = (std::min)(owed + (total - seenTotal), 1000.0f);        // a backlog is not a death sentence
    seenTotal = total;
    const std::uint64_t now = GetTickCount64();
    if (owed < 0.5f || now - lastMs < 100) return;
    lastMs = now;
    const float percent = g_hurtPercent.load(std::memory_order_relaxed);
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    std::uint32_t object = 0;
    if (percent <= 0.0f || table < 0x10000 || !resolvePlayer(table, object)) {
        if (percent <= 0.0f) owed = 0.0f;
        return;
    }
    ObjectMessage get{};
    get.descriptor = static_cast<std::uint32_t>(g_base + (kDescGetHealth - kGhidraBase));
    get.id = 0x14;
    get.sub = 1;
    get.a = get.b = -1.0f;
    if (sendObjectMessage(g_base + (kFnObjectQuery - kGhidraBase), object, &get) != 1 || !(get.b > 1.0f) || !(get.a >= 0.0f) ||
        !std::isfinite(get.a) || !std::isfinite(get.b)) {
        static bool said = false;
        if (!said) BR_LOG_WARN("[hurt] Mercer's health did not answer (health %.1f, max %.1f) - no damage from GTA", get.a, get.b);
        said = true;
        owed = 0.0f;
        return;
    }
    const float taken = owed;
    owed = 0.0f;
    float amount = taken * 0.01f * percent * 0.01f * get.b;
    amount = (std::min)(amount, get.a - kHurtFloor * get.b);
    float applied = 0.0f;
    if (amount > 0.0f) {
        ObjectMessage hit{};
        hit.descriptor = static_cast<std::uint32_t>(g_base + (kDescApplyDamage - kGhidraBase));
        hit.id = 0x14;
        hit.sub = 0xB;
        hit.a = amount;
        // One fault and this is off for the session: a second try would be the same call.
        faulted = sendObjectMessage(g_base + (kFnObjectCommand - kGhidraBase), object, &hit) < 0;
        applied = std::isfinite(hit.b) ? hit.b : 0.0f;
    }
    logTaken += taken;
    logApplied += applied;
    if (now - logMs >= 1000) {
        BR_LOG_INFO("[hurt] GTA took %.0f points off the ped: %.1f off Mercer's health (asked %.1f this time), he had %.0f of "
                    "%.0f%s",
                    logTaken, logApplied, amount > 0.0f ? amount : 0.0f, get.a, get.b,
                    faulted ? " - the damage call FAULTED (caught): off for this session" : amount > 0.0f ? "" : " - at the floor");
        logMs = now;
        logTaken = logApplied = 0.0f;
    }
}

// --- Water: GTA's sea through Prototype's own water manager ---------------------------------------
// Prototype's water is a trigger volume. Its manager (proto::WorldTriggerCollisionCallback at
// 0x11264740, made by 0x103B5040) keeps one 0x38-byte record per object touching a water volume
// (added by the contact, 0x103B5600), and its per-frame update (0x103B51B0) does the rest: the
// depth (+0x08 = the volume's top +0x1C minus the object's height), the water reaction the first time
// (0x103B4DE0: a ReactionScriptedEvent on the object; again every frame while the player is deeper
// than 0x10DFB9A4, a person or car that deep dies), the splash (0x103B4A50), and the record is
// dropped two updates after the last contact (+0x2C counts the updates, a contact zeroes it).
// DistanceFromWaterSurfaceCondition reads +0x08 (0x103B5980). GTA's sea is no volume in the
// guest's world, so while Mercer's feet are under the surface the host reports (ClientFrame.water_y)
// this stands in for the contact: it adds his record (kind 0 = water, a volume whose top is that
// surface) or refreshes it, once per frame. Everything after that is Prototype's.
// prototype_water.txt: absent / "on" = the host's water; "off" = none; a number = lab water with its
// surface at that Prototype y, under him wherever he is.
constexpr std::uintptr_t kWaterManager = 0x11264740u;   // 0x11264740
constexpr std::uint32_t kOurWaterTag = 0x52544157u;     // "WATR" in the record word nothing reads (+0x24)
struct WaterRecord {
    std::uint32_t handle;
    float volume;          // of the volume touched (the splash takes it)
    float depth;           // the update's: top - his height
    float lo[3], hi[3];    // the volume's box; hi[1] = the surface
    std::uint32_t spare;   // never set nor read by the engine (copied only)
    std::uint32_t kind;    // 0 water, 1 (no depth kept), 2 = a kill volume (never kept)
    std::uint32_t sinceContact;
    std::uint8_t entered, pad[3];
    std::uint32_t splash;
};
static_assert(sizeof(WaterRecord) == 0x38, "the engine's water record");
std::atomic<int> g_hostWaterCm{INT_MIN};   // bridge thread: ClientFrame.water_y (INT_MIN = none)
std::atomic<int> g_labWaterCm{INT_MIN};    // prototype_water.txt as a number
std::atomic<int> g_waterMode{1};           // 1 host, 0 off, 2 lab

// Bridge thread, once a second.
void pollWaterSetting() {
    int mode = 1, lab = INT_MIN;
    if (FILE* f = std::fopen("prototype_water.txt", "rb"); f != nullptr) {
        char text[32] = {};
        std::fread(text, 1, sizeof(text) - 1, f);
        std::fclose(f);
        char* end = nullptr;
        const float y = std::strtof(text, &end);
        if (std::strstr(text, "off") != nullptr || (end != text && y == 0.0f && std::strchr(text, '.') == nullptr)) {
            mode = 0;   // "off" or a bare "0"
        } else if (end != text && std::isfinite(y)) {
            mode = 2;
            lab = static_cast<int>(std::lround(y * 100.0f));
        }
    }
    g_labWaterCm.store(lab, std::memory_order_relaxed);
    g_waterMode.store(mode, std::memory_order_relaxed);
    static int saidMode = -1, saidLab = INT_MIN;
    if (saidMode != mode || saidLab != lab) {
        if (mode == 2) BR_LOG_INFO("[water] lab water: its surface at y %.2f, under him wherever he is", lab * 0.01f);
        else BR_LOG_INFO("[water] %s", mode == 0 ? "off: no water from the host" : "the host's water");
        saidMode = mode;
        saidLab = lab;
    }
}

// Game thread, every frame.
void runWaterJob() {
    const std::uint32_t mgr = readU32(g_base + (kWaterManager - kGhidraBase));
    if (mgr < 0x10000) return;
    static bool saidSetting = false;
    if (!saidSetting) {
        saidSetting = true;
        float deep = 0, splashIn = 0, splashOut = 0, tank = 0;
        safeRead(g_base + (0x10DFB9A4u - kGhidraBase), &deep, 4);
        safeRead(g_base + (0x10DFB9ACu - kGhidraBase), &splashIn, 4);
        safeRead(g_base + (0x10DFB9A8u - kGhidraBase), &splashOut, 4);
        safeRead(g_base + (0x10D946E0u - kGhidraBase), &tank, 4);
        BR_LOG_INFO("[water] Prototype's water manager at 0x%08X: records 0x%08X..0x%08X (room to 0x%08X); deep from %.2f, "
                    "splash in %.2f / out %.2f, a tank's %.2f",
                    mgr, readU32(mgr + 0x1C), readU32(mgr + 0x20), readU32(mgr + 0x24), deep, splashIn, splashOut, tank);
    }
    const std::uint32_t begin = readU32(mgr + 0x1C), end = readU32(mgr + 0x20), room = readU32(mgr + 0x24);
    if (begin < 0x10000 || end < begin || room < end || end - begin > 0x38u * 256u) return;
    const std::uint32_t handle = playerHandle();
    // Every record that appears is said once (Prototype's own water too): whose, what kind, where.
    static std::uint32_t saidHandles[16] = {};
    static int saidNext = 0;
    WaterRecord ours{};
    std::uint32_t oursAt = 0;
    for (std::uint32_t at = begin; at + sizeof(WaterRecord) <= end; at += sizeof(WaterRecord)) {
        WaterRecord r{};
        if (!safeRead(at, &r, sizeof(r))) return;
        if (r.handle == handle && handle != 0) {
            ours = r;
            oursAt = at;
        }
        bool said = false;
        for (std::uint32_t h : saidHandles) said = said || h == r.handle;
        if (!said) {
            saidHandles[saidNext] = r.handle;
            saidNext = (saidNext + 1) % 16;
            BR_LOG_INFO("[water] a record: 0x%08X%s kind %u, box (%.1f, %.1f, %.1f)..(%.1f, %.1f, %.1f) volume %.0f, depth %.2f%s",
                        r.handle, r.handle == handle ? " (Mercer)" : "", r.kind, r.lo[0], r.lo[1], r.lo[2], r.hi[0], r.hi[1], r.hi[2],
                        r.volume, r.depth, r.spare == kOurWaterTag ? " - the host's water" : "");
        }
    }
    // His depth while he has a record, said when it moves by half a metre or the record goes.
    static float saidDepth = -1000.0f;
    if (oursAt == 0 && saidDepth > -1000.0f) {
        BR_LOG_INFO("[water] Mercer's record is gone (out of the water)");
        saidDepth = -1000.0f;
        for (std::uint32_t& h : saidHandles) if (h == handle) h = 0;
    } else if (oursAt != 0 && std::fabs(ours.depth - saidDepth) >= 0.5f) {
        float him[3];
        handleAt(handle, him);
        BR_LOG_INFO("[water] Mercer %.2f under the surface (y %.2f, surface %.2f), entered %u, splash %u", ours.depth, him[1],
                    ours.hi[1], ours.entered, ours.splash);
        saidDepth = ours.depth;
    }

    const int mode = g_waterMode.load(std::memory_order_relaxed);
    const int cm = mode == 1 ? g_hostWaterCm.load(std::memory_order_relaxed) : mode == 2 ? g_labWaterCm.load(std::memory_order_relaxed) : INT_MIN;
    float him[3];
    if (cm == INT_MIN || handle == 0 || !handleAt(handle, him)) return;
    const float surface = cm * 0.01f;
    if (!(him[1] < surface)) return;   // his feet are out: no contact, Prototype drops the record
    if (oursAt != 0) {
        if (ours.spare != kOurWaterTag) return;   // Prototype's own water has him: its contact keeps it
        ours.hi[1] = surface;
        ours.sinceContact = 0;
        safeWrite(oursAt + offsetof(WaterRecord, hi) + 4, &ours.hi[1], 4);
        safeWrite(oursAt + offsetof(WaterRecord, sinceContact), &ours.sinceContact, 4);
        return;
    }
    if (end + sizeof(WaterRecord) > room) {
        static bool said = false;
        if (!said) BR_LOG_WARN("[water] Prototype's water records are full - no record for Mercer");
        said = true;
        return;
    }
    // As 0x103B45F0 fills one: a volume 400 m across and 100 m deep under the surface.
    WaterRecord r{};
    r.handle = handle;
    r.lo[0] = him[0] - 200.0f;
    r.lo[1] = surface - 100.0f;
    r.lo[2] = him[2] - 200.0f;
    r.hi[0] = him[0] + 200.0f;
    r.hi[1] = surface;
    r.hi[2] = him[2] + 200.0f;
    r.volume = (r.hi[0] - r.lo[0]) * (r.hi[1] - r.lo[1]) * (r.hi[2] - r.lo[2]);
    r.spare = kOurWaterTag;
    if (!safeWrite(end, &r, sizeof(r))) return;
    const std::uint32_t grown = end + sizeof(WaterRecord);
    safeWrite(mgr + 0x20, &grown, 4);
}

// --- Time of day: Prototype's own clock follows GTA's (lighting passthrough, engine side) --------
// Read (tools/static_re.py, 2026-11-27; not yet run): the global [0x1126F968] is proto::TimeOfDayManager
// (0x328 bytes, made at start by 0x1051F2C0, ctor 0x1051EF20). +0x24 = the time in hours
// (tod_GetTimeOfDay 0x105143B0), +0x3C = how fast it runs (tod_SetSpeed 0x10514580 writes it,
// tod_GetSpeed 0x105145A0 reads it), +0x40 = a lock byte: the start option LockTimeOfDay sets the
// time, speed 0 and then the lock (0x10516330), and a locked manager ignores both setters.
// tod_SetTimeOfDay = 0x105162D0, thiscall(float hours), ret 4: clamps to 0..24 ([0x10DE506C] = 24.0),
// stores +0x24 and re-evaluates (0x1004927E(1)). Prototype's GlobalLightingRig takes its sun, ambient,
// sky and fog from TimeOfDayVarChannels, so this lights him with Prototype's own light for that hour.
// prototype_timeofday.txt: absent / `host` (or `on`) = GTA's clock (ClientFrame.clock_hours, in 5-minute
// steps; the default since 11-28); `off` = Prototype's own clock; a number = LAB: that hour, held.
constexpr std::uintptr_t kTimeOfDayManager = 0x1126F968u;
constexpr std::uintptr_t kFnSetTimeOfDay = 0x105162D0u;
typedef void(__thiscall* SetTimeOfDayFn)(void* self, float hours);
std::atomic<int> g_hostClockMin{-1};   // bridge thread: ClientFrame.clock_hours in minutes (-1 = none)
std::atomic<int> g_labClockMin{-1};    // prototype_timeofday.txt as a number
std::atomic<int> g_todMode{0};         // 0 off, 1 the host's clock, 2 lab
std::atomic<bool> g_todFollowing{false};

bool callSetTimeOfDay(std::uint32_t mgr, float hours) {
    __try {
        reinterpret_cast<SetTimeOfDayFn>(g_base + (kFnSetTimeOfDay - kGhidraBase))(
            reinterpret_cast<void*>(static_cast<std::uintptr_t>(mgr)), hours);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Bridge thread, once a second.
void pollTimeOfDaySetting() {
    int mode = 1, lab = -1;   // absent = GTA's clock (seen 11-28: Prototype's own was at 2 am - he was night-lit in GTA's day)
    if (FILE* f = std::fopen("prototype_timeofday.txt", "rb"); f != nullptr) {
        char text[32] = {};
        std::fread(text, 1, sizeof(text) - 1, f);
        std::fclose(f);
        for (char* p = text; *p; ++p) *p = static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
        char* end = nullptr;
        const float h = std::strtof(text, &end);
        if (std::strstr(text, "off") == text) {
            mode = 0;
        } else if (std::strstr(text, "host") != nullptr || std::strstr(text, "on") == text) {
            mode = 1;
        } else if (end != text && std::isfinite(h) && h >= 0.0f && h <= 24.0f) {
            mode = 2;
            lab = static_cast<int>(std::lround(h * 60.0f));
        }
    }
    g_labClockMin.store(lab, std::memory_order_relaxed);
    g_todMode.store(mode, std::memory_order_relaxed);
    static int saidMode = -1, saidLab = -1;
    if (saidMode != mode || saidLab != lab) {
        if (mode == 2) BR_LOG_INFO("[tod] lab: Prototype's time of day held at %02d:%02d", lab / 60, lab % 60);
        else BR_LOG_INFO("[tod] %s", mode == 1 ? "Prototype's time of day follows GTA's clock" : "Prototype's own clock");
        saidMode = mode;
        saidLab = lab;
    }
}

// Game thread, every frame (cheap: acts once per new 5-minute step or lab hour).
void runTimeOfDayJob() {
    static bool following = false, saidLocked = false, broken = false;
    static float savedSpeed = 0.0f;
    static int sentMin = -1;
    const std::uint32_t mgr = readU32(g_base + (kTimeOfDayManager - kGhidraBase));
    if (mgr < 0x10000 || broken) return;
    const int mode = g_todMode.load(std::memory_order_relaxed);
    int want = -1;
    if (mode == 1) {
        const int m = g_hostClockMin.load(std::memory_order_relaxed);
        if (m >= 0) want = (m / 5) * 5;   // GTA's minute moves every 2 s; Prototype's light needs far less
    } else if (mode == 2) {
        want = g_labClockMin.load(std::memory_order_relaxed);
    }
    if (want < 0) {
        if (following) {   // give Prototype its own clock back, running as it ran
            safeWrite(mgr + 0x3C, &savedSpeed, 4);
            following = false;
            sentMin = -1;
            g_todFollowing.store(false, std::memory_order_relaxed);
            frame_export::setLitByOwnClock(false);
            BR_LOG_INFO("[tod] Prototype's own clock again (speed %.3f)", savedSpeed);
        }
        return;
    }
    std::uint8_t locked = 0;
    safeRead(mgr + 0x40, &locked, 1);
    if (locked != 0) {
        if (!saidLocked) {
            saidLocked = true;
            BR_LOG_INFO("[tod] Prototype's time of day is locked (the LockTimeOfDay option): left as it is");
        }
        return;
    }
    if (!following) {
        float hours = -1.0f;
        safeRead(mgr + 0x24, &hours, 4);
        safeRead(mgr + 0x3C, &savedSpeed, 4);
        following = true;
        BR_LOG_INFO("[tod] Prototype's clock was at %.2f h, speed %.3f: it is held and set from here", hours, savedSpeed);
    }
    // Speed 0, so Prototype's clock does not run on between the steps we set.
    float speed = 1.0f;
    safeRead(mgr + 0x3C, &speed, 4);
    if (speed != 0.0f) {
        const float zero = 0.0f;
        safeWrite(mgr + 0x3C, &zero, 4);
    }
    if (want == sentMin) return;
    if (!callSetTimeOfDay(mgr, static_cast<float>(want) / 60.0f)) {
        broken = true;
        frame_export::setLitByOwnClock(false);
        BR_LOG_WARN("[tod] tod_SetTimeOfDay faulted: Prototype's time of day is left alone from now on");
        return;
    }
    float now = -1.0f;
    safeRead(mgr + 0x24, &now, 4);
    if (sentMin < 0 || std::abs(want - sentMin) >= 30)
        BR_LOG_INFO("[tod] Prototype's time of day set to %02d:%02d (reads back %.2f h)", want / 60, want % 60, now);
    sentMin = want;
    g_todFollowing.store(true, std::memory_order_relaxed);
    // The published frames say so (descriptor flag 16): the compositor then does not apply its
    // own clock prior on top of Prototype's light for the hour.
    frame_export::setLitByOwnClock(true);
}

// --- His health, read all the time; and what a press of LB does (diagnostics) -------------------
// The human, after Los Santos had shot him down to under a third of his health: "I still cant
// dash or glide", "my momentum in the air also seems to just die off". Nothing in the log said
// why. So: his health is read twice a second and logged when it moves by 2% of the bar, a press
// of LB (dodge on the ground, air dash off it) gets one line with where he was and what his
// speed did in the 700 ms after it, and prototype_heal.txt ("<percent>", written while the game
// runs) sets his health to that share of the bar, once per write - engine::SetHealthMessage
// (vtable 0x10DE7F0C), id 0x14 sub 0, in: health; its handler 0x10848270 stops at the maximum.
constexpr std::uintptr_t kDescSetHealth = 0x10DE7F0Cu;
std::atomic<float> g_health{-1.0f}, g_healthMax{-1.0f};
std::atomic<float> g_healPercent{-1.0f};   // bridge thread: a fresh prototype_heal.txt
std::atomic<std::uint64_t> g_startPulseUntilMs{0};   // the pad hook holds Start down until then (submitHostMenu)
std::atomic<bool> g_hostMenuOpen{false};
std::atomic<bool> g_gtaPausedNow{false};   // GTA's pause menu is up (ClientFrame.gta_paused): pad 0 reads as at rest   // the host's F5 menu is open: the real pad's Start reaches Prototype

// His adrenaline surge, read (diagnostics). proto::PrototypeHealthBehaviour (vtable 0x10DE9080), read
// from its health-change slot 0x102C2A50 and update slot 0x102C2DE0: when his health changes, the
// surge upgrade is owned (+0x210, an unlockable checked by 0x105793F0) and the health is at or under
// +0x1F4 (adrenalineSurgeThresholdHealth), he enters the surge - +0x1F0 set, one more invulnerable count
// (+0x20), the timer +0x200 from 0, health set to +0x1F8 (adrenalineSurgeHealthOnEntry); the update ends
// the invulnerability after +0x1FC (adrenalineSurgeUndamageableTime). Also +0x208
// minTimeBetweenAdrenalineDevastators, +0x20C lowHealthThreshold.
constexpr std::uintptr_t kPrototypeHealthVtable = 0x10DE9080u;
std::uint32_t findBehaviour(std::uint32_t object, std::uintptr_t vtableGhidra);
void sayAdrenalineSurge(std::uint32_t object, float health, float max) {
    static std::uint32_t cachedObject = 0, behaviour = 0;
    static int saidState = -1;
    if (object != cachedObject) {
        cachedObject = object;
        behaviour = findBehaviour(object, kPrototypeHealthVtable);
        saidState = -1;
        float f[8] = {};
        std::uint32_t unlockable = 0;
        if (behaviour != 0 && safeRead(behaviour + 0x1F4, f, sizeof(f)) && safeRead(behaviour + 0x210, &unlockable, 4)) {
            BR_LOG_INFO("[surge] his adrenaline surge: from health %.0f (%.0f%% of %.0f), health on entry %.0f, undamageable %.1f s, "
                        "%.1f s between its devastators, low health from %.0f, needs unlockable 0x%08X; GTA's damage stops at %.0f",
                        f[0], 100.0f * f[0] / max, max, f[1], f[2], f[5], f[6], unlockable, kHurtFloor * max);
        } else {
            BR_LOG_WARN("[surge] his PrototypeHealthBehaviour was not found (object 0x%08X)", object);
        }
    }
    if (behaviour == 0) return;
    std::uint8_t surging = 0;
    float timer = 0.0f;
    if (!safeRead(behaviour + 0x1F0, &surging, 1) || !safeRead(behaviour + 0x200, &timer, 4)) return;
    const int state = surging != 0 ? 1 : 0;
    if (state != saidState) {
        if (saidState >= 0 || state == 1) {
            BR_LOG_INFO("[surge] %s (health %.0f of %.0f, timer %.1f s)", state ? "ADRENALINE SURGE on" : "adrenaline surge off", health,
                        max, timer);
        }
        saidState = state;
    }
}

// Bridge thread, once a second.
void pollHealRequest() {
    static bool first = true;
    static FILETIME seen{};
    WIN32_FILE_ATTRIBUTE_DATA info{};
    const bool have = GetFileAttributesExA("prototype_heal.txt", GetFileExInfoStandard, &info) != 0;
    const FILETIME stamp = have ? info.ftLastWriteTime : FILETIME{};
    const bool changed = stamp.dwLowDateTime != seen.dwLowDateTime || stamp.dwHighDateTime != seen.dwHighDateTime;
    seen = stamp;
    if (first) {  // a file left over from an earlier run is not a request
        first = false;
        return;
    }
    if (!have || !changed) return;
    float percent = 100.0f;
    if (FILE* f = std::fopen("prototype_heal.txt", "rb"); f != nullptr) {
        if (std::fscanf(f, "%f", &percent) != 1) percent = 100.0f;
        std::fclose(f);
    }
    if (percent >= 1.0f && percent <= 100.0f) g_healPercent.store(percent, std::memory_order_relaxed);
}

// Game thread.
void runHealthJob() {
    static std::uint64_t lastMs = 0;
    static float logged = -1.0f;
    const std::uint64_t now = GetTickCount64();
    const float heal = g_healPercent.load(std::memory_order_relaxed);
    if (heal < 0.0f && now - lastMs < 500) return;
    lastMs = now;
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    std::uint32_t object = 0;
    if (table < 0x10000 || !resolvePlayer(table, object)) return;
    auto read = [&](float& health, float& max) {
        ObjectMessage get{};
        get.descriptor = static_cast<std::uint32_t>(g_base + (kDescGetHealth - kGhidraBase));
        get.id = 0x14;
        get.sub = 1;
        get.a = get.b = -1.0f;
        if (sendObjectMessage(g_base + (kFnObjectQuery - kGhidraBase), object, &get) != 1 || !(get.b > 1.0f) ||
            !(get.a >= 0.0f) || !std::isfinite(get.a) || !std::isfinite(get.b)) {
            return false;
        }
        health = get.a;
        max = get.b;
        return true;
    };
    float health = 0.0f, max = 0.0f;
    if (!read(health, max)) return;
    if (heal >= 0.0f) {
        g_healPercent.store(-1.0f, std::memory_order_relaxed);
        ObjectMessage set{};
        set.descriptor = static_cast<std::uint32_t>(g_base + (kDescSetHealth - kGhidraBase));
        set.id = 0x14;
        set.sub = 0;
        set.a = max * heal * 0.01f;
        const int sent = sendObjectMessage(g_base + (kFnObjectCommand - kGhidraBase), object, &set);
        const float before = health;
        read(health, max);
        BR_LOG_INFO("[hurt] prototype_heal.txt %.0f%%: his health %.0f -> %.0f of %.0f (%s)", heal, before, health, max,
                    sent == 1 ? "ok" : sent == 0 ? "nothing took the message" : "FAULTED (caught)");
    }
    g_health.store(health, std::memory_order_relaxed);
    g_healthMax.store(max, std::memory_order_relaxed);
    if (logged < 0.0f || std::fabs(health - logged) >= 0.02f * max) {
        BR_LOG_INFO("[hurt] Mercer's health: %.0f of %.0f (%.0f%%)", health, max, 100.0f * health / max);
        logged = health;
    }
    sayAdrenalineSurge(object, health, max);
}

// --- Stand-ins, lab ------------------------------------------------------------------------------
// The human wants Mercer's grab, carry, consume, disguise and lock-on "1 to 1" with Prototype.
// Those are Prototype's own systems and need something of Prototype's to act on; his world is
// empty. So: a Prototype person next to him as the stand-in for a person of Los Santos. This is
// the first experiment only - can one be made at all. Read from the pinned build: ai_Spawn's
// handler ends in 0x103C2F80(out, &name, &template, position, direction), which asks the
// content manager ([0x11283818], vtable slot 5, with a DynamicCaster<MetaObjectTemplate>, vtable
// 0x10D95DB8) for the template of that 64-bit name hash and hands it to the thunk 0x10020310
// (out, &name, template, position, direction). Seen in the live game: in the void the content
// manager still holds the pedestrians' content, and every NPCType points to the
// MetaObjectTemplate with the key 64A1F50C0C0A1743.
// prototype_standin.txt: written while the game runs = one stand-in 1.3 m in front of Mercer,
// once per write; its content is the template's key in hex (empty = the one above). Both engine calls are
// made here one by one so a key the content manager does not have ends in a log line, not in the
// second call.
constexpr std::uintptr_t kContentManager = 0x11283818u;
constexpr std::uintptr_t kTemplateCaster = 0x10D95DB8u;
constexpr std::uintptr_t kFnMakeObject = 0x10020310u;
constexpr std::uint64_t kPedestrianTemplate = 0x64A1F50C0C0A1743ull;
std::atomic<std::uint64_t> g_standinRequest{0};   // bridge thread: the template key asked for (0 = none)
std::atomic<bool> g_standinBack{false};           // "<key> back": it faces the way he faces (its back to him)
std::atomic<int> g_standinCommand{0};             // bridge thread: 1 = put the newest in front of him, 2 = remove all
// A lab message for the newest stand-in ("msg") or for Mercer ("msgm"), handed over under the mutex.
struct LabMessage {
    bool pending, toMercer, query;
    std::uint32_t descriptor, id, sub, w[8];
};
std::mutex g_labMessageMutex;
LabMessage g_labMessage{};
// "ped <n> [flag]": a pedestrian from Prototype's own pedestrian manager (type bit n), in front of him.
std::atomic<int> g_labPedRequest{-1};
std::atomic<int> g_labPedFlag{0};
// "disguise <description key> [flag]" / "slot <description key>": what go_PutDescriptionInDisguiseSlot(AndTransform) does.
std::atomic<std::uint64_t> g_labDisguiseRequest{0};
std::atomic<int> g_labDisguiseFlag{0};   // low byte = the handler's flag, 0x100 = the slot only
// "look <description key> <package key> [name]": that StreamPackage becomes the description's look
// (0 = none), and the name hash its name.
std::atomic<std::uint64_t> g_labLookDescription{0};
std::atomic<std::uint64_t> g_labLookPackage{0};
std::atomic<std::uint64_t> g_labLookName{0};
// "assign <field> <object>" (hex addresses): 0x102EA390, the engine's counted-pointer assignment
// (cdecl(field*, object): the new one's vtable slot 0, the old one's slot 1), done on the game
// thread - e.g. a model (render::DrawableArchetype) into a RenderBehaviour's +0x2C.
std::atomic<std::uint32_t> g_labAssignField{0};
std::atomic<std::uint32_t> g_labAssignObject{0};
constexpr std::uintptr_t kFnAssignShared = 0x102EA390u;
// "faction <name>": go_SetFaction on the newest stand-in. Read: its handler 0x1028CFF0 is
// cdecl(script handle, const char* name), like go_Teleport's: it turns the name into a Name, sets
// it in the faction registry (0x1126B3D8) and sends proto::RegisterAIMsg (id 0x2B).
// go_IsFactionMilitary's handler 0x102849E0, cdecl(script handle) -> bool: the object's ped type
// (proto::GetPointPedTypeMessage, id 0x24 sub 0x17) is 3, or with no ped type its faction is one of
// seven names ("military", "commander", "blackwatch", "bwcommander" and three more, 0x1047BAE0).
// A consume hands the victim's faction on in proto::ObjectConsumedMessage (0x100ABEC0).
constexpr std::uintptr_t kFnSetFaction = 0x1028CFF0u;
constexpr std::uintptr_t kFnIsFactionMilitary = 0x102849E0u;
std::mutex g_labFactionMutex;
char g_labFaction[32] = {};   // under the mutex; empty = nothing asked
// "descfaction <description key> <name>": a TransformationDescription's faction (+0x50, the
// serialized field "faction", read from 0x10087AA0) - what a consume leaving that description
// makes him pass for (seen: the victim's own faction is not what he takes).
std::uint64_t g_labDescFactionKey = 0;   // under g_labFactionMutex
char g_labDescFaction[32] = {};
// "unlockable <id> ..." (hex): whether the save owns those upgrades. 0x105793F0, stdcall(0, id) ->
// bool, a bit in the table at 0x11274808 (e.g. 0x1D stealth consume, 0x15 adrenaline surge).
constexpr std::uintptr_t kFnUnlockableOwned = 0x105793F0u;
std::atomic<std::uint64_t> g_labUnlockables{0};   // up to eight ids, a byte each (0 = none)
// "package <name>": Prototype's own stream_PackageLoad(name) (0x1027FCE0, cdecl(const char*)).
// Read: the package by name (0x1027FCB0, cdecl(const char*) -> its definition, 0 = none) has its
// stream state at +0x2C, and stream_PackageReady (0x1027FD10) is that state's +0x8C == 5. The
// names are art.rcf's folders under art\packages (e.g. "Soldier"). Once it is in, what the content
// manager holds that it did not hold before is logged (key and class), so a template of it can be
// made with "<key>".
constexpr std::uintptr_t kFnPackageByName = 0x1027FCB0u;
constexpr std::uintptr_t kFnStreamPackageLoad = 0x1027FCE0u;
std::mutex g_labPackageMutex;
char g_labPackage[64] = {};   // under the mutex; empty = nothing asked
// "lod <level> [force]": what ai_SetGameObjectLOD(handle, level, force) sends to the newest stand-in:
// proto::SetGameObjectLODAIMsg (0x10DF6E74, id 0x3A sub 4, {level, bool}). Read: its
// LODAIBehaviour (vtable 0x10DFEC40) keeps a mode at +0x1C and a level at +0x20; level 0 = mode 3
// (frozen: the AI tree is not run and the drawable is released), level 1 = mode 1 (full AI), 2 / 3
// = mode 2. proto::GetLODStateAIMsg (0x10DFC2EC, id 0x3A sub 0) reads the mode. Prototype's
// spawners make an AI and freeze it at once (proto::InstantFreezeAIMsg, 0x103B9060). The mode is
// read before, right after, and then logged whenever it changes for ten seconds.
constexpr std::uintptr_t kDescSetGameObjectLod = 0x10DF6E74u;
constexpr std::uintptr_t kDescGetLodState = 0x10DFC2ECu;
std::atomic<int> g_labLod{-1};   // level | force << 8; -1 = nothing asked
// "promote [budget]": what makes a Prototype AI active. Read: the AI LOD manager
// ([[0x11263AB0] + 0x10], the object ai_SetCharacterBudget writes) keeps every AI at the level
// it decided (0x10387110, each frame: level 0 = frozen); 0x10388030 (thunk 0x1003F2C9,
// thiscall(manager, handle, bool take from the budget) -> bool) raises one to level 1. Its callers
// are Mercer's grab (what he holds goes active) and the pedestrian manager making an ambient person
// active (0x10413680). The mode is then watched as for "lod".
constexpr std::uintptr_t kAiManager = 0x11263AB0u;
constexpr std::uintptr_t kFnAiPromote = 0x1003F2C9u;
std::atomic<int> g_labPromote{-1};   // the budget flag; -1 = nothing asked
// "aibudget <value> <category>": the script function ai_SetCharacterBudget (its handler
// 0x10366BB0, cdecl(value, category)): the AI manager's +0x10 / +0x14 / +0x18 for category
// 1 / 2 / 3. Seen in the void: 20, 60, 0.
constexpr std::uintptr_t kFnAiSetCharacterBudget = 0x10366BB0u;
std::atomic<int> g_labBudget{-1};   // value | category << 16; -1 = nothing asked
// "lodwatch": a hardware write breakpoint (DR0) on the game thread, on the newest stand-in's entry
// in the AI LOD manager at +0x3C (the level 0x10387110 applies every frame) and DR1 on +0x34 (the
// level it has). A vectored handler keeps each write's EIP and the engine addresses on the stack;
// they are logged from the game thread. Lab only, until Prototype closes.
std::atomic<bool> g_labLodWatch{false};
// "lodkeep": every frame, the newest stand-in's entry +0x28 byte = 0. Read (0x10388180, the
// manager's per-frame flags): an entry is frozen (flag 8 -> level 0, 0x10389360) when it is
// outside every loaded world area (0x103873D0 -> +0x38) and its +0x28 byte is set. The void has
// no world areas, so every such AI sleeps there.
std::atomic<bool> g_labLodKeep{false};
struct WatchHit {
    std::uint32_t eip, which, value, frames[8];
};
constexpr int kWatchHitsMax = 64;
WatchHit g_watchHits[kWatchHitsMax];
std::atomic<int> g_watchHitCount{0};
std::uint32_t g_watchAddr[2] = {};

LONG CALLBACK watchHandler(EXCEPTION_POINTERS* info) {
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = info->ContextRecord;
    if ((c->Dr6 & 3u) == 0) return EXCEPTION_CONTINUE_SEARCH;
    const int n = g_watchHitCount.load(std::memory_order_relaxed);
    if (n < kWatchHitsMax) {
        WatchHit& hit = g_watchHits[n];
        hit.which = (c->Dr6 & 1u) != 0 ? 0 : 1;
        hit.eip = c->Eip;
        hit.value = *reinterpret_cast<const std::uint32_t*>(static_cast<std::uintptr_t>(g_watchAddr[hit.which]));
        int got = 0;
        const auto* stack = reinterpret_cast<const std::uint32_t*>(static_cast<std::uintptr_t>(c->Esp));
        for (int i = 0; i < 0x100 && got < 8; ++i) {
            const std::uint32_t w = stack[i];
            if (w >= g_base && w < g_base + 0x1400000u) hit.frames[got++] = w;
        }
        for (; got < 8; ++got) hit.frames[got] = 0;
        g_watchHitCount.store(n + 1, std::memory_order_release);
    }
    c->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

struct WatchSetup {
    DWORD thread;
    std::uint32_t addr[2];
};

DWORD WINAPI applyWatch(void* arg) {
    auto* setup = static_cast<WatchSetup*>(arg);
    HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, setup->thread);
    if (thread != nullptr) {
        if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
            CONTEXT c{};
            c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(thread, &c)) {
                c.Dr0 = setup->addr[0];
                c.Dr1 = setup->addr[1];
                // L0, L1; RW = 01 (write), LEN = 11 (4 bytes) for both
                c.Dr7 = (c.Dr7 & ~0x00FF000Fu) | 0x5u | (0xDu << 16) | (0xDu << 20);
                SetThreadContext(thread, &c);
            }
            ResumeThread(thread);
        }
        CloseHandle(thread);
    }
    delete setup;
    return 0;
}
// "lodtrace": LODAIBehaviour's message handler (vtable 0x10DFEC40 slot 6, 0x103EBC20,
// thiscall(behaviour, message)) is swapped for one that logs every id 0x3A message that freezes
// or sets the level (subs 1, 2, 3, 4) with the engine frames above it, then calls the original. Lab
// only: on from the command until Prototype closes.
constexpr std::uintptr_t kLodAiVtable = 0x10DFEC40u;
std::atomic<bool> g_labLodTrace{false};
using LodHandlerFn = void(__thiscall*)(void*, void*);
LodHandlerFn g_lodHandler = nullptr;
std::atomic<int> g_lodTraced{0};

void __fastcall tracedLodHandler(void* self, void* /*edx*/, void* message) {
    const std::uint32_t id = readU32(reinterpret_cast<std::uintptr_t>(message) + 4);
    const std::uint16_t sub = readU16(reinterpret_cast<std::uintptr_t>(message) + 8);
    if (id == 0x3A && sub >= 1 && sub <= 4 && g_lodTraced.fetch_add(1, std::memory_order_relaxed) < 200) {
        void* frames[12] = {};
        const USHORT got = CaptureStackBackTrace(1, 12, frames, nullptr);
        char line[256];
        int at = 0;
        for (USHORT i = 0; i < got && at < static_cast<int>(sizeof(line)) - 12; ++i) {
            const std::uintptr_t f = reinterpret_cast<std::uintptr_t>(frames[i]);
            if (f >= g_base && f < g_base + 0x1400000u) at += std::snprintf(line + at, sizeof(line) - at, " %08X", static_cast<unsigned>(f - g_base + kGhidraBase));
        }
        line[at] = '\0';
        BR_LOG_INFO("[standin] lodtrace: behaviour 0x%08X gets id 0x3A sub %u (w0 %u, w1 %u), mode %u; engine frames%s",
                    static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(self)), sub, readU32(reinterpret_cast<std::uintptr_t>(message) + 0xC),
                    readU32(reinterpret_cast<std::uintptr_t>(message) + 0x10), readU32(reinterpret_cast<std::uintptr_t>(self) + 0x1C), line);
    }
    g_lodHandler(self, message);
}

// 1 = raised, 0 = refused, -1 = FAULTED (caught).
int aiPromote(std::uint32_t manager, std::uint32_t handle, bool budget) {
    typedef bool(__thiscall* PromoteFn)(void*, std::uint32_t, bool);
    __try {
        return reinterpret_cast<PromoteFn>(g_base + (kFnAiPromote - kGhidraBase))(reinterpret_cast<void*>(static_cast<std::uintptr_t>(manager)), handle,
                                                                                 budget)
                   ? 1
                   : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

bool aiSetCharacterBudget(int value, int category) {
    typedef void(__cdecl* BudgetFn)(int, int);
    __try {
        reinterpret_cast<BudgetFn>(g_base + (kFnAiSetCharacterBudget - kGhidraBase))(value, category);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Game thread: puts the traced handler in once.
void installLodTrace() {
    if (g_lodHandler != nullptr) return;
    auto* slot = reinterpret_cast<std::uintptr_t*>(g_base + (kLodAiVtable - kGhidraBase) + 6 * 4);
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) {
        BR_LOG_WARN("[standin] lodtrace: the vtable would not open");
        return;
    }
    g_lodHandler = reinterpret_cast<LodHandlerFn>(*slot);
    *slot = reinterpret_cast<std::uintptr_t>(&tracedLodHandler);
    VirtualProtect(slot, sizeof(*slot), old, &old);
    BR_LOG_INFO("[standin] lodtrace: on (the handler was 0x%08X)", static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(g_lodHandler) - g_base + kGhidraBase));
}

// Bridge thread, once a second.
void pollStandinRequest() {
    static bool first = true;
    static FILETIME seen{};
    WIN32_FILE_ATTRIBUTE_DATA info{};
    const bool have = GetFileAttributesExA("prototype_standin.txt", GetFileExInfoStandard, &info) != 0;
    const FILETIME stamp = have ? info.ftLastWriteTime : FILETIME{};
    const bool changed = stamp.dwLowDateTime != seen.dwLowDateTime || stamp.dwHighDateTime != seen.dwHighDateTime;
    seen = stamp;
    if (first) {  // a file left over from an earlier run is not a request
        first = false;
        return;
    }
    if (!have || !changed) return;
    unsigned long long key = 0;
    char word[32] = {};
    if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
        if (std::fscanf(f, "%31s", word) != 1) word[0] = '\0';
        std::fclose(f);
    }
    if (std::strcmp(word, "front") == 0) {
        g_standinCommand.store(1, std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "remove") == 0) {
        g_standinCommand.store(2, std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "follow") == 0) {     // the newest one walks a 3 m circle, put there every tick (toggle)
        g_standinCommand.store(4, std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "frontoff") == 0) {   // "front" with its physics switched off around the move
        g_standinCommand.store(3, std::memory_order_relaxed);
        return;
    }
    // "msg q|c <descriptor> <id> <sub> [w0 .. w7]" (all hex): one engine message to the newest
    // stand-in, a query or a command, its payload logged as it comes back. "msgm" = to Mercer.
    if (std::strcmp(word, "msg") == 0 || std::strcmp(word, "msgm") == 0) {
        LabMessage message{};
        char kind[8] = {};
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            const int got = std::fscanf(f, "%*s %7s %x %x %x %x %x %x %x %x %x %x %x", kind, &message.descriptor, &message.id,
                                        &message.sub, &message.w[0], &message.w[1], &message.w[2], &message.w[3], &message.w[4],
                                        &message.w[5], &message.w[6], &message.w[7]);
            std::fclose(f);
            if (got < 4) return;
        }
        message.pending = true;
        message.toMercer = word[3] == 'm';
        message.query = kind[0] == 'q';
        std::lock_guard<std::mutex> lock(g_labMessageMutex);
        g_labMessage = message;
        return;
    }
    if (std::strcmp(word, "ped") == 0) {
        int type = 1, flag = 0;
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            if (std::fscanf(f, "%*s %d %d", &type, &flag) < 1) type = 1;
            std::fclose(f);
        }
        g_labPedFlag.store(flag, std::memory_order_relaxed);
        g_labPedRequest.store(type & 31, std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "assign") == 0) {
        unsigned int field = 0, object = 0;
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            if (std::fscanf(f, "%*s %x %x", &field, &object) < 2) field = 0;
            std::fclose(f);
        }
        g_labAssignObject.store(object, std::memory_order_relaxed);
        g_labAssignField.store(field, std::memory_order_release);
        return;
    }
    if (std::strcmp(word, "descfaction") == 0) {
        unsigned long long description = 0;
        char name[32] = {};
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            if (std::fscanf(f, "%*s %llx %31s", &description, name) != 2) description = 0;
            std::fclose(f);
        }
        if (description == 0) return;
        std::lock_guard<std::mutex> lock(g_labFactionMutex);
        g_labDescFactionKey = description;
        std::memcpy(g_labDescFaction, name, sizeof(g_labDescFaction));
        return;
    }
    if (std::strcmp(word, "unlockable") == 0) {
        unsigned int id[8] = {};
        int got = 0;
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            got = std::fscanf(f, "%*s %x %x %x %x %x %x %x %x", &id[0], &id[1], &id[2], &id[3], &id[4], &id[5], &id[6], &id[7]);
            std::fclose(f);
        }
        std::uint64_t packed = 0;
        for (int i = 0; i < got && i < 8; ++i) packed |= static_cast<std::uint64_t>(id[i] & 0xFF) << (8 * i);
        g_labUnlockables.store(packed, std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "lodkeep") == 0) {
        g_labLodKeep.store(!g_labLodKeep.load(std::memory_order_relaxed), std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "lodwatch") == 0) {
        g_labLodWatch.store(true, std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "aibudget") == 0) {
        int value = 0, category = 3;
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            if (std::fscanf(f, "%*s %d %d", &value, &category) < 2) category = -1;
            std::fclose(f);
        }
        if (category >= 1 && category <= 3) g_labBudget.store((value & 0xFFFF) | (category << 16), std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "promote") == 0) {
        int budget = 0;
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            if (std::fscanf(f, "%*s %d", &budget) < 1) budget = 0;
            std::fclose(f);
        }
        g_labPromote.store(budget != 0 ? 1 : 0, std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "lodtrace") == 0) {
        g_labLodTrace.store(true, std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "lod") == 0) {
        int level = 1, force = 1;
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            if (std::fscanf(f, "%*s %d %d", &level, &force) < 1) level = 1;
            std::fclose(f);
        }
        g_labLod.store((level & 0xFF) | ((force != 0 ? 1 : 0) << 8), std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "package") == 0) {
        char name[64] = {};
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            if (std::fscanf(f, "%*s %63s", name) != 1) name[0] = '\0';
            std::fclose(f);
        }
        if (name[0] == '\0') return;
        std::lock_guard<std::mutex> lock(g_labPackageMutex);
        std::memcpy(g_labPackage, name, sizeof(g_labPackage));
        return;
    }
    if (std::strcmp(word, "faction") == 0) {
        char name[32] = {};
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            if (std::fscanf(f, "%*s %31s", name) != 1) name[0] = '\0';
            std::fclose(f);
        }
        if (name[0] == '\0') return;
        std::lock_guard<std::mutex> lock(g_labFactionMutex);
        std::memcpy(g_labFaction, name, sizeof(g_labFaction));
        return;
    }
    if (std::strcmp(word, "look") == 0) {
        unsigned long long description = 0, package = 0, name = 0;
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            if (std::fscanf(f, "%*s %llx %llx %llx", &description, &package, &name) < 1) description = 0;
            std::fclose(f);
        }
        g_labLookName.store(name, std::memory_order_relaxed);
        g_labLookPackage.store(package, std::memory_order_relaxed);
        g_labLookDescription.store(description, std::memory_order_relaxed);
        return;
    }
    if (std::strcmp(word, "disguise") == 0 || std::strcmp(word, "slot") == 0) {
        unsigned long long description = 0;
        int flag = 1;
        if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
            if (std::fscanf(f, "%*s %llx %d", &description, &flag) < 1) description = 0;
            std::fclose(f);
        }
        g_labDisguiseFlag.store((flag & 0xFF) | (word[0] == 's' ? 0x100 : 0), std::memory_order_relaxed);
        g_labDisguiseRequest.store(description, std::memory_order_relaxed);
        return;
    }
    if (std::sscanf(word, "%llx", &key) != 1) key = 0;
    char second[16] = {};
    if (FILE* f = std::fopen("prototype_standin.txt", "rb"); f != nullptr) {
        if (std::fscanf(f, "%*s %15s", second) != 1) second[0] = '\0';
        std::fclose(f);
    }
    g_standinBack.store(std::strcmp(second, "back") == 0, std::memory_order_relaxed);
    g_standinRequest.store(key != 0 ? key : kPedestrianTemplate, std::memory_order_relaxed);
}

struct StandinCall {
    std::uintptr_t manager, lookup, make;
    std::uint64_t name, key;
    float at[4], facing[4];
    void* found;
    std::uint32_t out[4];
};

// 0 = no such template, 1 = made, -1 = the lookup faulted, -2 = the making faulted (caught).
int makeStandin(StandinCall* call) {
    struct Caster {
        std::uintptr_t vtable;
    } caster{g_base + (kTemplateCaster - kGhidraBase)};
    using LookupFn = void*(__thiscall*)(void*, Caster*, const std::uint64_t*, int);
    using MakeFn = void*(__cdecl*)(std::uint32_t*, const std::uint64_t*, void*, const float*, const float*);
    __try {
        call->found = reinterpret_cast<LookupFn>(call->lookup)(reinterpret_cast<void*>(call->manager), &caster, &call->key, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    if (call->found == nullptr) return 0;
    __try {
        reinterpret_cast<MakeFn>(call->make)(call->out, &call->name, call->found, call->at, call->facing);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -2;
    }
    return 1;
}

// What a stand-in is to him, read with the engine's own messages (read from the pinned build: the
// script handlers go_IsGrabbed, ai_GetGrabTarget, ai_GetTarget and their callers build exactly
// these). All of them are {descriptor, id, word sub, word 0, payload}:
//   on the stand-in: engine::AttachmentGetAttachmentStateMessage (0x10D9CF34, id 0xF sub 6, a
//     query; out: a pointer to the handle of what it is attached to) - go_IsGrabbed is this;
//     proto::GetGrabbableClassMessage (0x10D9D37C, id 0x3C sub 1, a command; out: a 64-bit name
//     hash) - answered only by something Prototype's grab can take; GetHealth as for Mercer.
//   on Mercer (commands; out: a handle, 0xFFFFFFFF = none): proto::GetGrabTargetGrabMessage
//     (0x10D9CF7C, id 0x1F sub 9), proto::GetTargetMessage (0x10D94CB0, id 0x20 sub 0),
//     proto::GetAutoTargetMessage (0x10D9C250, id 0x20 sub 3).
// The object manager ([0x1126B8A8], thunk 0x1002B08A, thiscall(manager, handle)) is what
// go_DestroyObject ends in.
constexpr std::uintptr_t kDescAttachmentState = 0x10D9CF34u;
constexpr std::uintptr_t kDescGrabbableClass = 0x10D9D37Cu;
constexpr std::uintptr_t kDescGrabTarget = 0x10D9CF7Cu;
constexpr std::uintptr_t kDescTarget = 0x10D94CB0u;
constexpr std::uintptr_t kDescAutoTarget = 0x10D9C250u;
constexpr std::uintptr_t kDescCollisionState = 0x10D946B4u;   // engine::CharacterQueryCollisionStateMessage
constexpr std::uintptr_t kObjectManager = 0x1126B8A8u;
constexpr std::uintptr_t kFnDestroyObject = 0x1002B08Au;
constexpr std::uint32_t kNoHandle = 0xFFFFFFFFu;

struct RawMessage {
    std::uint32_t descriptor, id;
    std::uint16_t sub, zero;
    std::uint32_t w[8];
};
static_assert(sizeof(RawMessage) == sizeof(ObjectMessage), "both go through sendObjectMessage");

// 1 / 0 / -1 as sendObjectMessage; the payload is left in `message`.
int sendRaw(bool query, std::uint32_t object, std::uintptr_t descriptor, std::uint32_t id, std::uint16_t sub,
            RawMessage& message) {
    message.descriptor = static_cast<std::uint32_t>(g_base + (descriptor - kGhidraBase));
    message.id = id;
    message.sub = sub;
    message.zero = 0;
    return sendObjectMessage(g_base + ((query ? kFnObjectQuery : kFnObjectCommand) - kGhidraBase), object,
                             reinterpret_cast<ObjectMessage*>(&message));
}

// A command whose answer is a handle at the start of its payload.
std::uint32_t askHandle(std::uint32_t object, std::uintptr_t descriptor, std::uint32_t id, std::uint16_t sub) {
    RawMessage message{};
    message.w[0] = kNoHandle;
    if (sendRaw(false, object, descriptor, id, sub, message) < 0) return kNoHandle;
    return message.w[0];
}

struct Standin {
    std::uint32_t handle;
    int number;
    bool alive;
    // what the log last said
    std::uint32_t parent;
    float at[3], health;
    bool said;
};
constexpr int kStandinsMax = 8;
Standin g_standins[kStandinsMax]{};   // game thread only
int g_standinCount = 0;

int standinOfHandle(std::uint32_t handle) {
    for (int i = 0; i < g_standinCount; ++i)
        if (g_standins[i].alive && g_standins[i].handle == handle) return g_standins[i].number;
    return 0;
}

// "stand-in #2", "Mercer", "nothing" or the bare handle.
void nameHandle(std::uint32_t handle, char* out, std::size_t room) {
    if (handle == kNoHandle || (handle & 0xFFFFu) == 0xFFFFu) {
        std::snprintf(out, room, "nothing");
    } else if (handle == playerHandle()) {
        std::snprintf(out, room, "Mercer");
    } else if (const int n = standinOfHandle(handle); n != 0) {
        std::snprintf(out, room, "stand-in #%d", n);
    } else {
        std::snprintf(out, room, "object 0x%08X", handle);
    }
}

// The script handlers (go_Teleport and the rest) take a handle with its two words the other way
// round: 0x107EF210 reads the index from the high word. Seen: a stand-in's own handle passed
// as it is moved nothing.
std::uint32_t scriptHandle(std::uint32_t handle) { return (handle << 16) | (handle >> 16); }

std::uint32_t contextUsed(std::uint32_t context);

int destroyObject(std::uint32_t handle) {
    using DestroyFn = void(__thiscall*)(void*, std::uint32_t);
    const std::uint32_t manager = readU32(g_base + (kObjectManager - kGhidraBase));
    if (manager < 0x10000) return 0;
    __try {
        reinterpret_cast<DestroyFn>(g_base + (kFnDestroyObject - kGhidraBase))(reinterpret_cast<void*>(manager), handle);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return 1;
}

// Game thread, four times a second: one log line whenever something about a stand-in or about
// what Mercer aims at changes.
void watchStandins() {
    static std::uint64_t lastMs = 0;
    const std::uint64_t now = GetTickCount64();
    if (g_standinCount == 0 || now - lastMs < 250) return;
    lastMs = now;
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    std::uint32_t mercer = 0;
    if (table < 0x10000 || !resolvePlayer(table, mercer)) return;
    Vec3 him{};
    playerPosition(him);

    static std::uint32_t saidGrab = 0, saidTarget = 0, saidAuto = 0;
    const std::uint32_t grab = askHandle(mercer, kDescGrabTarget, 0x1F, 9);
    const std::uint32_t target = askHandle(mercer, kDescTarget, 0x20, 0);
    const std::uint32_t autoTarget = askHandle(mercer, kDescAutoTarget, 0x20, 3);
    if (grab != saidGrab || target != saidTarget || autoTarget != saidAuto) {
        saidGrab = grab;
        saidTarget = target;
        saidAuto = autoTarget;
        char a[40], b[40], c[40];
        nameHandle(grab, a, sizeof(a));
        nameHandle(target, b, sizeof(b));
        nameHandle(autoTarget, c, sizeof(c));
        BR_LOG_INFO("[standin] Mercer: grab target %s, target %s, auto target %s", a, b, c);
    }

    for (int i = 0; i < g_standinCount; ++i) {
        Standin& one = g_standins[i];
        if (!one.alive) continue;
        std::uint32_t object = 0;
        if (!resolveHandle(table, one.handle, object)) {
            one.alive = false;
            BR_LOG_INFO("[standin] #%d is gone (its handle 0x%08X no longer names an object)", one.number, one.handle);
            continue;
        }
        float at[3] = {0.0f, 0.0f, 0.0f};
        const std::uint32_t matrix = readU32(object + 0x1C);
        if (matrix >= 0x10000) safeRead(matrix + 0x34, at, sizeof(at));
        std::uint32_t parent = kNoHandle;
        RawMessage attached{};
        if (sendRaw(true, object, kDescAttachmentState, 0xF, 6, attached) == 1 && attached.w[0] >= 0x10000) {
            safeRead(attached.w[0], &parent, sizeof(parent));
        }
        ObjectMessage get{};
        get.descriptor = static_cast<std::uint32_t>(g_base + (kDescGetHealth - kGhidraBase));
        get.id = 0x14;
        get.sub = 1;
        get.a = get.b = -1.0f;
        const bool healthy = sendObjectMessage(g_base + (kFnObjectQuery - kGhidraBase), object, &get) == 1;
        const float health = healthy ? get.a : -1.0f;
        const float moved = std::fabs(at[0] - one.at[0]) + std::fabs(at[1] - one.at[1]) + std::fabs(at[2] - one.at[2]);
        if (one.said && parent == one.parent && moved < 0.5f && std::fabs(health - one.health) < 1.0f) continue;
        if (!one.said) {
            // Once: is it something his grab can take at all?
            RawMessage kind{};
            const int answered = sendRaw(false, object, kDescGrabbableClass, 0x3C, 1, kind);
            BR_LOG_INFO("[standin] #%d: grabbable class %08X%08X (%s)", one.number, kind.w[1], kind.w[0],
                        answered == 1 ? "a behaviour answered" : answered == 0 ? "nothing answered - not grabbable" : "FAULTED (caught)");
        }
        one.said = true;
        one.parent = parent;
        one.health = health;
        std::memcpy(one.at, at, sizeof(at));
        char holder[40];
        nameHandle(parent, holder, sizeof(holder));
        const float apart = std::sqrt((at[0] - him.x) * (at[0] - him.x) + (at[1] - him.y) * (at[1] - him.y) +
                                      (at[2] - him.z) * (at[2] - him.z));
        BR_LOG_INFO("[standin] #%d at (%.1f, %.1f, %.1f), %.1f m from Mercer (%.1f, %.1f, %.1f); attached to %s; health %.0f%s",
                    one.number, at[0], at[1], at[2], apart, him.x, him.y, him.z, holder, health,
                    healthy ? (get.b > 0.0f ? "" : " (no maximum)") : " (no health behaviour answered)");
    }
}

// --- Lab: a pedestrian of Prototype's own, and the disguise slot ----------------------------------
// Read from the pinned build. A consume (0x100ABEC0(consumer, victim, ..)) asks the VICTIM for
// its look: proto::GetTransformationDescriptionMessage (0x10D9D87C, id 0x1E sub 0; out: the
// description and the health the consume gives). A description without a look gets one from the
// victim's pedestrian type (the attribute 0x11256298: the 64-bit name at +0x28 of what it points
// to, hashed on with "_Disguise", looked up as a StreamPackage). The stand-ins made from the bare
// template have no such attribute, so a consume leaves Mercer a description without a look (seen:
// the disguise wedge shows his own head). The pedestrian manager ([0x11267760]) is what gives a
// pedestrian its type: 0x1041E310 (thunk 0x100122D3), thiscall(manager, out handle, position,
// type bit, bool, out int) - ai_SpawnInfectedPedestrian is that with the bit 1 << 2. The types by
// number: 1 human, 2 cop, 3 infected1, 4 soldier (0x10412C70's names; which bit is which is to
// be seen).
// go_PutDescriptionInDisguiseSlotAndTransform(handle, name, flag) = two commands to the object:
// proto::SetConsumeTransformationDescriptionMessage (0x10D9D888, id 0x1E sub 7: +0x0C the
// description, +0x10 the 64-bit name at description + 0x18, +0x18 the flag, zero up to +0x30) and
// proto::SetDesiredTransformationMessage (0x10DA8F84, id 0x1E sub 3: +0x10 hash("Disguise"),
// +0x18 hash("on"), +0x20 the flag). go_PutDescriptionInDisguiseSlot sends the first only, flag 1.
constexpr std::uintptr_t kPedManager = 0x11267760u;
constexpr std::uintptr_t kFnPedSpawn = 0x100122D3u;
constexpr std::uintptr_t kDescriptionCaster = 0x10D97800u;
constexpr std::uintptr_t kPackageCaster = 0x10D97DB8u;   // DynamicCaster<engine::StreamPackage>
constexpr std::uintptr_t kFnAssignCounted = 0x10043D1Au;  // cdecl(field*, object): the counted pointer's assignment
constexpr std::uintptr_t kFnNameHash = 0x1063A460u;
constexpr std::uintptr_t kNameDisguise = 0x10DE26BCu;
constexpr std::uintptr_t kNameOn = 0x10DE26C8u;

struct PedCall {
    std::uintptr_t fn, manager;
    float at[4];
    std::uint32_t mask;
    int flag, out;
    std::uint32_t handle;
};

int spawnLabPed(PedCall* call) {
    using SpawnFn = void*(__thiscall*)(void*, std::uint32_t*, const float*, std::uint32_t, int, int*);
    __try {
        reinterpret_cast<SpawnFn>(call->fn)(reinterpret_cast<void*>(call->manager), &call->handle, call->at, call->mask, call->flag,
                                            &call->out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return 1;
}

struct ContentCall {
    std::uintptr_t manager, lookup, caster;
    std::uint64_t key;
    void* found;
};

int findContent(ContentCall* call) {
    struct Caster {
        std::uintptr_t vtable;
    } caster{call->caster};
    using LookupFn = void*(__thiscall*)(void*, Caster*, const std::uint64_t*, int);
    __try {
        call->found = reinterpret_cast<LookupFn>(call->lookup)(reinterpret_cast<void*>(call->manager), &caster, &call->key, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return call->found != nullptr ? 1 : 0;
}

// A description's look (its StreamPackage, at +0x10), set the way the consume itself sets it, and
// its name (the 64-bit hash at +0x18; 0 = left as it is).
// 1 = set, 0 = no such description or package, -1 = FAULTED (caught). `was` = the look before.
int setDescriptionLook(std::uint64_t descriptionKey, std::uint64_t packageKey, std::uint64_t name, std::uint32_t* was) {
    ContentCall description{}, package{};
    description.manager = package.manager = readU32(g_base + (kContentManager - kGhidraBase));
    if (description.manager < 0x10000) return 0;
    const std::uint32_t vtable = readU32(description.manager);
    description.lookup = package.lookup = vtable >= 0x10000 ? readU32(vtable + 0x14) : 0;
    if (description.lookup < 0x10000) return 0;
    description.caster = g_base + (kDescriptionCaster - kGhidraBase);
    description.key = descriptionKey;
    package.caster = g_base + (kPackageCaster - kGhidraBase);
    package.key = packageKey;
    if (const int found = findContent(&description); found != 1) return found;
    if (packageKey != 0) {
        if (const int found = findContent(&package); found != 1) return found;
    }
    const std::uint32_t object = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(description.found));
    if (was != nullptr) *was = readU32(object + 0x10);
    using AssignFn = void(__cdecl*)(void*, void*);
    __try {
        reinterpret_cast<AssignFn>(g_base + (kFnAssignCounted - kGhidraBase))(reinterpret_cast<void*>(object + 0x10), package.found);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    if (name != 0) safeWrite(object + 0x18, &name, sizeof(name));
    return 1;
}

// The engine's name hash of any string.
bool hashName(const char* text, std::uint64_t* out) {
    using HashFn = std::uint64_t(__cdecl*)(const char*, std::uint32_t, std::uint32_t);
    __try {
        *out = reinterpret_cast<HashFn>(g_base + (kFnNameHash - kGhidraBase))(text, 0, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// A TransformationDescription's faction (+0x50). 1 = set, 0 = no such description, -1 = FAULTED.
constexpr std::uint32_t kDescriptionFaction = 0x50;
int setDescriptionFaction(std::uint64_t descriptionKey, std::uint64_t faction, std::uint64_t* was) {
    ContentCall description{};
    description.manager = readU32(g_base + (kContentManager - kGhidraBase));
    if (description.manager < 0x10000) return 0;
    const std::uint32_t vtable = readU32(description.manager);
    description.lookup = vtable >= 0x10000 ? readU32(vtable + 0x14) : 0;
    if (description.lookup < 0x10000) return 0;
    description.caster = g_base + (kDescriptionCaster - kGhidraBase);
    description.key = descriptionKey;
    if (const int found = findContent(&description); found != 1) return found;
    const std::uint32_t object = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(description.found));
    if (was != nullptr && !safeRead(object + kDescriptionFaction, was, sizeof(*was))) *was = 0;
    return safeWrite(object + kDescriptionFaction, &faction, sizeof(faction)) ? 1 : -1;
}

// The engine's own name hash of one of its own strings, carried on from `seed`.
bool engineNameHash(std::uintptr_t name, std::uint64_t* out, std::uint64_t seed = 0) {
    using HashFn = std::uint64_t(__cdecl*)(const char*, std::uint32_t, std::uint32_t);
    __try {
        *out = reinterpret_cast<HashFn>(g_base + (kFnNameHash - kGhidraBase))(reinterpret_cast<const char*>(g_base + (name - kGhidraBase)),
                                                                             static_cast<std::uint32_t>(seed),
                                                                             static_cast<std::uint32_t>(seed >> 32));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

int assignShared(std::uint32_t field, std::uint32_t object) {
    using AssignFn = void(__cdecl*)(void*, void*);
    __try {
        reinterpret_cast<AssignFn>(g_base + (kFnAssignShared - kGhidraBase))(reinterpret_cast<void*>(static_cast<std::uintptr_t>(field)),
                                                                             reinterpret_cast<void*>(static_cast<std::uintptr_t>(object)));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return 1;
}

bool callSetFaction(std::uint32_t handle, const char* name) {
    typedef void(__cdecl* SetFactionFn)(std::uint32_t handle, const char* name);
    __try {
        reinterpret_cast<SetFactionFn>(g_base + (kFnSetFaction - kGhidraBase))(handle, name);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// 1 = military, 0 = not, -1 = FAULTED (caught).
int callIsFactionMilitary(std::uint32_t handle) {
    typedef bool(__cdecl* IsMilitaryFn)(std::uint32_t handle);
    __try {
        return reinterpret_cast<IsMilitaryFn>(g_base + (kFnIsFactionMilitary - kGhidraBase))(handle) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// 1 = owned, 0 = not, -1 = FAULTED (caught).
int unlockableOwned(std::uint32_t id) {
    typedef bool(__stdcall* OwnedFn)(std::uint32_t, std::uint32_t);   // RET 8; it loads ECX itself
    __try {
        return reinterpret_cast<OwnedFn>(g_base + (kFnUnlockableOwned - kGhidraBase))(0, id) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// The package's definition, 0 = no such package or FAULTED (caught).
std::uint32_t packageByName(const char* name) {
    typedef void*(__cdecl* ByNameFn)(const char*);
    __try {
        return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(reinterpret_cast<ByNameFn>(g_base + (kFnPackageByName - kGhidraBase))(name)));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool streamPackageLoad(const char* name) {
    typedef void(__cdecl* LoadFn)(const char*);
    __try {
        reinterpret_cast<LoadFn>(g_base + (kFnStreamPackageLoad - kGhidraBase))(name);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The class of a polymorphic object from its RTTI (MSVC x86: vtable[-1] = the complete object
// locator, whose +0x0C is the type descriptor, the name at its +8, e.g. ".?AVLoadInventory@content@@").
void rttiName(std::uint32_t object, char* out, std::size_t size) {
    out[0] = '\0';
    const std::uint32_t vtable = readU32(object);
    const std::uint32_t locator = vtable >= 0x10000 ? readU32(vtable - 4) : 0;
    const std::uint32_t type = locator >= 0x10000 ? readU32(locator + 0x0C) : 0;
    if (type < 0x10000 || !safeRead(type + 8, out, size - 1)) {
        std::snprintf(out, size, "(no RTTI, vtable 0x%08X)", vtable);
        return;
    }
    out[size - 1] = '\0';
}

// The entries of one of the engine's open-addressing tables (MODLOG "Content manager layout": u32
// capacity, +0x1C the values, +0x20 the 64-bit keys, table + 0x24 = a deleted slot). False = not one.
bool contentEntries(std::uint32_t table, std::vector<std::pair<std::uint64_t, std::uint32_t>>& out) {
    out.clear();
    const std::uint32_t capacity = readU32(table);
    if (capacity == 0 || capacity > 0x10000 || (capacity & (capacity - 1)) != 0) return false;
    std::vector<std::uint32_t> values(capacity);
    std::vector<std::uint64_t> keys(capacity);
    if (!safeRead(readU32(table + 0x1C), values.data(), 4u * capacity) || !safeRead(readU32(table + 0x20), keys.data(), 8u * capacity)) return false;
    for (std::uint32_t i = 0; i < capacity; ++i)
        if (values[i] != 0 && values[i] != table + 0x24) out.emplace_back(keys[i], values[i]);
    return true;
}

// Game thread: "package <name>", asked, then watched until it is in (or a minute has gone).
void runPackageLoad() {
    static char loading[64] = {};
    static std::uint64_t startMs = 0, pollMs = 0;
    static std::uint32_t phaseSaid = 0xFFFFFFFFu;
    static std::map<std::uint32_t, std::size_t> before;   // the content manager's children and how much each held
    char asked[64] = {};
    {
        std::lock_guard<std::mutex> lock(g_labPackageMutex);
        std::memcpy(asked, g_labPackage, sizeof(asked));
        g_labPackage[0] = '\0';
    }
    const std::uint64_t now = GetTickCount64();
    const std::uint32_t manager = readU32(g_base + (kContentManager - kGhidraBase));
    std::vector<std::pair<std::uint64_t, std::uint32_t>> top, inner;
    if (asked[0] != '\0') {
        const std::uint32_t definition = packageByName(asked);
        if (loading[0] != '\0') {
            BR_LOG_INFO("[standin] package \"%s\": still waiting on \"%s\"", asked, loading);
        } else if (definition < 0x10000) {
            BR_LOG_INFO("[standin] package \"%s\": no such package", asked);
        } else {
            before.clear();
            if (manager >= 0x10000 && contentEntries(readU32(manager + 0x0C), top)) {
                for (const auto& one : top) before[one.second] = contentEntries(readU32(one.second + 0x0C), inner) ? inner.size() : 0;
            }
            const std::uint32_t state = readU32(definition + 0x2C);
            const bool ok = streamPackageLoad(asked);
            BR_LOG_INFO("[standin] package \"%s\" (definition 0x%08X, stream state 0x%08X, phase %u): stream_PackageLoad %s; the content "
                        "manager has %zu children", asked, definition, state, state >= 0x10000 ? readU32(state + 0x8C) : 0u,
                        ok ? "returned" : "FAULTED (caught)", before.size());
            std::memcpy(loading, asked, sizeof(loading));
            startMs = now;
            phaseSaid = 0xFFFFFFFFu;
        }
    }
    if (loading[0] == '\0' || now - pollMs < 250) return;
    pollMs = now;
    const std::uint32_t definition = packageByName(loading);
    const std::uint32_t state = definition >= 0x10000 ? readU32(definition + 0x2C) : 0;
    const std::uint32_t phase = state >= 0x10000 ? readU32(state + 0x8C) : 0xFFFFFFFFu;
    if (phase != phaseSaid) {
        phaseSaid = phase;
        BR_LOG_INFO("[standin] package \"%s\": stream state 0x%08X, phase %d after %llu ms", loading, state, static_cast<int>(phase),
                    static_cast<unsigned long long>(now - startMs));
    }
    if (phase != 5) {
        if (now - startMs > 60000) {
            BR_LOG_WARN("[standin] package \"%s\": not in after a minute (phase %d)", loading, static_cast<int>(phase));
            loading[0] = '\0';
        }
        return;
    }
    // In: what is new, child by child.
    int lines = 0;
    if (manager >= 0x10000 && contentEntries(readU32(manager + 0x0C), top)) {
        for (const auto& child : top) {
            const auto was = before.find(child.second);
            const bool table = contentEntries(readU32(child.second + 0x0C), inner);
            if (was != before.end() && (!table || inner.size() == was->second)) continue;
            char kind[96];
            rttiName(child.second, kind, sizeof(kind));
            BR_LOG_INFO("[standin] package \"%s\": %s child %08X%08X %s (0x%08X), %zu entries (had %zu)", loading,
                        was == before.end() ? "new" : "grown", static_cast<std::uint32_t>(child.first >> 32),
                        static_cast<std::uint32_t>(child.first), kind, child.second, table ? inner.size() : 0,
                        was == before.end() ? 0 : was->second);
            if (!table) continue;
            std::map<std::string, int> kinds;
            for (const auto& entry : inner) {
                rttiName(entry.second, kind, sizeof(kind));
                ++kinds[kind];
                if (std::strstr(kind, "MetaObjectTemplate") != nullptr || std::strstr(kind, "NPCType") != nullptr ||
                    std::strstr(kind, "TransformationDescription") != nullptr || std::strstr(kind, "Spawner") != nullptr) {
                    if (lines++ < 300)
                        BR_LOG_INFO("[standin] package \"%s\":   %08X%08X %s (0x%08X)", loading, static_cast<std::uint32_t>(entry.first >> 32),
                                    static_cast<std::uint32_t>(entry.first), kind, entry.second);
                }
            }
            for (const auto& k : kinds) BR_LOG_INFO("[standin] package \"%s\":   %4d x %s", loading, k.second, k.first.c_str());
        }
    }
    BR_LOG_INFO("[standin] package \"%s\": in after %llu ms", loading, static_cast<unsigned long long>(now - startMs));
    loading[0] = '\0';
}

// Game thread: "lod <level> [force]" on the newest stand-in, and its mode watched afterwards.
void runLabLod() {
    if (g_labLodTrace.load(std::memory_order_relaxed)) installLodTrace();
    static int hitsSaid = 0;
    for (const int hits = g_watchHitCount.load(std::memory_order_acquire); hitsSaid < hits; ++hitsSaid) {
        const WatchHit& hit = g_watchHits[hitsSaid];
        char line[160];
        int at = 0;
        for (int i = 0; i < 8 && hit.frames[i] != 0; ++i)
            at += std::snprintf(line + at, sizeof(line) - at, " %08X", static_cast<unsigned>(hit.frames[i] - g_base + kGhidraBase));
        line[at] = '\0';
        BR_LOG_INFO("[standin] lodwatch: entry +0x%X written = %u by EIP %08X%s; on the stack%s", hit.which == 0 ? 0x3C : 0x34, hit.value,
                    static_cast<unsigned>(hit.eip - (hit.eip >= g_base && hit.eip < g_base + 0x1400000u ? g_base - kGhidraBase : 0)),
                    hit.eip >= g_base && hit.eip < g_base + 0x1400000u ? " (engine)" : "", line);
    }
    if (g_labLodKeep.load(std::memory_order_relaxed)) {
        static std::uint32_t keptSaid = 0;
        std::uint32_t handle = kNoHandle;
        for (int i = g_standinCount - 1; i >= 0 && handle == kNoHandle; --i)
            if (g_standins[i].alive) handle = g_standins[i].handle;
        const std::uint32_t ai = readU32(g_base + (kAiManager - kGhidraBase));
        const std::uint32_t manager = ai >= 0x10000 ? readU32(ai + 0x10) : 0;
        if (manager >= 0x10000) {
            for (std::uint32_t e = readU32(manager), end = readU32(manager + 4); e != 0 && e < end; e += 0x50) {
                if (readU32(e) != handle) continue;
                const std::uint8_t zero = 0;
                std::uint8_t was = 0;
                safeRead(e + 0x28, &was, 1);
                if (was != 0) safeWrite(e + 0x28, &zero, 1);
                if (keptSaid != e) {
                    keptSaid = e;
                    BR_LOG_INFO("[standin] lodkeep: entry 0x%08X of handle 0x%08X: +0x28 was %u, now 0 every frame (flags +0x40 = 0x%02X, level +0x3C = %d)",
                                e, handle, was, readU32(e + 0x40) & 0xFF, static_cast<int>(readU32(e + 0x3C)));
                }
            }
        }
    }
    if (g_labLodWatch.exchange(false, std::memory_order_relaxed)) {
        std::uint32_t handle = kNoHandle;
        for (int i = g_standinCount - 1; i >= 0 && handle == kNoHandle; --i)
            if (g_standins[i].alive) handle = g_standins[i].handle;
        const std::uint32_t ai = readU32(g_base + (kAiManager - kGhidraBase));
        const std::uint32_t manager = ai >= 0x10000 ? readU32(ai + 0x10) : 0;
        std::uint32_t entry = 0;
        if (manager >= 0x10000) {
            for (std::uint32_t e = readU32(manager), end = readU32(manager + 4); e != 0 && e < end; e += 0x50)
                if (readU32(e) == handle) entry = e;
        }
        if (entry == 0) {
            BR_LOG_INFO("[standin] lodwatch: the newest stand-in (0x%08X) has no entry in the AI manager 0x%08X", handle, manager);
        } else {
            static bool handler = false;
            if (!handler) handler = AddVectoredExceptionHandler(1, &watchHandler) != nullptr;
            g_watchAddr[0] = entry + 0x3C;
            g_watchAddr[1] = entry + 0x34;
            auto* setup = new WatchSetup{GetCurrentThreadId(), {entry + 0x3C, entry + 0x34}};
            HANDLE t = CreateThread(nullptr, 0, &applyWatch, setup, 0, nullptr);
            if (t != nullptr) CloseHandle(t);
            BR_LOG_INFO("[standin] lodwatch: handle 0x%08X, entry 0x%08X (+0x34 = %u, +0x3C = %u) watched on thread %lu", handle, entry,
                        readU32(entry + 0x34), readU32(entry + 0x3C), static_cast<unsigned long>(GetCurrentThreadId()));
        }
    }
    static std::uint32_t watched = kNoHandle;
    static std::uint64_t untilMs = 0;
    static std::uint32_t modeSaid = 0xFFFFFFFFu;
    const std::uint64_t now = GetTickCount64();
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    auto mode = [&](std::uint32_t object) -> std::uint32_t {
        RawMessage get{};
        get.w[0] = 0xFFFFFFFFu;
        return sendRaw(false, object, kDescGetLodState, 0x3A, 0, get) == 1 ? get.w[0] : 0xFFFFFFFFu;
    };
    if (const int asked = g_labLod.exchange(-1, std::memory_order_relaxed); asked >= 0) {
        std::uint32_t handle = kNoHandle, object = 0;
        for (int i = g_standinCount - 1; i >= 0 && handle == kNoHandle; --i)
            if (g_standins[i].alive) handle = g_standins[i].handle;
        if (table < 0x10000 || !resolveHandle(table, handle, object)) {
            BR_LOG_INFO("[standin] lod: no stand-in");
        } else {
            const std::uint32_t before = mode(object);
            RawMessage set{};
            set.w[0] = static_cast<std::uint32_t>(asked & 0xFF);
            set.w[1] = static_cast<std::uint32_t>(asked >> 8) & 1u;
            const int sent = sendRaw(false, object, kDescSetGameObjectLod, 0x3A, 4, set);
            const std::uint32_t after = mode(object);
            BR_LOG_INFO("[standin] lod: handle 0x%08X, SetGameObjectLODAIMsg(level %d, force %d): %s; its mode %d before, %d right after",
                        handle, asked & 0xFF, (asked >> 8) & 1, sent == 1 ? "taken" : sent == 0 ? "nothing took it" : "FAULTED (caught)",
                        static_cast<int>(before), static_cast<int>(after));
            watched = handle;
            untilMs = now + 10000;
            modeSaid = after;
        }
    }
    if (const int asked = g_labBudget.exchange(-1, std::memory_order_relaxed); asked >= 0) {
        const std::uint32_t ai = readU32(g_base + (kAiManager - kGhidraBase));
        const std::uint32_t manager = ai >= 0x10000 ? readU32(ai + 0x10) : 0;
        std::uint32_t was[5] = {}, now5[5] = {};
        if (manager >= 0x10000) safeRead(manager + 0x10, was, sizeof(was));
        const bool ok = manager >= 0x10000 && aiSetCharacterBudget(asked & 0xFFFF, asked >> 16);
        if (manager >= 0x10000) safeRead(manager + 0x10, now5, sizeof(now5));
        BR_LOG_INFO("[standin] aibudget: ai_SetCharacterBudget(%d, %d): %s; the manager's +0x10..+0x20 %u %u %u %u %u -> %u %u %u %u %u",
                    asked & 0xFFFF, asked >> 16, ok ? "returned" : "FAULTED or no manager", was[0], was[1], was[2], was[3], was[4], now5[0],
                    now5[1], now5[2], now5[3], now5[4]);
    }
    if (const int budget = g_labPromote.exchange(-1, std::memory_order_relaxed); budget >= 0) {
        std::uint32_t handle = kNoHandle, object = 0;
        for (int i = g_standinCount - 1; i >= 0 && handle == kNoHandle; --i)
            if (g_standins[i].alive) handle = g_standins[i].handle;
        const std::uint32_t ai = readU32(g_base + (kAiManager - kGhidraBase));
        const std::uint32_t manager = ai >= 0x10000 ? readU32(ai + 0x10) : 0;
        if (table < 0x10000 || !resolveHandle(table, handle, object) || manager < 0x10000) {
            BR_LOG_INFO("[standin] promote: no stand-in or no AI manager (0x%08X)", manager);
        } else {
            const std::uint32_t before = mode(object);
            const int result = aiPromote(manager, handle, budget != 0);
            const std::uint32_t after = mode(object);
            BR_LOG_INFO("[standin] promote: handle 0x%08X by the AI manager 0x%08X (budget %d, %d tracked): %s; its mode %d before, %d right after",
                        handle, manager, budget, static_cast<int>((readU32(manager + 4) - readU32(manager)) / 0x50),
                        result == 1 ? "raised" : result == 0 ? "refused" : "FAULTED (caught)", static_cast<int>(before), static_cast<int>(after));
            watched = handle;
            untilMs = now + 10000;
            modeSaid = after;
        }
    }
    if (watched == kNoHandle) return;
    std::uint32_t object = 0;
    if (now > untilMs || table < 0x10000 || !resolveHandle(table, watched, object)) {
        BR_LOG_INFO("[standin] lod: watch over, mode %d", static_cast<int>(modeSaid));
        watched = kNoHandle;
        return;
    }
    if (const std::uint32_t m = mode(object); m != modeSaid) {
        BR_LOG_INFO("[standin] lod: its mode %d -> %d, %llu ms before the watch ends", static_cast<int>(modeSaid), static_cast<int>(m),
                    static_cast<unsigned long long>(untilMs - now));
        modeSaid = m;
    }
}

// Game thread.
void runLabExtras() {
    runPackageLoad();
    runLabLod();
    if (std::uint64_t ids = g_labUnlockables.exchange(0, std::memory_order_relaxed); ids != 0) {
        for (; ids != 0; ids >>= 8) {
            const std::uint32_t id = static_cast<std::uint32_t>(ids & 0xFF);
            if (id == 0) continue;
            const int owned = unlockableOwned(id);
            BR_LOG_INFO("[standin] unlockable 0x%02X: %s", id, owned == 1 ? "owned" : owned == 0 ? "NOT owned" : "FAULTED (caught)");
        }
    }
    char faction[32] = {}, descFaction[32] = {};
    std::uint64_t descKey = 0;
    {
        std::lock_guard<std::mutex> lock(g_labFactionMutex);
        std::memcpy(faction, g_labFaction, sizeof(faction));
        g_labFaction[0] = '\0';
        std::memcpy(descFaction, g_labDescFaction, sizeof(descFaction));
        descKey = g_labDescFactionKey;
        g_labDescFactionKey = 0;
    }
    if (descKey != 0) {
        std::uint64_t name = 0, was = 0;
        const int result = hashName(descFaction, &name) ? setDescriptionFaction(descKey, name, &was) : -1;
        BR_LOG_INFO("[standin] descfaction: description %08X%08X gets the faction \"%s\" (%08X%08X): %s; it was %08X%08X",
                    static_cast<std::uint32_t>(descKey >> 32), static_cast<std::uint32_t>(descKey), descFaction,
                    static_cast<std::uint32_t>(name >> 32), static_cast<std::uint32_t>(name),
                    result == 1 ? "set" : result == 0 ? "no such description" : "FAULTED (caught)", static_cast<std::uint32_t>(was >> 32),
                    static_cast<std::uint32_t>(was));
    }
    if (faction[0] != '\0') {
        std::uint32_t handle = kNoHandle, object = 0;
        int number = 0;
        for (int i = g_standinCount - 1; i >= 0 && handle == kNoHandle; --i)
            if (g_standins[i].alive) {
                handle = g_standins[i].handle;
                number = g_standins[i].number;
            }
        const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
        if (table < 0x10000 || !resolveHandle(table, handle, object)) {
            BR_LOG_INFO("[standin] faction: no stand-in to give it to");
        } else {
            const int before = callIsFactionMilitary(scriptHandle(handle));
            const bool ok = callSetFaction(scriptHandle(handle), faction);
            const int after = callIsFactionMilitary(scriptHandle(handle));
            static const char* const kMilitary[] = {"FAULTED (caught)", "no", "yes"};
            BR_LOG_INFO("[standin] faction: #%d (handle 0x%08X) set to \"%s\": %s; go_IsFactionMilitary before %s, after %s", number, handle,
                        faction, ok ? "returned" : "FAULTED (caught)", kMilitary[before + 1], kMilitary[after + 1]);
        }
    }
    if (const std::uint32_t field = g_labAssignField.exchange(0, std::memory_order_acquire); field >= 0x10000) {
        const std::uint32_t object = g_labAssignObject.load(std::memory_order_relaxed);
        const std::uint32_t was = readU32(field);
        const int result = assignShared(field, object);
        BR_LOG_INFO("[standin] assign: 0x%08X = 0x%08X (was 0x%08X): %s; it reads 0x%08X now", field, object, was,
                    result == 1 ? "done" : "FAULTED (caught)", readU32(field));
    }
    if (const int type = g_labPedRequest.exchange(-1, std::memory_order_relaxed); type >= 0) {
        PedCall call{};
        call.fn = g_base + (kFnPedSpawn - kGhidraBase);
        call.manager = readU32(g_base + (kPedManager - kGhidraBase));
        call.mask = 1u << type;
        call.flag = g_labPedFlag.load(std::memory_order_relaxed);
        call.handle = kNoHandle;
        Vec3 him{};
        float heading = 0.0f;
        if (call.manager < 0x10000 || !playerPosition(him) || !playerHeading(heading)) {
            BR_LOG_WARN("[standin] ped: no pedestrian manager or no Mercer yet");
        } else {
            const float radians = heading * 3.14159265f / 180.0f;
            call.at[0] = him.x + std::sin(radians) * 1.3f;
            call.at[1] = him.y;
            call.at[2] = him.z - std::cos(radians) * 1.3f;
            call.at[3] = 1.0f;
            std::uint8_t enabled = 0;
            safeRead(call.manager + 0x40, &enabled, 1);
            const std::uint32_t pools = (readU32(call.manager + 0x228) - readU32(call.manager + 0x224)) / 4;
            const int result = spawnLabPed(&call);
            std::uint32_t object = 0;
            const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
            const bool resolved = result == 1 && table >= 0x10000 && (call.handle & 0xFFFFu) != 0xFFFFu &&
                                  resolveHandle(table, call.handle, object);
            static std::uint32_t made = 100;
            const bool watched = resolved && g_standinCount < kStandinsMax;
            if (watched) {
                g_standins[g_standinCount++] = Standin{call.handle, static_cast<int>(++made), true, kNoHandle, {0.0f, 0.0f, 0.0f}, -1.0f, false};
            }
            BR_LOG_INFO("[standin] ped: the pedestrian manager 0x%08X (enabled %u, %u pools, world query 0x%08X) asked for type bit %d "
                        "(flag %d) at (%.1f, %.1f, %.1f): %s; handle 0x%08X -> object 0x%08X, out 0x%08X%s",
                        static_cast<std::uint32_t>(call.manager), enabled, pools, readU32(call.manager + 0x20C), type, call.flag,
                        call.at[0], call.at[1], call.at[2], result == 1 ? "returned" : "FAULTED (caught)", call.handle, object,
                        static_cast<std::uint32_t>(call.out), watched ? ", watched as a stand-in" : resolved ? "" : " (nobody made)");
        }
    }
    if (const std::uint64_t key = g_labLookDescription.exchange(0, std::memory_order_relaxed); key != 0) {
        const std::uint64_t package = g_labLookPackage.load(std::memory_order_relaxed);
        const std::uint64_t name = g_labLookName.load(std::memory_order_relaxed);
        std::uint32_t was = 0;
        const int result = setDescriptionLook(key, package, name, &was);
        BR_LOG_INFO("[standin] look: description %08X%08X gets the package %08X%08X as its look and the name %08X%08X: %s (its look "
                    "was 0x%08X)",
                    static_cast<std::uint32_t>(key >> 32), static_cast<std::uint32_t>(key), static_cast<std::uint32_t>(package >> 32),
                    static_cast<std::uint32_t>(package), static_cast<std::uint32_t>(name >> 32), static_cast<std::uint32_t>(name),
                    result == 1 ? "set" : result == 0 ? "no such description or package" : "FAULTED (caught)", was);
    }
    if (const std::uint64_t key = g_labDisguiseRequest.exchange(0, std::memory_order_relaxed); key != 0) {
        const int flags = g_labDisguiseFlag.load(std::memory_order_relaxed);
        ContentCall call{};
        call.manager = readU32(g_base + (kContentManager - kGhidraBase));
        const std::uint32_t vtable = call.manager >= 0x10000 ? readU32(call.manager) : 0;
        call.lookup = vtable >= 0x10000 ? readU32(vtable + 0x14) : 0;
        call.caster = g_base + (kDescriptionCaster - kGhidraBase);
        call.key = key;
        const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
        std::uint32_t mercer = 0;
        if (call.lookup < 0x10000 || table < 0x10000 || !resolvePlayer(table, mercer)) {
            BR_LOG_WARN("[standin] disguise: no content manager or no Mercer yet");
            return;
        }
        const int found = findContent(&call);
        if (found != 1) {
            BR_LOG_INFO("[standin] disguise: description %08X%08X: %s", static_cast<std::uint32_t>(key >> 32), static_cast<std::uint32_t>(key),
                        found == 0 ? "the content manager has no such TransformationDescription" : "the lookup FAULTED (caught)");
            return;
        }
        const std::uint32_t description = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(call.found));
        struct Wide {
            RawMessage head;
            std::uint32_t more[8];
        } slot{};
        slot.head.w[0] = description;
        safeRead(description + 0x18, &slot.head.w[1], 8);
        slot.head.w[3] = (flags & 0x100) != 0 ? 1u : static_cast<std::uint32_t>(flags & 0xFF);
        const int first = sendRaw(false, mercer, 0x10D9D888u, 0x1E, 7, slot.head);
        int second = -2;
        std::uint64_t disguise = 0, on = 0;
        if ((flags & 0x100) == 0 && engineNameHash(kNameDisguise, &disguise) && engineNameHash(kNameOn, &on)) {
            Wide desired{};
            std::memcpy(&desired.head.w[1], &disguise, 8);
            std::memcpy(&desired.head.w[3], &on, 8);
            desired.head.w[5] = static_cast<std::uint32_t>(flags & 0xFF);
            second = sendRaw(false, mercer, 0x10DA8F84u, 0x1E, 3, desired.head);
        }
        BR_LOG_INFO("[standin] disguise: description %08X%08X at 0x%08X (its look 0x%08X, name %08X%08X) put in Mercer's slot: %s; "
                    "SetDesiredTransformation(Disguise %08X%08X, on %08X%08X, flag %d): %s",
                    static_cast<std::uint32_t>(key >> 32), static_cast<std::uint32_t>(key), description, readU32(description + 0x10),
                    slot.head.w[2], slot.head.w[1], first == 1 ? "taken" : first == 0 ? "nothing took it" : "FAULTED (caught)",
                    static_cast<std::uint32_t>(disguise >> 32), static_cast<std::uint32_t>(disguise), static_cast<std::uint32_t>(on >> 32),
                    static_cast<std::uint32_t>(on), flags & 0xFF,
                    second == -2 ? "not sent" : second == 1 ? "taken" : second == 0 ? "nothing took it" : "FAULTED (caught)");
    }
}

// Game thread.
void runStandinJob() {
    runLabExtras();
    watchStandins();
    {
        LabMessage lab{};
        {
            std::lock_guard<std::mutex> lock(g_labMessageMutex);
            lab = g_labMessage;
            g_labMessage.pending = false;
        }
        if (lab.pending) {
            std::uint32_t handle = lab.toMercer ? playerHandle() : kNoHandle, object = 0;
            for (int i = g_standinCount - 1; i >= 0 && !lab.toMercer && handle == kNoHandle; --i)
                if (g_standins[i].alive) handle = g_standins[i].handle;
            const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
            if (table >= 0x10000 && handle != 0 && resolveHandle(table, handle, object)) {  // 0: no player yet
                RawMessage message{};
                std::memcpy(message.w, lab.w, sizeof(message.w));
                const int result = sendRaw(lab.query, object, lab.descriptor, lab.id, static_cast<std::uint16_t>(lab.sub), message);
                BR_LOG_INFO("[standin] %s 0x%08X id 0x%X sub 0x%X to %s: %s; payload %08X %08X %08X %08X %08X %08X %08X %08X",
                            lab.query ? "query" : "command", lab.descriptor, lab.id, lab.sub, lab.toMercer ? "Mercer" : "the newest stand-in",
                            result == 1 ? "taken" : result == 0 ? "nothing took it" : "FAULTED (caught)", message.w[0], message.w[1],
                            message.w[2], message.w[3], message.w[4], message.w[5], message.w[6], message.w[7]);
            } else {
                BR_LOG_INFO("[standin] lab message: nobody to send it to");
            }
        }
    }
    // "follow": the newest stand-in is put on a circle every tick, the way a person of Los Santos
    // would be put where GTA has them - unless Mercer holds it.
    static bool following = false;
    static Vec3 followCentre{};
    static std::uint64_t followStart = 0;
    if (following) {
        for (int i = g_standinCount - 1; i >= 0; --i) {
            Standin& one = g_standins[i];
            if (!one.alive) continue;
            if (one.parent == kNoHandle) {
                const float angle = static_cast<float>(GetTickCount64() - followStart) * 0.0005f;
                callTeleport(scriptHandle(one.handle), followCentre.x + std::cos(angle) * 3.0f, followCentre.y,
                             followCentre.z + std::sin(angle) * 3.0f, -std::sin(angle), 0.0f, std::cos(angle));
            }
            break;
        }
    }
    if (const int command = g_standinCommand.exchange(0, std::memory_order_relaxed); command == 4) {
        following = !following && playerPosition(followCentre);
        followStart = GetTickCount64();
        BR_LOG_INFO("[standin] follow %s (a 3 m circle around (%.1f, %.1f, %.1f), 1.5 m/s)", following ? "on" : "off", followCentre.x,
                    followCentre.y, followCentre.z);
    } else if (command != 0) {
        Vec3 him{};
        float heading = 0.0f;
        for (int i = g_standinCount - 1; i >= 0; --i) {
            Standin& one = g_standins[i];
            if (!one.alive) continue;
            if (command == 2) {
                const int result = destroyObject(one.handle);
                BR_LOG_INFO("[standin] #%d removed (%s)", one.number, result == 1 ? "ok" : result == 0 ? "no object manager" : "FAULTED (caught)");
                one.alive = false;
                continue;
            }
            if (playerPosition(him) && playerHeading(heading)) {
                const float radians = heading * 3.14159265f / 180.0f;
                const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
                std::uint32_t object = 0;
                const bool around = command == 3 && table >= 0x10000 && resolveHandle(table, one.handle, object);
                RawMessage physics{};
                if (around) sendRaw(false, object, 0x10D94E68u, 3, 0x11, physics);   // engine::PhysicsSetEnabledMessage, off
                const bool ok = callTeleport(scriptHandle(one.handle), him.x + std::sin(radians) * 1.3f, him.y,
                                             him.z - std::cos(radians) * 1.3f, 0.0f, 0.0f, 1.0f);
                physics.w[0] = 1;
                if (around) sendRaw(false, object, 0x10D94E68u, 3, 0x11, physics);
                BR_LOG_INFO("[standin] #%d put 1.3 m in front of Mercer%s (%s)", one.number, around ? ", physics off around it" : "",
                            ok ? "ok" : "FAULTED (caught)");
            }
            break;   // "front" is for the newest one only
        }
    }
    const std::uint64_t key = g_standinRequest.exchange(0, std::memory_order_relaxed);
    if (key == 0) return;
    static std::uint32_t made = 0;
    Vec3 position{};
    StandinCall call{};
    call.manager = readU32(g_base + (kContentManager - kGhidraBase));
    if (call.manager < 0x10000 || !playerPosition(position)) {
        BR_LOG_WARN("[standin] no content manager or no Mercer yet");
        return;
    }
    const std::uint32_t vtable = readU32(call.manager);
    call.lookup = vtable >= 0x10000 ? readU32(vtable + 0x14) : 0;
    call.make = g_base + (kFnMakeObject - kGhidraBase);
    if (call.lookup < 0x10000) return;
    call.name = 0x5354414E44494E00ull + (++made);   // a name of our own for each one
    call.key = key;
    // In front of him, within arm's reach: his forward is (sin h, 0, -cos h) of the heading the
    // log prints (checked against his logged velocity while he walked). The first two were
    // made 2 m along x and he was 50 m away before a press of B could be tried on them.
    float heading = 0.0f;
    const bool faced = playerHeading(heading);
    const float radians = heading * 3.14159265f / 180.0f;
    call.at[0] = position.x + (faced ? std::sin(radians) : 1.0f) * 1.3f;
    call.at[1] = position.y;
    call.at[2] = position.z - (faced ? std::cos(radians) : 0.0f) * 1.3f;
    call.at[3] = 1.0f;
    call.facing[2] = 1.0f;
    if (faced && g_standinBack.load(std::memory_order_relaxed)) {
        call.facing[0] = std::sin(radians);
        call.facing[2] = -std::cos(radians);
    }
    const int result = makeStandin(&call);
    std::uint32_t object = 0;
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    const bool resolved = result == 1 && table >= 0x10000 && resolveHandle(table, call.out[0], object);
    if (resolved && g_standinCount < kStandinsMax) {
        g_standins[g_standinCount++] = Standin{call.out[0], static_cast<int>(made), true, kNoHandle, {0.0f, 0.0f, 0.0f}, -1.0f, false};
    }
    BR_LOG_INFO("[standin] the physics context holds %u objects now", contextUsed(readU32(g_base + (0x1128356Cu - kGhidraBase))));   // kPhysContextPtr, declared further down
    BR_LOG_INFO("[standin] template %08X%08X at (%.1f, %.1f, %.1f): %s; template object 0x%08X, handle 0x%08X -> object "
                "0x%08X%s",
                static_cast<std::uint32_t>(key >> 32), static_cast<std::uint32_t>(key), call.at[0], call.at[1], call.at[2],
                result == 1 ? "made" : result == 0 ? "the content manager has no such template" :
                result == -1 ? "the lookup FAULTED (caught)" : "the making FAULTED (caught)",
                static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(call.found)), call.out[0], object,
                resolved ? "" : " (not resolved)");
}

// --- The people mirror ---------------------------------------------------------------------------
// The lab above showed (in the real game, Prototype alone) that a stand-in made from the
// pedestrians' template is taken by Mercer's own grab, carried, thrown, consumed - with the
// health Prototype itself gives for it - picked by his auto-target and his lock-on, and killed
// and knocked away by his blows. So the people of Los Santos near him are mirrored: the host
// lists them (ClientFrame.people), each gets a stand-in here, and a stand-in is in one of these
// states:
//   free      the host decides where it is: it is put there every tick (go_Teleport);
//   held      it is attached to Mercer (engine::AttachmentGetAttachmentStateMessage): Prototype
//             decides, the host puts its person where the stand-in is;
//   flung     it came out of his grip, lost health to a blow, or was shoved (Prototype moved it
//             off its place, away from him, while he was close - his sprint's "feel" volume, mask
//             0x4080, makes him shove people without hurting them): Prototype has it until it rests
//             (or kFlungMaxMs), and the host makes its person follow the stand-in's flight. Its
//             velocity is taken from where it is from tick to tick: the engine's own velocity
//             message says 0 while a thrown person is still in his throw (seen), and handing it
//             back then put it on the host's spot in mid-throw;
//   consumed  its health went to 0 while it was still attached, which is what Prototype's
//             consume does to it (a strike drops it instead): the host removes its person.
// "dead" rides along once its health is 0. Everything Prototype decides goes back as one row per
// stand-in (ServerFrame.people), a snapshot, so a lost frame loses nothing.
// A stand-in is removed when the host has not listed its person for kPeopleUnseenMs (never while
// held or flung), and all of them when the host stops the mirror or goes silent.
// prototype_peopletest.txt: "N" = no host needed: N made-up people as if the host listed them -
// the first stands 1.3 m in front of where Mercer is when it appears, the others walk circles
// around the place he stood at; a dead or consumed one is dropped from the list two seconds
// later and someone new takes its place ten seconds after that. For trying the mirror on
// Prototype alone, with the lab pad. "N M S": S bit 0 makes the made-up people police or army
// (people::kSoldier), as the host flags them; bit 1 turns the first one's back to him.
constexpr std::uint64_t kPeopleUnseenMs = 1000;
constexpr std::uint64_t kHostPeopleStaleMs = 1500;
constexpr std::uint64_t kFlungMinMs = 900, kFlungMaxMs = 5000, kFlungRestMs = 450;
constexpr float kFlungRestSpeed = 0.5f;             // m/s
// A shove: a free one moved this far sideways (m) in a tick, away from him, with him this near and
// going this fast (m/s; his shove is the sprint's - walking into someone only nudges them, and seen
// with both games: a walk-up nudged a stand-in 0.3 m and GTA's person went down).
constexpr float kShoveMin = 0.25f, kShoveReach = 2.5f, kShoveSpeed = 6.0f;
constexpr std::uint64_t kConsumedAfterMs = 350;     // dead in his grip at least this long before it can be consumed
// ... and consumed when Prototype's absorb heals him (his health up by kConsumeHealShare of his bar or more), or after
// kConsumedLatestMs dead in his grip. Seen 12-03 (`[execdiag]`): the body stays in his hand, still animated, for 7 - 8 s
// after death; the absorb's heal (+322 of 2700) lands 1.8 - 3.5 s after it. The old rule (consumed at 350 ms) hid
// GTA's person while Prototype was still playing the execution ("civs disappearing during certain executions").
constexpr std::uint64_t kConsumedLatestMs = 5000;
constexpr float kConsumeHealShare = 0.05f;
// With his health over-healed to its cap (seen: 3863 of 2700, 143%) the absorb heals nothing, so there is no heal to wait
// for: consumed after kConsumedCappedMs instead, about when the heal would have landed (seen 12-03: bodies "floating
// around being pulled into mercer" for the whole 5 s).
constexpr float kOverhealCap = 1.43f;
constexpr std::uint64_t kConsumedCappedMs = 3000;
constexpr std::uint64_t kConsumedKeepMs = 9000;     // the consume animation still uses the object
constexpr float kHipsAboveGround = 1.0f;            // a standing pedestrian's origin (seen: 601.0 on a floor at 600)

struct HostPerson {
    std::int32_t id;
    float at[3], facing[2];
    std::int32_t flags = 0;   // people::kWoman
};
std::mutex g_peopleMutex;
std::vector<HostPerson> g_hostPeople;                 // guarded by g_peopleMutex
bool g_hostPeopleOn = false;                          // guarded
std::uint64_t g_hostPeopleMs = 0;                     // guarded
std::vector<std::array<std::int32_t, 11>> g_peopleOut;  // guarded
std::atomic<int> g_peopleTest{0};
std::atomic<int> g_carsTest{0};
std::atomic<int> g_propsTest{0};      // "N M S P": P made-up loose objects in a row in front of him, kinds in turn
std::atomic<int> g_soldiersTest{0};
std::atomic<int> g_backTest{0};
std::atomic<int> g_priorityTest{0};   // "N M 4": a civilian 1.3 m in front, a soldier standing 3 m in front, off to one side
std::atomic<int> g_fullBody{1};   // prototype_fullbody.txt (see makeWholeBody)
std::atomic<int> g_showHeld{0};   // prototype_showheld.txt: "1" = a whole body in his hand is drawn (lab)
// prototype_standin_quiet.txt: absent / "1" = a car stand-in is lifted out of the feed's solid like
// people and loose objects (see settleHostPlace); "0" = cars are put where GTA has them, as before.
std::atomic<int> g_standinQuiet{1};

// Bridge thread, once a second.
void pollPeopleTest() {
    int n = 0, cars = 0, soldiers = 0, props = 0;
    if (FILE* f = std::fopen("prototype_peopletest.txt", "rb"); f != nullptr) {
        const int got = std::fscanf(f, "%d %d %d %d", &n, &cars, &soldiers, &props);
        if (got < 1) n = 0;
        if (got < 2) cars = 0;
        if (got < 3) soldiers = 0;
        if (got < 4) props = 0;
        std::fclose(f);
    }
    cars = (std::max)(0, (std::min)(cars, people::kCarsMax));
    props = (std::max)(0, (std::min)(props, people::kPropKinds));
    n = (std::max)(0, (std::min)(n, people::kMax - cars - props));
    const int back = (soldiers & 2) != 0 ? 1 : 0;
    const int priority = (soldiers & 4) != 0 ? 1 : 0;
    soldiers = (soldiers & 1) != 0 ? people::kSoldier : 0;
    const bool changed = (g_carsTest.exchange(cars) != cars) | (g_propsTest.exchange(props) != props) |
                         (g_soldiersTest.exchange(soldiers) != soldiers) |
                         (g_backTest.exchange(back) != back) | (g_priorityTest.exchange(priority) != priority);
    if (g_peopleTest.exchange(n) != n || changed) {
        BR_LOG_INFO("[people] self-test: %d made-up people%s%s%s, %d made-up cars, %d made-up loose objects%s", n,
                    soldiers != 0 ? " (police or army)" : "", back != 0 ? " (the first with its back to him)" : "",
                    priority != 0 ? " (target priority: a civilian 1.3 m ahead, a soldier standing 3 m ahead)" : "", cars, props,
                    n + cars + props > 0 ? "" : " (off)");
    }
    int whole = 1;
    if (FILE* f = std::fopen("prototype_fullbody.txt", "rb"); f != nullptr) {
        if (std::fscanf(f, "%d", &whole) != 1) whole = 1;
        std::fclose(f);
    }
    if (g_fullBody.exchange(whole != 0 ? 1 : 0) != (whole != 0 ? 1 : 0)) {
        BR_LOG_INFO("[people] new stand-ins for people: %s", whole != 0 ? "whole bodies (a civilian's model, the victim's own animation)" : "the bare pedestrian template");
    }
    int show = 0;
    if (FILE* f = std::fopen("prototype_showheld.txt", "rb"); f != nullptr) {
        if (std::fscanf(f, "%d", &show) != 1) show = 0;
        std::fclose(f);
    }
    if (g_showHeld.exchange(show != 0 ? 1 : 0) != (show != 0 ? 1 : 0)) {
        BR_LOG_INFO("[people] a whole body in his hand is %s", show != 0 ? "DRAWN in his picture (lab)" : "hidden like every stand-in");
    }
    int quiet = 1;
    if (FILE* f = std::fopen("prototype_standin_quiet.txt", "rb"); f != nullptr) {
        if (std::fscanf(f, "%d", &quiet) != 1) quiet = 1;
        std::fclose(f);
    }
    if (g_standinQuiet.exchange(quiet != 0 ? 1 : 0) != (quiet != 0 ? 1 : 0)) {
        BR_LOG_INFO("[people] car stand-ins: %s", quiet != 0 ? "lifted out of the feed's solid like people and objects"
                                                              : "put where GTA has them, inside the feed's solid or not (prototype_standin_quiet.txt)");
    }
}

struct Person {
    std::int32_t id;
    std::uint32_t handle;
    std::int32_t state;
    bool dead;
    std::uint64_t seenMs, stateMs, deadHeldMs, slowMs, sampleMs;
    float healthAtDeath = 0.0f;   // Mercer's health when it died in his grip (his absorb's heal ends the hold)
    float host[3], hostFacing[2];
    float at[3], sample[3], facing[2], velocity[3], health, fullHealth;
    float forward[3] = {0.0f, 0.0f, 1.0f}, up[3] = {0.0f, 1.0f, 0.0f};   // its matrix' -z and +y (a loose object's tumble)
    std::int32_t hostFlags;
    bool everHeld;            // a car: it has been in his hands
    std::uint64_t wreckMs;    // a car: when it was found dead and free
    bool saidWreck;           // a car: dead by the bridge's word (thrown), the object itself is whole
    std::uint32_t poseAttribute;   // a whole body: its Attribute<pure3d::Pose*> (0 = a bare stand-in)
    bool shown;                    // prototype_showheld.txt: drawn in his picture while in his hand
    // Where it was last put for the host (a free, living one), to tell what Prototype itself did
    // to it since: "sprinting into civilians isnt working right" (the human).
    float put[3];
    bool havePut;
    std::uint64_t nearSaidMs, movedSaidMs, liftSaidMs, speedSaidMs, poseSaidMs, unhurtSaidMs;
    bool unhurt;   // set undamageable: nothing of ours under it (see feedSupports)
    bool thrown;   // flung out of his hand (not knocked away): its flight is logged
    float flightPeak;
    std::uint64_t joltMs;   // last found going faster than kJoltSpeed when put back
    bool soldierBody;       // made from Prototype's own Soldier (police or army): its AI kept awake, hidden every tick
    std::uint64_t awakeSaidMs;
    std::uint64_t awareness;  // a soldier's TargetSelectionBehaviour: state | level << 8 | target << 16, as last logged
    bool hostile;             // ...its own hostile flag (+0x2B) set, Mercer its target: the disguise is blown for it
    std::uint64_t goneMs;     // dead, and its stand-in taken away by the engine at this time (0 = not)
    // Deep under our ground or inside our solid where GTA has them (downhill of him: the feed's ground is
    // one slab at his height): put where GTA has them anyway, its physics off so the slab does not throw
    // it out - his lock-on lands on them, not in the air over them (the human, 11-28: "locking onto
    // people that are below me ... the lock on is always above their heads in the air").
    bool inSolid = false;
    bool physicsOff = false;
    std::uint64_t putMs = 0;   // last put where the host has it (see needPut)
};
// A stand-in put partly inside one of our boxes (GTA's person in a hedge or a gate) is thrown out by
// Prototype's physics - seen: 96 m/s - and the landing hurt it the moment it counted as on our
// ground again; its flight then read 47 m/s upwards (the guest's own put back up) and GTA launched
// the person 15 m into the air. After such a jolt it cannot be hurt for a moment.
constexpr float kJoltSpeed = 8.0f;              // m/s
constexpr std::uint64_t kJoltGraceMs = 1000;
constexpr float kPutResample = 1.0f;            // m: a put this far is no motion of its own
std::vector<Person> g_people;   // game thread only
// For the log: what the engine's overlap pushes did to the free stand-ins over 5 s. Each put back
// over 1 m/s is a push since the last tick (its velocity is zeroed every tick), so a contact
// Prototype may have played an impact or scrape sound for (the human: "collisions, glitchy
// sounds"). Lifted = how many stand-ins were put on top of the feed's solid at least once.
struct ContactTally {
    unsigned over1[3] = {};   // people, cars, loose objects
    float fastest = 0.0f;     // m/s
    std::vector<std::int32_t> lifted;
};
ContactTally g_contacts;   // game thread only

// Game thread, four times a second: which mirrored person or car his lock-on (LT) and his
// auto-target pick, whenever that changes - Prototype's own targeting, on the stand-ins.
void sayTargets() {
    static std::uint64_t lastMs = 0;
    static std::uint32_t saidTarget = 0, saidAuto = 0;
    const std::uint64_t now = GetTickCount64();
    if (g_people.empty() || now - lastMs < 250) return;
    lastMs = now;
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    std::uint32_t mercer = 0;
    if (table < 0x10000 || !resolvePlayer(table, mercer)) return;
    const std::uint32_t target = askHandle(mercer, kDescTarget, 0x20, 0);
    const std::uint32_t autoTarget = askHandle(mercer, kDescAutoTarget, 0x20, 3);
    if (target == saidTarget && autoTarget == saidAuto) return;
    saidTarget = target;
    saidAuto = autoTarget;
    const auto who = [](std::uint32_t handle, char* out, std::size_t n) {
        if (handle == 0) {
            std::snprintf(out, n, "nobody");
            return;
        }
        for (const Person& p : g_people) {
            if (p.handle == handle) {
                std::snprintf(out, n, "%s %d", (p.hostFlags & people::kCar) != 0 ? "car" : (p.hostFlags & people::kProp) != 0 ? "object" : "person",
                              static_cast<int>(p.id));
                return;
            }
        }
        std::snprintf(out, n, "0x%08X (not a stand-in)", handle);
    };
    char a[48], b[48];
    who(target, a, sizeof(a));
    who(autoTarget, b, sizeof(b));
    BR_LOG_INFO("[people] his target: %s; his auto target: %s", a, b);
    // What Prototype's Groundspike reads of a target: engine::CharacterQueryCollisionStateMessage
    // (0x10D946B4, id 0x10 sub 2) answers a pointer to the character's collision state - its first
    // byte "on the ground" (0x100D7B80 lands a jump on it), +0x14 the point of contact (the
    // Devastator's spike goes there, 0x100B5800). Seen: his Groundspike on a stand-in erupted at
    // his own feet, never under it.
    const auto footing = [&](const char* label, std::uint32_t handle) {
        std::uint32_t object = 0;
        if (handle == kNoHandle || handle == 0 || !resolveHandle(table, handle, object)) return;
        RawMessage state{};
        const int sent = sendRaw(false, object, kDescCollisionState, 0x10, 2, state);
        std::uint32_t words[16] = {};
        const bool have = sent == 1 && state.w[0] >= 0x10000 && safeRead(state.w[0], words, sizeof(words));
        BR_LOG_INFO("[people]   %s's collision state: %s%s %08X %08X %08X %08X %08X | %08X %08X %08X (contact) | %08X %08X %08X "
                    "%08X %08X %08X %08X %08X",
                    label, sent == 1 ? "answered" : sent == 0 ? "nothing took the message" : "FAULTED", have ? ":" : " (no state)",
                    words[0], words[1], words[2], words[3], words[4], words[5], words[6], words[7], words[8], words[9], words[10],
                    words[11], words[12], words[13], words[14], words[15]);
    };
    footing("his", playerHandle());
    if (std::strncmp(a, "person", 6) == 0 || std::strncmp(a, "car", 3) == 0 || std::strncmp(a, "prop", 4) == 0) footing(a, target);
    // What else he auto-targets (his Groundspike makes its master spike his auto target): where it is.
    if (autoTarget != kNoHandle && (autoTarget & 0xFFFF) != 0xFFFF && std::strncmp(b, "0x", 2) == 0) {
        std::uint32_t object = 0;
        float at[3] = {0.0f, 0.0f, 0.0f};
        Vec3 me{};
        if (resolveHandle(table, autoTarget, object) && readU32(object + 0x1C) >= 0x10000 &&
            safeRead(readU32(object + 0x1C) + 0x34, at, sizeof(at)) && playerPosition(me)) {
            BR_LOG_INFO("[people]   his auto target %08X is at (%.1f, %.1f, %.1f), %.1f m from him, %.1f m above his feet", autoTarget,
                        at[0], at[1], at[2], std::sqrt((at[0] - me.x) * (at[0] - me.x) + (at[2] - me.z) * (at[2] - me.z)), at[1] - me.y);
        }
    }
}

// --- The military alert and its strike teams (log only) ---
// Prototype's strike-team manager, *(*(0x11263AB0) + 0x20) (ai_TryCallingStrikeTeam,
// 0x10372A70): +0x00 on, +0x08/+0x0C its teams (0x4C each: +4 usable, +5 called, +0xC a time),
// +0x1C a call under way, +0x6C the meter, +0x74 where a call is allowed (0x1037C860), +0x78..
// the meter's rates (ai_SetStrikeTeamMeterConfig: idle, attack, consume, gunfire, throw, enter
// vehicle). His own alert: proto::GetAlertedDisguiseMsg (0x2A sub 0xD, what disguise_IsInAlert
// sends), the answer a byte and a float.
constexpr std::uintptr_t kAiDirector = 0x11263AB0u;
constexpr std::uintptr_t kDescGetAlertedDisguise = 0x10DC8F70u;
// LAB: prototype_striketest.txt, each write = one call of the spawn test a strike-team call makes
// (0x1037D6E0, what ai_TestStrikeTeamSpawn calls: stdcall, the target's handle and where the team
// would come from; 0x103C5040 inside it tries ten points round the target).
constexpr std::uintptr_t kFnTestStrikeTeamSpawn = 0x1037D6E0u;
// Which test of the search says no: for the length of one lab call, the calls inside it go through a
// stub that counts them and their yes answers (al). The stub takes the return address off the stack,
// calls the real one (so callee- and caller-cleaned both work) and puts it back. Game thread only.
struct SpawnSite { std::uintptr_t at; const char* what; };
constexpr SpawnSite kSpawnSites[] = {
    {0x103C5182u, "candidate point (0x103C4DF0)"}, {0x103C5221u, "point accepted (0x103C3880)"},
    {0x103C38F0u, "  away from the target (0x103BD3B0)"}, {0x103C3944u, "  0x103BD180"},
    {0x103C39C6u, "  height against the ground grid (0x103C3480)"}, {0x103C3A9Au, "  0x106DD380"},
    {0x103C3B2Cu, "  0x10382880"}, {0x103C3B40u, "  0x103828F0"}, {0x103C3B47u, "  0x103826D0"},
    {0x103C3C05u, "  0x103B9CE0"}, {0x103C3C3Du, "  0x103BD030"}, {0x103C3C67u, "  0x103C3830"},
};
constexpr int kSpawnSiteCount = sizeof(kSpawnSites) / sizeof(kSpawnSites[0]);
extern "C" {
std::uint32_t g_siteOrig[kSpawnSiteCount];
std::uint32_t g_siteRet[kSpawnSiteCount];
std::uint32_t g_siteCalls[kSpawnSiteCount];
std::uint32_t g_siteYes[kSpawnSiteCount];
}
#define BR_SPAWN_SITE(n)                                        \
    __declspec(naked) void SpawnSiteStub##n() {                 \
        __asm pop dword ptr [g_siteRet + n * 4]                 \
        __asm call dword ptr [g_siteOrig + n * 4]               \
        __asm push dword ptr [g_siteRet + n * 4]                \
        __asm inc dword ptr [g_siteCalls + n * 4]               \
        __asm movzx ecx, al                                     \
        __asm add dword ptr [g_siteYes + n * 4], ecx            \
        __asm ret                                               \
    }
BR_SPAWN_SITE(0) BR_SPAWN_SITE(1) BR_SPAWN_SITE(2) BR_SPAWN_SITE(3) BR_SPAWN_SITE(4) BR_SPAWN_SITE(5)
BR_SPAWN_SITE(6) BR_SPAWN_SITE(7) BR_SPAWN_SITE(8) BR_SPAWN_SITE(9) BR_SPAWN_SITE(10) BR_SPAWN_SITE(11)
#undef BR_SPAWN_SITE
void (*const kSpawnStubs[kSpawnSiteCount])() = {SpawnSiteStub0, SpawnSiteStub1, SpawnSiteStub2, SpawnSiteStub3,
                                                 SpawnSiteStub4, SpawnSiteStub5, SpawnSiteStub6, SpawnSiteStub7,
                                                 SpawnSiteStub8, SpawnSiteStub9, SpawnSiteStub10, SpawnSiteStub11};
// Points every call site at its stub (on) or back at its own target (off). False if a site is not
// the call it should be.
bool routeSpawnSites(bool on) {
    for (int i = 0; i < kSpawnSiteCount; ++i)
        if (*reinterpret_cast<const std::uint8_t*>(g_base + (kSpawnSites[i].at - kGhidraBase)) != 0xE8) return false;
    for (int i = 0; i < kSpawnSiteCount; ++i) {
        auto* at = reinterpret_cast<std::uint8_t*>(g_base + (kSpawnSites[i].at - kGhidraBase));
        std::int32_t rel = 0;
        std::memcpy(&rel, at + 1, 4);
        const std::uint32_t next = reinterpret_cast<std::uint32_t>(at) + 5;
        if (on) {
            g_siteOrig[i] = next + rel;
            g_siteCalls[i] = g_siteYes[i] = 0;
        }
        const std::int32_t want = static_cast<std::int32_t>(
            (on ? reinterpret_cast<std::uint32_t>(kSpawnStubs[i]) : g_siteOrig[i]) - next);
        DWORD old = 0;
        if (!VirtualProtect(at + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
        std::memcpy(at + 1, &want, 4);
        VirtualProtect(at + 1, 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, 5);
    }
    return true;
}
void runStrikeSpawnTest() {
    static bool first = true;
    static FILETIME seen{};
    static std::uint64_t lastMs = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - lastMs < 1000) return;
    lastMs = now;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    const bool have = GetFileAttributesExA("prototype_striketest.txt", GetFileExInfoStandard, &info) != 0;
    const FILETIME stamp = have ? info.ftLastWriteTime : FILETIME{};
    const bool changed = stamp.dwLowDateTime != seen.dwLowDateTime || stamp.dwHighDateTime != seen.dwHighDateTime;
    seen = stamp;
    if (first) {  // a file left over from an earlier run is not a request
        first = false;
        return;
    }
    if (!have || !changed) return;
    const std::uint32_t handle = playerHandle();
    if (handle == 0) return;
    using TestFn = bool(__stdcall*)(std::uint32_t, float*);
    float out[16] = {};
    const bool routed = routeSpawnSites(true);
    const bool ok = reinterpret_cast<TestFn>(g_base + (kFnTestStrikeTeamSpawn - kGhidraBase))(handle, out);
    if (routed) routeSpawnSites(false);
    Vec3 me{};
    playerPosition(me);
    BR_LOG_INFO("[strike] spawn test for Mercer at (%.1f, %.1f, %.1f): %s - (%.1f, %.1f, %.1f)", me.x, me.y, me.z,
                ok ? "a place found" : "NO place", out[0], out[1], out[2]);
    // What the height test needs (0x103C3480 with the strike team's flag): the AI director's ground
    // grid (+0x28; +0x2C a local one) - and the point no higher than 250 (p5[0xF]). And the teams'
    // templates (ai_striketeam_CreateTemplate, 0x10380FA0: manager +0x3DC.., 0x44 each, up to 32).
    const std::uint32_t director = readU32(g_base + (kAiDirector - kGhidraBase));
    const std::uint32_t manager = director >= 0x10000 ? readU32(director + 0x20) : 0;
    const std::uint32_t templatesEnd = manager >= 0x10000 ? readU32(manager + 0xC5C) : 0;
    BR_LOG_INFO("[strike]   ground grid %08X (local %08X); %d team template(s)", director >= 0x10000 ? readU32(director + 0x28) : 0,
                director >= 0x10000 ? readU32(director + 0x2C) : 0,
                templatesEnd >= manager + 0x3DC && manager >= 0x10000 ? static_cast<int>((templatesEnd - (manager + 0x3DC)) / 0x44) : -1);
    if (!routed) {
        BR_LOG_INFO("[strike]   (the call sites were not as expected: no per-test counts)");
        return;
    }
    for (int i = 0; i < kSpawnSiteCount; ++i)
        BR_LOG_INFO("[strike]   %s: %u call(s), %u yes", kSpawnSites[i].what, g_siteCalls[i], g_siteYes[i]);
}

void sayStrikeTeams() {
    runStrikeSpawnTest();
    static std::uint64_t lastMs = 0, meterSaidMs = 0;
    static std::string said;
    static float meterSaid = -1.0f;
    const std::uint64_t now = GetTickCount64();
    if (now - lastMs < 500) return;
    lastMs = now;
    const std::uint32_t director = readU32(g_base + (kAiDirector - kGhidraBase));
    const std::uint32_t manager = director >= 0x10000 ? readU32(director + 0x20) : 0;
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    std::uint32_t mercer = 0;
    bool alerted = false;
    float alertValue = 0.0f;
    if (table >= 0x10000 && resolvePlayer(table, mercer)) {
        RawMessage m{};
        if (sendRaw(false, mercer, kDescGetAlertedDisguise, 0x2A, 0xD, m) == 1) {
            alerted = (m.w[0] & 0xFFu) != 0;
            std::memcpy(&alertValue, &m.w[1], sizeof(alertValue));
        }
    }
    char line[768];
    int n = 0;
    float meter = 0.0f, allowed = 0.0f;
    if (manager < 0x10000) {
        n = std::snprintf(line, sizeof(line), "no manager (director %08X)", director);
    } else {
        std::uint8_t on = 0, calling = 0;
        safeRead(manager, &on, 1);
        safeRead(manager + 0x1C, &calling, 1);
        safeRead(manager + 0x6C, &meter, 4);
        safeRead(manager + 0x74, &allowed, 4);
        const std::uint32_t first = readU32(manager + 0x08), end = readU32(manager + 0x0C);
        const int teams = end >= first && first >= 0x10000 ? static_cast<int>((end - first) / 0x4C) : -1;
        n = std::snprintf(line, sizeof(line), "on %d, %d team(s)", on, teams);
        for (int i = 0; i < teams && i < 4 && n < 400; ++i) {
            std::uint8_t usable = 0, called = 0;
            safeRead(first + i * 0x4C + 4, &usable, 1);
            safeRead(first + i * 0x4C + 5, &called, 1);
            n += std::snprintf(line + n, sizeof(line) - n, " [%s%s]", usable ? "usable" : "-", called ? " CALLED" : "");
        }
        n += std::snprintf(line + n, sizeof(line) - n, ", a call under way %d", calling);
        // What else 0x1037C860 asks: +0x04 at most 0; a team whose +0xC is over +0x18; and,
        // when a soldier asks for a target, the target inside one of the zone's areas (+0x54 the
        // zone, its areas from +0x30 + 16 * zone to +0x34 + 16 * zone, 0x18 each: x, y, z, radius,
        // a timer that must be under 0).
        float wait = 0.0f, ready = 0.0f, teamTime = 0.0f;
        safeRead(manager + 0x04, &wait, 4);
        safeRead(manager + 0x18, &ready, 4);
        if (teams > 0) safeRead(first + 0xC, &teamTime, 4);
        const std::uint32_t zone = readU32(manager + 0x54);
        const std::uint32_t areas = zone < 64 ? readU32(manager + 0x30 + zone * 16) : 0;
        const std::uint32_t areasEnd = zone < 64 ? readU32(manager + 0x34 + zone * 16) : 0;
        const int areaCount = areasEnd >= areas && areas >= 0x10000 ? static_cast<int>((areasEnd - areas) / 0x18) : -1;
        n += std::snprintf(line + n, sizeof(line) - n, "; wait %.1f, team time %.0f over %.0f; %d area(s)", wait, teamTime,
                           ready, areaCount);
        if (areaCount > 0) {
            float a[5] = {};
            safeRead(areas, a, sizeof(a));
            n += std::snprintf(line + n, sizeof(line) - n, ", the first (%.0f, %.0f, %.0f) r %.0f timer %s0", a[0], a[1], a[2],
                               a[3], a[4] < 0.0f ? "under " : a[4] > 0.0f ? "over " : "exactly ");
        }
        // The soldiers that put an area round their target each frame (0x103808F0): the
        // TargetSelectionBehaviours registered at +0xA8..+0x3C8 (0x103FF260, with their +0x2B);
        // each needs +0x29, bit 7 of +0x0A and a target (+0x18), and Mercer's own reaction 0x6E.
        const std::uint32_t listEnd = readU32(manager + 0x3C8);
        const int registered = listEnd >= manager + 0xA8 && listEnd - (manager + 0xA8) <= 800
                                   ? static_cast<int>((listEnd - (manager + 0xA8)) / 4) : -1;
        n += std::snprintf(line + n, sizeof(line) - n, "; %d soldier(s) registered", registered);
        for (int i = 0; i < registered && i < 3 && n < 440; ++i) {
            const std::uint32_t tsb = readU32(manager + 0xA8 + i * 4);
            std::uint8_t f29 = 0, f0a = 0, s37 = 0;
            safeRead(tsb + 0x29, &f29, 1);
            safeRead(tsb + 0x0A, &f0a, 1);
            safeRead(tsb + 0x37, &s37, 1);
            n += std::snprintf(line + n, sizeof(line) - n, " [+29 %d, bit7 %d, target %s, state %d]", f29, (f0a >> 7) & 1,
                               readU32(tsb + 0x18) != 0 ? "yes" : "no", s37);
        }
    }
    std::snprintf(line + n, sizeof(line) - n, "; Mercer %s", alerted ? "IN ALERT" : "not in alert");
    if (said != line) {
        said = line;
        BR_LOG_INFO("[strike] %s (meter %.2f, a call from %.2f; his alert value %.2f)", line, meter, allowed, alertValue);
        meterSaid = meter;
        meterSaidMs = now;
    } else if (std::fabs(meter - meterSaid) > 0.01f && now - meterSaidMs >= 2000) {
        BR_LOG_INFO("[strike] meter %.2f (a call from %.2f; his alert value %.2f)", meter, allowed, alertValue);
        meterSaid = meter;
        meterSaidMs = now;
    }
}

std::uint32_t standinNear(const float at[3], float reach, float& gap) {
    std::uint32_t best = kNoHandle;
    float bestD = reach * reach;
    for (const Person& person : g_people) {
        if (person.dead || person.state != people::kFree || (person.hostFlags & (people::kCar | people::kProp)) != 0) continue;
        const float dx = person.at[0] - at[0], dz = person.at[2] - at[2];
        if (dx * dx + dz * dz < bestD && std::fabs(person.at[1] - at[1]) < 3.0f) {
            bestD = dx * dx + dz * dz;
            best = person.handle;
        }
    }
    gap = std::sqrt(bestD);
    return best;
}

// The ground the target stands on, from its own collision state (engine::CharacterQueryCollisionStateMessage,
// +0x14 the point of contact), and the master spike put kSpikeMasterDepth under it.
bool sinkSpikeMaster(std::uint32_t master, std::uint32_t target, const float at[3], float& ground) {
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    std::uint32_t object = 0;
    if (table < 0x10000 || target == 0 || !resolveHandle(table, target, object)) return false;  // 0: no player yet
    RawMessage state{};
    float contact[3] = {0.0f, 0.0f, 0.0f};
    std::uint8_t onGround = 0;
    if (sendRaw(false, object, kDescCollisionState, 0x10, 2, state) != 1 || state.w[0] < 0x10000 ||
        !safeRead(state.w[0], &onGround, 1) || onGround == 0 || !safeRead(state.w[0] + 0x14, contact, sizeof(contact))) {
        return false;
    }
    ground = contact[1];
    g_spikeGroundY.store(ground, std::memory_order_relaxed);
    g_spikeGroundMs.store(GetTickCount64(), std::memory_order_relaxed);
    return callTeleport(scriptHandle(master), at[0], ground - kSpikeMasterDepth, at[2], 0.0f, 0.0f, 1.0f);
}

// --- Groundspike: where a cluster's spikes stand (the ground probe, bridged) --------------------
// READ (pinned build, disassembly): GroundSpikeBehaviour's GroundSpikeSpawnClusterMessage handler
// (0x30 sub 1, 0x1006E010) asks 0x1006DC90 (thiscall, through the thunk 0x1001CD82; out, probe,
// targeted; ret 0xC) where the ground is, and spawns the cluster's spike object (0x107F2710) there
// only if it answers yes. Untargeted, it takes the master's own collision contact; targeted (or with
// probe set) it casts a ray from the master's place 7 m straight up (0x10FEC250 = (0, 1, 0), 0x10FEC25C
// = 7) and takes the first surface facing up. Prototype buries the master (4.5 m on Manhattan), so the
// ray finds the street from below. Ours is buried in the ground slab GTA feeds (100 m thick): a ray
// that starts inside a box hits nothing, the probe says no and no spike is ever made (seen 11-28: four
// census frames over 3 s of the move and Prototype's own whole picture held no spike). So when
// Prototype's probe finds nothing and the host's ground (the one the master was buried under, at most
// 10 s ago) lies within the 7 m the ray would have covered, the answer is that ground straight above
// the master. Prototype's answer is kept whenever it has one.
constexpr std::uintptr_t kSpikeGroundThunk = 0x1001CD82u;   // E9 rel32 -> 0x1006DC90
constexpr std::uintptr_t kSpikeGroundFn = 0x1006DC90u;
constexpr float kSpikeGroundRay = 7.0f;
using SpikeGroundFn = std::uint32_t(__thiscall*)(void*, float*, std::uint32_t, std::uint32_t);
SpikeGroundFn g_spikeGroundOrig = nullptr;

std::uint32_t __fastcall SpikeGround(void* self, void* /*edx*/, float* out, std::uint32_t probe, std::uint32_t targeted) {
    const std::uint32_t found = g_spikeGroundOrig(self, out, probe, targeted);
    static std::uint32_t asked = 0, own = 0, bridged = 0, missed = 0;
    static float lastPos[3] = {}, lastGround = 0.0f;
    static std::uint64_t saidMs = 0;
    ++asked;
    bool answered = false;
    if ((found & 0xFFu) != 0) {
        ++own;
    } else if (((probe | targeted) & 0xFFu) != 0 && g_spikeTarget.load(std::memory_order_relaxed)) {
        std::uint32_t owner = 0, xf = 0;
        float pos[3] = {};
        const float ground = g_spikeGroundY.load(std::memory_order_relaxed);
        const std::uint64_t groundMs = g_spikeGroundMs.load(std::memory_order_relaxed);
        if (safeRead(reinterpret_cast<std::uintptr_t>(self) + 4, &owner, 4) && owner >= 0x10000 && safeRead(owner + 0x1C, &xf, 4) &&
            xf >= 0x10000 && safeRead(xf + 0x34, pos, sizeof(pos)) && std::isfinite(pos[0]) && std::isfinite(pos[1]) &&
            std::isfinite(pos[2])) {
            std::memcpy(lastPos, pos, sizeof(pos));
            lastGround = ground;
            if (groundMs != 0 && GetTickCount64() - groundMs < 10000 && ground > pos[1] && ground <= pos[1] + kSpikeGroundRay) {
                out[0] = pos[0];
                out[1] = ground;
                out[2] = pos[2];
                answered = true;
            }
        }
        ++(answered ? bridged : missed);
    }
    const std::uint64_t now = GetTickCount64();
    if (now - saidMs >= 1000 && (bridged != 0 || missed != 0 || own != 0)) {
        saidMs = now;
        BR_LOG_INFO("[fight] Groundspike ground probe: %u asked, %u found by Prototype, %u answered from the host's ground, %u not "
                    "(last master at (%.1f, %.1f, %.1f), ground %.1f)",
                    asked, own, bridged, missed, lastPos[0], lastPos[1], lastPos[2], lastGround);
        asked = own = bridged = missed = 0;
    }
    return answered ? ((found & ~0xFFu) | 1u) : found;
}

// Sends the thunk's jump through SpikeGround, if it is the jump this build has.
void installSpikeGroundHook() {
    std::uint8_t* jump = reinterpret_cast<std::uint8_t*>(g_base + (kSpikeGroundThunk - kGhidraBase));
    const std::uintptr_t fn = g_base + (kSpikeGroundFn - kGhidraBase);
    std::uint8_t op = 0;
    std::int32_t rel = 0;
    bool ok = safeRead(reinterpret_cast<std::uintptr_t>(jump), &op, 1) && op == 0xE9u &&
              safeRead(reinterpret_cast<std::uintptr_t>(jump) + 1, &rel, 4) &&
              reinterpret_cast<std::uintptr_t>(jump) + 5 + rel == fn;
    DWORD old = 0;
    if (ok) {
        g_spikeGroundOrig = reinterpret_cast<SpikeGroundFn>(fn);
        ok = VirtualProtect(jump + 1, 4, PAGE_EXECUTE_READWRITE, &old) != 0;
    }
    if (ok) {
        rel = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(&SpikeGround) - (reinterpret_cast<std::uintptr_t>(jump) + 5));
        std::memcpy(jump + 1, &rel, 4);
        VirtualProtect(jump + 1, 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), jump, 5);
    }
    BR_LOG_INFO("hook: Groundspike ground probe (0x1006DC90) answered from the host's ground when Prototype finds none: %s",
                ok ? "yes" : "FAILED (not the jump this build has)");
}

// The master spike's update (GroundSpikeMasterBehaviour slot 4, vt 0x10D95E0C, thunk 0x10023CD6 ->
// 0x1006F300; thiscall, two stack words, ret 8; this+4 its object, whose word +0x58 is its handle's
// index). Seen on Manhattan's street (Prototype alone): Prototype puts the master 4.5 m under the
// ground (y 10.5 under a street at 15), its SupportingSurfaceCondition says no, and its graph goes on
// to the cluster (ClassName 8BC584E0 on him, then GroundSpikeSpawnCluster with the person as target).
// On our floor (and GTA's ground) Prototype's probe finds no ground: the master stays on the surface,
// SupportingSurface says yes and no cluster ever starts. So in its first second, a master that is not
// under the ground he stands on is put kSpikeMasterDepth under it, keeping its facing.
// --- Dissection: what Prototype spawns when a body is cut (survey, log only) ---
// proto::fightitems::motion::SpawnGibAction (vt 0x10DA7D64), its start slot 5 (thunk 0x1002E2F3 ->
// 0x10117D80, thiscall, two stack words, ret 8): +0x1C the handle of the body it belongs to, +0x20
// its track - +0x28 a MetaObjectTemplate, +0x20 a bone of the body, +0x30 / +0x3C offsets. It spawns
// one new object from the template (0x107F2710, cdecl, five arguments, returns the object), puts it
// at that bone, gives it the body's collision state and wakes its physics: a gib, i.e. a piece of the
// cut body. Logged: whose body, every object spawned during the call, and for 5 s each piece's place.
constexpr std::uintptr_t kFnSpawnFromTemplate = 0x107F2710u;
constexpr std::uint8_t kSpawnFromTemplatePrologue[8] = {0x8B, 0x44, 0x24, 0x14, 0x8B, 0x4C, 0x24, 0x10};
using SpawnFromTemplateFn = std::uint32_t(__cdecl*)(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
void* g_origSpawnFromTemplate = nullptr;
using SpawnGibStartFn = std::uint32_t(__thiscall*)(void*, std::uint32_t, std::uint32_t);
SpawnGibStartFn g_origSpawnGibStart = nullptr;
thread_local int t_inSpawnGib = 0;
thread_local std::uint32_t t_gibSpawned[4] = {};
thread_local int t_gibSpawnedCount = 0;
struct GibSeen {
    std::uint32_t object, handle, body;
    std::uint64_t ms, saidMs;
};
GibSeen g_gibs[16] = {};   // game thread
int g_gibNext = 0;
// The pieces of mirrored people, for the host (ServerFrame.cut): game thread.
struct CutPiece {
    std::int32_t person;     // its person's id
    std::int32_t part;       // 0 = the first piece Prototype spawned for that body, 1 = the second
    std::uint32_t handle;
    std::uint64_t ms;
    bool hidden;
    bool vertical;           // cut down the middle (left / right), not at the waist
};
std::vector<CutPiece> g_cutPieces;
// Which gib templates are a cut down the middle: seen 11-27 (the human, twice: "a vertical one at my
// feet") - both were the pair 8AB46EA3 / E835481C (low words of the 64-bit template names); the waist
// cuts were A6800371 / 23B65545 and 709EE04E / 13108244.
bool verticalGib(std::uint32_t templateLow) { return templateLow == 0x8AB46EA3u || templateLow == 0xE835481Cu; }
constexpr std::uint64_t kCutPieceMs = 120000;   // how long a piece is followed at most

std::uint32_t objectHandleOf(std::uint32_t object) {
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    std::uint16_t index = 0xFFFF, serial = 0;
    if (object < 0x10000 || table < 0x10000 || !safeRead(object + 0x58, &index, sizeof(index)) || index == 0xFFFF ||
        !safeRead(table + index * 8u + 4, &serial, sizeof(serial)))
        return 0;
    const std::uint32_t handle = (static_cast<std::uint32_t>(serial) << 16) | index;
    std::uint32_t check = 0;
    return resolveHandle(table, handle, check) && check == object ? handle : 0;
}

std::uint32_t __cdecl HookedSpawnFromTemplate(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d, std::uint32_t e) {
    const std::uint32_t made = reinterpret_cast<SpawnFromTemplateFn>(g_origSpawnFromTemplate)(a, b, c, d, e);
    if (t_inSpawnGib > 0 && made != 0 && t_gibSpawnedCount < 4) t_gibSpawned[t_gibSpawnedCount++] = made;
    return made;
}

const char* bodyLabel(std::uint32_t handle, char* out, std::size_t n) {
    if (handle == playerHandle()) {
        std::snprintf(out, n, "Mercer");
        return out;
    }
    for (const Person& p : g_people) {
        if (p.handle == handle) {
            std::snprintf(out, n, "%s %d",
                          (p.hostFlags & people::kCar) != 0 ? "car" : (p.hostFlags & people::kProp) != 0 ? "object" : "person",
                          static_cast<int>(p.id));
            return out;
        }
    }
    std::snprintf(out, n, "%08X (not a stand-in)", handle);
    return out;
}

// --- GTA's police shoot with GTA's guns: the soldier stand-ins hold their fire ---
// The human (11-27): "all cops not using assault rifles" - every GTA officer stood in as Prototype's Soldier,
// whose rifle fire was the damage he took. Now the stand-in's proto::fightitems::motion::ShootAction (vt
// 0x10DA7440, start = slot 5: thunk 0x10007248 -> 0x101122F0, thiscall, two stack words, ret 8) does not
// start for a soldier stand-in: its AI still sees him, turns hostile and calls the alert, and GTA's own
// officer (TASK_COMBAT_PED on his ped) shoots with the gun GTA gave it - a patrol pistol, a SWAT rifle.
// The owner's handle: checked at +0x1C and +0x28 (the start reads a handle at +0x28).
// prototype_soldierfire.txt "1" = the soldiers fire again (Prototype's rifle as the damage).
std::atomic<std::uint32_t> g_mercerShots{0};   // his ShootAction starts (a gun picked up)
using ShootStartFn = std::uint32_t(__thiscall*)(void*, std::uint32_t, std::uint32_t);
ShootStartFn g_origShootStart = nullptr;
std::atomic<bool> g_soldierFire{false};
// His shots' hits: proto::fightitems::motion::ShootCalculateHitPositionAction (vt 0x10DA7500, start = slot 5:
// thunk 0x100428BB -> 0x10112850, thiscall, two stack words, ret 8; its owner's handle at +0x28 like the
// ShootAction's) does not start for Mercer: his gun fires (motion, ammo, the counted shot the host turns
// into GTA's bullet) but Prototype's bullet finds no hit. prototype_gunbullets.txt "1" = Prototype's hits too.
ShootStartFn g_origHitPosStart = nullptr;
std::uint32_t __fastcall HookedHitPosStart(void* self, void* /*edx*/, std::uint32_t a, std::uint32_t b) {
    const std::uint32_t action = reinterpret_cast<std::uint32_t>(self);
    const std::uint32_t mercerHandle = playerHandle();   // 0 = not known yet: nobody is Mercer (a review, 11-29)
    if (mercerHandle != 0 && (readU32(action + 0x28) == mercerHandle || readU32(action + 0x1C) == mercerHandle)) {
        static bool protoHits = false;
        static std::uint64_t readMs = 0;
        if (const std::uint64_t t = GetTickCount64(); t - readMs >= 2000) {
            readMs = t;
            protoHits = false;
            if (FILE* f = std::fopen("prototype_gunbullets.txt", "rb"); f != nullptr) {
                protoHits = std::fgetc(f) == '1';
                std::fclose(f);
            }
        }
        if (!protoHits) {
            static std::uint64_t saidMs = 0;
            if (const std::uint64_t t = GetTickCount64(); t - saidMs >= 2000) {
                saidMs = t;
                BR_LOG_INFO("[gun] his shot: Prototype's hit held back, GTA's bullet is the damage (%u shots so far)",
                            g_mercerShots.load(std::memory_order_relaxed));
            }
            return 0;
        }
    }
    return g_origHitPosStart(self, a, b);
}

std::uint32_t __fastcall HookedShootStart(void* self, void* /*edx*/, std::uint32_t a, std::uint32_t b) {
    if (!g_soldierFire.load(std::memory_order_relaxed)) {
        const std::uint32_t action = reinterpret_cast<std::uint32_t>(self);
        const std::uint32_t h1 = readU32(action + 0x1C), h2 = readU32(action + 0x28);
        for (const Person& p : g_people) {
            if (!p.soldierBody || p.handle == 0 || (p.handle != h1 && p.handle != h2)) continue;
            static std::uint64_t windowMs = 0;
            static unsigned blocked = 0;
            ++blocked;
            const std::uint64_t now = GetTickCount64();
            if (now - windowMs >= 5000) {
                BR_LOG_INFO("[people] person %d (a soldier stand-in): its shot held back (%u in 5 s) - GTA's officer fires GTA's gun", static_cast<int>(p.id),
                            blocked);
                windowMs = now;
                blocked = 0;
            }
            return 0;
        }
    }
    // His own shots (a gun picked up): logged, for the gun work (who fires, how often).
    {
        const std::uint32_t action = reinterpret_cast<std::uint32_t>(self);
        const std::uint32_t h1 = readU32(action + 0x1C), h2 = readU32(action + 0x28);
        const std::uint32_t mercerHandle = playerHandle();   // 0 = not known yet: nobody is Mercer
        if (mercerHandle != 0 && (h1 == mercerHandle || h2 == mercerHandle)) {
            // GTA's bullet is his shot (the human: "i want him to shoot gta bullets instead of the prototype
            // weapons", then 11-28: "I dont want to shoot the prototype bullets"). His ShootAction does not
            // start, so Prototype fires nothing of its own (no bullet, tracer, flash or sound); GTA fires while
            // X is held (g_fireButtonMs, counted in runGunsJob). Seen 11-27: with this blocked, a count of
            // these starts rose once and stopped - which is why the fire is now taken from the button.
            static bool protoBullets = true;
            static std::uint64_t readMs = 0;
            if (const std::uint64_t t = GetTickCount64(); t - readMs >= 2000) {
                readMs = t;
                protoBullets = false;
                if (FILE* f = std::fopen("prototype_gunbullets.txt", "rb"); f != nullptr) {
                    protoBullets = std::fgetc(f) == '1';
                    std::fclose(f);
                }
            }
            static std::uint64_t windowMs = 0;
            static unsigned shots = 0;
            ++shots;
            const std::uint64_t now = GetTickCount64();
            if (now - windowMs >= 2000) {
                BR_LOG_INFO("[gun] Mercer's ShootAction %s (%u in 2 s)", protoBullets ? "started (prototype_gunbullets.txt 1)" : "held back - GTA fires", shots);
                windowMs = now;
                shots = 0;
            }
            if (!protoBullets) return 0;
        }
    }
    return g_origShootStart(self, a, b);
}

// The last body Prototype cut (handle) and when: a cut of the one in his grip is his consume with a cut (claws),
// which drops the halves out of his hand before the absorb's heal lands (seen 12-03).
std::atomic<std::uint32_t> g_lastGibBody{0};
std::atomic<std::uint64_t> g_lastGibMs{0};

std::uint32_t __fastcall HookedSpawnGibStart(void* self, void* /*edx*/, std::uint32_t a, std::uint32_t b) {
    ++t_inSpawnGib;
    t_gibSpawnedCount = 0;
    const std::uint32_t result = g_origSpawnGibStart(self, a, b);
    --t_inSpawnGib;
    const std::uint32_t action = reinterpret_cast<std::uint32_t>(self);
    std::uint16_t hw[2] = {0xFFFF, 0};
    safeRead(action + 0x1C, hw, sizeof(hw));
    const std::uint32_t body = (static_cast<std::uint32_t>(hw[1]) << 16) | hw[0];
    const std::uint32_t track = readU32(action + 0x20);
    std::uint32_t tw[12] = {};
    if (track >= 0x10000) safeRead(track + 0x20, tw, sizeof(tw));
    float off[3];
    std::memcpy(off, &tw[4], sizeof(off));
    g_lastGibBody.store(body, std::memory_order_relaxed);
    g_lastGibMs.store(GetTickCount64(), std::memory_order_relaxed);
    char who[48];
    bodyLabel(body, who, sizeof(who));
    float bodyAt[3] = {};
    handleAt(body, bodyAt);
    BR_LOG_INFO("[gib] SpawnGib on %s at (%.1f, %.1f, %.1f): track 0x%08X bone %08X template %08X %08X, offset (%.2f %.2f %.2f); "
                "%d object(s) spawned, result %u",
                who, bodyAt[0], bodyAt[1], bodyAt[2], track, tw[0], tw[2], tw[3], off[0], off[1], off[2], t_gibSpawnedCount, result);
    for (int i = 0; i < t_gibSpawnedCount; ++i) {
        const std::uint32_t object = t_gibSpawned[i];
        const std::uint32_t handle = objectHandleOf(object);
        float at[3] = {};
        handleAt(handle, at);
        BR_LOG_INFO("[gib]   piece %d: object 0x%08X %s, handle %08X, at (%.1f, %.1f, %.1f)", i, object, rttiName(object).c_str(), handle,
                    at[0], at[1], at[2]);
        g_gibs[g_gibNext] = {object, handle, body, GetTickCount64(), 0};
        g_gibNext = (g_gibNext + 1) % 16;
        // Prototype keeps its pieces and uses them again for the next cut (seen 11-27: the pieces
        // followed for one person jumped 30 m to the next one cut): a piece already followed now
        // belongs to this cut.
        for (auto old = g_cutPieces.begin(); old != g_cutPieces.end();) {
            if (old->handle == handle) {
                BR_LOG_INFO("[gib] piece %08X (person %d's piece %d) is used again by Prototype for this cut", handle,
                            static_cast<int>(old->person), static_cast<int>(old->part));
                old = g_cutPieces.erase(old);
            } else {
                ++old;
            }
        }
        // A mirrored person's piece: followed for the host.
        for (const Person& p : g_people) {
            if (p.handle != body || (p.hostFlags & (people::kCar | people::kProp)) != 0 || handle == 0) continue;
            int part = 0;
            for (const CutPiece& c : g_cutPieces) part += c.person == p.id ? 1 : 0;
            if (part < 2) {
                g_cutPieces.push_back({p.id, part, handle, GetTickCount64(), false, verticalGib(tw[2])});
                BR_LOG_INFO("[gib] person %d cut: piece %d is %08X - its joints go to the host", static_cast<int>(p.id), part, handle);
            }
        }
    }
    return result;
}

// Game thread: where the pieces are, twice a second for 5 s after each was made.
bool readSkeletonAt(std::uint32_t object, std::uint32_t attribute, std::vector<std::int32_t>& out);
void followGibs() {
    const std::uint64_t now = GetTickCount64();
    for (GibSeen& g : g_gibs) {
        if (g.handle == 0 || now - g.ms > 5000 || now - g.saidMs < 500) continue;
        g.saidMs = now;
        float at[3] = {};
        const bool live = handleAt(g.handle, at);
        float m[3] = {};
        std::uint32_t object = 0;
        const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
        if (live && resolveHandle(table, g.handle, object) && readU32(object + 0x1C) >= 0x10000)
            safeRead(readU32(object + 0x1C) + 0x24, m, sizeof(m));
        float bodyAt[3] = {};
        const bool bodyLive = handleAt(g.body, bodyAt);
        BR_LOG_INFO("[gib] piece %08X %u ms: %s (%.2f, %.2f, %.2f), row +24 (%.2f %.2f %.2f); its body %08X %s (%.1f, %.1f, %.1f)", g.handle,
                    static_cast<unsigned>(now - g.ms), live ? "at" : "GONE", at[0], at[1], at[2], m[0], m[1], m[2], g.body,
                    bodyLive ? "at" : "GONE", bodyAt[0], bodyAt[1], bodyAt[2]);
        // Its pose, if it has one (a gib is a model of its own: is its skeleton the whole biped?).
        if (object != 0) {
            constexpr std::uintptr_t kRenderBehaviourVt = 0x10E730C8u;   // = kRenderBehaviourVtable, defined further down
            const std::uint32_t attribute = readU32(findBehaviour(object, kRenderBehaviourVt) + 0x0C);
            static std::vector<std::int32_t> joints;
            std::uint32_t pose = 0, count = 0;
            if (attribute >= 0x10000) {
                pose = readU32(attribute + 4);
                if (pose >= 0x10000) count = readU32(pose + 0x14);
            }
            if (readSkeletonAt(object, attribute, joints)) {
                const auto y = [&](int j) { return joints[j * skeleton::kNumbersPerJoint + 1] * 0.01f; };
                BR_LOG_INFO("[gib]   its pose: %u joints; y of hips %.2f, spine2 %.2f, head %.2f, hand A %.2f, foot A %.2f, foot B %.2f",
                            count, y(skeleton::kHips), y(skeleton::kSpine2), y(skeleton::kHead), y(skeleton::kHandA), y(skeleton::kFootA),
                            y(skeleton::kFootB));
            } else {
                BR_LOG_INFO("[gib]   its pose: not read (attribute 0x%08X, pose 0x%08X, %u joints)", attribute, pose, count);
            }
        }
    }
}

using MasterUpdateFn = void(__thiscall*)(void*, std::uint32_t, float);
MasterUpdateFn g_origMasterUpdate = nullptr;
// The master last put under a lock-on target, and when (game thread writes, the condition below reads).
std::atomic<std::uint32_t> g_lockedMaster{0};
std::atomic<std::uint64_t> g_lockedMasterMs{0};
constexpr std::uint64_t kLockedMasterRestMs = 2500;

void sinkNewMaster(void* behaviour) {
    struct Seen {
        void* behaviour;
        std::uint64_t ms;
        bool said;
    };
    static Seen seen[8] = {};
    static int next = 0;
    const std::uint64_t now = GetTickCount64();
    Seen* mine = nullptr;
    for (Seen& s : seen) {
        if (s.behaviour == behaviour && now - s.ms < 10000) mine = &s;
    }
    if (mine == nullptr) {
        mine = &seen[next];
        next = (next + 1) % 8;
        *mine = {behaviour, now, false};
    }
    if (now - mine->ms > 1000) return;
    const std::uint32_t object = readU32(reinterpret_cast<std::uint32_t>(behaviour) + 4);
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    if (object < 0x10000 || table < 0x10000) return;
    std::uint16_t index = 0xFFFF, serial = 0;
    if (!safeRead(object + 0x58, &index, sizeof(index)) || index == 0xFFFF ||
        !safeRead(table + index * 8u + 4, &serial, sizeof(serial)))
        return;
    const std::uint32_t master = (static_cast<std::uint32_t>(serial) << 16) | index;
    std::uint32_t check = 0;
    if (!resolveHandle(table, master, check) || check != object) return;
    float m[12] = {};
    const std::uint32_t matrix = readU32(object + 0x1C);
    if (matrix < 0x10000 || !safeRead(matrix + 0x24, m, sizeof(m))) return;   // +0x24 forward, +0x34 position
    const float* at = &m[4];
    // His ground, from his own collision state (he stands next to it).
    std::uint32_t him = 0;
    if (!resolvePlayer(table, him)) return;
    RawMessage state{};
    float contact[3] = {0.0f, 0.0f, 0.0f};
    std::uint8_t onGround = 0;
    if (sendRaw(false, him, kDescCollisionState, 0x10, 2, state) != 1 || state.w[0] < 0x10000 ||
        !safeRead(state.w[0], &onGround, 1) || onGround == 0 || !safeRead(state.w[0] + 0x14, contact, sizeof(contact)))
        return;
    // Where it goes: under his lock-on target when that is a mirrored person, car or object within
    // kSpikeLockReach - on Manhattan's street the master appears at the locked-on person (seen 10-19),
    // and the cluster starts wherever the master is ~60 ms after it is under the ground (seen
    // 11-27: no travel). Sinking it where it was made put the spikes ~2 m in front of him whatever
    // he had locked on (the human: "it just comes up from under mercer"). Otherwise where it is.
    // Not straight under the target but kSpikeLockShort short of it on the line from him, facing it:
    // the master's TargetAngleCondition (0x1011E0B0) compares its facing (minus its matrix row
    // +0x24) with the level direction to its target, which is nothing straight under it (seen
    // 11-27: NO, no cluster); its TargetDistanceCondition (0x1011E660) wants it within 2.0 m.
    constexpr float kSpikeLockReach = 40.0f;   // m along the ground
    constexpr float kSpikeLockShort = 1.0f;    // m
    float spot[3] = {at[0], contact[1], at[2]};
    float facing[3] = {m[0], m[1], m[2]};
    std::uint32_t locked = 0;
    {
        const std::uint32_t target = askHandle(him, kDescTarget, 0x20, 0);
        float tp[3];
        bool mirrored = false;
        for (const Person& p : g_people) mirrored = mirrored || (target != 0 && p.handle == target);
        if (mirrored && handleAt(target, tp)) {
            const float dx = tp[0] - contact[0], dz = tp[2] - contact[2];
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d <= kSpikeLockReach && d > kSpikeLockShort + 0.5f && std::fabs(tp[1] - contact[1]) < 10.0f) {
                const float ux = dx / d, uz = dz / d;
                spot[0] = tp[0] - ux * kSpikeLockShort;
                spot[1] = tp[1];
                spot[2] = tp[2] - uz * kSpikeLockShort;
                facing[0] = -ux;
                facing[1] = 0.0f;
                facing[2] = -uz;
                locked = target;
            }
        }
    }
    const bool moved = std::fabs(at[0] - spot[0]) > 0.5f || std::fabs(at[2] - spot[2]) > 0.5f;
    if (!moved && at[1] < spot[1] - 1.0f) return;   // under that ground already (Prototype's own ground)
    // Our floor is solid below its height and pushes the master back up every frame, so it is put
    // back each update of that second; said once per master.
    const bool sunk = callTeleport(scriptHandle(master), spot[0], spot[1] - kSpikeMasterDepth, spot[2], facing[0], facing[1], facing[2]);
    if (sunk && locked != 0 && g_lockedMaster.load(std::memory_order_relaxed) != master) {
        g_lockedMasterMs.store(now, std::memory_order_relaxed);
        g_lockedMaster.store(master, std::memory_order_relaxed);
    }
    if (!mine->said) {
        mine->said = true;
        if (locked != 0) {
            const float dx = spot[0] - contact[0], dz = spot[2] - contact[2];
            const float ax = at[0] - contact[0], az = at[2] - contact[2];
            BR_LOG_INFO("[fight] Groundspike master %08X made at (%.1f, %.1f, %.1f) (%.1f, %.1f from him, row +24 %.2f %.2f %.2f), %u ms "
                        "old: %s under the ground 1 m short of his lock-on target %08X, %.1f m from him (ground %.1f), row +24 %.2f 0 %.2f",
                        master, at[0], at[1], at[2], ax, az, m[0], m[1], m[2], static_cast<unsigned>(now - mine->ms),
                        sunk ? "put 4.5 m" : "NOT put", locked, std::sqrt(dx * dx + dz * dz), spot[1], facing[0], facing[2]);
        } else {
            BR_LOG_INFO("[fight] Groundspike master %08X at (%.1f, %.1f, %.1f), %u ms old, on his ground at %.1f: %s", master, at[0],
                        at[1], at[2], static_cast<unsigned>(now - mine->ms), contact[1],
                        sunk ? "put 4.5 m under it, as Prototype does on its own ground (kept there for 1 s)" : "NOT moved");
        }
    }
}

// engine::SupportingSurfaceCondition (vt 0x10E79760, slot 9 = 0x10809C00): the subject's collision state
// (CharacterQueryCollisionStateMessage) first byte "on the ground" compared with the condition's +0xC.
// The Groundspike graph starts the cluster when this test says NO for its buried master: so it did on
// Manhattan's street (10-19), under his own feet on our floor, and in the one run (11-27) where the
// master put under a lock-on target 13.7 m off erupted there. Elsewhere under a far target (where the
// feed's boxes leave it nothing to rest on) it said yes and no cluster ever came (seen 11-27, 3 runs).
// So for kLockedMasterRestMs after a master is put under a lock-on target, this one test answers for it
// as it does for a master buried under his own feet: NO.
SpikeCondFn g_origSupportingSurface = nullptr;
bool __fastcall HookedSupportingSurface(void* self, void* /*edx*/, std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
    const std::uint32_t master = g_lockedMaster.load(std::memory_order_relaxed);
    if (master != 0 && c >= 0x10000) {
        const std::uint64_t now = GetTickCount64();
        if (now - g_lockedMasterMs.load(std::memory_order_relaxed) < kLockedMasterRestMs && readU32(c + 0xC) == master) {
            const bool real = g_origSupportingSurface(self, a, b, c, d);
            static std::uint32_t said = 0;
            if (said != master) {
                said = master;
                BR_LOG_INFO("[fight] Groundspike master %08X under the lock-on target, %u ms after it was put there: its supporting-"
                            "surface test answers NO, as under his own feet (Prototype's own answer here: %s)",
                            master, static_cast<unsigned>(now - g_lockedMasterMs.load(std::memory_order_relaxed)), real ? "yes" : "NO");
            }
            return false;
        }
    }
    return g_origSupportingSurface(self, a, b, c, d);
}

void __fastcall HookedMasterUpdate(void* self, void* /*edx*/, std::uint32_t a, float dt) {
    g_origMasterUpdate(self, a, dt);
    if (g_spikeTarget.load(std::memory_order_relaxed)) sinkNewMaster(self);
}

bool labGoTarget(int mode, float& x, float& z, std::int32_t& id) {
    Vec3 me{};
    if (!playerPosition(me)) return false;
    float best = 1e30f;
    for (const Person& p : g_people) {
        const int kind = (p.hostFlags & people::kCar) != 0 ? 3 : (p.hostFlags & people::kProp) != 0 ? 4 : 2;
        if (kind != mode || p.dead || p.state != people::kFree) continue;
        const float dx = p.at[0] - me.x, dz = p.at[2] - me.z, d = dx * dx + dz * dz;
        if (d < best) {
            best = d;
            x = p.at[0];
            z = p.at[2];
            id = p.id;
        }
    }
    return best < 1e30f;
}

// --- Cars ---
// The same mirror carries the cars next to him (flags & people::kCar). Seen, Prototype alone: an
// object made from the template behind one of the loaded proto::VehicleSpawner contents is a whole
// Prototype car (drawn, a driver in it, one object of the physics context); his own grab lifts it
// over his head and the next press throws it (20 m through the air, then 60 m along the ground);
// engine::... visibility (0x10DA6ED8, id 8 sub 2, {bool}: what go_SetVisibility sends) hides it and
// its driver completely and he still lifts it - so GTA can draw its own car in his hands. With its
// physics switched off he can NOT take it (his auto-target finds it, the grab does nothing): a car
// stand-in keeps its body, and the host stops sending the box of a car that has one.
// The templates by the size the host gives: a taxi, an SUV, a box truck, a bus (seen in pictures).
// A car's origin is lower than GTA's: 0.25 m above its ground when at rest (seen: the taxi).
constexpr std::uint64_t kCarTemplates[4] = {0xF0430C27766BF56Eull, 0x07CDCD15E7637E71ull, 0xACE7CFC2D49AB7C9ull,
                                            0x7D550D9E39282E68ull};
constexpr std::uintptr_t kDescSetVisible = 0x10DA6ED8u;
// engine::PhysicsGetLinearVelocityMessage (id 3 sub 6, a query: the vector in words 1 - 3) and
// engine::PhysicsSetLinearVelocityMessage (id 3 sub 5: word 0 = -1, the vector in words 1 - 3, as
// the engine's own senders build it at 0x101099B0 / 0x1028B41A).
constexpr std::uintptr_t kDescGetLinearVelocity = 0x10D957A8u;
constexpr std::uintptr_t kDescSetLinearVelocity = 0x10DA64FCu;
// engine::SetUndamageableMessage (id 0x14 sub 7, {bool}; what go_SetDamageable sends). Seen with
// both games: a car stand-in reads health 2 and 41 of them died where they stood in one session
// (each death: the engine swaps the car for its wreck - drawn, left in his picture - and a new
// stand-in is made). A car stand-in cannot be hurt; that a thrown car is a wreck when it comes
// down (5 of 5 seen) is for the host to do.
constexpr std::uintptr_t kDescSetUndamageable = 0x10DA950Cu;
// The size asked for, then the nearest one that is loaded (seen: not every vehicle type always is).
constexpr int kCarSizeOrder[4][4] = {{0, 1, 2, 3}, {1, 0, 2, 3}, {2, 1, 0, 3}, {3, 2, 1, 0}};
constexpr float kCarOriginDrop = 0.3f;     // m: the host's origin of a car above ours
constexpr float kCarAboveGround = 0.25f;   // m: never lower than this above our ground
constexpr std::uint64_t kWreckSaidMs = 600;

// --- Loose objects ---
// The host's loose objects (flags & people::kProp: a bin, a bench, a barrier of Los Santos) have
// Prototype's own props as stand-ins, from the props package loaded in the void (336CDCE3D1D59483,
// 200 templates, all named by the engine's hash from strings in art.rcf). Seen, Prototype alone:
// made 1.3 m in front of him, each of these answers with a grabbable class and his own grab takes
// it ("attached to Mercer"); the mailbox flew 90 m from his throw. By the host's kind: a traffic
// barrel, a bin, a mailbox, a bench, a dumpster. Hidden like the cars; its origin is the middle of
// its base, as the host sends it.
constexpr std::uint64_t kPropTemplates[people::kPropKinds] = {
    0x39D06A3E29C7BCC0ull,   // trafficBarrel001
    0x8E6498F2377CC3D2ull,   // garbageBin002
    0xA20ABB8C249BAF81ull,   // mailbox001
    0x00233351BCB58CAFull,   // bench001
    0x81270B1D4B1B831Dull};  // DumpsterOS001
constexpr int kPropOrder[people::kPropKinds][people::kPropKinds] = {
    {0, 1, 2, 3, 4}, {1, 0, 2, 3, 4}, {2, 1, 0, 3, 4}, {3, 4, 1, 2, 0}, {4, 3, 1, 2, 0}};
constexpr float kPropHiddenReach[people::kPropKinds] = {1.2f, 1.5f, 1.8f, 2.5f, 3.5f};

bool isCar(const Person& person) { return (person.hostFlags & people::kCar) != 0; }
bool isProp(const Person& person) { return (person.hostFlags & people::kProp) != 0; }
bool isThing(const Person& person) { return isCar(person) || isProp(person); }   // a car or a loose object: nobody
int propKind(const Person& person) {
    const int kind = (person.hostFlags >> people::kPropKindShift) & people::kPropKindMask;
    return kind < people::kPropKinds ? kind : 0;
}
const char* kindName(const Person& person) { return isCar(person) ? "car" : isProp(person) ? "object" : "person"; }

// Where the host has it, as a place for its stand-in.
// How far up a body at (x, y, z) (its origin, a metre over its feet) must go to stand on the
// solid the world feed has there instead of inside it (0 = not inside any); `above` = how far its
// origin is over its feet (a person's hips; 0 for a loose object, whose origin is its base; a car's
// kCarAboveGround). `noVehicles` = leave the host's vehicle boxes out (a car stand-in: its own box
// can still be in the feed for a revision after it is made). Defined with the feed.
float feedLiftOut(float x, float y, float z, float above = 1.0f, bool noVehicles = false);
// Whether a body at (x, y, z) (its origin, a metre over its feet) stands on one of the feed's boxes
// (within 0.5 m under its feet). Defined with the feed.
bool feedSupports(float x, float y, float z);

constexpr std::uintptr_t kDescPhysicsSetEnabled = 0x10D94E68u;   // engine::PhysicsSetEnabledMessage, id 3 sub 0x11, {bool}
constexpr float kSunkIn = 0.8f, kSunkOut = 0.4f;   // m a person would have to go up: in / out of that state

void settleHostPlace(Person& person, bool haveFloor, float floorY) {
    const bool car = isCar(person);
    if (car) person.host[1] -= kCarOriginDrop;
    const float hostY = person.host[1];
    if (haveFloor) person.host[1] = (std::max)(person.host[1], floorY + (car ? kCarAboveGround : isProp(person) ? 0.0f : kHipsAboveGround));
    // Never inside a box: the feed's far tiles are cut coarsely (tops rounded up to 3 m) and the
    // ground box is wherever Mercer stands, so GTA's person can be inside what the guest has as
    // solid - and the engine pushed the stand-in out at up to 80 m/s and it died of it, 17 - 33 m
    // from him (seen with both games; GTA then killed its person too). At its making as well.
    // A car too (prototype_standin_quiet.txt, on by default): seen, 2026-11-26, a car stand-in put
    // back going 16.4 m/s straight up - its body started inside a box. Its origin is
    // kCarAboveGround over its wheels; the host's vehicle boxes do not count for it.
    if (!car || g_standinQuiet.load(std::memory_order_relaxed) != 0) {
        const float above = car ? kCarAboveGround : isProp(person) ? 0.0f : 1.0f;
        const float lift = feedLiftOut(person.host[0], person.host[1], person.host[2], above, car);
        if (lift > 0.0f) {
            person.host[1] += lift;
            if (std::find(g_contacts.lifted.begin(), g_contacts.lifted.end(), person.id) == g_contacts.lifted.end())
                g_contacts.lifted.push_back(person.id);
            const std::uint64_t now = GetTickCount64();
            if (now - person.liftSaidMs >= 3000) {
                person.liftSaidMs = now;
                BR_LOG_INFO("[people] %s %d: put %.2f m higher, on top of the feed's solid (GTA has them inside it)",
                            kindName(person), person.id, lift);
            }
        }
    }
    // A person who would have to go far up: where GTA has them, its physics off (see Person::inSolid).
    if (!isThing(person)) {
        const float up = person.host[1] - hostY;
        person.inSolid = up > (person.inSolid ? kSunkOut : kSunkIn);
        if (person.inSolid) person.host[1] = hostY;
    }
}

// --- The look a consumed person leaves him ---
// Prototype's disguise is its own: a consume copies the victim's TransformationDescription into
// Mercer's consume description, the "Disguise" slot takes it, and d-pad left turns him into it and
// back (seen, Prototype alone: the whole transformation with its effect, both ways). What the
// consume needs from the victim is a look (a StreamPackage) and a name; a Prototype pedestrian has
// both from its pedestrian type and its model, and a stand-in has neither - every stand-in answers
// with the one description of the bare pedestrian template (key 13B40B7B242EAD9E), which has no
// look and no name (seen: the consume then leaves a wedge on the HUD that d-pad left cannot use).
// So the person he takes in his hand gets them here, before he can consume them: that one
// description is given the look of one of Prototype's own civilian pedestrian types, the way the
// consume itself would take it from a pedestrian - the package named <type>_Disguise - and the
// type's name as its name. The types are read from the pedestrian manager ([0x11267760] + 0x170: a
// vector at +0x30 of 0x48-byte entries, the type's name at +0, its kind bits at +0x44; bit 0 = a
// civilian). Seen in the void: 11 civilian types, every <type>_Disguise package known to the
// content manager, each one loads and is drawn on him. Which of them are women was seen in the
// pictures and is the table below; a type not in the table is taken for a man.
constexpr std::uint64_t kPedestrianDescription = 0x13B40B7B242EAD9Eull;
constexpr std::uint64_t kFactionAlex = 0x006147828BC584E0ull;
// Whom he passes for in a civilian's disguise. "Anything but Alex" was wrong: seen with both games,
// a change of power (claws and the rest) drew the consumed person in his place too.
constexpr std::uint64_t kFactionCivilian = 0x8BA528A9AE0DB067ull;
// And in a soldier's: the engine's hash of "military" (seen, 10-19h).
constexpr std::uint64_t kFactionMilitary = 0xB9A1A37A01E4C225ull;
constexpr std::uintptr_t kNameDisguiseSuffix = 0x10D9D9A4u;   // "_Disguise"
constexpr std::uint64_t kWomenTypes[] = {0xC2A83C5BF56AD916ull, 0xC46978859B621788ull, 0xDAB027BC777D14C7ull};

// Each type's model too: the manager's vector of proto::NPCType* (+0x5A8 / +0x5AC), an NPCType
// holding its name at +0x28 and its render::DrawableArchetype at +0x14 (seen in the void: 12
// types, the 11 civilians among them). So the body a stand-in wears and the look its consume
// leaves are the same person.
struct PedLook {
    std::uint64_t type, package;
    bool woman;
    std::uint32_t model;   // render::DrawableArchetype, 0 = none found
};
PedLook g_pedLooks[16]{};   // game thread only
int g_pedLookCount = -1;    // -1 = not read yet
std::uint64_t g_pedLookReadMs = 0;

// Read again while there are none: seen with both games, the first read came before Prototype had
// its pedestrian types (`0 civilian pedestrian types`), and that stayed for the whole session.
void readPedLooks() {
    g_pedLookCount = 0;
    g_pedLookReadMs = GetTickCount64();
    const std::uint32_t manager = readU32(g_base + (kPedManager - kGhidraBase));
    if (manager < 0x10000) return;
    const std::uint32_t first = readU32(manager + 0x170 + 0x30), last = readU32(manager + 0x170 + 0x34);
    if (first < 0x10000 || last < first || (last - first) / 0x48 > 64) return;
    const std::uint32_t typesFirst = readU32(manager + 0x5A8), typesLast = readU32(manager + 0x5AC);
    const bool haveTypes = typesFirst >= 0x10000 && typesLast >= typesFirst && (typesLast - typesFirst) / 4 <= 64;
    for (std::uint32_t entry = first; entry < last && g_pedLookCount < 16; entry += 0x48) {
        std::uint64_t type = 0, package = 0;
        if ((readU32(entry + 0x44) & 1u) == 0 || !safeRead(entry, &type, sizeof(type)) || type == 0) continue;
        if (!engineNameHash(kNameDisguiseSuffix, &package, type)) continue;
        bool woman = false;
        for (const std::uint64_t one : kWomenTypes) woman = woman || one == type;
        std::uint32_t model = 0;
        for (std::uint32_t at = typesFirst; haveTypes && at < typesLast && model == 0; at += 4) {
            const std::uint32_t npcType = readU32(at);
            std::uint64_t name = 0;
            if (npcType >= 0x10000 && safeRead(npcType + 0x28, &name, sizeof(name)) && name == type) model = readU32(npcType + 0x14);
        }
        g_pedLooks[g_pedLookCount++] = PedLook{type, package, woman, model};
    }
    int women = 0, models = 0;
    for (int i = 0; i < g_pedLookCount; ++i) {
        women += g_pedLooks[i].woman;
        models += g_pedLooks[i].model >= 0x10000;
    }
    BR_LOG_INFO("[people] looks a consume can leave: %d civilian pedestrian types (%d women), %d with their model", g_pedLookCount, women,
                models);
}

// The civilian type a person is: one of the right sex, the same for the same id every time.
const PedLook* lookFor(std::int32_t id, bool woman) {
    if (g_pedLookCount < 0 || (g_pedLookCount == 0 && GetTickCount64() - g_pedLookReadMs > 3000)) readPedLooks();
    int fitting[16], count = 0;
    for (int i = 0; i < g_pedLookCount; ++i)
        if (g_pedLooks[i].woman == woman) fitting[count++] = i;
    if (count == 0) {
        for (int i = 0; i < g_pedLookCount; ++i) fitting[count++] = i;
    }
    if (count == 0) return nullptr;
    return &g_pedLooks[fitting[(static_cast<std::uint32_t>(id) * 2654435761u >> 16) % static_cast<std::uint32_t>(count)]];
}

// The person in his hand: the look his consume would leave, and whom he would pass for - a soldier
// (GTA's police, SWAT, army) leaves him military, as a consumed soldier does in Prototype: there
// the faction is the description's (+0x50), not the victim's.
void dressForConsume(std::int32_t id, bool woman, bool soldier) {
    const PedLook* found = lookFor(id, woman);
    if (found == nullptr) return;
    const PedLook& look = *found;
    const int result = setDescriptionLook(kPedestrianDescription, look.package, look.type, nullptr);
    const int faction = setDescriptionFaction(kPedestrianDescription, soldier ? kFactionMilitary : kFactionCivilian, nullptr);
    BR_LOG_INFO("[people] person %d (%s%s) in his hand: a consume would leave the look of the pedestrian type %08X%08X: %s; "
                "the %s faction: %s",
                id, woman ? "a woman" : "a man", soldier ? ", a soldier" : "", static_cast<std::uint32_t>(look.type >> 32),
                static_cast<std::uint32_t>(look.type),
                result == 1 ? "set" : result == 0 ? "the content manager has no such description or package" : "FAULTED (caught)",
                soldier ? "military" : "civilian", faction == 1 ? "set" : faction == 0 ? "no such description" : "FAULTED (caught)");
}

const char* personStateName(std::int32_t state) {
    return state == people::kFree ? "free" : state == people::kHeld ? "held" : state == people::kFlung ? "flung" : "consumed";
}

// --- What a death leaves behind ---
// Seen with both games (the human: "sometimes npcs leave behind corpses from prototype and cars
// sometimes leave behind the destroyed car from prototype"): his picture keeps every mesh of
// Prototype's within 40 m of him, and when a stand-in dies the engine can put something new
// there - a car's wreck (the log: "the engine removed its stand-in"), a body. So for a few seconds
// after a stand-in died by a blow or a throw, a game object that is new, lies where it died and can
// be grabbed (a wreck and a body can; his own spikes and tendrils cannot) is hidden with the
// engine's visibility message and then put far below the world, out of his way.
struct Grave {
    float at[3];
    std::uint64_t ms;
};
struct Leftover {
    std::uint32_t handle;
    std::uint64_t ms;
};
std::vector<Grave> g_graves;                 // game thread only
std::vector<Leftover> g_leftovers;           // game thread only
std::vector<std::uint32_t> g_objectsBefore;  // the handles of the last sweep, sorted
constexpr std::uint64_t kGraveMs = 6000;
constexpr float kGraveReach = 5.0f;
constexpr std::uint64_t kLeftoverSinkMs = 300;
constexpr float kSinkDepth = 900.0f;
constexpr std::uint32_t kHandleSlotsMax = 0x4000;

void digGrave(const float at[3], std::uint64_t now) { g_graves.push_back(Grave{{at[0], at[1], at[2]}, now}); }

// What sits in an object's grab slots (a soldier's rifle): proto::GetGrabSlotsMessage (0x10D9E09C,
// id 0x1F sub 3; out +0x0C: a vector of 0x10-byte slots, the handle at +8), as 0x103E99B0 reads it.
// Hidden with it: dropped at its death, the rifle was drawn in his picture (seen 10-20a).
constexpr std::uintptr_t kDescGetGrabSlots = 0x10D9E09Cu;
void hideCarried(std::uint32_t object, std::uint32_t table) {
    RawMessage slots{};
    if (sendRaw(false, object, kDescGetGrabSlots, 0x1F, 3, slots) != 1 || slots.w[0] < 0x10000) return;
    const std::uint32_t first = readU32(slots.w[0]), end = readU32(slots.w[0] + 4);
    if (first < 0x10000 || end < first || (end - first) / 0x10 > 16) return;
    for (std::uint32_t slot = first; slot < end; slot += 0x10) {
        const std::uint32_t handle = readU32(slot + 8);
        std::uint32_t carried = 0;
        if ((handle & 0xFFFFu) != 0xFFFFu && resolveHandle(table, handle, carried)) {
            RawMessage hide{};
            sendRaw(false, carried, kDescSetVisible, 8, 2, hide);
        }
    }
}

void hideObject(std::uint32_t object) {
    RawMessage hide{};
    sendRaw(false, object, kDescSetVisible, 8, 2, hide);
}

// Hidden and far below: of no more concern to his picture or his feet. The engine removes it when it likes.
void sinkStandin(std::uint32_t handle, std::uint32_t object, const float at[3]) {
    hideObject(object);
    callTeleport(scriptHandle(handle), at[0], at[1] - kSinkDepth, at[2], 0.0f, 0.0f, 1.0f);
}

std::vector<struct Person>& peopleList();

// Readable memory, asked of the OS once per region and sweep. Not per address: safeRead does that,
// and 16384 slots of it a sweep cost Prototype a fifth of its ticks (seen with both games: 50 ticks
// a second before the sweep, 40 with it). Not a guarded read either: this process' crash handler
// writes a full record for every fault, caught or not (seen: 4300 records from a few sweeps).
struct MemoryRegion {
    std::uint32_t begin, end;
    bool readable;
};
bool readableAt(std::vector<MemoryRegion>& known, std::uint32_t address, std::uint32_t size) {
    auto after = std::upper_bound(known.begin(), known.end(), address,
                                  [](std::uint32_t a, const MemoryRegion& region) { return a < region.begin; });
    if (after != known.begin()) {
        const MemoryRegion& region = *(after - 1);
        if (address < region.end) return region.readable && address + size <= region.end;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(static_cast<std::uintptr_t>(address)), &mbi, sizeof(mbi)) == 0) return false;
    MemoryRegion region{};
    region.begin = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(mbi.BaseAddress));
    region.end = region.begin + static_cast<std::uint32_t>(mbi.RegionSize);
    region.readable = mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0;
    if (region.end <= address) return false;
    known.insert(after, region);
    return region.readable && address + size <= region.end;
}

double g_sweepRunWorstMs = 0.0;   // the slowest run of the pass under way
bool isGunStandin(std::uint32_t handle);   // defined with g_gunStandins below

void sweepLeftovers(std::uint32_t table, std::uint32_t mercerObject, std::uint64_t now) {
    static std::uint64_t lastMs = 0;
    for (std::size_t i = 0; i < g_leftovers.size();) {
        if (now - g_leftovers[i].ms < kLeftoverSinkMs) {
            ++i;
            continue;
        }
        std::uint32_t object = 0;
        if (resolveHandle(table, g_leftovers[i].handle, object)) {
            float at[3] = {0.0f, 0.0f, 0.0f};
            const std::uint32_t matrix = readU32(object + 0x1C);
            if (matrix >= 0x10000 && safeRead(matrix + 0x34, at, sizeof(at))) sinkStandin(g_leftovers[i].handle, object, at);
        }
        g_leftovers.erase(g_leftovers.begin() + static_cast<std::ptrdiff_t>(i));
    }
    for (std::size_t i = 0; i < g_graves.size();) {
        if (now - g_graves[i].ms > kGraveMs) g_graves.erase(g_graves.begin() + static_cast<std::ptrdiff_t>(i));
        else ++i;
    }
    // One pass over the handle table is spread over several runs, kSweepSlotsPerRun slots each (seen 11-28:
    // the whole pass at once took 8 - 21 ms, five times a second in a fight - a hitch each time: "still drops
    // some"). A new pass starts once a second, five times a second while a death is fresh.
    constexpr std::uint32_t kSweepSlotsPerRun = 2048;
    static bool sweeping = false;
    static std::uint32_t cursor = 0;
    static std::vector<std::uint32_t> seen;
    static std::vector<MemoryRegion> regions;
    if (!sweeping) {
        if (now - lastMs < (g_graves.empty() ? 1000u : 200u)) return;
        lastMs = now;
        sweeping = true;
        cursor = 0;
        seen.clear();
        seen.reserve(g_objectsBefore.size() + 32);
    }
    regions.clear();   // asked of the OS afresh each run: memory can go between runs of one pass
    LARGE_INTEGER began{};
    QueryPerformanceCounter(&began);

    // Every live game object: the handle table's slots are {object, generation}; an object knows
    // its own handle at +0x58 and all of them share Mercer's class.
    const std::uint32_t vtable = readU32(mercerObject);
    struct Slot {
        std::uint32_t object;
        std::uint16_t generation, pad;
    };
    static Slot slots[256];
    const std::uint32_t stop = (std::min)(kHandleSlotsMax, cursor + kSweepSlotsPerRun);
    bool ended = false;
    for (std::uint32_t first = cursor; first < stop; first += 256) {
        if (!safeRead(table + first * 8, slots, sizeof(slots))) {
            ended = true;
            break;
        }
        for (std::uint32_t i = 0; i < 256; ++i) {
            const std::uint32_t object = slots[i].object;
            if (object < 0x10000) continue;
            const std::uint32_t handle = (first + i) | (static_cast<std::uint32_t>(slots[i].generation) << 16);
            if (!readableAt(regions, object, 0x5C)) continue;
            if (*reinterpret_cast<const std::uint32_t*>(static_cast<std::uintptr_t>(object)) != vtable ||
                *reinterpret_cast<const std::uint32_t*>(static_cast<std::uintptr_t>(object) + 0x58) != handle) {
                continue;
            }
            seen.push_back(handle);
        }
    }
    cursor = stop;
    if (!ended && cursor < kHandleSlotsMax) {   // more of this pass next run
        LARGE_INTEGER done{}, perSecond{};
        QueryPerformanceCounter(&done);
        QueryPerformanceFrequency(&perSecond);
        g_sweepRunWorstMs = (std::max)(g_sweepRunWorstMs, 1000.0 * static_cast<double>(done.QuadPart - began.QuadPart) / static_cast<double>(perSecond.QuadPart));
        return;
    }
    sweeping = false;
    std::sort(seen.begin(), seen.end());
    {
        LARGE_INTEGER done{}, perSecond{};
        QueryPerformanceCounter(&done);
        QueryPerformanceFrequency(&perSecond);
        const double ms = (std::max)(g_sweepRunWorstMs, 1000.0 * static_cast<double>(done.QuadPart - began.QuadPart) / static_cast<double>(perSecond.QuadPart));
        g_sweepRunWorstMs = 0.0;
        static double worst = 0.0;
        static std::uint64_t saidMs = 0;
        worst = (std::max)(worst, ms);
        if (now - saidMs >= 30000) {
            saidMs = now;
            BR_LOG_INFO("[people] the sweep for what a death leaves behind: %u live objects in %u regions of memory, %.2f ms at worst a run in the last 30 s (a pass spread over runs)",
                        static_cast<unsigned>(seen.size()), static_cast<unsigned>(regions.size()), worst);
            worst = 0.0;
        }
    }
    if (!g_graves.empty() && !g_objectsBefore.empty()) {
        const std::uint32_t mercerHandle = playerHandle();
        for (const std::uint32_t handle : seen) {
            if (handle == mercerHandle || std::binary_search(g_objectsBefore.begin(), g_objectsBefore.end(), handle)) continue;
            bool ours = false;
            for (const Person& person : peopleList()) ours = ours || person.handle == handle;
            // Our own new objects too (a review, 11-29): the rifles made for GTA's dropped guns lie by the
            // body, and a cut person's pieces are followed for the host; neither is a leftover to sink.
            ours = ours || isGunStandin(handle);
            for (const CutPiece& piece : g_cutPieces) ours = ours || piece.handle == handle;
            std::uint32_t object = 0;
            if (ours || !resolveHandle(table, handle, object)) continue;
            float at[3] = {0.0f, 0.0f, 0.0f};
            const std::uint32_t matrix = readU32(object + 0x1C);
            if (matrix < 0x10000 || !safeRead(matrix + 0x34, at, sizeof(at))) continue;
            bool close = false;
            for (const Grave& grave : g_graves) {
                const float dx = at[0] - grave.at[0], dy = at[1] - grave.at[1], dz = at[2] - grave.at[2];
                close = close || dx * dx + dy * dy + dz * dz < kGraveReach * kGraveReach;
            }
            if (!close) continue;
            RawMessage kind{};
            if (sendRaw(false, object, kDescGrabbableClass, 0x3C, 1, kind) != 1) continue;   // not a body, not a wreck
            std::uint32_t parent = kNoHandle;
            RawMessage attached{};
            if (sendRaw(true, object, kDescAttachmentState, 0xF, 6, attached) == 1 && attached.w[0] >= 0x10000) {
                safeRead(attached.w[0], &parent, sizeof(parent));
            }
            if (parent == mercerHandle) continue;   // something he has taken up
            hideObject(object);
            g_leftovers.push_back(Leftover{handle, now});
            BR_LOG_INFO("[people] left behind where a stand-in died: object 0x%08X (grabbable class %08X%08X) at (%.1f, %.1f, %.1f) - "
                        "hidden, then put %.0f m below",
                        handle, kind.w[1], kind.w[0], at[0], at[1], at[2], kSinkDepth);
        }
    }
    g_objectsBefore.swap(seen);
}

// --- Who he passes for ---
// proto::GetTransformationFactionMessage (0x10D9F3F8, id 0x1E sub 0xD): seen 006147828BC584E0 as
// himself and another name in a civilian's disguise. The host gets the id of the person whose
// consume filled the disguise, to draw that very person in his place.
constexpr std::uintptr_t kDescGetFaction = 0x10D9F3F8u;
std::int32_t g_lastConsumedId = 0;            // game thread only

// The people who died in Prototype, by id, and when their record went: not made again for
// kDeadIdMs while the host still lists them.
std::unordered_map<std::int32_t, std::uint64_t> g_deadIds;
constexpr std::uint64_t kDeadIdMs = 60000;

// Prototype's own list of military factions: the seven names 0x1047BAE0 (what
// go_IsFactionMilitary falls back on) compares with, filled in at start-up (seen: "military"
// B9A1A37A01E4C225, and the Soldier package's disguise passes for "commander" F8824B5203A81D12).
constexpr std::uintptr_t kMilitaryFactions[] = {0x1126B390u, 0x1126B3C8u, 0x1126B400u, 0x1126B3F8u,
                                                0x1126B3A8u, 0x1126B3D0u, 0x1126B3E0u};
bool isMilitaryFaction(std::uint64_t name) {
    for (const std::uintptr_t at : kMilitaryFactions) {
        std::uint64_t one = 0;
        if (safeRead(g_base + (at - kGhidraBase), &one, sizeof(one)) && one != 0 && one == name) return true;
    }
    return false;
}

// --- His skeleton ---
// A game object's pose is the value of the engine::Attribute<pure3d::Pose*> it carries (Mercer:
// at +0xB0, the value at +4). pure3d::Pose: +0x14 the joint count, +0x34 one 4x4 a joint in the
// object's own space, the position in the fourth row. All seen in the running game (MODLOG).
constexpr std::uintptr_t kPoseAttributeVtable = 0x10E80688u;
constexpr std::uintptr_t kPoseVtable = 0x10E54FB4u;
std::vector<std::int32_t> g_skeletonOut;      // guarded by g_peopleMutex
// The joints of the people in his hand (whole bodies): {id, then as g_skeletonOut} each.
std::vector<std::vector<std::int32_t>> g_posedOut;   // guarded by g_peopleMutex
std::vector<people::TurnRow> g_turnedOut;            // guarded by g_peopleMutex
std::vector<std::vector<std::int32_t>> g_cutOut;     // guarded by g_peopleMutex
std::atomic<bool> g_cutByHost{false};                // ClientFrame.cut_by_host

bool readPoseJoints(std::uint32_t object, std::uint32_t pose, std::vector<std::int32_t>& out);

// The joints the host wants, in the world: 9 numbers each (skeleton::kNumbersPerJoint). False = no pose.
bool readSkeleton(std::uint32_t object, std::vector<std::int32_t>& out) {
    out.clear();
    if (readU32(object + 0xB0) != static_cast<std::uint32_t>(g_base + (kPoseAttributeVtable - kGhidraBase))) return false;
    return readPoseJoints(object, readU32(object + 0xB4), out);
}

// The same for any body, by the address of its Attribute<pure3d::Pose*> (a whole-body stand-in's:
// its RenderBehaviour's +0xC).
bool readSkeletonAt(std::uint32_t object, std::uint32_t attribute, std::vector<std::int32_t>& out) {
    out.clear();
    if (attribute < 0x10000 || readU32(attribute) != static_cast<std::uint32_t>(g_base + (kPoseAttributeVtable - kGhidraBase))) return false;
    return readPoseJoints(object, readU32(attribute + 4), out);
}

// The bridged joints by name: pure3d::Skeleton (Pose +0x0C) has its joint count at +0x08 and a 64-bit
// name hash per joint behind +0x4C. The 67-joint biped's names of skeleton::kJoints are learnt from the
// first 67-joint skeleton read; another skeleton (seen 11-27: some of Prototype's pedestrians have 69
// joints - their pieces, when cut, could not be posed) is mapped by those names.
constexpr int kPoseJointsMax = 128;
std::mutex g_jointNamesMutex;
std::uint64_t g_bridgedNames[skeleton::kJointCount] = {};   // guarded
bool g_haveBridgedNames = false;                             // guarded
struct SkeletonMap {
    std::uint32_t skeleton;
    int index[skeleton::kJointCount];
    bool ok;
};
std::vector<SkeletonMap> g_skeletonMaps;   // guarded

bool bridgedIndices(std::uint32_t pose, std::uint32_t count, int out[skeleton::kJointCount]) {
    if (count == static_cast<std::uint32_t>(skeleton::kSourceJoints)) {
        for (int j = 0; j < skeleton::kJointCount; ++j) out[j] = skeleton::kJoints[j];
    }
    const std::uint32_t skel = readU32(pose + 0x0C);
    if (skel < 0x10000 || readU32(skel + 0x08) != count) return count == static_cast<std::uint32_t>(skeleton::kSourceJoints);
    const std::uint32_t names = readU32(skel + 0x4C);
    std::lock_guard<std::mutex> lock(g_jointNamesMutex);
    if (count == static_cast<std::uint32_t>(skeleton::kSourceJoints)) {
        if (!g_haveBridgedNames && names >= 0x10000) {
            std::uint64_t all[skeleton::kSourceJoints];
            if (safeRead(names, all, sizeof(all))) {
                for (int j = 0; j < skeleton::kJointCount; ++j) g_bridgedNames[j] = all[skeleton::kJoints[j]];
                g_haveBridgedNames = true;
                BR_LOG_INFO("[skel] the bridged joints' names learnt from a 67-joint skeleton (hips %016llX, head %016llX)",
                            static_cast<unsigned long long>(g_bridgedNames[skeleton::kHips]),
                            static_cast<unsigned long long>(g_bridgedNames[skeleton::kHead]));
            }
        }
        return true;
    }
    if (!g_haveBridgedNames || count > static_cast<std::uint32_t>(kPoseJointsMax) || names < 0x10000) return false;
    for (const SkeletonMap& m : g_skeletonMaps) {
        if (m.skeleton != skel) continue;
        if (m.ok) std::memcpy(out, m.index, sizeof(m.index));
        return m.ok;
    }
    SkeletonMap map{skel, {}, true};
    std::uint64_t all[kPoseJointsMax];
    if (!safeRead(names, all, count * sizeof(std::uint64_t))) map.ok = false;
    int missing = 0;
    for (int j = 0; j < skeleton::kJointCount && map.ok; ++j) {
        map.index[j] = -1;
        for (std::uint32_t k = 0; k < count; ++k) {
            if (all[k] == g_bridgedNames[j]) {
                map.index[j] = static_cast<int>(k);
                break;
            }
        }
        if (map.index[j] < 0) ++missing;
    }
    if (missing > 0) map.ok = false;
    BR_LOG_INFO("[skel] a %u-joint skeleton (0x%08X): the bridged joints %s by name%s", count, skel, map.ok ? "found" : "NOT all found",
                missing > 0 ? " (some missing)" : "");
    if (g_skeletonMaps.size() < 32) g_skeletonMaps.push_back(map);
    if (map.ok) std::memcpy(out, map.index, sizeof(map.index));
    return map.ok;
}

bool readPoseJoints(std::uint32_t object, std::uint32_t pose, std::vector<std::int32_t>& out) {
    out.clear();
    if (pose < 0x10000 || readU32(pose) != static_cast<std::uint32_t>(g_base + (kPoseVtable - kGhidraBase))) return false;
    const std::uint32_t count = readU32(pose + 0x14);
    if (count < 24 || count > static_cast<std::uint32_t>(kPoseJointsMax)) return false;
    int indices[skeleton::kJointCount];
    if (!bridgedIndices(pose, count, indices)) return false;
    thread_local float joints[kPoseJointsMax][16];   // the game thread and the draw side both read
    float world[16];
    const std::uint32_t matrices = readU32(pose + 0x34), matrix = readU32(object + 0x1C);
    if (matrices < 0x10000 || matrix < 0x10000 || !safeRead(matrices, joints, count * 64u) || !safeRead(matrix + 4, world, sizeof(world))) return false;
    out.reserve(skeleton::kJointCount * skeleton::kNumbersPerJoint);
    for (const int index : indices) {
        const float* m = joints[index];
        // Row vectors: a row of the joint's matrix through the object's matrix.
        const auto through = [&](const float* row, bool point, float scale) {
            for (int c = 0; c < 3; ++c) {
                float v = row[0] * world[c] + row[1] * world[4 + c] + row[2] * world[8 + c] + (point ? world[12 + c] : 0.0f);
                if (!std::isfinite(v)) v = 0.0f;
                out.push_back(static_cast<std::int32_t>(std::lround(v * scale)));
            }
        };
        through(m + 12, true, 100.0f);
        through(m, false, 1000.0f);
        through(m + 4, false, 1000.0f);
    }
    return true;
}

// Where the car stand-ins are, for the picture: the engine's visibility message does not hold
// (seen, Prototype alone: he lands on a hidden car, its windows break and the car is drawn until
// it is hidden again), so the draw side leaves out whatever mesh lies at one of these places.
std::mutex g_hiddenPlacesMutex;
float g_hiddenPlaces[people::kMax][4] = {};   // guarded
std::uint32_t g_hiddenMatrices[people::kMax] = {};   // guarded: each car's matrix, read again at the draw
unsigned g_hiddenPlaceCount = 0;              // guarded
std::atomic<unsigned> g_hiddenPlacesAny{0};
// By the host's size of car. 2 m more than the car itself (was 4 / 4.5 / 6 / 8): a dented car throws off its own
// parts - doors, bumpers, glass - and they were drawn 4.0 - 4.6 m from its place (the human, 11-29: "I still see
// them flash in sometimes when theyre being dented"; 119 `outside its hidden reach` lines, most 4.0 - 4.6 m).
constexpr float kCarHiddenReach[4] = {6.0f, 6.5f, 8.0f, 10.0f};
// A car or prop stand-in just removed is still hidden where it was for kGoneHiddenMs (game thread): the
// engine lets go of a destroyed object in its own time and it was drawn for a frame or two with no place
// hiding it (the human, 11-29: "a slight flash of the prototype car sometimes when running across cars" -
// running past cars swaps the four car stand-ins all the time).
struct GoneThing {
    float place[4];
    std::uint64_t ms;
};
std::vector<GoneThing> g_goneThings;
constexpr std::uint64_t kGoneHiddenMs = 1000;
std::atomic<std::int32_t> g_disguiseOut{0};
std::atomic<bool> g_disguiseHeld{false};   // the disguise has ended but the host still draws its body (disguiseNow)

// --- A whole body in his hand ---
// The bare pedestrian template is no body: no model, no pose, so nothing of the victim's own
// animation could reach GTA. Seen, Prototype alone (MODLOG session 31): the infected type's
// template C9B0D3B7EB8568DA makes a complete character (puppet, ragdoll, grab, consume, fight
// tree, RenderBehaviour) whose RenderBehaviour only lacks a model; given a civilian type's
// render::DrawableArchetype at its +0x2C (the engine's counted assignment) and
// engine::RenderCreateDrawableMessage (0x10D95CD8, id 7 sub 9; the RenderBehaviour's handler
// 0x10863060 builds the drawable, the pose and through it the puppet), it is that civilian,
// 67 joints, and in his grip it plays Prototype's own victim animation (hands on his arm, legs
// kicking). Given the model only once in his grip it stays in its rest pose - so at its making.
// Its infected AI went for Mercer (his health 70% -> 50%); proto::NoAIStateChangeMessage
// (0x10DF6FB8, id 0x2F sub 2, {bool no AI}: what ai_SetCharacterAIEnabled(h, false) sends)
// stopped that, and the victim animation still plays. Its ConsumableBehaviour (0x10D97994) has
// no TransformationDescription at +0x0C and gives 350 at +0x18; the bare template's has the
// pedestrian description and gives 450 (seen) - those are put in, so a consume does what it did.
// prototype_fullbody.txt: "0" = the bare template as before (default: whole bodies).
constexpr std::uint64_t kFullBodyTemplate = 0xC9B0D3B7EB8568DAull;
constexpr std::uintptr_t kRenderBehaviourVtable = 0x10E730C8u;
constexpr std::uintptr_t kTargetSelectionVtable = 0x10E009B4u;
constexpr std::uintptr_t kConsumableVtable = 0x10D97994u;
constexpr std::uintptr_t kDescCreateDrawable = 0x10D95CD8u;
constexpr std::uintptr_t kDescNoAI = 0x10DF6FB8u;
constexpr float kPedestrianConsumeHealth = 450.0f;
constexpr std::uint32_t kBehaviourReach = 0x8000;   // seen: a behaviour 0xBC0 - 0x3BE0 past its object

// A behaviour of this object by its vtable. The object's own list first: std::vector<Behaviour*> at
// +0x30 / +0x34 (seen: Mercer's 38, a stand-in's). Laid out after the object was only true for
// some (seen with both games: 12 of 30 whole bodies not made - their RenderBehaviour lay before
// the object or 0x75000 bytes after it); that scan stays as the fallback. Its +4 = the object.
std::uint32_t findBehaviour(std::uint32_t object, std::uintptr_t vtableGhidra) {
    const std::uint32_t vtable = static_cast<std::uint32_t>(g_base + (vtableGhidra - kGhidraBase));
    const std::uint32_t first = readU32(object + 0x30), last = readU32(object + 0x34);
    if (first >= 0x10000 && last > first && (last - first) / 4 <= 256) {
        std::uint32_t list[256];
        if (safeRead(first, list, last - first)) {
            for (std::uint32_t i = 0; i < (last - first) / 4; ++i)
                if (list[i] >= 0x10000 && readU32(list[i]) == vtable && readU32(list[i] + 4) == object) return list[i];
        }
    }
    std::uint32_t chunk[0x200 + 1];
    for (std::uint32_t at = 0; at < kBehaviourReach; at += 0x800) {
        if (!safeRead(object + at, chunk, sizeof(chunk))) return 0;
        for (std::uint32_t i = 0; i < 0x200; ++i)
            if (chunk[i] == vtable && chunk[i + 1] == object) return object + at + i * 4;
    }
    return 0;
}

// GTA's police and army stand in as Prototype's own soldiers: the template `Soldier` of the Soldier
// package, which the void has loaded (seen 10-20a: a GameObject with its whole AI - perception,
// target selection, aim, squad, threat, LOD - its body, its rifle and its consume). Its AI sleeps in
// the void: the AI LOD manager ([[0x11263AB0] + 0x10], entries of 0x50) freezes every AI outside a
// loaded world area when the entry's +0x28 byte is set (0x10388180, 0x10389360), and the void
// has none. Cleared every tick, the manager raises it itself (seen: drawn, its AI ticking, Mercer
// in its perception; disguised, hold RB then B from behind = Prototype's stealth consume).
constexpr std::uint64_t kSoldierTemplate = 0xDFF71B392C48D34Eull;

// The AI of this handle kept out of the void's freeze. False = the manager has no entry for it (yet).
bool keepAiAwake(std::uint32_t handle) {
    const std::uint32_t ai = readU32(g_base + (kAiManager - kGhidraBase));
    const std::uint32_t manager = ai >= 0x10000 ? readU32(ai + 0x10) : 0;
    if (manager < 0x10000) return false;
    const std::uint32_t first = readU32(manager), end = readU32(manager + 4);
    if (first < 0x10000 || end < first || (end - first) / 0x50 > 1024) return false;
    for (std::uint32_t e = first; e < end; e += 0x50) {
        if (readU32(e) != handle) continue;
        std::uint8_t freeze = 0;
        if (safeRead(e + 0x28, &freeze, 1) && freeze != 0) {
            const std::uint8_t zero = 0;
            safeWrite(e + 0x28, &zero, 1);
        }
        return true;
    }
    return false;
}

// Gives a stand-in made from kFullBodyTemplate its model, its quiet and its consume.
// Returns what went wrong, or nullptr.
const char* makeWholeBody(std::uint32_t object, const PedLook& look, std::uint32_t* poseOut) {
    if (look.model < 0x10000) return "the type has no model";
    const std::uint32_t render = findBehaviour(object, kRenderBehaviourVtable);
    if (render == 0) return "no RenderBehaviour";
    if (readU32(render + 0x2C) == 0 && assignShared(render + 0x2C, look.model) != 1) return "the model's assignment FAULTED (caught)";
    RawMessage create{};
    if (sendRaw(false, object, kDescCreateDrawable, 7, 9, create) != 1) return "RenderCreateDrawable not taken";
    RawMessage quiet{};
    quiet.w[0] = 1;
    sendRaw(false, object, kDescNoAI, 0x2F, 2, quiet);
    if (const std::uint32_t consumable = findBehaviour(object, kConsumableVtable); consumable != 0) {
        ContentCall description{};
        description.manager = readU32(g_base + (kContentManager - kGhidraBase));
        const std::uint32_t vtable = description.manager >= 0x10000 ? readU32(description.manager) : 0;
        description.lookup = vtable >= 0x10000 ? readU32(vtable + 0x14) : 0;
        description.caster = g_base + (kDescriptionCaster - kGhidraBase);
        description.key = kPedestrianDescription;
        if (description.lookup >= 0x10000 && findContent(&description) == 1) {
            assignShared(consumable + 0x0C, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(description.found)));
            safeWrite(consumable + 0x18, &kPedestrianConsumeHealth, sizeof(kPedestrianConsumeHealth));
        }
    }
    const std::uint32_t attribute = readU32(render + 0x0C);
    if (poseOut != nullptr) *poseOut = attribute >= 0x10000 ? readU32(attribute + 4) : 0;
    return nullptr;
}

// What making stand-ins costs (the [jobs] line): how many since the last line, and the slowest (ms).
std::uint32_t g_spawnCount = 0;
double g_spawnMaxMs = 0.0;
double jobsNowMs();

// Makes the stand-in for one person where the host has them. False = not made (logged once a second at most).
bool spawnPersonInner(Person& person);
bool spawnPerson(Person& person) {
    const double from = jobsNowMs();
    const bool made = spawnPersonInner(person);
    const double took = jobsNowMs() - from;
    ++g_spawnCount;
    if (took > g_spawnMaxMs) g_spawnMaxMs = took;
    if (took > 5.0)
        BR_LOG_INFO("[people] %s %d: its stand-in took %.1f ms to make%s (%s)", kindName(person), person.id, took,
                    (person.hostFlags & people::kSoldier) != 0 ? " - a soldier" : "", made ? "made" : "NOT made");
    return made;
}
bool spawnPersonInner(Person& person) {
    static std::uint32_t made = 0;
    static std::uint64_t saidMs = 0;
    StandinCall call{};
    call.manager = readU32(g_base + (kContentManager - kGhidraBase));
    const std::uint32_t vtable = call.manager >= 0x10000 ? readU32(call.manager) : 0;
    call.lookup = vtable >= 0x10000 ? readU32(vtable + 0x14) : 0;
    call.make = g_base + (kFnMakeObject - kGhidraBase);
    int result = -3;
    const PedLook* whole = nullptr;
    if (call.lookup >= 0x10000) {
        call.name = 0x50454F504C450000ull + (++made);
        call.at[0] = person.host[0];
        call.at[1] = person.host[1];
        call.at[2] = person.host[2];
        call.at[3] = 1.0f;
        call.facing[0] = person.hostFacing[0];
        call.facing[2] = person.hostFacing[1];
        if (call.facing[0] == 0.0f && call.facing[2] == 0.0f) call.facing[2] = 1.0f;
        const bool car = isCar(person);
        const bool prop = isProp(person);
        const int size = (person.hostFlags >> people::kCarSizeShift) & people::kCarSizeMask;
        whole = !car && !prop && g_fullBody.load(std::memory_order_relaxed) != 0 ? lookFor(person.id, (person.hostFlags & people::kWoman) != 0) : nullptr;
        if (whole != nullptr && whole->model < 0x10000) whole = nullptr;
        person.soldierBody = false;
        if (!car && !prop && (person.hostFlags & people::kSoldier) != 0) {
            call.key = kSoldierTemplate;
            result = makeStandin(&call);
            person.soldierBody = result == 1;
            if (result == 1) whole = nullptr;
        }
        for (int attempt = 0; attempt < (car ? 4 : prop ? people::kPropKinds : 1) && !person.soldierBody; ++attempt) {
            call.key = car ? kCarTemplates[kCarSizeOrder[size][attempt]] : prop ? kPropTemplates[kPropOrder[propKind(person)][attempt]] :
                       whole != nullptr ? kFullBodyTemplate : kPedestrianTemplate;
            result = makeStandin(&call);
            if (result != 0) break;
        }
    }
    std::uint32_t object = 0;
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    if (result == 1 && table >= 0x10000 && resolveHandle(table, call.out[0], object)) {
        person.handle = call.out[0];
        if (whole != nullptr) {
            std::uint32_t pose = 0;
            const char* wrong = makeWholeBody(object, *whole, &pose);
            if (wrong == nullptr) person.poseAttribute = readU32(findBehaviour(object, kRenderBehaviourVtable) + 0x0C);
            BR_LOG_INFO("[people] person %d: a whole body, the pedestrian type %08X%08X's model 0x%08X: %s%s (pose 0x%08X, %u joints)",
                        person.id, static_cast<std::uint32_t>(whole->type >> 32), static_cast<std::uint32_t>(whole->type), whole->model,
                        wrong == nullptr ? "made" : "NOT made - ", wrong == nullptr ? "" : wrong, pose, pose >= 0x10000 ? readU32(pose + 0x14) : 0u);
        }
        RawMessage hide{};   // GTA draws them; nothing of ours may show in his picture
        sendRaw(false, object, kDescSetVisible, 8, 2, hide);
        if ((person.hostFlags & people::kSoldier) != 0 && !isThing(person)) {
            // Prototype's own word for a soldier: what its perception, its disguise checks and
            // go_IsFactionMilitary read.
            const bool set = callSetFaction(scriptHandle(person.handle), "military");
            if (person.soldierBody) person.poseAttribute = readU32(findBehaviour(object, kRenderBehaviourVtable) + 0x0C);
            BR_LOG_INFO("[people] person %d is police or army: %s (%s; go_IsFactionMilitary %s; pose 0x%08X)", person.id,
                        person.soldierBody ? "one of Prototype's own soldiers (the template Soldier)" : "a soldier to Prototype (the bare template)",
                        set ? "go_SetFaction military" : "go_SetFaction FAULTED (caught)",
                        callIsFactionMilitary(scriptHandle(person.handle)) == 1 ? "yes" : "NO", person.poseAttribute);
        } else if (!isThing(person)) {
            // Everybody else is one of Prototype's civilians. A whole body is made from the infected
            // template and kept its faction: an awake soldier stand-in shot one dead (seen 10-25a,
            // none of Mercer's actions on it). Prototype's soldiers leave civilians alone.
            const bool set = callSetFaction(scriptHandle(person.handle), "civilian");
            BR_LOG_INFO("[people] person %d is a civilian to Prototype (%s)", person.id,
                        set ? "go_SetFaction civilian" : "go_SetFaction FAULTED (caught)");
        }
        if (isThing(person)) {
            // Nothing breaks it where it stands (a bump in passing); what his throw does to it is
            // GTA's object's business.
            RawMessage unhurt{};
            unhurt.w[0] = 1;
            sendRaw(false, object, kDescSetUndamageable, 0x14, 7, unhurt);
        }
        return true;
    }
    const std::uint64_t now = GetTickCount64();
    if (now - saidMs >= 1000) {
        saidMs = now;
        BR_LOG_WARN("[people] no stand-in for %s %d: %s", kindName(person), person.id,
                    result == 1 ? "made, but its handle names nothing" : result == 0 ? "the content manager has no such template" :
                    result == -3 ? "no content manager" : "the engine call FAULTED (caught)");
    }
    return false;
}

std::vector<Person>& peopleList() { return g_people; }

// Game thread.
// --- GTA's guns, Prototype's fire (the human, 11-27: "pickup gta guns and use them") ---
// Where GTA's people dropped a rifle-class gun (ClientFrame.guns; GTA's own drop is stopped), Prototype's
// own rifle (the Soldier package's template rifle001, 12B856284C91947B; grabbable class "firearm") is made
// there: his grab (B) takes it, LT aims, X fires - Prototype's ShootAction, its bullets hit the stand-ins
// (seen 11-27: the human grabbed one and killed GTA's people with it). While he holds one, its place and
// axes go to the host (ServerFrame.gun), which draws GTA's gun there and plays GTA's shot for each of his.
std::mutex g_gunsMutex;
std::vector<std::vector<std::int32_t>> g_hostGuns;   // guarded by g_gunsMutex
std::vector<std::int32_t> g_gunOut;                  // guarded by g_gunsMutex
std::vector<std::vector<std::int32_t>> g_gunsLyingOut;  // guarded by g_gunsMutex
constexpr std::uint64_t kRifleTemplate = 0x12B856284C91947Bull;   // rifle001
struct GunStandin {
    std::int32_t id, kind;
    std::uint32_t handle;
    std::uint64_t madeMs, listedMs;
    bool held;
};
std::vector<GunStandin> g_gunStandins;   // game thread
// A matrix read from the engine is used only if every number in it is finite (a review, 11-29: a NaN or
// infinity went through std::lround into the frame for the host, which is undefined).
bool finiteAll(const float* v, int count) {
    for (int i = 0; i < count; ++i)
        if (!std::isfinite(v[i])) return false;
    return true;
}
bool isGunStandin(std::uint32_t handle) {
    for (const GunStandin& g : g_gunStandins)
        if (g.handle == handle) return true;
    return false;
}
std::vector<std::int32_t> g_gunsTried;   // ids already made (or failed): made once each

void sinkStandin(std::uint32_t handle, std::uint32_t object, const float at[3]);
// What an object hangs on (engine::AttachmentGetAttachmentStateMessage), kNoHandle for nothing.
std::uint32_t attachedTo(std::uint32_t object) {
    std::uint32_t parent = kNoHandle;
    RawMessage attached{};
    if (sendRaw(true, object, kDescAttachmentState, 0xF, 6, attached) == 1 && attached.w[0] >= 0x10000) safeRead(attached.w[0], &parent, sizeof(parent));
    return parent;
}

void runGunsJob() {
    std::vector<std::vector<std::int32_t>> host;
    {
        std::lock_guard<std::mutex> lock(g_gunsMutex);
        host = g_hostGuns;
    }
    const std::uint64_t now = GetTickCount64();
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    if (table < 0x10000) return;
    // New guns from the host: one of Prototype's rifles at each - within kGunMakeReach of him and at most
    // kGunsLyingMax lying about (seen 11-28: a fresh Prototype made 41 at once for the host's two-minute list,
    // each a physics object; the context's own share started near 240).
    constexpr float kGunMakeReach = 40.0f, kGunKeepReach = 60.0f;
    constexpr int kGunsLyingMax = 6;
    Vec3 me{};
    const bool haveMe = playerPosition(me);
    int lyingNow = 0;
    for (const GunStandin& g : g_gunStandins) lyingNow += g.held ? 0 : 1;
    for (const auto& row : host) {
        if (row.size() < 5) continue;
        const std::int32_t id = row[0];
        bool known = false;
        for (GunStandin& g : g_gunStandins)
            if (g.id == id) {
                g.listedMs = now;
                known = true;
            }
        if (known || std::find(g_gunsTried.begin(), g_gunsTried.end(), id) != g_gunsTried.end()) continue;
        {
            const float dx = row[2] * 0.01f - me.x, dz = row[4] * 0.01f - me.z;
            if (!haveMe || dx * dx + dz * dz > kGunMakeReach * kGunMakeReach || lyingNow >= kGunsLyingMax) continue;
            ++lyingNow;
        }
        g_gunsTried.push_back(id);
        if (g_gunsTried.size() > 256) g_gunsTried.erase(g_gunsTried.begin());
        StandinCall call{};
        call.manager = readU32(g_base + (kContentManager - kGhidraBase));
        const std::uint32_t vtable = call.manager >= 0x10000 ? readU32(call.manager) : 0;
        call.lookup = vtable >= 0x10000 ? readU32(vtable + 0x14) : 0;
        call.make = g_base + (kFnMakeObject - kGhidraBase);
        if (call.lookup < 0x10000) continue;
        static std::uint32_t made = 0;
        call.name = 0x47554E0000000000ull + (++made);   // "GUN" and a number: a name of our own
        call.key = kRifleTemplate;
        call.at[0] = row[2] * 0.01f;
        call.at[1] = row[3] * 0.01f + 0.3f;
        call.at[2] = row[4] * 0.01f;
        call.at[3] = 1.0f;
        call.facing[2] = 1.0f;
        const int result = makeStandin(&call);
        std::uint32_t object = 0;
        const bool ok = result == 1 && resolveHandle(table, call.out[0], object);
        if (ok) g_gunStandins.push_back({id, row[1], call.out[0], now, now, false});
        BR_LOG_INFO("[gun] GTA's ped %d dropped a gun (kind %d): Prototype's rifle %s at (%.1f, %.1f, %.1f)%s", static_cast<int>(id),
                    static_cast<int>(row[1]), ok ? "made" : "NOT made", call.at[0], call.at[1], call.at[2], ok ? "" : " (template not loaded?)");
    }
    // Which one he holds; the ones the host no longer lists (and he does not hold) go.
    std::vector<std::int32_t> out;
    std::vector<std::vector<std::int32_t>> lying;
    const std::uint32_t him = playerHandle();
    for (auto it = g_gunStandins.begin(); it != g_gunStandins.end();) {
        std::uint32_t object = 0;
        if (!resolveHandle(table, it->handle, object)) {
            BR_LOG_INFO("[gun] Prototype's rifle for GTA's ped %d is gone", static_cast<int>(it->id));
            it = g_gunStandins.erase(it);
            continue;
        }
        const bool held = attachedTo(object) == him && him != 0;
        if (held != it->held) {
            it->held = held;
            BR_LOG_INFO("[gun] the rifle for GTA's ped %d: %s", static_cast<int>(it->id), held ? "in his hands" : "out of his hands");
        }
        if (held && out.empty()) {
            if (now - g_fireButtonMs.load(std::memory_order_relaxed) < 120) g_mercerShots.fetch_add(1, std::memory_order_relaxed);
            const std::uint32_t matrix = readU32(object + 0x1C);
            float m[16] = {};
            if (matrix >= 0x10000 && safeRead(matrix + 4, m, sizeof(m)) && finiteAll(m, 16)) {
                out = {it->id, it->kind, static_cast<std::int32_t>(std::lround(m[12] * 100.0f)), static_cast<std::int32_t>(std::lround(m[13] * 100.0f)),
                       static_cast<std::int32_t>(std::lround(m[14] * 100.0f))};
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c) out.push_back(static_cast<std::int32_t>(std::lround(m[r * 4 + c] * 1000.0f)));
                out.push_back(static_cast<std::int32_t>(g_mercerShots.load(std::memory_order_relaxed)));
                // Who he has locked on (a mirrored person: the host's ped), 0 for nobody: GTA's bullet goes there.
                std::int32_t aim = 0;
                std::uint32_t mercer = 0;
                if (him != 0 && resolveHandle(table, him, mercer)) {
                    const std::uint32_t target = askHandle(mercer, kDescTarget, 0x20, 0);
                    for (const Person& p : g_people)
                        if (target != 0 && p.handle == target) aim = p.id;
                }
                out.push_back(aim);
                // His two hands (side A, side B), from his own pose - for the host's log of where they are on
                // GTA's model. His whole pose is read for them: every 200 ms, not every run (guns 1.45 ms a run
                // in fights while he held one, [jobs] 11-28).
                static std::vector<std::int32_t> joints;
                static std::uint64_t handsMs = 0;
                static bool haveHands = false;
                if (mercer != 0 && now - handsMs >= 200) {
                    handsMs = now;
                    haveHands = readPoseJoints(mercer, readU32(mercer + 0xB4), joints);
                }
                if (haveHands) {
                    for (const int j : {skeleton::kHandA, skeleton::kHandB})
                        for (int k = 0; k < 3; ++k) out.push_back(joints[j * skeleton::kNumbersPerJoint + k]);
                }
            }
        }
        if (!held) {
            const std::uint32_t matrix = readU32(object + 0x1C);
            float m[16] = {};
            if (matrix >= 0x10000 && safeRead(matrix + 4, m, sizeof(m)) && finiteAll(m, 16)) {
                std::vector<std::int32_t> row = {it->id, it->kind, static_cast<std::int32_t>(std::lround(m[12] * 100.0f)),
                                                 static_cast<std::int32_t>(std::lround(m[13] * 100.0f)), static_cast<std::int32_t>(std::lround(m[14] * 100.0f))};
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c) row.push_back(static_cast<std::int32_t>(std::lround(m[r * 4 + c] * 1000.0f)));
                lying.push_back(std::move(row));
            }
        }
        const bool listed = now - it->listedMs < 3000;
        // Far from him: destroyed, and made again if he comes back while the host still lists it.
        if (!held && listed && haveMe) {
            float at[3] = {};
            if (handleAt(it->handle, at) && (at[0] - me.x) * (at[0] - me.x) + (at[2] - me.z) * (at[2] - me.z) > kGunKeepReach * kGunKeepReach) {
                hideObject(object);
                destroyObject(it->handle);
                const std::int32_t farId = it->id;
                g_gunsTried.erase(std::remove(g_gunsTried.begin(), g_gunsTried.end(), farId), g_gunsTried.end());
                BR_LOG_INFO("[gun] the rifle for GTA's ped %d: over %.0f m from him - destroyed (made again if he comes back)", static_cast<int>(farId),
                            kGunKeepReach);
                it = g_gunStandins.erase(it);
                continue;
            }
        }
        if (!held && !listed && now - it->madeMs > 3000) {
            // Destroyed, not sunk: a sunk rifle kept its place in the physics context for good (seen 11-28:
            // 555 sunk over the day, 24 in one short session; the context's own share grew to ~240 and an
            // X + Y move pushed it past 512 - the fourth hang). It is ours, made by makeStandin.
            hideObject(object);
            const int result = destroyObject(it->handle);
            BR_LOG_INFO("[gun] the rifle for GTA's ped %d: no longer listed by the host - destroyed (%s)", static_cast<int>(it->id),
                        result == 1 ? "ok" : result == 0 ? "no object manager" : "FAULTED (caught)");
            it = g_gunStandins.erase(it);
            continue;
        }
        ++it;
    }
    std::lock_guard<std::mutex> lock(g_gunsMutex);
    g_gunOut.swap(out);
    g_gunsLyingOut.swap(lying);
}

// [people-perf]: the people job's phases (avg / max ms over 3 s) - spawns, every stand-in's tick, faction /
// disguise / held joints, the cut pieces, the rows for the host. Seen 11-28: single runs of 34 - 42 ms in fights
// with no stand-in made that second.
double jobsNowMs();
double g_peopleSum[5] = {}, g_peopleMax[5] = {};
std::uint32_t g_putsDone = 0, g_putsSkipped = 0;   // stand-ins put where the host has them / left as they were
double g_putSumMs = 0.0;
std::uint32_t g_peopleRuns = 0;
void peopleMark(int part, double& from) {
    const double t = jobsNowMs(), d = t - from;
    g_peopleSum[part] += d;
    if (d > g_peopleMax[part]) g_peopleMax[part] = d;
    from = t;
    if (part != 4) return;
    ++g_peopleRuns;
    static double saidMs = 0.0;
    if (t - saidMs < 3000.0) return;
    if (saidMs > 0.0 && g_peopleRuns > 0) {
        static const char* const names[5] = {"host list + spawns", "each stand-in", "faction / disguise / held", "cut pieces", "rows"};
        char line[400];
        int used = std::snprintf(line, sizeof(line), "[people-perf] %u runs, %u stand-ins | avg / max ms:", g_peopleRuns,
                                 static_cast<unsigned>(g_people.size()));
        for (int k = 0; k < 5; ++k) {
            used += std::snprintf(line + used, sizeof(line) - used, " %s %.2f / %.1f;", names[k], g_peopleSum[k] / g_peopleRuns, g_peopleMax[k]);
            g_peopleSum[k] = g_peopleMax[k] = 0.0;
        }
        std::snprintf(line + used, sizeof(line) - used, " puts %u (%.2f ms in all), %u not needed", g_putsDone, g_putSumMs, g_putsSkipped);
        BR_LOG_INFO("%s", line);
    }
    g_putsDone = g_putsSkipped = 0;
    g_putSumMs = 0.0;
    saidMs = t;
    g_peopleRuns = 0;
}

void runPeopleJob() {
    static std::uint64_t lastMs = 0, saidMs = 0;
    static bool wasOn = false;
    const std::uint64_t now = GetTickCount64();
    if (now - lastMs < 8) return;
    lastMs = now;

    std::vector<HostPerson> host;
    bool on = false;
    {
        std::lock_guard<std::mutex> lock(g_peopleMutex);
        on = g_hostPeopleOn && now - g_hostPeopleMs < kHostPeopleStaleMs;
        if (on) host = g_hostPeople;
    }
    const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
    std::uint32_t mercer = 0;
    Vec3 him{};
    const bool haveMercer = table >= 0x10000 && resolvePlayer(table, mercer) && playerPosition(him);

    // The self-test stands in for the host.
    static Vec3 testCentre{}, testFront{};
    static float testAway[2] = {0.0f, -1.0f};   // "N M 2"/"N M 3": the first one faces away from him, this way
    static std::uint64_t testStartMs = 0;
    static std::uint64_t testGoneMs[people::kMax] = {};
    static int testRound[people::kMax] = {};
    const int testCars = on ? 0 : g_carsTest.load(std::memory_order_relaxed);
    const int testProps = on ? 0 : g_propsTest.load(std::memory_order_relaxed);
    const int test = on ? 0 : g_peopleTest.load(std::memory_order_relaxed);
    const std::int32_t soldierTest = g_soldiersTest.load(std::memory_order_relaxed);
    const bool backTest = g_backTest.load(std::memory_order_relaxed) != 0;
    const bool priorityTest = g_priorityTest.load(std::memory_order_relaxed) != 0;
    static std::uint64_t carGoneMs[people::kCarsMax] = {};
    static int carRound[people::kCarsMax] = {};
    static Vec3 carCentre{};
    static float carAhead[2] = {0.0f, -1.0f};
    static bool carsPlaced = false;
    if (testCars > 0 && haveMercer) {
        if (!carsPlaced) {
            carsPlaced = true;
            carCentre = him;
            float heading = 0.0f;
            playerHeading(heading);
            carAhead[0] = std::sin(heading * 3.14159265f / 180.0f);
            carAhead[1] = -std::cos(heading * 3.14159265f / 180.0f);
            std::memset(carGoneMs, 0, sizeof(carGoneMs));
        }
        for (int i = 0; i < testCars; ++i) {
            std::int32_t id = 2000 + i + 100 * carRound[i];
            bool known = false;
            for (const Person& person : g_people) {
                if (person.id != id) continue;
                known = true;
                if ((person.dead || person.state == people::kFlung) && carGoneMs[i] == 0) carGoneMs[i] = now;   // thrown: as GTA's wreck
            }
            if (carGoneMs[i] != 0) {
                if (now - carGoneMs[i] > 15000) {
                    carGoneMs[i] = 0;
                    id = 2000 + i + 100 * ++carRound[i];
                } else if (now - carGoneMs[i] > 6000 || !known) {
                    continue;
                }
            }
            // The first one across his way 3.2 m ahead (its side within reach), the others in a row behind it;
            // sizes in turn. As the host would send it: its origin 0.55 m above the ground he stands on.
            const float ahead = 3.2f + 4.5f * static_cast<float>(i);
            host.push_back(HostPerson{id, {carCentre.x + carAhead[0] * ahead, carCentre.y - 1.2f + 0.55f, carCentre.z + carAhead[1] * ahead},
                                      {-carAhead[1], carAhead[0]}, people::kCar | (((i + carRound[i]) & people::kCarSizeMask) << people::kCarSizeShift)});
        }
        on = true;
    } else if (testCars == 0) {
        carsPlaced = false;
    }
    // Made-up loose objects: the first 1.6 m in front of him, the others a step further on each,
    // kinds in turn; one he threw is listed again in its place 8 s later (as GTA's would be, back
    // in reach). As the host sends them: the middle of the base, on the ground he stands on.
    static Vec3 propCentre{};
    static float propAhead[2] = {0.0f, -1.0f};
    static bool propsPlaced = false;
    static std::uint64_t propGoneMs[people::kPropKinds] = {};
    static int propRound[people::kPropKinds] = {};
    if (testProps > 0 && haveMercer) {
        if (!propsPlaced) {
            propsPlaced = true;
            propCentre = him;
            float heading = 0.0f;
            playerHeading(heading);
            propAhead[0] = std::sin(heading * 3.14159265f / 180.0f);
            propAhead[1] = -std::cos(heading * 3.14159265f / 180.0f);
            std::memset(propGoneMs, 0, sizeof(propGoneMs));
        }
        for (int i = 0; i < testProps; ++i) {
            std::int32_t id = 3000 + i + 100 * propRound[i];
            for (const Person& person : g_people) {
                if (person.id == id && person.state != people::kFree && propGoneMs[i] == 0) propGoneMs[i] = now;
            }
            if (propGoneMs[i] != 0) {
                if (now - propGoneMs[i] > 8000) {
                    propGoneMs[i] = 0;
                    id = 3000 + i + 100 * ++propRound[i];
                } else {
                    bool known = false;
                    for (const Person& person : g_people) known |= person.id == id;
                    if (known) {
                        // still Prototype's: listed where it is, as the host lists what is in his hand
                        for (const Person& person : g_people) {
                            if (person.id == id)
                                host.push_back(HostPerson{id, {person.at[0], person.at[1], person.at[2]}, {person.facing[0], person.facing[1]},
                                                          people::kProp | (i << people::kPropKindShift)});
                        }
                    }
                    continue;
                }
            }
            const float ahead = 1.6f + 1.8f * static_cast<float>(i);
            host.push_back(HostPerson{id, {propCentre.x + propAhead[0] * ahead, propCentre.y - 1.0f, propCentre.z + propAhead[1] * ahead},
                                      {-propAhead[1], propAhead[0]}, people::kProp | (i << people::kPropKindShift)});
        }
        on = true;
    } else if (testProps == 0) {
        propsPlaced = false;
    }
    if (test > 0 && haveMercer) {
        auto inFront = [&]() {
            float heading = 0.0f;
            playerHeading(heading);
            const float radians = heading * 3.14159265f / 180.0f;
            testFront = Vec3{him.x + std::sin(radians) * 1.3f, him.y, him.z - std::cos(radians) * 1.3f};
            testAway[0] = std::sin(radians);
            testAway[1] = -std::cos(radians);
        };
        if (testStartMs == 0) {
            testStartMs = now;
            testCentre = him;
            inFront();
            std::memset(testGoneMs, 0, sizeof(testGoneMs));
        }
        for (int i = 0; i < test; ++i) {
            std::int32_t id = 1000 + i + 100 * testRound[i];
            for (const Person& person : g_people) {
                if (person.id == id && (person.dead || person.state == people::kConsumed) && testGoneMs[i] == 0) testGoneMs[i] = now;
            }
            if (testGoneMs[i] != 0) {
                if (now - testGoneMs[i] > 12000) {   // someone new in its place
                    testGoneMs[i] = 0;
                    id = 1000 + i + 100 * ++testRound[i];
                    if (i == 0) inFront();
                } else if (now - testGoneMs[i] > 2000) {
                    continue;                        // the host no longer lists the dead
                }
            }
            if (i == 0) {
                const float facing[2] = {backTest ? testAway[0] : 0.0f, backTest ? testAway[1] : 1.0f};
                host.push_back(HostPerson{id, {testFront.x, testFront.y, testFront.z}, {facing[0], facing[1]},
                                          ((id / 100) & 1) | (priorityTest ? 0 : soldierTest)});
                continue;
            }
            if (i == 1 && priorityTest) {
                // Which of the two his lock-on and auto target take is Prototype's target priority.
                const Vec3 at{testCentre.x + testAway[0] * 3.0f - testAway[1] * 1.0f, testCentre.y,
                              testCentre.z + testAway[1] * 3.0f + testAway[0] * 1.0f};
                host.push_back(HostPerson{id, {at.x, at.y, at.z}, {-testAway[0], -testAway[1]}, people::kSoldier});
                continue;
            }
            const float radius = 1.8f + 1.2f * static_cast<float>(i);
            const float angle = static_cast<float>(now - testStartMs) * 0.001f * (1.2f / radius) + 2.1f * static_cast<float>(i);
            host.push_back(HostPerson{id, {testCentre.x + std::cos(angle) * radius, testCentre.y, testCentre.z + std::sin(angle) * radius},
                                      {-std::sin(angle), std::cos(angle)}, soldierTest});
        }
        on = true;
    } else if (test == 0) {
        testStartMs = 0;
    }

    if (!on) {
        g_disguiseOut.store(0, std::memory_order_relaxed);
        if (wasOn || !g_people.empty()) {
            for (Person& person : g_people) destroyObject(person.handle);
            BR_LOG_INFO("[people] the mirror is off: %u stand-ins removed", static_cast<unsigned>(g_people.size()));
            g_people.clear();
            g_hiddenPlacesAny.store(0, std::memory_order_relaxed);
            // A review, 11-29: the joints, held bodies and cut pieces kept their last contents and went out in
            // every ServerFrame after the mirror was off; so did the cut pieces' places on the draw side.
            g_lastConsumedId = 0;
            d3d9hook::setExtraBodies(nullptr, 0);
            std::lock_guard<std::mutex> lock(g_peopleMutex);
            g_peopleOut.clear();
            g_turnedOut.clear();
            g_posedOut.clear();
            g_cutOut.clear();
            g_skeletonOut.clear();
        }
        wasOn = false;
        return;
    }
    if (!haveMercer) return;
    if (!wasOn) BR_LOG_INFO("[people] the mirror is on%s", test + testCars > 0 ? " (self-test)" : "");
    wasOn = true;

    float floorY = 0.0f;
    const bool haveFloor = guestVoidFloor(floorY);
    double pf = jobsNowMs();
    bool spawned = false;
    for (const HostPerson& listed : host) {
        Person* person = nullptr;
        for (Person& known : g_people)
            if (known.id == listed.id) person = &known;
        if (person == nullptr) {
            if (spawned || g_people.size() >= static_cast<std::size_t>(people::kMax)) continue;   // one new stand-in a tick
            // Dead in Prototype is dead: the host may list a body a while longer (seen 10-25a: a
            // soldier killed by his claws made again, alive and firing). The self-test reuses its ids.
            if (test + testCars == 0) {
                const auto died = g_deadIds.find(listed.id);
                if (died != g_deadIds.end() && now - died->second < kDeadIdMs) continue;
            }
            Person fresh{};
            fresh.id = listed.id;
            std::memcpy(fresh.host, listed.at, sizeof(fresh.host));
            std::memcpy(fresh.hostFacing, listed.facing, sizeof(fresh.hostFacing));
            fresh.hostFlags = listed.flags;
            settleHostPlace(fresh, haveFloor, floorY);
            spawned = true;
            if (!spawnPerson(fresh)) continue;
            fresh.state = people::kFree;
            fresh.seenMs = fresh.stateMs = now;
            fresh.health = fresh.fullHealth = -1.0f;
            std::memcpy(fresh.at, fresh.host, sizeof(fresh.at));
            std::memcpy(fresh.sample, fresh.host, sizeof(fresh.sample));
            fresh.sampleMs = now;
            g_people.push_back(fresh);
            // Hidden from its first frame: the places are rebuilt only at the end of this run, and the draw side
            // does not wait for it.
            if (isThing(fresh)) {
                std::lock_guard<std::mutex> lock(g_hiddenPlacesMutex);
                if (g_hiddenPlaceCount < static_cast<unsigned>(people::kMax)) {
                    g_hiddenMatrices[g_hiddenPlaceCount] = 0u;
                    float* place = g_hiddenPlaces[g_hiddenPlaceCount++];
                    std::memcpy(place, fresh.host, 3 * sizeof(float));
                    place[3] = isProp(fresh) ? kPropHiddenReach[propKind(fresh)]
                                             : kCarHiddenReach[(fresh.hostFlags >> people::kCarSizeShift) & people::kCarSizeMask];
                    g_hiddenPlacesAny.store(g_hiddenPlaceCount, std::memory_order_relaxed);
                }
            }
            BR_LOG_INFO("[people] %s %d: stand-in made at (%.1f, %.1f, %.1f), %u now", kindName(fresh), fresh.id, fresh.host[0],
                        fresh.host[1], fresh.host[2], static_cast<unsigned>(g_people.size()));
            continue;
        }
        std::memcpy(person->host, listed.at, sizeof(person->host));
        std::memcpy(person->hostFacing, listed.facing, sizeof(person->hostFacing));
        person->hostFlags = listed.flags;
        // Never inside our ground: a person lower than Mercer's ground stands on it instead.
        settleHostPlace(*person, haveFloor, floorY);
        person->seenMs = now;
    }

    peopleMark(0, pf);
    const std::uint32_t mercerHandle = playerHandle();
    for (std::size_t i = 0; i < g_people.size();) {
        Person& person = g_people[i];
        std::uint32_t object = 0;
        const bool unseen = now - person.seenMs > kPeopleUnseenMs;
        const char* gone = nullptr;
        if (!resolveHandle(table, person.handle, object)) {
            if (person.state == people::kHeld && !isThing(person)) {
                // Taken out of his hand by the engine itself: a stealth consume removes its victim
                // before it has been dead in his grip for kConsumedAfterMs (seen 10-20a). Consumed,
                // and said so to the host for as long as a consume is.
                BR_LOG_INFO("[people] %s %d: held -> consumed (the engine took its stand-in out of his hand: a stealth consume)",
                            kindName(person), person.id);
                person.state = people::kConsumed;
                person.stateMs = now;
                person.dead = true;
                g_lastConsumedId = person.id;
            }
            if (person.state == people::kConsumed && now - person.stateMs <= kConsumedKeepMs) {
                ++i;
                continue;
            }
            if (person.dead && !isThing(person)) {
                // Died in Prototype and taken away by the engine (a soldier's body is swapped for its
                // corpse). The host still lists them while they fall, so they are kept as dead, without
                // a stand-in, for as long as a consume is: seen 10-25a, re-made at once - a living
                // soldier where the corpse lay, hostile to Mercer.
                if (person.goneMs == 0) {
                    person.goneMs = now;
                    digGrave(person.at, now);
                    BR_LOG_INFO("[people] %s %d: dead, and the engine took its stand-in away - kept as dead, not made again",
                                kindName(person), person.id);
                }
                if (now - person.goneMs <= kConsumedKeepMs) {
                    ++i;
                    continue;
                }
            }
            gone = "the engine removed its stand-in";
            if (person.goneMs == 0) digGrave(person.at, now);
        } else if (person.state == people::kConsumed) {
            if (now - person.stateMs > kConsumedKeepMs) {
                destroyObject(person.handle);
                gone = "consumed";
            }
        } else if (unseen && person.state == people::kFree) {
            destroyObject(person.handle);
            gone = person.dead ? "dead, no longer listed" : "no longer listed";
        } else if (isCar(person) && person.dead && person.state == people::kFree) {
            // A wreck is of no use to his grab. One he threw is reported dead for a moment first;
            // one that died where it stood (his blows on cars are still GTA's) just gets a new stand-in.
            if (person.wreckMs == 0) person.wreckMs = now;
            if (!person.everHeld || now - person.wreckMs > kWreckSaidMs) {
                // Not destroyed by us: the engine swaps a dead car for its wreck in its own time
                // (seen: "the engine removed its stand-in"), and two removals of one object are
                // not worth finding out about.
                if (person.saidWreck) destroyObject(person.handle);   // whole, and ours to remove
                else sinkStandin(person.handle, object, person.at);
                gone = person.saidWreck ? "thrown: a wreck on the host's side" :
                       person.everHeld ? "a wreck he threw, put far below" : "a wreck, put far below; a new one if the host still lists the car";
            }
        } else if (isProp(person) && person.dead && person.state == people::kFree) {
            destroyObject(person.handle);
            gone = "broken in Prototype; a new one if the host still lists it";
        }
        if (gone != nullptr) {
            if (isThing(person)) {
                const float reach = isProp(person) ? kPropHiddenReach[propKind(person)]
                                                   : kCarHiddenReach[(person.hostFlags >> people::kCarSizeShift) & people::kCarSizeMask];
                g_goneThings.push_back(GoneThing{{person.at[0], person.at[1], person.at[2], reach}, now});
            }
            BR_LOG_INFO("[people] %s %d: stand-in removed (%s), %u left", kindName(person), person.id, gone,
                        static_cast<unsigned>(g_people.size() - 1));
            if (person.dead && !isThing(person)) g_deadIds[person.id] = now;
            g_people.erase(g_people.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;

        float m[16] = {};
        const std::uint32_t matrix = readU32(object + 0x1C);
        if (matrix >= 0x10000 && safeRead(matrix + 4, m, sizeof(m)) && finiteAll(m, 16)) {   // else its last place
            person.at[0] = m[12];
            person.at[1] = m[13];
            person.at[2] = m[14];
            person.facing[0] = -m[8];    // its forward is the matrix' -z, as Mercer's is
            person.facing[1] = -m[10];
            for (int k = 0; k < 3; ++k) {
                person.forward[k] = -m[8 + k];
                person.up[k] = m[4 + k];
            }
        }
        std::uint32_t parent = kNoHandle;
        RawMessage attached{};
        if (sendRaw(true, object, kDescAttachmentState, 0xF, 6, attached) == 1 && attached.w[0] >= 0x10000) {
            safeRead(attached.w[0], &parent, sizeof(parent));
        }
        const bool inHand = parent == mercerHandle && (parent & 0xFFFFu) != 0xFFFFu;
        ObjectMessage get{};
        get.descriptor = static_cast<std::uint32_t>(g_base + (kDescGetHealth - kGhidraBase));
        get.id = 0x14;
        get.sub = 1;
        get.a = get.b = -1.0f;
        float health = person.health;
        if (sendObjectMessage(g_base + (kFnObjectQuery - kGhidraBase), object, &get) == 1 && std::isfinite(get.a)) {
            health = get.a;
            if (person.fullHealth <= 0.0f) person.fullHealth = get.b > 0.0f ? get.b : (std::max)(get.a, 1.0f);
        }
        const bool hurt = person.health >= 0.0f && health < person.health - 1e-4f;
        person.health = health;
        if (hurt && person.state == people::kFree) {
            // What hurt it: his blows are swings; the rest is one of the surveyed actions, or none.
            char what[200];
            int len = 0;
            what[0] = 0;
            for (int k = 0; k < 7 && len < 180; ++k) {
                const std::uint64_t at = g_fightLastMs[k].load(std::memory_order_relaxed);
                if (at != 0 && now - at < 500)
                    len += std::snprintf(what + len, sizeof(what) - len, " %s %llu ms ago (+1C %08X);", kFightSurveyNames[k],
                                         static_cast<unsigned long long>(now - at), g_fightLastWord[k].load(std::memory_order_relaxed));
            }
            Vec3 hv{};
            playerVelocity(hv);
            BR_LOG_INFO("[people] %s %d (handle %08X): hurt, health %.0f of %.0f, %.1f m from Mercer (him going %.1f m/s up); "
                        "in the last 0.5 s:%s",
                        kindName(person), person.id, person.handle, health, person.fullHealth,
                        std::sqrt((person.at[0] - him.x) * (person.at[0] - him.x) + (person.at[2] - him.z) * (person.at[2] - him.z)),
                        hv.y, len > 0 ? what : " none of his surveyed actions");
        }
        if (health <= 0.0f && person.fullHealth > 0.0f && !person.dead) {
            person.dead = true;
            hideObject(object);
            if (person.state != people::kHeld) digGrave(person.at, now);   // in his hand it is his consume: nothing to hide
            BR_LOG_INFO("[people] %s %d: dead (%s)", kindName(person), person.id, personStateName(person.state));
        }
        // How fast it goes: from where it was 40 ms or more ago.
        if (person.sampleMs == 0) {
            person.sampleMs = now;
            std::memcpy(person.sample, person.at, sizeof(person.sample));
        } else if (now - person.sampleMs >= 40) {
            const float dt = static_cast<float>(now - person.sampleMs) * 0.001f;
            for (int k = 0; k < 3; ++k) {
                const float v = (person.at[k] - person.sample[k]) / dt;
                person.velocity[k] = std::isfinite(v) ? (std::max)(-80.0f, (std::min)(80.0f, v)) : 0.0f;
            }
            person.sampleMs = now;
            std::memcpy(person.sample, person.at, sizeof(person.sample));
            // How Prototype's own throw sends a person: the host gives its ragdoll this speed.
            if (person.thrown && person.state == people::kFlung && now - person.stateMs <= 800) {
                const float along = std::sqrt(person.velocity[0] * person.velocity[0] + person.velocity[2] * person.velocity[2]);
                person.flightPeak = (std::max)(person.flightPeak, along);
                BR_LOG_INFO("[people] %s %d thrown, %llu ms on: at (%.1f, %.1f, %.1f), going (%.1f, %.1f, %.1f) - %.1f m/s along "
                            "the ground (fastest yet %.1f)",
                            kindName(person), person.id, static_cast<unsigned long long>(now - person.stateMs), person.at[0],
                            person.at[1], person.at[2], person.velocity[0], person.velocity[1], person.velocity[2], along,
                            person.flightPeak);
            }
        }

        const bool car = isCar(person);
        const bool thing = isThing(person);
        // What Prototype did to a free one since it was put where the host has it: moved it (a
        // shove, a knock-down), or nothing while he ran right past. Seen with both games: his
        // shove moved a stand-in 0.3 - 0.45 m sideways in one tick, and the next put undid it
        // ("the npcs dont budge when I run into them but mercer acts like he's shoving them").
        bool shoved = false;
        if (!thing && person.state == people::kFree && !person.dead && person.havePut && haveMercer) {
            const float ox = person.at[0] - person.put[0], oy = person.at[1] - person.put[1], oz = person.at[2] - person.put[2];
            const float off = std::sqrt(ox * ox + oy * oy + oz * oz);
            const float mx = person.at[0] - him.x, mz = person.at[2] - him.z;
            const float gap = std::sqrt(mx * mx + mz * mz);
            const float side = std::sqrt(ox * ox + oz * oz);
            Vec3 going{};
            playerVelocity(going);
            const float pace = std::sqrt(going.x * going.x + going.z * going.z);
            shoved = side > kShoveMin && gap < kShoveReach && ox * mx + oz * mz > 0.0f && pace >= kShoveSpeed;
            if (shoved) {
                BR_LOG_INFO("[people] person %d: shoved - Prototype moved it %.2f m away from Mercer (%.1f m off, he goes "
                            "%.1f m/s), it is Prototype's until it rests",
                            person.id, side, gap, pace);
            } else if (off > 0.3f && gap < 6.0f && now - person.movedSaidMs >= 500) {
                person.movedSaidMs = now;
                BR_LOG_INFO("[people] person %d: Prototype moved it %.2f m (%.2f, %.2f, %.2f) off where it was put, Mercer "
                            "%.1f m away; health %.0f of %.0f%s",
                            person.id, off, ox, oy, oz, gap, health, person.fullHealth, hurt ? " (hurt)" : "");
            }
            if (gap < 1.5f && std::fabs(person.at[1] - him.y) < 1.5f && now - person.nearSaidMs >= 1000) {
                person.nearSaidMs = now;
                BR_LOG_INFO("[people] person %d: Mercer %.2f m from it; it is %.2f m off where it was put, health %.0f of %.0f%s",
                            person.id, gap, off, health, person.fullHealth, hurt ? " (hurt)" : "");
            }
        }
        std::int32_t next = person.state;
        switch (person.state) {
        case people::kFree:
            if (inHand) next = people::kHeld;
            else if (hurt && !thing) next = people::kFlung;   // a blow on a car or an object is still GTA's to answer
            else if (shoved) next = people::kFlung;
            break;
        case people::kHeld:
            if (!thing && person.handle == g_lastGibBody.load(std::memory_order_relaxed) &&
                GetTickCount64() - g_lastGibMs.load(std::memory_order_relaxed) < 1500) {
                next = people::kConsumed;   // cut in his grip: his consume with a cut, whatever the heal does
                BR_LOG_INFO("[people] %s %d: cut in his grip - consumed (a consume with a cut)", kindName(person), person.id);
            } else if (!inHand) {
                next = people::kFlung;
            } else if (person.dead && !thing) {
                const float his = g_health.load(std::memory_order_relaxed), hisMax = g_healthMax.load(std::memory_order_relaxed);
                if (person.deadHeldMs == 0) {
                    person.deadHeldMs = now;
                    person.healthAtDeath = his;
                }
                const bool healed = hisMax > 0.0f && his - person.healthAtDeath >= kConsumeHealShare * hisMax;
                const bool capped = hisMax > 0.0f && kOverhealCap * hisMax - person.healthAtDeath < kConsumeHealShare * hisMax;
                const std::uint64_t held = now - person.deadHeldMs;
                if ((healed && held >= kConsumedAfterMs) || (capped && held >= kConsumedCappedMs) || held >= kConsumedLatestMs) {
                    next = people::kConsumed;
                    BR_LOG_INFO("[people] %s %d: consumed %llu ms after it died in his grip (%s)", kindName(person), person.id,
                                static_cast<unsigned long long>(held),
                                healed ? "his absorb healed him" : capped ? "his health at its cap: no heal to wait for"
                                                                          : "no heal seen: the latest");
                }
            }
            break;
        case people::kFlung: {
            const float v = std::sqrt(person.velocity[0] * person.velocity[0] + person.velocity[1] * person.velocity[1] +
                                      person.velocity[2] * person.velocity[2]);
            if (v > kFlungRestSpeed) person.slowMs = now;
            if (inHand) next = people::kHeld;
            else if (now - person.stateMs > kFlungMaxMs || (now - person.stateMs > kFlungMinMs && now - person.slowMs > kFlungRestMs))
                next = people::kFree;
            break;
        }
        default:
            break;
        }
        if (next != person.state) {
            BR_LOG_INFO("[people] %s %d: %s -> %s%s at (%.1f, %.1f, %.1f), %.1f m from Mercer, going (%.1f, %.1f, %.1f)",
                        kindName(person), person.id, personStateName(person.state), personStateName(next), person.dead ? " (dead)" : "",
                        person.at[0], person.at[1], person.at[2],
                        std::sqrt((person.at[0] - him.x) * (person.at[0] - him.x) + (person.at[1] - him.y) * (person.at[1] - him.y) +
                                  (person.at[2] - him.z) * (person.at[2] - him.z)),
                        person.velocity[0], person.velocity[1], person.velocity[2]);
            if (next == people::kHeld && !thing)
                dressForConsume(person.id, (person.hostFlags & people::kWoman) != 0, (person.hostFlags & people::kSoldier) != 0);
            if (next == people::kHeld) person.everHeld = true;
            person.thrown = next == people::kFlung && person.state == people::kHeld;
            person.flightPeak = 0.0f;
            if (next == people::kConsumed) g_lastConsumedId = person.id;
            if (car && next == people::kFlung && person.state == people::kHeld && !person.dead) {
                // A car he throws is a wreck. That is Prototype's own rule (seen with both games:
                // `dead` on the line after the throw for most thrown cars), but letting the engine
                // apply it means its wreck - a new object, drawn in his picture ("destroyed ghost
                // cars", the human) - and its smoke and explosion. So the stand-in can never be
                // hurt, and the bridge says `dead` for it at the throw.
                person.dead = true;
                person.saidWreck = true;
                BR_LOG_INFO("[people] car %d: thrown, so a wreck (said by the bridge; Prototype's own car is not hurt)", person.id);
            }
            person.state = next;
            person.stateMs = person.slowMs = now;
            person.deadHeldMs = 0;
        }
        // Hidden, and hidden again: seen with both games, a car of ours now and then drawn in his
        // picture while he ran across it.
        if (thing || person.soldierBody) hideObject(object);
        if (person.soldierBody) hideCarried(object, table);
        if (person.soldierBody && !keepAiAwake(person.handle) && now - person.awakeSaidMs >= 5000) {
            person.awakeSaidMs = now;
            BR_LOG_INFO("[people] person %d: its AI is not in the AI manager yet", person.id);
        }
        if (person.soldierBody) {
            // What the soldier makes of Mercer: its TargetSelectionBehaviour (vtable 0x10E009B4, the
            // handler of GetTargetSuspicionState 0x10402750) - state +0x34 (11 = no target), level
            // +0x35, target object +0x18. 0x104016E0 picks the target and sets the state from its
            // perception's reaction to it; a reaction of 0x6C or more on a live target sets +0x2B, its
            // own hostile flag (read). Seen with Prototype alone, disguised: a punch = 0x3A (noticed,
            // no fire); claws picked from his wheel and used = 0x6E, the soldier fired on him.
            const std::uint32_t select = findBehaviour(object, kTargetSelectionVtable);
            if (select >= 0x10000) {
                std::uint8_t state = 0, level = 0, flag = 0;
                safeRead(select + 0x34, &state, 1);
                safeRead(select + 0x35, &level, 1);
                safeRead(select + 0x2B, &flag, 1);
                const std::uint32_t target = readU32(select + 0x18);
                std::uint32_t mercer = 0;
                const bool him = target >= 0x10000 && resolvePlayer(table, mercer) && mercer == target;
                const std::uint64_t now3 = state | (level << 8) | (static_cast<std::uint64_t>(target) << 16);
                if (now3 != person.awareness) {
                    person.awareness = now3;
                    BR_LOG_INFO("[people] person %d (a soldier): suspicion state %u, level %u, target 0x%08X%s%s", person.id, state, level,
                                target, him ? " (Mercer)" : "", flag != 0 ? ", hostile" : "");
                }
                const bool hostile = flag != 0 && him;
                if (hostile != person.hostile) {
                    person.hostile = hostile;
                    BR_LOG_INFO("[people] person %d (a soldier): %s", person.id,
                                hostile ? "hostile to Mercer - his disguise is blown for it; the host's officer fights him"
                                        : "no longer hostile to Mercer");
                }
            }
        }
        // A car or loose object whose host place has not changed since the last put is left to
        // settle in Prototype's own physics, as long as it stays within 1.5 m of that place: put back
        // every tick, a bench GTA has on a planter was lifted onto the feed's solid, slid off it
        // (3.5 m/s) and was put back on top - the human heard a collision sound repeat next to it
        // with nothing moving. Only one with something of ours under it: with nothing there (GTA has it
        // on what the feed does not cut - the pots and planters at Michael's house) it fell 1.5 m, landed
        // and was put back, a thud every 0.8 s; such a one is held where the host has it every tick.
        bool restsWhereHostHasIt = false;
        if (isThing(person) && person.havePut && person.state == people::kFree) {
            float moved = 0.0f, off = 0.0f;
            for (int k = 0; k < 3; ++k) {
                moved += (person.host[k] - person.put[k]) * (person.host[k] - person.put[k]);
                off += (person.at[k] - person.host[k]) * (person.at[k] - person.host[k]);
            }
            const float feet = person.host[1] - (isCar(person) ? kCarAboveGround : 0.0f);
            const bool underIt = feedSupports(person.host[0], feet + 1.0f, person.host[2]) || (haveFloor && std::fabs(feet - floorY) < 0.3f);
            restsWhereHostHasIt = underIt && moved < 0.02f * 0.02f && off < 1.5f * 1.5f;
            static std::uint64_t restLogMs = 0, restTicks = 0, putTicks = 0;
            ++(restsWhereHostHasIt ? restTicks : putTicks);
            if (now - restLogMs >= 5000) {
                if (restLogMs != 0)
                    BR_LOG_INFO("[people] cars and objects in 5 s: %llu ticks left to settle, %llu put where the host has them",
                                static_cast<unsigned long long>(restTicks), static_cast<unsigned long long>(putTicks));
                restLogMs = now;
                restTicks = putTicks = 0;
            }
        }
        // A person where Mercer stands (the host has it within 1.25 m of him) is not put back into him:
        // put there every tick, Prototype's physics pushed the two apart again every tick - 31 put-backs
        // over 1 m/s in 5 s for one walk into one person, 80 - 120 at a sprint, a collision each time,
        // and the stand-in "jolted" and so could not be hurt (launchers missed). Prototype resolves the
        // contact once; it is put where the host has it again when he steps away.
        bool touching = false;
        if (!isThing(person) && haveMercer && person.state == people::kFree && person.havePut) {
            const float tx = person.host[0] - him.x, tz = person.host[2] - him.z;
            touching = tx * tx + tz * tz < 1.25f * 1.25f && std::fabs(person.host[1] - him.y) < 1.5f;
            static std::uint64_t touchLogMs = 0, touchTicks = 0;
            if (touching) ++touchTicks;
            if (now - touchLogMs >= 5000) {
                if (touchTicks != 0)
                    BR_LOG_INFO("[people] people touching Mercer in 5 s: %llu ticks left to Prototype's physics",
                                static_cast<unsigned long long>(touchTicks));
                touchLogMs = now;
                touchTicks = 0;
            }
        }
        // A free, living one goes where the host has its person.
        if (person.state == people::kFree && !person.dead && !unseen && !restsWhereHostHasIt && !touching) {
            float dx = person.hostFacing[0], dz = person.hostFacing[1];
            if (dx * dx + dz * dz < 0.25f) {
                dx = 0.0f;
                dz = 1.0f;
            }
            {
                const float jx = person.host[0] - person.at[0], jy = person.host[1] - person.at[1], jz = person.host[2] - person.at[2];
                if (jx * jx + jy * jy + jz * jz > kPutResample * kPutResample) person.sampleMs = 0;   // measure afresh
            }
            // A car or object put here every tick is put 3 cm over where it would touch what is under it:
            // put touching, it was a fresh contact every tick (a mailbox lifted onto the feed's solid
            // in Michael's yard, small knocks heard in bursts); a tick's fall is a fraction of a mm.
            const float hover = isThing(person) ? 0.03f : 0.0f;
            // Put again only when it matters (the human, 11-28: "still drops some"; [people-perf]: ~0.7 ms a
            // stand-in a run, every one teleported 60 - 100 times a second, standing still or not): its person
            // moved over 1 cm, the stand-in drifted over 5 cm from where it was put, or 100 ms have passed.
            bool needPut = !person.havePut || now - person.putMs >= 100;
            if (!needPut) {
                float moved = 0.0f, drift = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    moved += (person.host[k] - person.put[k]) * (person.host[k] - person.put[k]);
                    const float placed = person.put[k] + (k == 1 ? hover : 0.0f);
                    drift += (person.at[k] - placed) * (person.at[k] - placed);
                }
                needPut = moved > 0.01f * 0.01f || drift > 0.05f * 0.05f;
            }
            const double putFrom = jobsNowMs();
            if (needPut) {
                callTeleport(scriptHandle(person.handle), person.host[0], person.host[1] + hover, person.host[2], dx, 0.0f, dz);
                std::memcpy(person.put, person.host, sizeof(person.put));
                person.putMs = now;
                ++g_putsDone;
            } else {
                ++g_putsSkipped;
            }
            if (person.inSolid != person.physicsOff) {
                RawMessage enable{};
                enable.w[0] = person.inSolid ? 0u : 1u;
                sendRaw(false, object, kDescPhysicsSetEnabled, 3, 0x11, enable);
                person.physicsOff = person.inSolid;
                static std::uint64_t sunkSaidMs = 0;
                if (now - sunkSaidMs >= 2000) {
                    sunkSaidMs = now;
                    BR_LOG_INFO("[people] person %d: %s", person.id,
                                person.physicsOff ? "deep in our ground/solid where GTA has them (below him): put there, physics off - his lock-on lands on them"
                                                  : "out of our solid again: physics on");
                }
            }
            // And at rest: put back every tick, a stand-in still kept the speed its physics gave it
            // (gravity, being pushed out of a box) and was hurt by it at the next touch - civilians
            // dying where nothing happened. Its velocity is read for the log, then set to nothing.
            RawMessage v{};
            v.w[0] = 0xFFFFFFFFu;
            if (needPut && sendRaw(true, object, kDescGetLinearVelocity, 3, 6, v) == 1) {
                float got[3];
                std::memcpy(got, &v.w[1], sizeof(got));
                const float speed = std::sqrt(got[0] * got[0] + got[1] * got[1] + got[2] * got[2]);
                if (std::isfinite(speed) && speed > kJoltSpeed) person.joltMs = now;
                if (std::isfinite(speed) && speed > 1.0f) {
                    ++g_contacts.over1[isCar(person) ? 1 : isProp(person) ? 2 : 0];
                    g_contacts.fastest = (std::max)(g_contacts.fastest, speed);
                }
                // The tick count, to match the line to a recording of the game's sound.
                if (std::isfinite(speed) && speed > 3.0f && now - person.speedSaidMs >= 3000) {
                    person.speedSaidMs = now;
                    BR_LOG_INFO("[people] %s %d: put back with its physics going %.1f m/s (%.1f, %.1f, %.1f) - stopped, at %llu ms",
                                kindName(person), person.id, speed, got[0], got[1], got[2], static_cast<unsigned long long>(now));
                }
            }
            RawMessage stop{};
            stop.w[0] = 0xFFFFFFFFu;
            if (needPut) sendRaw(false, object, kDescSetLinearVelocity, 3, 5, stop);
            g_putSumMs += jobsNowMs() - putFrom;
            // Nothing of the guest's under its feet (a far tile not cut yet, GTA's person over the
            // ground box): it falls in its own physics from tick to tick, and Prototype's own fall
            // rule killed it - its own CauseDamage, 18 - 32 m from Mercer (seen with both games:
            // "npcs in the distance are still dying"). GTA holds such a person up, so it cannot be
            // hurt until it stands on something of ours (everyone near him does). The self-test's
            // made-up people stand on the floor plane, with no feed: always hurtable.
            const bool supported = isThing(person) || g_peopleTest.load() > 0 || feedSupports(person.put[0], person.put[1], person.put[2]);
            const bool jolted = person.joltMs != 0 && now - person.joltMs < kJoltGraceMs;
            const bool keepSafe = !supported || jolted;
            if (!isThing(person) && keepSafe != person.unhurt) {
                person.unhurt = keepSafe;
                RawMessage unhurt{};
                unhurt.w[0] = person.unhurt ? 1u : 0u;
                sendRaw(false, object, kDescSetUndamageable, 0x14, 7, unhurt);
                if (now - person.unhurtSaidMs >= 3000) {
                    person.unhurtSaidMs = now;
                    BR_LOG_INFO("[people] person %d: %s", person.id,
                                !person.unhurt ? "on our ground again - can be hurt"
                                : supported    ? "thrown out of one of our boxes by its physics - cannot be hurt for a moment"
                                               : "nothing of ours under it - cannot be hurt while it is so");
                }
            }
            person.havePut = true;
        } else if (!restsWhereHostHasIt && !touching) {
            person.havePut = false;
            if (person.physicsOff) {   // held, flung, dead: its body is Prototype's again
                RawMessage enable{};
                enable.w[0] = 1u;
                sendRaw(false, object, kDescPhysicsSetEnabled, 3, 0x11, enable);
                person.physicsOff = person.inSolid = false;
            }
            // Held, flung, dead: Prototype's own rules again, falls included.
            if (person.unhurt && !isThing(person)) {
                person.unhurt = false;
                RawMessage hurtable{};
                sendRaw(false, object, kDescSetUndamageable, 0x14, 7, hurtable);
            }
        }
    }

    peopleMark(1, pf);
    {
        std::lock_guard<std::mutex> lock(g_hiddenPlacesMutex);
        g_hiddenPlaceCount = 0;
        for (const Person& person : g_people) {
            if (!isThing(person) || g_hiddenPlaceCount >= static_cast<unsigned>(people::kMax)) continue;
            std::uint32_t object = 0;
            g_hiddenMatrices[g_hiddenPlaceCount] = resolveHandle(table, person.handle, object) ? readU32(object + 0x1C) : 0u;
            float* place = g_hiddenPlaces[g_hiddenPlaceCount++];
            place[0] = person.at[0];
            place[1] = person.at[1];
            place[2] = person.at[2];
            place[3] = isProp(person) ? kPropHiddenReach[propKind(person)]
                                      : kCarHiddenReach[(person.hostFlags >> people::kCarSizeShift) & people::kCarSizeMask];
        }
        g_goneThings.erase(std::remove_if(g_goneThings.begin(), g_goneThings.end(),
                                          [&](const GoneThing& g) { return now - g.ms > kGoneHiddenMs; }),
                           g_goneThings.end());
        for (const GoneThing& g : g_goneThings) {
            if (g_hiddenPlaceCount >= static_cast<unsigned>(people::kMax)) break;
            g_hiddenMatrices[g_hiddenPlaceCount] = 0u;   // gone: its place as it was
            std::memcpy(g_hiddenPlaces[g_hiddenPlaceCount++], g.place, sizeof(g.place));
        }
        g_hiddenPlacesAny.store(g_hiddenPlaceCount, std::memory_order_relaxed);
    }

    sweepLeftovers(table, mercer, now);

    // Who he passes for, four times a second.
    static std::uint64_t factionMs = 0;
    if (now - factionMs >= 250) {
        factionMs = now;
        RawMessage faction{};
        std::int32_t disguise = 0;
        if (sendRaw(false, mercer, kDescGetFaction, 0x1E, 0xD, faction) == 1) {
            const std::uint64_t name = faction.w[1] | (static_cast<std::uint64_t>(faction.w[2]) << 32);
            const bool military = name == kFactionMilitary || isMilitaryFaction(name);
            if (name == kFactionCivilian || military) disguise = g_lastConsumedId != 0 ? g_lastConsumedId : -1;
            static std::uint64_t said = 0;
            if (name != said) {
                said = name;
                BR_LOG_INFO("[people] he passes for %08X%08X (%s)", static_cast<std::uint32_t>(name >> 32), static_cast<std::uint32_t>(name),
                            name == kFactionAlex ? "himself" : name == kFactionCivilian ? "a civilian: a disguise" :
                            military ? "a soldier: a disguise" : "not a known disguise");
            }
        }
        if (g_disguiseOut.exchange(disguise, std::memory_order_relaxed) != disguise) {
            if (disguise != 0) BR_LOG_INFO("[people] he wears a disguise: the person consumed last was %d", disguise);
            else BR_LOG_INFO("[people] he is himself again");
        }
    }

    // His joints, every tick he wears a disguise: the host poses the person it draws for him. Also while the host
    // still draws that body after the disguise ended (disguiseNow holds the end until his own body is drawn): its
    // joints are his morph back (the human, 12-02: "the ped is only rigged incorrectly as hes transforming back").
    const bool wantJoints = g_disguiseOut.load(std::memory_order_relaxed) != 0 || g_disguiseHeld.load(std::memory_order_relaxed);
    if (!wantJoints) {
        std::lock_guard<std::mutex> lock(g_peopleMutex);
        g_skeletonOut.clear();
    } else {
        static std::vector<std::int32_t> joints;
        static bool said = false;
        const bool have = readSkeleton(mercer, joints);
        if (have != said) {
            said = have;
            if (have) {
                BR_LOG_INFO("[skel] his joints go to the host: %u of them; hips at (%.2f, %.2f, %.2f), head at (%.2f, %.2f, %.2f)",
                            static_cast<unsigned>(joints.size() / skeleton::kNumbersPerJoint), joints[0] * 0.01f, joints[1] * 0.01f,
                            joints[2] * 0.01f, joints[skeleton::kHead * 9] * 0.01f, joints[skeleton::kHead * 9 + 1] * 0.01f,
                            joints[skeleton::kHead * 9 + 2] * 0.01f);
            } else {
                BR_LOG_WARN("[skel] no pose of 67 joints on his object: no joints for the host");
            }
        }
        std::lock_guard<std::mutex> lock(g_peopleMutex);
        g_skeletonOut = joints;
    }

    // The joints of whoever is in his hand: Prototype's own victim animation, for the host to pose
    // its person by (a whole body only; the bare template has no pose).
    std::vector<std::vector<std::int32_t>> posed;
    for (Person& person : g_people) {
        // Lab (prototype_showheld.txt): the held whole body drawn in his picture, to set Prototype's
        // own drawing of it beside GTA's ped (how the held anchor was chosen); hidden once out of his hand.
        if (person.poseAttribute != 0 && !isThing(person)) {
            const bool show = g_showHeld.load(std::memory_order_relaxed) != 0 && person.state == people::kHeld && !person.dead;
            std::uint32_t shownObject = 0;
            if ((show || person.shown) && resolveHandle(table, person.handle, shownObject)) {
                RawMessage visible{};
                visible.w[0] = show ? 1u : 0u;
                sendRaw(false, shownObject, kDescSetVisible, 8, 2, visible);
            }
            person.shown = show;
        }
        const bool flung = person.state == people::kFlung && !person.dead;
        if ((person.state != people::kHeld && !flung) || isThing(person) || person.poseAttribute == 0) continue;
        std::uint32_t object = 0;
        static std::vector<std::int32_t> joints;
        if (!resolveHandle(table, person.handle, object) || !readSkeletonAt(object, person.poseAttribute, joints)) continue;
        if (flung) {
            // Knocked away (a shove, a blow it lived through): does Prototype play a fall on its body?
            // Its head over its hips, now and then, for the log; the rows go to the host as well.
            const float headUp = (joints[skeleton::kHead * 9 + 1] - joints[1]) * 0.01f;
            const std::uint64_t since = now - person.stateMs;
            if (since < 2500 && now - person.poseSaidMs >= 250) {
                person.poseSaidMs = now;
                BR_LOG_INFO("[skel] person %d knocked away, %llu ms on: its head %.2f m over its hips, hips at y %.2f",
                            person.id, static_cast<unsigned long long>(since), headUp, joints[1] * 0.01f);
            }
        }
        std::vector<std::int32_t> row;
        row.reserve(joints.size() + 1);
        row.push_back(person.id);
        row.insert(row.end(), joints.begin(), joints.end());
        posed.push_back(std::move(row));
        static std::int32_t saidId = 0;
        if (saidId != person.id) {
            saidId = person.id;
            BR_LOG_INFO("[skel] person %d in his hand: its joints go to the host (%u of them); hips at (%.2f, %.2f, %.2f), head at (%.2f, %.2f, %.2f)",
                        person.id, static_cast<unsigned>(joints.size() / skeleton::kNumbersPerJoint), joints[0] * 0.01f, joints[1] * 0.01f,
                        joints[2] * 0.01f, joints[skeleton::kHead * 9] * 0.01f, joints[skeleton::kHead * 9 + 1] * 0.01f,
                        joints[skeleton::kHead * 9 + 2] * 0.01f);
        }
    }
    peopleMark(2, pf);
    {
        std::lock_guard<std::mutex> lock(g_peopleMutex);
        g_posedOut.swap(posed);
    }

    // The pieces of the people Prototype cut in two: their joints go to the host, which draws GTA's
    // own person in two; Prototype's pieces (its New Yorker's look) are hidden from his picture.
    // prototype_showcut.txt (lab): "1" = both pieces left in his picture, "0" = only piece 0.
    {
        static int showCut = -1;
        static std::uint64_t showReadMs = 0;
        if (now - showReadMs >= 2000) {
            showReadMs = now;
            showCut = -1;
            if (FILE* f = std::fopen("prototype_showcut.txt", "rb"); f != nullptr) {
                const int c = std::fgetc(f);
                if (c == '1') showCut = 1;
                else if (c == '0') showCut = 0;
                std::fclose(f);
            }
        }
        // The bridged joints' names, from his own 67-joint pose (GameObject + 0xB4), before any cut
        // of a person with another skeleton needs them.
        static std::uint64_t namesTriedMs = 0;
        bool haveNames = false;
        {
            std::lock_guard<std::mutex> names(g_jointNamesMutex);
            haveNames = g_haveBridgedNames;
        }
        if (!haveNames && now - namesTriedMs >= 2000) {
            namesTriedMs = now;
            std::uint32_t him = 0;
            if (resolvePlayer(table, him)) {
                const std::uint32_t pose = readU32(him + 0xB4);
                int unused[skeleton::kJointCount];
                if (pose >= 0x10000 && readU32(pose) == static_cast<std::uint32_t>(g_base + (kPoseVtable - kGhidraBase)))
                    bridgedIndices(pose, readU32(pose + 0x14), unused);
            }
        }
        std::vector<std::vector<std::int32_t>> cut;
        constexpr std::uintptr_t kRenderBehaviourVt = 0x10E730C8u;   // = kRenderBehaviourVtable
        // Pieces just gone: said for a second ({person, 100 + piece}), so the host takes their halves
        // away at once (it waited 3 s of silence before - "bodies take a little to disapear after absorbtion").
        struct GonePiece {
            std::int32_t person, part;
            std::uint64_t ms;
        };
        static std::vector<GonePiece> gone;
        gone.erase(std::remove_if(gone.begin(), gone.end(), [&](const GonePiece& g) { return now - g.ms > 1000; }), gone.end());
        for (auto it = g_cutPieces.begin(); it != g_cutPieces.end();) {
            std::uint32_t object = 0;
            if (now - it->ms > kCutPieceMs || !resolveHandle(table, it->handle, object)) {
                gone.push_back({it->person, it->part, now});
                BR_LOG_INFO("[gib] person %d piece %d (%08X): %s after %llu ms", static_cast<int>(it->person), static_cast<int>(it->part),
                            it->handle, object == 0 ? "gone from Prototype" : "no longer followed",
                            static_cast<unsigned long long>(now - it->ms));
                it = g_cutPieces.erase(it);
                continue;
            }
            // Prototype's own pieces are the halves in his picture unless the host draws its own
            // (ClientFrame.cut_by_host); the lab file overrides.
            const bool show = showCut == 1 || (showCut == 0 && it->part == 0) || (showCut < 0 && !g_cutByHost.load(std::memory_order_relaxed));
            if (show == it->hidden || !it->hidden) {
                RawMessage visible{};
                visible.w[0] = show ? 1u : 0u;
                sendRaw(false, object, kDescSetVisible, 8, 2, visible);
                it->hidden = !show;
            }
            static std::vector<std::int32_t> joints;
            const std::uint32_t attribute = readU32(findBehaviour(object, kRenderBehaviourVt) + 0x0C);
            if (readSkeletonAt(object, attribute, joints)) {
                std::vector<std::int32_t> row;
                row.reserve(joints.size() + 2);
                row.push_back(it->person);
                row.push_back(it->part + (it->vertical ? 2 : 0));   // 2 / 3 = a cut down the middle
                row.insert(row.end(), joints.begin(), joints.end());
                cut.push_back(std::move(row));
            }
            ++it;
        }
        for (const GonePiece& g : gone) cut.push_back({g.person, 100 + g.part});
        // The shown pieces' places, for the draw side (their draws go into his picture).
        {
            float places[8][3];
            unsigned n = 0;
            for (const CutPiece& c : g_cutPieces) {
                if (c.hidden || n >= 8) continue;
                if (handleAt(c.handle, places[n])) ++n;
            }
            d3d9hook::setExtraBodies(places, n);
        }
        std::lock_guard<std::mutex> lock(g_peopleMutex);
        g_cutOut.swap(cut);
    }

    std::vector<std::array<std::int32_t, 11>> rows;
    std::vector<people::TurnRow> turned;
    rows.reserve(g_people.size());
    peopleMark(3, pf);
    int held = 0, flung = 0, dead = 0;
    for (const Person& person : g_people) {
        const bool own = person.state == people::kFree && !person.dead;   // the host's place is the truth for these
        const float* at = own ? person.host : person.at;
        const float full = person.fullHealth > 0.0f ? person.fullHealth : 1.0f;
        const bool car = isCar(person);
        const float lift = car ? kCarOriginDrop : 0.0f;   // back to the host's origin of a car
        // A car is reported dead only when he has had it in his hands (thrown, it blew up there); a
        // loose object never (nothing breaks it here: GTA's object is what flies).
        const bool saidDead = person.dead && !isProp(person) && (!car || person.everHeld);
        const std::int32_t hostile = person.hostile && own ? people::kHostile : 0;
        rows.push_back({person.id, person.state | (saidDead ? people::kDead : 0) | hostile, static_cast<std::int32_t>(std::lround(at[0] * 100.0f)),
                        static_cast<std::int32_t>(std::lround((at[1] + lift) * 100.0f)), static_cast<std::int32_t>(std::lround(at[2] * 100.0f)),
                        static_cast<std::int32_t>(std::lround(person.facing[0] * 1000.0f)),
                        static_cast<std::int32_t>(std::lround(person.facing[1] * 1000.0f)),
                        static_cast<std::int32_t>(std::lround(person.velocity[0] * 100.0f)),
                        static_cast<std::int32_t>(std::lround(person.velocity[1] * 100.0f)),
                        static_cast<std::int32_t>(std::lround(person.velocity[2] * 100.0f)),
                        static_cast<std::int32_t>(std::lround(1000.0f * (std::max)(0.0f, person.health) / full))});
        if (isProp(person) && (person.state == people::kHeld || person.state == people::kFlung)) {
            const auto milli = [](float v) { return static_cast<std::int32_t>(std::lround(v * 1000.0f)); };
            turned.push_back({person.id, milli(person.forward[0]), milli(person.forward[1]), milli(person.forward[2]), milli(person.up[0]),
                              milli(person.up[1]), milli(person.up[2])});
        }
        held += person.state == people::kHeld;
        flung += person.state == people::kFlung;
        dead += person.dead;
    }
    {
        std::lock_guard<std::mutex> lock(g_peopleMutex);
        g_peopleOut.swap(rows);
        g_turnedOut.swap(turned);
    }
    peopleMark(4, pf);
    if (now - saidMs >= 5000) {
        saidMs = now;
        BR_LOG_INFO("[people] %u listed by the host, %u stand-ins (%d held, %d flung, %d dead); the physics context holds %u objects",
                    static_cast<unsigned>(host.size()), static_cast<unsigned>(g_people.size()), held, flung, dead,
                    contextUsed(readU32(g_base + (0x1128356Cu - kGhidraBase))));
        const unsigned pushes = g_contacts.over1[0] + g_contacts.over1[1] + g_contacts.over1[2];
        if (!g_people.empty() || pushes != 0 || !g_contacts.lifted.empty()) {
            BR_LOG_INFO("[people] contacts in 5 s: %u put back over 1 m/s (people %u, cars %u, objects %u), fastest %.1f m/s; "
                        "%u lifted out of the feed",
                        pushes, g_contacts.over1[0], g_contacts.over1[1], g_contacts.over1[2], g_contacts.fastest,
                        static_cast<unsigned>(g_contacts.lifted.size()));
        }
        g_contacts = ContactTally{};
    }
}

// Game thread, every read of pad 0, with what the real pad holds.
void probeDash(std::uint16_t buttons, unsigned rt, int stickX, int stickY) {
    struct Probe {
        bool on;
        std::uint64_t startMs;
        float before, peak, climb, above;
        int stickX, stickY;
        unsigned rt;
        std::uint16_t buttons, pressed;
    };
    static Probe probe{};
    static std::uint16_t previous = 0;
    static int presses = 0;
    // The air dash turned out not to be on LB (a run with air bursts of 37 m/s had four seconds
    // of LB in it), so: LB anywhere, and A / B / X / Y / RB while he is off the ground.
    const std::uint16_t fresh = static_cast<std::uint16_t>(buttons & ~previous);
    previous = buttons;
    constexpr std::uint16_t kAirButtons = kBtnA | kBtnB | kBtnX | kBtnY | kBtnRightShoulder;
    if (!probe.on && (fresh & (kBtnLeftShoulder | kAirButtons)) == 0) return;
    Vec3 velocity{};
    playerVelocity(velocity);
    const float sideways = std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z);
    const std::uint64_t now = GetTickCount64();
    if (probe.on) {
        probe.peak = (std::max)(probe.peak, sideways);
        if (now - probe.startMs < 700) return;
        probe.on = false;
        BR_LOG_INFO("[dash] press #%d of 0x%04X (A=1000 B=2000 X=4000 Y=8000 LB=0100 RB=0200): his origin %.1f m above the "
                    "ground box, going %s at %.1f m/s, stick (%.2f, %.2f), RT %u, buttons 0x%04X; sideways %.1f m/s before, "
                    "peak %.1f in the 700 ms after, %.1f at their end; health %.0f of %.0f",
                    presses, probe.pressed, probe.above, probe.climb >= 0.0f ? "up" : "down", std::fabs(probe.climb),
                    static_cast<float>(probe.stickX) / 32767.0f, static_cast<float>(probe.stickY) / 32767.0f, probe.rt,
                    probe.buttons, probe.before, probe.peak, sideways, g_health.load(std::memory_order_relaxed),
                    g_healthMax.load(std::memory_order_relaxed));
        return;
    }
    Vec3 position{};
    float floorY = 0.0f;
    const bool placed = playerPosition(position) && guestVoidFloor(floorY);
    const float above = placed ? position.y - floorY : -1.0f;
    const bool offGround = above > 1.6f || std::fabs(velocity.y) > 2.0f;
    if ((fresh & kBtnLeftShoulder) == 0 && !offGround) return;
    ++presses;
    probe = Probe{true, now, sideways, sideways, velocity.y, above, stickX, stickY, rt, buttons, fresh};
}

// Replaces one vtable slot if it still holds the function this build is known to have there.
bool patchVtableSlot(std::uintptr_t vtable, int slot, std::uintptr_t expected, void* hook, void** original) {
    void** at = reinterpret_cast<void**>(g_base + (vtable - kGhidraBase) + static_cast<std::uintptr_t>(slot) * 4);
    void* want = reinterpret_cast<void*>(g_base + (expected - kGhidraBase));
    void* now = nullptr;
    if (!safeRead(reinterpret_cast<std::uintptr_t>(at), &now, sizeof(now)) || now != want) return false;
    DWORD old = 0;
    if (!VirtualProtect(at, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *original = now;
    *at = hook;
    VirtualProtect(at, sizeof(void*), old, &old);
    return true;
}

// Prototype's map edge. HeliBoundaryStatusCondition (vtable 0x10DAC7E4, evaluate slot 9 = thunk 0x1001318D ->
// 0x1009E620, thiscall, 4 stack words, ret 0x10) asks the boundary manager (*0x11263AB0, status 0x10360C20, its
// only caller) where the subject stands: 0 inside Manhattan's inner region, 1 between inner and outer, 2 outside
// both, -1 no boundary, and answers "status == wanted" (wanted at +0xC). Mercer's fight data has nodes A658E73E /
// 07603E55 ("0DAF708A == 0 and status 1 or 2") that run node 7A040919, which sets his air-dash counter 4857884B to 2
// and leaves the air moves off; seen 2026-12-03 when Los Santos travel took his Prototype-space x past ~600.
// The world here is GTA's, so Prototype's island edge does not exist: every subject is answered as inside (0).
using BoundaryStatusFn = std::uint32_t(__thiscall*)(void*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
BoundaryStatusFn g_origBoundaryStatus = nullptr;
std::atomic<int> g_boundaryOverrides{0};

std::uint32_t __fastcall HookedBoundaryStatus(void* self, void* /*edx*/, std::uint32_t a, std::uint32_t b,
                                              std::uint32_t c, std::uint32_t d) {
    std::int32_t wanted = 0;
    if (!safeRead(reinterpret_cast<std::uintptr_t>(self) + 0xC, &wanted, sizeof(wanted)))
        return g_origBoundaryStatus(self, a, b, c, d);
    const std::uint32_t mine = (wanted == 0) ? 1u : 0u;
    const std::uint32_t real = g_origBoundaryStatus(self, a, b, c, d) & 0xFFu;
    if (real != mine) {
        const int n = ++g_boundaryOverrides;
        if (n == 1 || n % 500 == 0)
            BR_LOG_INFO("[boundary] Prototype's map edge would answer %s for 'status %d' (subject 0x%08X); answered "
                        "as inside the map (%d times so far)",
                        real ? "YES" : "no", wanted, c, n);
    }
    return mine;
}

void installMapBoundaryHook() {
    static bool done = false;
    if (done || g_base == 0) return;
    done = true;
    void* orig = nullptr;
    if (patchVtableSlot(0x10DAC7E4u, 9, 0x1001318Du, reinterpret_cast<void*>(&HookedBoundaryStatus), &orig)) {
        g_origBoundaryStatus = reinterpret_cast<BoundaryStatusFn>(orig);
        BR_LOG_INFO("[boundary] map-edge condition hooked: Mercer is always inside Prototype's map");
    } else {
        BR_LOG_WARN("[boundary] map-edge condition NOT hooked (vtable 0x10DAC7E4 slot 9 not as expected)");
    }
}

void installFightHooks() {
    if (g_fightHooked.load() || g_base == 0) return;
    int hits = 0;
    // The shared start / update are patched in both vtables; the original is the same function.
    void* start = nullptr;
    void* update = nullptr;
    void* end = nullptr;
    void* weaponEnd = nullptr;
    void* scratch = nullptr;
    hits += patchVtableSlot(kVtCollisionHitAction, 5, kFnHitStartThunk, reinterpret_cast<void*>(&HookedHitStart), &start);
    hits += patchVtableSlot(kVtCollisionHitAction, 7, kFnHitUpdateThunk, reinterpret_cast<void*>(&HookedHitUpdate), &update);
    hits += patchVtableSlot(kVtCollisionHitAction, 6, kFnHitEndThunk, reinterpret_cast<void*>(&HookedHitEnd), &end);
    if (hits == 3) {
        g_origHitStart = reinterpret_cast<HitStepFn>(start);
        g_origHitUpdate = reinterpret_cast<HitStepFn>(update);
        g_origHitEnd = reinterpret_cast<HitEndFn>(end);
        // HitWeaponAction: only once the originals above are in place.
        if (patchVtableSlot(kVtHitWeaponAction, 6, kFnWeaponHitEndThunk, reinterpret_cast<void*>(&HookedWeaponHitEnd),
                            &weaponEnd)) {
            g_origWeaponHitEnd = reinterpret_cast<HitEndFn>(weaponEnd);
            hits += patchVtableSlot(kVtHitWeaponAction, 5, kFnHitStartThunk, reinterpret_cast<void*>(&HookedHitStart), &scratch);
            hits += patchVtableSlot(kVtHitWeaponAction, 7, kFnHitUpdateThunk, reinterpret_cast<void*>(&HookedHitUpdate), &scratch);
            ++hits;
        }
        g_fightHooked.store(true);
    }
    struct Survey {
        std::uintptr_t vtable;
        int slot;
        std::uintptr_t expected;
        void* hook;
        void** original;
    };
    const Survey surveys[] = {
        {0x10E1DC04u, 7, 0x1000FA6Fu, reinterpret_cast<void*>(&HookedFightWorldDamage), &g_origFightWorldDamage},
        {0x10E1DC34u, 7, 0x100122C4u, reinterpret_cast<void*>(&HookedFightWorldConeDamage), &g_origFightWorldConeDamage},
        {0x10E1D3F0u, 5, 0x10017A5Du, reinterpret_cast<void*>(&HookedFightCauseDamage), &g_origFightCauseDamage},
        {0x10DA0100u, 5, 0x10045D72u, reinterpret_cast<void*>(&HookedFightFootstepDamage), &g_origFightFootstepDamage},
        {0x10D9FAC0u, 5, 0x10001ADCu, reinterpret_cast<void*>(&HookedFightFlyingAttack), &g_origFightFlyingAttack},
        {0x10D9FF70u, 5, 0x10003A6Cu, reinterpret_cast<void*>(&HookedFightFlyingGroundAttack),
         &g_origFightFlyingGroundAttack},
        {0x10D9E728u, 5, 0x10025793u, reinterpret_cast<void*>(&HookedFightDevastatorTargetHit),
         &g_origFightDevastatorTargetHit},
        {0x10DA1604u, 5, 0x1002F3B5u, reinterpret_cast<void*>(&HookedFightGroundSpikeSpawnCluster),
         &g_origFightGroundSpikeSpawnCluster},
        {0x10E2E0B0u, 5, 0x105B1BC0u, reinterpret_cast<void*>(&HookedFightSpawn), &g_origFightSpawn},
        {0x10DDECA8u, 5, 0x10013BFBu, reinterpret_cast<void*>(&HookedFightCallStrikeTeamTargeted),
         &g_origFightCallStrikeTeamTargeted},
        {0x10DDECD8u, 5, 0x100326E1u, reinterpret_cast<void*>(&HookedFightCallStrikeTeamNearest),
         &g_origFightCallStrikeTeamNearest},
    };
    int surveyed = 0;
    for (const Survey& v : surveys) surveyed += patchVtableSlot(v.vtable, v.slot, v.expected, v.hook, v.original);
    int spikeConds = 0;
    void* orig = nullptr;
    if (patchVtableSlot(0x10DDF0FCu, 9, 0x1001C5D5u, reinterpret_cast<void*>(&HookedShouldCallStrikeTeam), &orig)) {
        g_origShouldCallStrikeTeam = reinterpret_cast<StrikeCondFn>(orig);
        BR_LOG_INFO("[strike] ShouldCallStrikeTeamCondition hooked");
    }
    if (patchVtableSlot(0x10DB6588u, 9, 0x1004D1CBu, reinterpret_cast<void*>(&HookedSpikeTestState), &orig)) {
        g_origSpikeTestState = reinterpret_cast<SpikeCondFn>(orig);
        ++spikeConds;
    }
    if (patchVtableSlot(0x10DB6554u, 9, 0x10027AC5u, reinterpret_cast<void*>(&HookedSpikeParentGroup), &orig)) {
        g_origSpikeParentGroup = reinterpret_cast<SpikeCondFn>(orig);
        ++spikeConds;
    }
    const std::uintptr_t condList = g_base + (kFnCondList - kGhidraBase);
    if (std::memcmp(reinterpret_cast<const void*>(condList), kCondListPrologue, sizeof(kCondListPrologue)) == 0) {
        installInlineHook(condList, sizeof(kCondListPrologue), reinterpret_cast<void*>(&HookedCondList), &g_origCondList);
        if (g_origCondList != nullptr) ++spikeConds;
    }
    struct TargetCond {
        std::uintptr_t vtable, expected;
        void* hook;
    } const targetConds[kTargetConds] = {
        {0x10DD9E68u, 0x10026DCDu, reinterpret_cast<void*>(&HookedTargetCond0)},
        {0x10DD9ED0u, 0x100412AEu, reinterpret_cast<void*>(&HookedTargetCond1)},
        {0x10DC3E0Cu, 0x10014475u, reinterpret_cast<void*>(&HookedTargetCond2)},
        {0x10DC3CFCu, 0x10038087u, reinterpret_cast<void*>(&HookedTargetCond3)},
    };
    for (int i = 0; i < kTargetConds; ++i) {
        if (patchVtableSlot(targetConds[i].vtable, 9, targetConds[i].expected, targetConds[i].hook, &orig)) {
            g_origTargetCond[i] = reinterpret_cast<SpikeCondFn>(orig);
            ++spikeConds;
        }
    }
    if (patchVtableSlot(0x10D95E0Cu, 4, 0x10023CD6u, reinterpret_cast<void*>(&HookedMasterUpdate), &orig)) {
        g_origMasterUpdate = reinterpret_cast<MasterUpdateFn>(orig);
        ++spikeConds;
    }
    {
        const std::uintptr_t spawnTemplate = g_base + (kFnSpawnFromTemplate - kGhidraBase);
        const bool prologueOk =
            std::memcmp(reinterpret_cast<const void*>(spawnTemplate), kSpawnFromTemplatePrologue, sizeof(kSpawnFromTemplatePrologue)) == 0;
        if (prologueOk)
            installInlineHook(spawnTemplate, sizeof(kSpawnFromTemplatePrologue), reinterpret_cast<void*>(&HookedSpawnFromTemplate),
                              &g_origSpawnFromTemplate);
        void* gibOrig = nullptr;
        const bool gib = g_origSpawnFromTemplate != nullptr &&
                         patchVtableSlot(0x10DA7D64u, 5, 0x1002E2F3u, reinterpret_cast<void*>(&HookedSpawnGibStart), &gibOrig);
        if (gib) g_origSpawnGibStart = reinterpret_cast<SpawnGibStartFn>(gibOrig);
        void* shootOrig = nullptr;
        const bool shoot = patchVtableSlot(0x10DA7440u, 5, 0x10007248u, reinterpret_cast<void*>(&HookedShootStart), &shootOrig);
        if (shoot) g_origShootStart = reinterpret_cast<ShootStartFn>(shootOrig);
        void* hitOrig = nullptr;
        const bool hit = patchVtableSlot(0x10DA7500u, 5, 0x100428BBu, reinterpret_cast<void*>(&HookedHitPosStart), &hitOrig);
        if (hit) g_origHitPosStart = reinterpret_cast<ShootStartFn>(hitOrig);
        BR_LOG_INFO("[gun] his shots' hit position %s", hit ? "hooked (GTA's bullets are the damage)" : "NOT hooked");
        if (FILE* f = std::fopen("prototype_soldierfire.txt", "rb"); f != nullptr) {
            g_soldierFire.store(std::fgetc(f) == '1');
            std::fclose(f);
        }
        BR_LOG_INFO("[people] soldier stand-ins' ShootAction %s (they %s)", shoot ? "hooked" : "NOT hooked",
                    g_soldierFire.load() ? "fire - prototype_soldierfire.txt" : "hold their fire; GTA's officers shoot");
        BR_LOG_INFO("[gib] dissection survey: template spawn %s, SpawnGibAction start %s",
                    g_origSpawnFromTemplate != nullptr ? "hooked" : "NOT hooked", gib ? "hooked" : "NOT hooked");
    }
    if (patchVtableSlot(0x10E79760u, 9, 0x10809C00u, reinterpret_cast<void*>(&HookedSupportingSurface), &orig)) {
        g_origSupportingSurface = reinterpret_cast<SpikeCondFn>(orig);
    } else {
        BR_LOG_WARN("[fight] SupportingSurfaceCondition not hooked (vtable slot not as expected): Groundspike on a far lock-on target "
                    "may come up in front of him");
    }
    BR_LOG_INFO("[fight] hit-sphere hooks: %d of 6 vtable slots (%s); damage action survey: %d of 9; Groundspike conditions: "
                "%d of 8; world-damage ray hook: %d",
                hits, g_fightHooked.load() ? "swings go to GTA as MELEE_VOLUME" : "NOT active, buttons still send MELEE",
                surveyed, spikeConds, installWorldRayHook() ? 1 : 0);
}

void installObstacleSurvey() {
    if (g_origObstacleEval != nullptr || g_base == 0) return;
    const std::uintptr_t target = g_base + (kFnObstacleTypeEval - kGhidraBase);
    if (std::memcmp(reinterpret_cast<const void*>(target), kObstacleEvalPrologue, 5) != 0) {
        BR_LOG_WARN("[obstacle] evaluate prologue mismatch - survey not installed");
        return;
    }
    installInlineHook(target, 5, reinterpret_cast<void*>(&HookedObstacleEval), &g_origObstacleEval);
    // The other nine evaluators. Each patch covers whole, position-independent instructions.
    struct CondHook {
        std::uintptr_t address;
        std::size_t length;
        std::uint8_t prologue[7];
        void* hook;
        void** original;
    };
    const CondHook condHooks[] = {
        {0x100F8D30u, 5, {0x51, 0x8B, 0x44, 0x24, 0x10}, reinterpret_cast<void*>(&HookedCondDistance), &g_origCondDistance},
        {0x100F8EB0u, 6, {0x83, 0xEC, 0x0C, 0x56, 0x8B, 0xF1}, reinterpret_cast<void*>(&HookedCondVelocity), &g_origCondVelocity},
        {0x100F8F50u, 5, {0x51, 0x8B, 0x44, 0x24, 0x10}, reinterpret_cast<void*>(&HookedCondTimeTo), &g_origCondTimeTo},
        {0x100F9140u, 5, {0x51, 0x8B, 0x44, 0x24, 0x10}, reinterpret_cast<void*>(&HookedCondHeight), &g_origCondHeight},
        {0x100F9280u, 6, {0x51, 0x56, 0x8B, 0x74, 0x24, 0x14}, reinterpret_cast<void*>(&HookedCondLength), &g_origCondLength},
        {0x100F9320u, 6, {0x51, 0x56, 0x8B, 0x74, 0x24, 0x14}, reinterpret_cast<void*>(&HookedCondWidth), &g_origCondWidth},
        {0x100F93C0u, 5, {0x51, 0x8B, 0x44, 0x24, 0x10}, reinterpret_cast<void*>(&HookedCondFaceHeight), &g_origCondFaceHeight},
        {0x100F9500u, 6, {0x51, 0x56, 0x8B, 0x74, 0x24, 0x14}, reinterpret_cast<void*>(&HookedCondSlope), &g_origCondSlope},
        {0x100F95A0u, 7, {0x8B, 0x44, 0x24, 0x0C, 0x83, 0xEC, 0x0C}, reinterpret_cast<void*>(&HookedCondFaceHeightSlope),
         &g_origCondFaceHeightSlope},
    };
    int condInstalled = 0;
    for (const CondHook& h : condHooks) {
        const std::uintptr_t at = g_base + (h.address - kGhidraBase);
        if (std::memcmp(reinterpret_cast<const void*>(at), h.prologue, h.length) != 0) continue;
        installInlineHook(at, h.length, h.hook, h.original);
        ++condInstalled;
    }
    BR_LOG_INFO("[obstacle] condition survey: %d of 9 evaluators hooked", condInstalled);
    const std::uintptr_t ctor = g_base + (kFnObstacleCtxCtor - kGhidraBase);
    if (std::memcmp(reinterpret_cast<const void*>(ctor), kObstacleCtorPrologue, 7) == 0) {
        installInlineHook(ctor, 7, reinterpret_cast<void*>(&HookedObstacleCtor), &g_origObstacleCtor);
    }
    const std::uintptr_t wallGetter = g_base + (kFnWallMsgVecGetter - kGhidraBase);
    if (std::memcmp(reinterpret_cast<const void*>(wallGetter), kWallGetterPrologue, 7) == 0) {
        installInlineHook(wallGetter, 7, reinterpret_cast<void*>(&HookedWallGetter),
                          &g_origWallGetter);
    }
    const std::uintptr_t moveColl = g_base + (kFnSetMovementCollisionProps - kGhidraBase);
    if (std::memcmp(reinterpret_cast<const void*>(moveColl), kMoveCollPrologue, 7) == 0) {
        installInlineHook(moveColl, 7, reinterpret_cast<void*>(&HookedMovementCollision),
                          &g_origMoveColl);
    }
    BR_LOG_INFO("[movecoll] survey hook %s", g_origMoveColl != nullptr ? "installed" : "NOT installed (prologue mismatch)");
    // Hot path (every engine message): opt-in only - prototype_intersect_survey.txt = "1".
    bool wantSendTap = false;
    if (FILE* f = std::fopen("prototype_intersect_survey.txt", "rb"); f != nullptr) {
        wantSendTap = std::fgetc(f) == '1';
        std::fclose(f);
    }
    const std::uintptr_t send = g_base + (kFnSendMessage - kGhidraBase);
    if (wantSendTap && std::memcmp(reinterpret_cast<const void*>(send), kSendMessagePrologue, 8) == 0) {
        g_vtIntersectionMsg = static_cast<std::uint32_t>(g_base + (kVtSetIntersectionMoveMsg - kGhidraBase));
        installInlineHook(send, 8, reinterpret_cast<void*>(&HookedSendMessage),
                          &g_origSendMessage);
    }
    BR_LOG_INFO("[intersect] send-message tap %s",
                g_origSendMessage != nullptr ? "installed" : "NOT installed (prologue mismatch)");
    BR_LOG_INFO("[obstacle] survey hooks installed: evaluate=%d ctor=%d wallcache=%d",
                g_origObstacleEval != nullptr ? 1 : 0, g_origObstacleCtor != nullptr ? 1 : 0,
                g_origWallGetter != nullptr ? 1 : 0);
}

// What the guest world looks like to the host (ServerFrame.guest_void / guest_floor_y).
std::atomic<bool> g_guestVoid{false};   // our stream POI is pushed (sim thread writes)
std::atomic<bool> g_guestFloor{false};  // our ground plane is in the physics context
std::atomic<float> g_guestFloorY{0.0f};

// Runs queued engine calls on the object-simulation thread (from HookedWorldMatrix).
// --- Void world (universal-modder: the guest stands in an empty world) ------------------------
// Prototype streams Manhattan's cells around each player slot's streaming point-of-interest stack
// (slot = 0x100408FE(i) -> base [0x1130D31C] + i*0xE0; entries 0x18 bytes at +0x14, count at
// +0xD4, max 8). 0x10825C90 (thiscall, slot, x,y,z, ret 0Ch) pushes a POI and 0x10825DD0
// (thiscall, slot, id, ret 4) pops one; both notify the streamer.
// psm_SetStreamerPOI pushes onto slot 1 and activates slot 1's proxy GameObject - that crashed in
// single-player (null deref in the GO update loop), so here the POI goes on player 0's own stack
// and no GameObject is (de)activated.
// prototype_voidworld.txt: "x y z" = stream around that Prototype point instead of Mercer
// (somewhere empty -> Manhattan unloads around him); "0" / absent = normal streaming.
constexpr std::uintptr_t kFnPlayerSlot = 0x100B7690u;
constexpr std::uintptr_t kFnPushStreamPOI = 0x10825C90u;
constexpr std::uintptr_t kFnPopStreamPOI = 0x10825DD0u;
typedef std::uint32_t(__cdecl* PlayerSlotFn)(int index);
typedef int(__thiscall* PushStreamPOIFn)(void* slot, float x, float y, float z);
typedef void(__thiscall* PopStreamPOIFn)(void* slot, int id);
// psm's resync (0x1056F810, thiscall): with [this+0Ch] < 0 it sends StreamDriverReSync
// (message 0x18) to the current player's stream-driver GameObject.
constexpr std::uintptr_t kFnStreamResync = 0x1056F810u;
typedef void(__thiscall* StreamResyncFn)(void* self);
struct ResyncSelf { std::uint32_t pad[3]; std::int32_t poiId; };
ResyncSelf g_resyncSelf = {{0, 0, 0}, -1};
struct VoidRequest { bool on; float x, y, z; };
std::atomic<std::uint32_t> g_voidSeq{0};    // bumped by the bridge thread on change
VoidRequest g_voidRequest = {false, 0, 0, 0};  // written before g_voidSeq is bumped
std::uint32_t g_voidApplied = 0;             // sim thread only
int g_voidPushed = 0;                        // POIs we pushed on slot 0 (sim thread only)

// Type of the i-th entry on a POI stack: 1 = follow an object (the player's own), 2 = fixed point.
std::uint32_t poiType(std::uint32_t slot, std::uint32_t i) {
    return readU32(slot + 0x14 + i * 0x18 + 0x10);
}

void runVoidWorldJob() {
    const std::uint32_t seq = g_voidSeq.load(std::memory_order_acquire);
    if (seq == g_voidApplied) return;
    const VoidRequest r = g_voidRequest;
    bool ok = true, wait = false;
    int id = -1;
    std::uint32_t slot = 0, before = 0, after = 0;
    __try {
        slot = reinterpret_cast<PlayerSlotFn>(g_base + (kFnPlayerSlot - kGhidraBase))(0);
        before = slot != 0 ? readU32(slot + 0xD4) : 0;
        // Not before the player exists. His own follow entry must already be on the stack: pushed
        // earlier (at the main menu), ours ends up underneath it, nothing unloads, and the resync
        // faults. Seen once: the host then fed Los Santos into a fully loaded Manhattan.
        bool playerEntry = false;
        for (std::uint32_t i = 0; i < before && i < 8; ++i) playerEntry = playerEntry || poiType(slot, i) == 1;
        if (r.on && g_voidPushed == 0 && !playerEntry) {
            wait = true;
        } else {
            // One POI of ours at a time, and only ever pop ours (a fixed point on top).
            if (g_voidPushed > 0 && before > 0 && poiType(slot, before - 1) == 2) {
                reinterpret_cast<PopStreamPOIFn>(g_base + (kFnPopStreamPOI - kGhidraBase))(
                    reinterpret_cast<void*>(slot), 0);
                --g_voidPushed;
            }
            if (r.on && readU32(slot + 0xD4) < 8) {
                id = reinterpret_cast<PushStreamPOIFn>(g_base + (kFnPushStreamPOI - kGhidraBase))(
                    reinterpret_cast<void*>(slot), r.x, r.y, r.z);
                ++g_voidPushed;
            }
            after = readU32(slot + 0xD4);
            reinterpret_cast<StreamResyncFn>(g_base + (kFnStreamResync - kGhidraBase))(&g_resyncSelf);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (wait) {  // the request stays pending
        static bool logged = false;
        if (!logged) BR_LOG_INFO("[void] waiting for the player's own stream entry before pushing ours");
        logged = true;
        return;
    }
    g_voidApplied = seq;
    g_guestVoid.store(ok && g_voidPushed > 0, std::memory_order_relaxed);
    BR_LOG_INFO("[void] %s (%.1f, %.1f, %.1f) on player-0 POI stack 0x%08X: depth %u -> %u, id %d %s",
                r.on ? "push" : "restore", r.x, r.y, r.z, slot, before, after, id,
                ok ? "ok" : "FAULTED (caught)");
    for (std::uint32_t i = 0; slot != 0 && i < after && i < 8; ++i) {
        std::uint32_t e[6] = {};
        safeRead(slot + 0x14 + i * 0x18, e, sizeof(e));
        float f[6];
        std::memcpy(f, e, sizeof(f));
        BR_LOG_INFO("[void]   poi[%u]: %08X %08X %08X %08X %08X %08X (%.1f %.1f %.1f | %.1f %.1f %.1f)",
                    i, e[0], e[1], e[2], e[3], e[4], e[5], f[0], f[1], f[2], f[3], f[4], f[5]);
    }
}

// Bridge thread: poll prototype_voidworld.txt (called once a second).
void pollVoidWorldToggle() {
    VoidRequest want = {false, 0, 0, 0};
    if (FILE* f = std::fopen("prototype_voidworld.txt", "rb"); f != nullptr) {
        float x = 0, y = 0, z = 0;
        if (std::fscanf(f, "%f %f %f", &x, &y, &z) == 3) want = {true, x, y, z};
        std::fclose(f);
    }
    static VoidRequest last = {false, 0, 0, 0};
    static bool first = true;
    const bool changed = want.on != last.on ||
                         (want.on && (want.x != last.x || want.y != last.y || want.z != last.z));
    if (!changed && !first) return;
    const bool wasFirst = first;
    first = false;
    last = want;
    if (wasFirst && !want.on) return;  // nothing to undo at startup
    g_voidRequest = want;
    g_voidSeq.fetch_add(1, std::memory_order_release);
}

// --- Our own colliders (universal-modder "one cube" test: guest colliders we created) ----------
// ravenphysics builds a static object in three steps (SimplePhysicsObjectFactory::Create,
// 0x1066D240): a volume factory makes the collision volume, 0x10655F60 wraps it in a collision
// object, 0x10661040 makes the PhysicsObject and returns its handle. The caller then adds it to
// the physics context (0x1128356C) with 0x10657A50(handle); 0x10657B60(PO*) removes it.
// Volume factories keep their shape as floats from +10h:
//   CollisionPlaneFactory (ctor 0x1067AC70, 20h bytes, volume type 5): normal n (axis-aligned), d;
//     an infinite plane, solid side n.p + d <= 0.
//   CollisionOBBFactory (ctor 0x1067B300, 4Ch bytes, volume type 1): centre, 3x3 axes, half-extents.
// Volumes carry the collider-type mask at +1Ch and a second mask at +20h, read from the live static
// list: Manhattan's ground is 0x08400005 (StaticObject|SupportingSurface|World|CameraPop) / 2 with
// material byte [2] = 6; its wall-runnable building walls add the Building bit (0x08410005),
// material 25.
// A PhysicsObject names the GameObject that owns it at +48h (vtable slot 5), and the engine sends
// that GameObject messages without a null check: 0x1011B300 asks it for its velocity when Mercer
// is about to land on it, which crashed at 0x107E0850 with our ownerless floor. Ours are owned by
// player 0's stream-driver GameObject: it lives as long as the player and ignores those messages.
// prototype_floor.txt: a number = ground plane at that Prototype height; anything else removes it.
// prototype_wall.txt: "x <coord>" or "z <coord>" = building wall there, solid on the lower side of
// the axis; a trailing "-" makes the higher side solid. Anything else removes it.
// prototype_box.txt: "cx cy cz hx hy hz" = axis-aligned building box (centre, half-extents);
// anything else removes it.
constexpr std::uintptr_t kPhysContextPtr = 0x1128356Cu;
constexpr std::uintptr_t kPhysHandleTable = 0x1127CAC0u;  // [+0Ch] -> {PO*, gen} * index
constexpr std::uintptr_t kPhysLocked = 0x1127D3D8u;       // gLock.IsLocked(): physics is stepping
constexpr std::uintptr_t kStreamManagerPtr = 0x1130D350u; // [+C0h] -> stream-driver handle per player
constexpr std::uintptr_t kObjectHandleTable = 0x1128348Cu;
constexpr std::uintptr_t kFnEngineAlloc = 0x107DEF50u;
constexpr std::uintptr_t kFnPlaneFactoryCtor = 0x1067AC70u;
constexpr std::uintptr_t kFnBoxFactoryCtor = 0x1067B300u;
constexpr std::uintptr_t kFnSimpleFactoryCtor = 0x1066DF60u;
constexpr std::uintptr_t kFnSimpleFactoryCreate = 0x1066D240u;
constexpr std::uintptr_t kFnContextAdd = 0x10657A50u;
constexpr std::uintptr_t kFnContextRemove = 0x10657B60u;
constexpr std::uint32_t kGroundColliderMask = 0x08400005u;
constexpr std::uint32_t kBuildingColliderMask = 0x08410005u;
// Manhattan's own static props (read live: lamp posts, benches...) carry 0x00000075 =
// StaticObject|Attachable|HitReaction|Prop (+ bit 0) with second mask 0x302. A vehicle from the
// host gets the same, so Mercer treats it as a thing in the street, not as a building to wall-run.
constexpr std::uint32_t kPropColliderMask = 0x00000075u;
constexpr std::uint32_t kPropSecondMask = 0x00000302u;
// Prototype's own MOVABLE props (its cars) reach Mercer's obstacle sensor as 0x87E: no
// StaticObject bit, SimulatedObject (bit 1), bit 3, the prop bits and Grabbable (bit 11). Bit 1
// is the one that matters: above 1.25 m the motion tree asks "colliderType any of 0x2" (the
// obstacle condition survey below logged it), and only then does he vault a car instead of
// climbing it like a wall. prototype_vehiclemask.txt (hex, read once a second, applied live)
// overrides the mask for experiments.
std::atomic<std::uint32_t> g_vehicleMask{0x0000087Eu};
constexpr std::uint8_t kVolumeBox = 1;
constexpr std::uint8_t kVolumePlane = 5;
typedef void*(__cdecl* EngineAllocFn)(std::uint32_t size);
typedef void*(__thiscall* FactoryCtorFn)(void* self);
typedef std::uint32_t*(__thiscall* FactoryCreateFn)(void* self, std::uint32_t* outHandle);
typedef void(__thiscall* ContextAddFn)(void* context, std::uint32_t handle);
typedef void(__thiscall* ContextRemoveFn)(void* context, void* physicsObject);
struct ColliderSpec {
    bool on;
    std::uint8_t kind;  // kVolumePlane or kVolumeBox
    float shape[15];    // plane: n, d. box: centre, 3x3 axes, half-extents (the factory's +10h block)
    std::uint32_t mask;
    std::uint8_t material;
};
struct ColliderSlot {
    const char* name;
    std::atomic<std::uint32_t> seq{0};  // bumped by the bridge thread on change
    ColliderSpec request = {};          // written before seq is bumped
    std::uint32_t applied = 0;          // sim thread only
    std::uint32_t object = 0;           // our PhysicsObject (sim thread only); 0 = none
    std::uint32_t handle = 0;           // its physics handle
    bool waitLogged = false;            // sim thread only
    explicit ColliderSlot(const char* n) : name(n) {}
};
ColliderSlot g_floorCollider{"floor"};
ColliderSlot g_wallCollider{"wall"};
ColliderSlot g_boxCollider{"box"};

// Player 0's stream-driver GameObject, or 0 while there is none.
std::uint32_t streamDriverObject() {
    const std::uint32_t manager = readU32(g_base + (kStreamManagerPtr - kGhidraBase));
    if (manager < 0x10000u || readU32(manager + 0xC4) == 0) return 0;
    const std::uint32_t handles = readU32(manager + 0xC0);
    const std::uint32_t table = readU32(g_base + (kObjectHandleTable - kGhidraBase));
    if (handles < 0x10000u || table < 0x10000u) return 0;
    std::uint32_t object = 0;
    return resolveHandle(table, readU32(handles), object) ? object : 0;
}

void runColliderJob(ColliderSlot& slot) {
    const std::uint32_t seq = slot.seq.load(std::memory_order_acquire);
    if (seq == slot.applied) return;
    // Never touch ravenphysics while it is stepping; try again on the next call.
    std::uint8_t locked = 1;
    if (!safeRead(g_base + (kPhysLocked - kGhidraBase), &locked, 1) || locked != 0) return;
    const std::uint32_t context = readU32(g_base + (kPhysContextPtr - kGhidraBase));
    if (context == 0) return;  // no physics world yet: keep the request pending
    const ColliderSpec r = slot.request;
    const std::uint32_t owner = r.on ? streamDriverObject() : 0;
    if (r.on && owner == 0) {  // an ownerless collider crashes the engine: wait for the player
        if (!slot.waitLogged) BR_LOG_INFO("[%s] waiting for a stream-driver GameObject to own it", slot.name);
        slot.waitLogged = true;
        return;
    }
    slot.waitLogged = false;
    slot.applied = seq;
    const std::uintptr_t rebase = g_base - kGhidraBase;
    const bool box = r.kind == kVolumeBox;
    bool ok = true;
    std::uint32_t handle = 0xFFFFFFFFu, po = 0, volume = 0, removed = 0;
    __try {
        if (slot.object != 0) {
            removed = slot.object;
            slot.object = 0;
            reinterpret_cast<ContextRemoveFn>(kFnContextRemove + rebase)(
                reinterpret_cast<void*>(context), reinterpret_cast<void*>(removed));
        }
        if (r.on) {
            const EngineAllocFn alloc = reinterpret_cast<EngineAllocFn>(kFnEngineAlloc + rebase);
            std::uint8_t* shape = static_cast<std::uint8_t*>(alloc(box ? 0x4C : 0x20));
            std::uint8_t* factory = static_cast<std::uint8_t*>(alloc(0x20));
            if (shape != nullptr && factory != nullptr) {
                reinterpret_cast<FactoryCtorFn>((box ? kFnBoxFactoryCtor : kFnPlaneFactoryCtor) + rebase)(shape);
                std::memcpy(shape + 0x10, r.shape, (box ? 15 : 4) * sizeof(float));
                reinterpret_cast<FactoryCtorFn>(kFnSimpleFactoryCtor + rebase)(factory);
                std::memcpy(factory + 0x10, &shape, sizeof(shape));
                reinterpret_cast<FactoryCreateFn>(kFnSimpleFactoryCreate + rebase)(factory, &handle);
            }
            if (handle != 0xFFFFFFFFu) {
                const std::uint32_t table = readU32(readU32(kPhysHandleTable + rebase) + 0xC);
                po = readU32(table + (handle & 0xFFFFu) * 8);
                const std::uint32_t co = po != 0 ? readU32(readU32(po + 0x54)) : 0;
                volume = co != 0 ? readU32(readU32(co + 0x50)) : 0;
            }
            // Only add what we fully resolved, and only if the volume is the kind we asked for.
            if (volume != 0 && *reinterpret_cast<std::uint8_t*>(volume) == r.kind) {
                *reinterpret_cast<std::uint8_t*>(volume + 2) = r.material;
                *reinterpret_cast<std::uint32_t*>(volume + 0x1C) = r.mask;
                *reinterpret_cast<std::uint32_t*>(volume + 0x20) = 2;
                *reinterpret_cast<std::uint32_t*>(po + 0x48) = owner;
                reinterpret_cast<ContextAddFn>(kFnContextAdd + rebase)(
                    reinterpret_cast<void*>(context), handle);
                slot.object = po;
                slot.handle = handle;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (&slot == &g_floorCollider) {
        g_guestFloorY.store(-r.shape[3], std::memory_order_relaxed);
        g_guestFloor.store(slot.object != 0, std::memory_order_relaxed);
    }
    if (removed != 0) {
        BR_LOG_INFO("[%s] removed PO 0x%08X (inContext now %u) %s", slot.name, removed,
                    (readU32(removed + 0x3C) >> 16) & 1u, ok ? "ok" : "FAULTED (caught)");
    }
    if (!r.on) return;
    float aabb[6] = {};
    if (po != 0) safeRead(po + 0x08, aabb, sizeof(aabb));
    BR_LOG_INFO("[%s] %s (%.2f %.2f %.2f %.2f) mask 0x%08X: handle 0x%08X PO 0x%08X volume 0x%08X "
                "owner 0x%08X aabb x=[%.1f, %.1f] y=[%.1f, %.1f] z=[%.1f, %.1f] inContext=%u %s",
                slot.name, box ? "box" : "plane", r.shape[0], r.shape[1], r.shape[2], r.shape[3], r.mask,
                handle, po, volume, owner, aabb[0], aabb[3], aabb[1], aabb[4], aabb[2], aabb[5],
                po != 0 ? (readU32(po + 0x3C) >> 16) & 1u : 0u,
                ok ? (slot.object != 0 ? "ADDED" : "not added (unresolved)") : "FAULTED (caught)");
}

void requestCollider(ColliderSlot& slot, const ColliderSpec& want, ColliderSpec& last) {
    if (want.on == last.on && want.kind == last.kind && want.mask == last.mask && want.material == last.material &&
        std::memcmp(want.shape, last.shape, sizeof(want.shape)) == 0) {
        return;
    }
    last = want;
    slot.request = want;
    slot.seq.fetch_add(1, std::memory_order_release);
}

// Bridge thread: poll prototype_floor.txt, prototype_wall.txt and prototype_box.txt (once a second).
void pollColliderToggles() {
    static ColliderSpec lastFloor = {}, lastWall = {}, lastBox = {};
    {
        bool spike = true;
        if (FILE* f = std::fopen("prototype_spiketarget.txt", "rb"); f != nullptr) {
            int v = 1;
            if (std::fscanf(f, "%d", &v) == 1) spike = v != 0;
            std::fclose(f);
        }
        g_spikeTarget.store(spike, std::memory_order_relaxed);
        bool trace = false;
        if (FILE* f = std::fopen("prototype_spiketrace.txt", "rb"); f != nullptr) {
            int v = 0;
            if (std::fscanf(f, "%d", &v) == 1) trace = v != 0;
            std::fclose(f);
        }
        g_spikeTrace.store(trace, std::memory_order_relaxed);
        bool field = true;
        if (FILE* f = std::fopen("prototype_spikefield.txt", "rb"); f != nullptr) {
            int v = 1;
            if (std::fscanf(f, "%d", &v) == 1) field = v != 0;
            std::fclose(f);
        }
        g_spikeField.store(field, std::memory_order_relaxed);
    }
    ColliderSpec floor = {};
    if (FILE* f = std::fopen("prototype_floor.txt", "rb"); f != nullptr) {
        float h = 0;
        int material = 6;
        if (std::fscanf(f, "%f %d", &h, &material) >= 1) {
            floor.on = true;
            floor.kind = kVolumePlane;
            floor.shape[1] = 1.0f;  // solid below: y <= h
            floor.shape[3] = -h;
            floor.mask = kGroundColliderMask;
            floor.material = static_cast<std::uint8_t>(material);   // LAB: "<height> <material>"
        }
        std::fclose(f);
    }
    requestCollider(g_floorCollider, floor, lastFloor);

    ColliderSpec wall = {};
    if (FILE* f = std::fopen("prototype_wall.txt", "rb"); f != nullptr) {
        char axis = 0, side = 0;
        float c = 0;
        const int got = std::fscanf(f, " %c %f %c", &axis, &c, &side);
        if (got >= 2 && (axis == 'x' || axis == 'z')) {
            const bool upper = got == 3 && side == '-';  // solid on the higher side of the axis
            wall.on = true;
            wall.kind = kVolumePlane;
            wall.shape[axis == 'x' ? 0 : 2] = upper ? -1.0f : 1.0f;
            wall.shape[3] = upper ? c : -c;
            wall.mask = kBuildingColliderMask;
            wall.material = 25;
        }
        std::fclose(f);
    }
    requestCollider(g_wallCollider, wall, lastWall);

    ColliderSpec boxSpec = {};
    if (FILE* f = std::fopen("prototype_box.txt", "rb"); f != nullptr) {
        float v[6] = {};
        char kind[16] = {};
        const int got = std::fscanf(f, "%f %f %f %f %f %f %15s", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], kind);
        if (got >= 6 && v[3] > 0 && v[4] > 0 && v[5] > 0) {
            boxSpec.on = true;
            boxSpec.kind = kVolumeBox;
            std::memcpy(boxSpec.shape, v, 3 * sizeof(float));           // centre
            boxSpec.shape[3] = boxSpec.shape[7] = boxSpec.shape[11] = 1.0f;  // axes = identity
            std::memcpy(boxSpec.shape + 12, v + 3, 3 * sizeof(float));  // half-extents
            boxSpec.mask = kBuildingColliderMask;
            boxSpec.material = 25;
            if (got == 7 && kind[0] == 'g') {   // LAB: "... g" = ground, as the feed's ground boxes
                boxSpec.mask = kGroundColliderMask;
                boxSpec.material = 6;
            }
            // LAB: "... m<hex>" = this collider-type mask (bit 24 Water, 10 Volume: what makes
            // Prototype's water?), material 6.
            if (got == 7 && kind[0] == 'm') {
                boxSpec.mask = static_cast<std::uint32_t>(std::strtoul(kind + 1, nullptr, 16));
                boxSpec.material = 6;
            }
        }
        std::fclose(f);
    }
    requestCollider(g_boxCollider, boxSpec, lastBox);
}

// --- World feed: Los Santos as building boxes --------------------------------------------------
// In takeover, GTA measures Los Santos around Mercer and sends it as axis-aligned boxes in
// Prototype space (ClientFrame.world_boxes, centimetres: centre, half-extents). Each box lives in a
// pooled building box of ours. A box that leaves the set is taken out of the physics context and
// its PhysicsObject is reused for the next new box: the shape is rewritten in the volume (+48h),
// then the volume's bounds are recomputed (0x106642D0) and copied to the object, and the
// object is added again. One factory pair makes every pooled box, so nothing is allocated per box
// while Mercer roams.
// A box of kind 1 is the ground: a huge box with the ground mask whose top is where Mercer walks.
// The host moves it (down when he walks off a roof, up to his feet when he lands on something), so
// while one is live the plane from prototype_floor.txt is taken out of the context; it comes back
// when the feed stops.
// The context keeps every object in fixed-size tables ([context+C4h]: u16 moving count, u16 static
// count, first table at +0Ch as {begin, end} of 4-byte entries, sized once at start-up) and adds
// without checking for room. Overfilling them corrupted its hash chains: the next remove never
// returned (0x106822D0, main thread at 100%). So the pool takes boxes out before it puts new
// ones in, and never adds unless kFeedHeadroom entries stay free.
constexpr std::uintptr_t kFnBoxVolumeBounds = 0x106642D0u;  // thiscall(volume)
constexpr std::size_t kFeedPool = 420;
constexpr int kFeedOpsPerCall = 48;  // boxes placed/removed per engine frame
constexpr std::uint32_t kFeedHeadroom = 96;  // table entries always left to the engine
// THE LIMIT IS 512 OBJECTS. The tables at [context+C4h] hold 768, but the hashes beside them
// ([tables+34h], +44h, +54h: {next-link array, capacity}) are built for 200h object indices, and an
// index is the object's place among static + moving objects. Past 511 the engine reads and writes
// outside the link array and its chains become cyclic: it hung twice that way (0x106822D0,
// 0x10689EE0), each time when our boxes plus the engine's own objects crossed 512. The engine's
// own share is not small: Manhattan's cells and props around the far stream point reach ~170.
// So: no add once the context holds kFeedMaxObjects, and if the engine's own objects push the
// total past kFeedShedObjects our boxes are taken out again, a few per frame.
// Seen 11-28 (a fourth hang, 0x10689EE0 again, on an X + Y move; its chain index 0xE560 against 0x200): the
// context at 410 and shedding when the move's burst came - a burst inside one engine frame cannot be shed in
// time. Our share is kept small instead (nearest boxes first): Prototype's own fights fit in 512 by themselves.
// Seen after the rifle leak was fixed (6ff93d9): the context at rest 136 - 207 (the engine's own share small
// again), but with 150 boxes the far terrain was gone - the critical-mass Groundspike's clusters 35 - 65 m out
// came up on the slab 17 m under GTA's ground there ("I dont think all the spikes are coming"). 220 now.
constexpr std::uint32_t kFeedMaxLive = 220;
// Seen 11-28 (a third hang, 0x10689EE0's walk at 0x10689FE0, during the Tendril Barrage): the context at
// 413 - 430 all session, the engine's own share up to ~260 in fights - a Devastator's burst of tendrils,
// debris and bodies crossed 512 before 16 boxes a frame could be shed. More room is left now.
constexpr std::uint32_t kFeedMaxObjects = 340;
constexpr std::uint32_t kFeedShedObjects = 380;
constexpr std::uint32_t kFeedShedPerCall = 64;
std::uint32_t g_contextPeak = 0;   // most objects the context held since the last [jobs] line
typedef void(__thiscall* BoundsFn)(void* self);
// cx, cy, cz, h0, hy, h2 (cm), kind, ax, az (the box's own axis in x/z, x 10000), id
typedef std::array<std::int32_t, 10> FeedBox;
constexpr std::int32_t kFeedVehicle = 2;  // moves: matched by id, not by where it is
constexpr std::int32_t kFeedGround = 1;
std::atomic<bool> g_feedFloor{false};    // a ground box is live (sim thread writes)
std::atomic<float> g_feedFloorY{0.0f};   // its top
struct FeedSlot {
    std::uint32_t po = 0, handle = 0, volume = 0;
    bool live = false;  // in the physics context, at `box`
    FeedBox box{};
    // Its place in the host's list (nearest first). When the engine's tables are short, boxes go
    // in by it and come out against it, so what is left out is the far end, never his wall.
    std::uint32_t rank = 0;
};
std::mutex g_feedMutex;
std::vector<FeedBox> g_feedPending;          // guarded by g_feedMutex
bool g_feedDirty = false;                    // guarded by g_feedMutex
std::atomic<std::uint32_t> g_feedRev{0};     // newest revision received (bridge thread writes)
// Sim thread only.
std::vector<FeedSlot> g_feedSlots;

bool feedSupports(float x, float y, float z) {
    const float feet = y - 1.0f;
    for (const FeedSlot& slot : g_feedSlots) {
        if (!slot.live) continue;
        const FeedBox& b = slot.box;
        const float top = (b[1] + b[4]) * 0.01f;
        if (top > feet + 0.1f || top < feet - 0.5f) continue;
        const float dx = x - b[0] * 0.01f, dz = z - b[2] * 0.01f;
        float ax = b[7] * 0.0001f, az = b[8] * 0.0001f;
        if (ax * ax + az * az < 0.25f) {
            ax = 1.0f;
            az = 0.0f;
        }
        if (std::fabs(dx * ax + dz * az) < b[3] * 0.01f && std::fabs(-dx * az + dz * ax) < b[5] * 0.01f) return true;
    }
    return false;
}

float feedLiftOut(float x, float y, float z, float above, bool noVehicles) {
    float lift = 0.0f;
    // A few passes: out of one box can be into the one above it.
    for (int pass = 0; pass < 3; ++pass) {
        bool moved = false;
        const float feet = y + lift - above;
        for (const FeedSlot& slot : g_feedSlots) {
            if (!slot.live || (noVehicles && slot.box[6] == kFeedVehicle)) continue;
            const FeedBox& b = slot.box;
            const float cx = b[0] * 0.01f, cy = b[1] * 0.01f, cz = b[2] * 0.01f;
            const float hx = b[3] * 0.01f, hy = b[4] * 0.01f, hz = b[5] * 0.01f;
            const float top = cy + hy, bottom = cy - hy;
            if (!(feet < top - 0.05f && (std::max)(y + lift, feet + 0.5f) > bottom)) continue;
            const float dx = x - cx, dz = z - cz;
            float ax = b[7] * 0.0001f, az = b[8] * 0.0001f;
            if (ax * ax + az * az < 0.25f) {
                ax = 1.0f;
                az = 0.0f;
            }
            const float u = dx * ax + dz * az, w = -dx * az + dz * ax;
            if (std::fabs(u) >= hx || std::fabs(w) >= hz) continue;
            lift = top + above - y;
            moved = true;
        }
        if (!moved) break;
    }
    return lift > 0.0f ? lift : 0.0f;
}
std::vector<std::pair<std::uint32_t, FeedBox>> g_feedRetunes;  // live slot, its new box (same footprint)
std::vector<std::uint32_t> g_feedRemoves;                      // slot index
std::vector<std::pair<std::uint32_t, FeedBox>> g_feedAdds;     // free slot, box: go in BEFORE the removes
std::vector<std::pair<std::uint32_t, FeedBox>> g_feedLateAdds; // slot freed by a remove, box
bool g_feedJobActive = false;
std::uint32_t g_feedJobBoxes = 0, g_feedJobAdds = 0, g_feedJobRemoves = 0, g_feedJobRetunes = 0;
std::uint32_t g_feedJobFailed = 0, g_feedJobNoRoom = 0;
std::uint8_t* g_feedShape = nullptr;    // the pool's CollisionOBBFactory
std::uint8_t* g_feedFactory = nullptr;  // the pool's SimplePhysicsObjectFactory
std::uint32_t g_feedLockedCalls = 0, g_feedCalls = 0;
std::atomic<std::uint32_t> g_chainMisses{0};   // broadphase chain unlinks that found nothing (SafeChainUnlink)
std::uint32_t g_feedStillIn = 0;   // pooled boxes found still in the context when re-placed (taken out first)

// Puts a pooled box at `shape` (centre, 3x3 axes, half-extents) and adds it to the context.
bool feedPlace(FeedSlot* slot, const float* shape, std::int32_t kind, std::uint32_t context,
               std::uint32_t owner) {
    const std::uintptr_t rebase = g_base - kGhidraBase;
    __try {
        if (slot->po == 0) {
            if (g_feedFactory == nullptr) {
                const EngineAllocFn alloc = reinterpret_cast<EngineAllocFn>(kFnEngineAlloc + rebase);
                std::uint8_t* boxFactory = static_cast<std::uint8_t*>(alloc(0x4C));
                std::uint8_t* factory = static_cast<std::uint8_t*>(alloc(0x20));
                if (boxFactory == nullptr || factory == nullptr) return false;
                reinterpret_cast<FactoryCtorFn>(kFnBoxFactoryCtor + rebase)(boxFactory);
                reinterpret_cast<FactoryCtorFn>(kFnSimpleFactoryCtor + rebase)(factory);
                std::memcpy(factory + 0x10, &boxFactory, sizeof(boxFactory));
                g_feedShape = boxFactory;
                g_feedFactory = factory;
            }
            std::memcpy(g_feedShape + 0x10, shape, 15 * sizeof(float));
            std::uint32_t handle = 0xFFFFFFFFu;
            reinterpret_cast<FactoryCreateFn>(kFnSimpleFactoryCreate + rebase)(g_feedFactory, &handle);
            if (handle == 0xFFFFFFFFu) return false;
            const std::uint32_t table = readU32(readU32(kPhysHandleTable + rebase) + 0xC);
            const std::uint32_t po = readU32(table + (handle & 0xFFFFu) * 8);
            const std::uint32_t co = po != 0 ? readU32(readU32(po + 0x54)) : 0;
            const std::uint32_t volume = co != 0 ? readU32(readU32(co + 0x50)) : 0;
            if (volume == 0 || *reinterpret_cast<std::uint8_t*>(volume) != kVolumeBox) return false;
            slot->po = po;
            slot->handle = handle;
            slot->volume = volume;
        } else {
            // Still in the context (a remove that faulted, a slot marked free with its box still in):
            // taken out first, with the bounds it went in with. Seen 11-28 (twice, PIDs 30168 / 29084):
            // Prototype froze in the context's remove (0x10657B60 -> 0x10684840 -> 0x106822D0),
            // whose bucket walk has no end check - an object re-shaped while in, then removed, is looked
            // for in buckets of its new bounds where it never was, forever.
            if (((readU32(slot->po + 0x3C) >> 16) & 1u) != 0) {
                reinterpret_cast<ContextRemoveFn>(kFnContextRemove + rebase)(reinterpret_cast<void*>(context),
                                                                             reinterpret_cast<void*>(slot->po));
                ++g_feedStillIn;
            }
            std::memcpy(reinterpret_cast<void*>(slot->volume + 0x48), shape, 15 * sizeof(float));
            reinterpret_cast<BoundsFn>(kFnBoxVolumeBounds + rebase)(reinterpret_cast<void*>(slot->volume));
            // One volume, so the object's bounds (+08h) are the volume's (+04h): min, max.
            std::memcpy(reinterpret_cast<void*>(slot->po + 0x08),
                        reinterpret_cast<const void*>(slot->volume + 0x04), 6 * sizeof(float));
        }
        *reinterpret_cast<std::uint8_t*>(slot->volume + 2) = kind == kFeedGround ? 6 : 25;
        *reinterpret_cast<std::uint32_t*>(slot->volume + 0x1C) =
            kind == kFeedGround ? kGroundColliderMask
                                : (kind == kFeedVehicle ? g_vehicleMask.load(std::memory_order_relaxed)
                                                        : kBuildingColliderMask);
        *reinterpret_cast<std::uint32_t*>(slot->volume + 0x20) =
            kind == kFeedVehicle ? kPropSecondMask : 2u;
        *reinterpret_cast<std::uint32_t*>(slot->po + 0x48) = owner;
        reinterpret_cast<ContextAddFn>(kFnContextAdd + rebase)(reinterpret_cast<void*>(context),
                                                               slot->handle);
        return ((readU32(slot->po + 0x3C) >> 16) & 1u) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool feedRemove(std::uint32_t po, std::uint32_t context) {
    // Not in the context: nothing to take out (a review, 11-29: a slot shed or evicted for room could
    // still be queued as a remove, and the engine's remove ran a second time on an object not in -
    // the bucket walk that froze Prototype, see feedPlace). The same in-context bit feedPlace reads.
    if (((readU32(po + 0x3C) >> 16) & 1u) == 0) return true;
    __try {
        reinterpret_cast<ContextRemoveFn>(kFnContextRemove + (g_base - kGhidraBase))(
            reinterpret_cast<void*>(context), reinterpret_cast<void*>(po));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Entries still free in the context's object tables (0 when they cannot be read).
std::uint32_t contextRoom(std::uint32_t context) {
    const std::uint32_t tables = readU32(context + 0xC4);
    if (tables < 0x10000u) return 0;
    const std::uint32_t begin = readU32(tables + 0x0C), end = readU32(tables + 0x10);
    if (begin < 0x10000u || end <= begin) return 0;
    const std::uint32_t capacity = (end - begin) / 4u;
    const std::uint32_t used = static_cast<std::uint32_t>(readU16(tables)) + readU16(tables + 2);
    return capacity > used ? capacity - used : 0;
}

// Objects in the context right now, moving and static (0xFFFF when it cannot be read).
std::uint32_t contextUsed(std::uint32_t context) {
    const std::uint32_t tables = readU32(context + 0xC4);
    if (tables < 0x10000u) return 0xFFFFu;
    return static_cast<std::uint32_t>(readU16(tables)) + readU16(tables + 2);
}

bool g_feedJobGround = false;  // the set being applied has a ground box

// Takes prototype_floor.txt's plane out of the context or puts it back (it keeps existing).
void showFilePlane(bool show, std::uint32_t context) {
    const std::uint32_t po = g_floorCollider.object;
    if (po == 0 || context == 0) return;
    const bool in = ((readU32(po + 0x3C) >> 16) & 1u) != 0;
    if (in == show) return;
    __try {
        const std::uintptr_t rebase = g_base - kGhidraBase;
        if (show) {
            reinterpret_cast<ContextAddFn>(kFnContextAdd + rebase)(reinterpret_cast<void*>(context),
                                                                   g_floorCollider.handle);
        } else {
            reinterpret_cast<ContextRemoveFn>(kFnContextRemove + rebase)(
                reinterpret_cast<void*>(context), reinterpret_cast<void*>(po));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// The live ground box's top, published for the host; false when there is none.
bool feedGroundTop(float& y) {
    for (const FeedSlot& slot : g_feedSlots) {
        if (slot.live && slot.box[6] == kFeedGround) {
            y = (slot.box[1] + slot.box[4]) * 0.01f;
            return true;
        }
    }
    return false;
}

std::uint32_t feedLive() {
    std::uint32_t live = 0;
    for (const FeedSlot& slot : g_feedSlots) live += slot.live ? 1u : 0u;
    return live;
}

// Works out which pooled boxes stay, which only change height, which go and which are new.
void planWorldFeed(const std::vector<FeedBox>& want) {
    std::map<FeedBox, int> missing;
    std::map<FeedBox, std::uint32_t> rankOf;
    for (std::uint32_t n = 0; n < want.size(); ++n) {
        ++missing[want[n]];
        rankOf.emplace(want[n], n);
    }
    g_feedRetunes.clear();
    g_feedRemoves.clear();
    g_feedAdds.clear();
    g_feedLateAdds.clear();
    std::vector<std::uint32_t> spare, stale, freed;
    for (std::uint32_t i = 0; i < g_feedSlots.size(); ++i) {
        FeedSlot& s = g_feedSlots[i];
        if (!s.live) {
            spare.push_back(i);
            continue;
        }
        const auto it = missing.find(s.box);
        if (it != missing.end() && it->second > 0) {  // already in place
            --it->second;
            s.rank = rankOf[s.box];
        } else {
            stale.push_back(i);
        }
    }
    // A box that keeps its footprint (same x/z centre and size) is retuned in one step, so the
    // roof Mercer stands on is never missing while the anchor's height offset moves.
    typedef std::array<std::int32_t, 5> Footprint;
    // The ground counts as one footprint wherever it is: it is moved in one step, never absent.
    const auto footprintOf = [](const FeedBox& b) {
        if (b[6] == kFeedGround) return Footprint{0, 0, 0, 0, kFeedGround};
        if (b[6] == kFeedVehicle) return Footprint{b[9], 0, 0, 0, kFeedVehicle};
        return Footprint{b[0], b[2], b[3], b[5], b[6]};
    };
    std::map<Footprint, std::vector<FeedBox>> byFootprint;
    for (const auto& [box, count] : missing) {
        for (int n = 0; n < count; ++n) byFootprint[footprintOf(box)].push_back(box);
    }
    for (const std::uint32_t i : stale) {
        const FeedBox& old = g_feedSlots[i].box;
        const auto it = byFootprint.find(footprintOf(old));
        if (it != byFootprint.end() && !it->second.empty()) {
            g_feedRetunes.emplace_back(i, it->second.back());
            it->second.pop_back();
        } else {
            g_feedRemoves.push_back(i);
            freed.push_back(i);
        }
    }
    // New boxes go in BEFORE old ones come out wherever a slot is free (a wall that is only being
    // re-cut must not be missing for a frame: Mercer wall-running it went straight through). Only
    // when the pool is full do they wait for a slot a remove frees.
    for (const auto& [footprint, boxes] : byFootprint) {
        for (const FeedBox& box : boxes) {
            if (!spare.empty()) {
                g_feedAdds.emplace_back(spare.back(), box);
                spare.pop_back();
            } else if (g_feedSlots.size() < kFeedPool) {
                g_feedSlots.emplace_back();
                g_feedAdds.emplace_back(static_cast<std::uint32_t>(g_feedSlots.size() - 1), box);
            } else if (!freed.empty()) {
                g_feedLateAdds.emplace_back(freed.back(), box);
                freed.pop_back();
            } else {
                ++g_feedJobFailed;  // pool exhausted: this box is dropped
            }
        }
    }
    // Back of each list runs first: the ground before anything else, then the host's order.
    const auto groundLast = [&rankOf](const std::pair<std::uint32_t, FeedBox>& a,
                                      const std::pair<std::uint32_t, FeedBox>& b) {
        const bool ga = a.second[6] == kFeedGround, gb = b.second[6] == kFeedGround;
        if (ga != gb) return gb;
        return rankOf[a.second] > rankOf[b.second];
    };
    std::stable_sort(g_feedRetunes.begin(), g_feedRetunes.end(), groundLast);
    std::stable_sort(g_feedAdds.begin(), g_feedAdds.end(), groundLast);
    std::stable_sort(g_feedLateAdds.begin(), g_feedLateAdds.end(), groundLast);
    for (const auto* list : {&g_feedRetunes, &g_feedAdds, &g_feedLateAdds}) {
        for (const auto& [index, box] : *list) g_feedSlots[index].rank = rankOf[box];
    }
    g_feedJobGround = false;
    for (const FeedBox& b : want) g_feedJobGround = g_feedJobGround || b[6] == kFeedGround;
    g_feedJobBoxes = static_cast<std::uint32_t>(want.size());
    g_feedJobRetunes = static_cast<std::uint32_t>(g_feedRetunes.size());
    g_feedJobRemoves = static_cast<std::uint32_t>(g_feedRemoves.size());
    g_feedJobAdds = static_cast<std::uint32_t>(g_feedAdds.size() + g_feedLateAdds.size());
}

// The engine's own objects have grown: give table room back by taking building boxes out.
void shedWorldFeed() {
    const std::uint32_t context = readU32(g_base + (kPhysContextPtr - kGhidraBase));
    std::uint8_t locked = 1;
    if (context == 0 || !safeRead(g_base + (kPhysLocked - kGhidraBase), &locked, 1) || locked != 0) return;
    std::uint32_t used = contextUsed(context);
    if (used != 0xFFFFu && used > g_contextPeak) g_contextPeak = used;
    if (used == 0xFFFFu || used < kFeedShedObjects) return;
    std::uint32_t shed = 0;
    while (used >= kFeedShedObjects && shed < kFeedShedPerCall) {  // the far end of the host's list first
        FeedSlot* last = nullptr;
        for (FeedSlot& slot : g_feedSlots) {
            if (slot.live && slot.box[6] != kFeedGround && (last == nullptr || slot.rank > last->rank)) last = &slot;
        }
        if (last == nullptr) break;
        feedRemove(last->po, context);
        last->live = false;
        ++shed;
        --used;
    }
    static std::uint64_t lastLog = 0;
    const std::uint64_t now = GetTickCount64();
    if (shed != 0 && now - lastLog >= 1000) {
        lastLog = now;
        BR_LOG_WARN("[feed] the context holds %u objects: took %u of our boxes out", used + shed, shed);
    }
}

// For the log: the box he comes to rest on, when it is not the ground. GTA logs where he stands on
// nothing of its own (`[air] standing on nothing of GTA's`); this says which of our boxes held him
// there (seen: 20 m over Legion Square, 7 m over a street by a scaffolded front).
void sayFootingBox() {
    static std::uint64_t stillSinceMs = 0, saidMs = 0;
    static FeedBox said{};
    const std::uint64_t now = GetTickCount64();
    Vec3 me{}, going{};
    if (!playerPosition(me) || !playerVelocity(going)) return;
    if (std::fabs(going.y) > 0.5f) {
        stillSinceMs = now;
        return;
    }
    if (now - stillSinceMs < 300 || now - saidMs < 1000) return;
    float groundTop = 0.0f;
    const bool haveGround = feedGroundTop(groundTop);
    const float feet = me.y - 1.0f;
    if (haveGround && feet < groundTop + 1.5f) return;
    for (const FeedSlot& slot : g_feedSlots) {
        if (!slot.live || slot.box[6] == kFeedGround) continue;
        const FeedBox& b = slot.box;
        const float top = (b[1] + b[4]) * 0.01f;
        if (feet < top - 0.6f || feet > top + 0.6f) continue;
        float ax = b[7] * 0.0001f, az = b[8] * 0.0001f;
        const float len = std::sqrt(ax * ax + az * az);
        if (len < 0.5f) { ax = 1.0f; az = 0.0f; } else { ax /= len; az /= len; }
        const float dx = me.x - b[0] * 0.01f, dz = me.z - b[2] * 0.01f;
        if (std::fabs(dx * ax + dz * az) > b[3] * 0.01f + 0.4f || std::fabs(dz * ax - dx * az) > b[5] * 0.01f + 0.4f) continue;
        saidMs = now;
        if (b == said) return;
        said = b;
        BR_LOG_INFO("[feed] he rests on a box %.1f m over the ground box: kind %d, centre (%.2f, %.2f, %.2f), half (%.2f, %.2f, %.2f), "
                    "axis (%.3f, %.3f), id %d, rank %u; him at (%.2f, %.2f, %.2f)",
                    feet - groundTop, b[6], b[0] * 0.01f, b[1] * 0.01f, b[2] * 0.01f, b[3] * 0.01f, b[4] * 0.01f, b[5] * 0.01f, ax, az,
                    b[9], slot.rank, me.x, me.y, me.z);
        return;
    }
}

void runWorldFeedJob() {
    if (!g_feedJobActive) {
        std::vector<FeedBox> want;
        {
            std::lock_guard<std::mutex> lock(g_feedMutex);
            if (!g_feedDirty) return;
            g_feedDirty = false;
            want.swap(g_feedPending);
        }
        g_feedJobFailed = g_feedJobNoRoom = 0;
        planWorldFeed(want);
        g_feedJobActive = true;
    }
    // Never touch ravenphysics while it is stepping; carry on at the next call.
    ++g_feedCalls;
    std::uint8_t locked = 1;
    if (!safeRead(g_base + (kPhysLocked - kGhidraBase), &locked, 1) || locked != 0) {
        ++g_feedLockedCalls;
        return;
    }
    const std::uint32_t context = readU32(g_base + (kPhysContextPtr - kGhidraBase));
    if (context == 0) return;
    const std::uint32_t owner = streamDriverObject();
    if (owner == 0 && !(g_feedRetunes.empty() && g_feedAdds.empty() && g_feedLateAdds.empty())) {
        return;  // ownerless = crash
    }
    // A set without ground: the file's plane has to be back before our ground box goes.
    if (!g_feedJobGround) showFilePlane(true, context);
    const auto shapeOf = [](const FeedBox& box, float* shape) {
        // The volume's three triplets are the box's axes in world space (its bounds routine
        // 0x107D4450 scales each triplet by its own half-extent): our axis, up, and their
        // cross product.
        float ax = box[7] * 0.0001f, az = box[8] * 0.0001f;
        const float len = std::sqrt(ax * ax + az * az);
        if (len < 0.5f) { ax = 1.0f; az = 0.0f; } else { ax /= len; az /= len; }
        const float s[15] = {box[0] * 0.01f, box[1] * 0.01f, box[2] * 0.01f, ax, 0, az, 0, 1, 0,
                             -az, 0, ax, box[3] * 0.01f, box[4] * 0.01f, box[5] * 0.01f};
        std::memcpy(shape, s, sizeof(s));
    };
    float shape[15];
    int ops = 0;
    static std::uint32_t appliedVehicleMask = 0;
    const std::uint32_t vehicleMask = g_vehicleMask.load(std::memory_order_relaxed);
    if (vehicleMask != appliedVehicleMask && owner != 0) {  // new type: live vehicle boxes go in again
        appliedVehicleMask = vehicleMask;
        std::uint32_t redone = 0;
        for (FeedSlot& slot : g_feedSlots) {
            if (!slot.live || slot.box[6] != kFeedVehicle) continue;
            shapeOf(slot.box, shape);
            slot.live = feedRemove(slot.po, context) && feedPlace(&slot, shape, kFeedVehicle, context, owner);
            ++redone;
        }
        BR_LOG_INFO("[feed] vehicle collider type 0x%08X (%u live vehicle boxes redone)", vehicleMask, redone);
    }
    while (!g_feedRetunes.empty() && ops < kFeedOpsPerCall) {
        FeedSlot& slot = g_feedSlots[g_feedRetunes.back().first];
        const FeedBox box = g_feedRetunes.back().second;
        g_feedRetunes.pop_back();
        // Shed for room since the plan (shedWorldFeed): it stays out, not put back by its retune (a review, 11-29).
        if (!slot.live) continue;
        ++ops;
        shapeOf(box, shape);
        slot.live = feedRemove(slot.po, context) && feedPlace(&slot, shape, box[6], context, owner);
        if (slot.live) slot.box = box;
        else ++g_feedJobFailed;
    }
    // One new box into its slot, if the engine's tables have room (the ground always goes in).
    // Short of room, a nearer box takes the place of the farthest live one: as he runs, the far
    // boxes already in would otherwise keep the tiles he reaches out.
    const auto full = [&]() {
        return feedLive() >= kFeedMaxLive || contextUsed(context) >= kFeedMaxObjects ||
               contextRoom(context) <= kFeedHeadroom;
    };
    const auto place = [&](std::uint32_t index, const FeedBox& box) {
        if (box[6] != kFeedGround && full()) {
            FeedSlot* farthest = nullptr;
            for (FeedSlot& other : g_feedSlots) {
                if (!other.live || other.box[6] == kFeedGround || &other == &g_feedSlots[index]) continue;
                if (farthest == nullptr || other.rank > farthest->rank) farthest = &other;
            }
            if (farthest == nullptr || farthest->rank <= g_feedSlots[index].rank) return false;
            ++ops;
            feedRemove(farthest->po, context);
            farthest->live = false;
            if (full()) return false;
        }
        shapeOf(box, shape);
        FeedSlot& slot = g_feedSlots[index];
        if (feedPlace(&slot, shape, box[6], context, owner)) {
            slot.live = true;
            slot.box = box;
        } else {
            slot = FeedSlot{};  // never add the same object twice: start this slot afresh
            ++g_feedJobFailed;
        }
        return true;
    };
    // New boxes first...
    while (g_feedRetunes.empty() && !g_feedAdds.empty() && ops < kFeedOpsPerCall) {
        const std::uint32_t index = g_feedAdds.back().first;
        const FeedBox box = g_feedAdds.back().second;
        g_feedAdds.pop_back();
        ++ops;
        // No room yet: it waits for the removes like the late ones (its slot stays its own).
        if (!place(index, box)) g_feedLateAdds.emplace_back(index, box);
    }
    // ...then the old ones out...
    while (g_feedRetunes.empty() && g_feedAdds.empty() && !g_feedRemoves.empty() && ops < kFeedOpsPerCall) {
        FeedSlot& slot = g_feedSlots[g_feedRemoves.back()];
        g_feedRemoves.pop_back();
        ++ops;
        if (!feedRemove(slot.po, context)) ++g_feedJobFailed;
        slot.live = false;
    }
    // ...then whatever had to wait for room or for a slot.
    while (g_feedRetunes.empty() && g_feedAdds.empty() && g_feedRemoves.empty() && !g_feedLateAdds.empty() &&
           ops < kFeedOpsPerCall) {
        const std::uint32_t index = g_feedLateAdds.back().first;
        const FeedBox box = g_feedLateAdds.back().second;
        g_feedLateAdds.pop_back();
        ++ops;
        if (!place(index, box)) ++g_feedJobNoRoom;  // the engine's tables are nearly full: left out
    }
    // Our ground in place: the file's plane steps aside (it may be above the new ground).
    float groundTop = 0.0f;
    const bool haveGround = feedGroundTop(groundTop);
    if (haveGround) showFilePlane(false, context);
    g_feedFloorY.store(groundTop, std::memory_order_relaxed);
    g_feedFloor.store(haveGround, std::memory_order_relaxed);
    if (!g_feedRetunes.empty() || !g_feedRemoves.empty() || !g_feedAdds.empty() || !g_feedLateAdds.empty()) {
        return;
    }
    g_feedJobActive = false;
    static std::uint64_t lastLog = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - lastLog >= 1000 || g_feedJobFailed != 0) {
        lastLog = now;
        std::uint32_t live = 0;
        for (const FeedSlot& slot : g_feedSlots) live += slot.live ? 1u : 0u;
        BR_LOG_INFO("[feed] rev %u applied: %u boxes (retuned %u, -%u, +%u; %u failed, %u no room), "
                    "live %u of pool %u, context objects %u of 512, physics busy on %u of %u calls; %u found still in when re-placed; %u chain unlinks that found nothing",
                    g_feedRev.load(std::memory_order_relaxed), g_feedJobBoxes, g_feedJobRetunes,
                    g_feedJobRemoves, g_feedJobAdds, g_feedJobFailed, g_feedJobNoRoom, live,
                    static_cast<std::uint32_t>(g_feedSlots.size()), contextUsed(context),
                    g_feedLockedCalls, g_feedCalls, g_feedStillIn, g_chainMisses.load(std::memory_order_relaxed));
    }
}

void storeWorldFeed(std::uint32_t rev, const std::int32_t* boxes, std::size_t count) {
    if (rev == g_feedRev.load(std::memory_order_relaxed)) return;  // this revision is already here
    std::lock_guard<std::mutex> lock(g_feedMutex);
    g_feedPending.resize(count);
    if (count != 0) std::memcpy(g_feedPending.data(), boxes, count * sizeof(FeedBox));
    g_feedDirty = true;
    g_feedRev.store(rev, std::memory_order_relaxed);
}

// prototype_feedtest.txt: "N" = exercise the pool without GTA. Once a second a different set of up
// to N small boxes, far from Mercer (x 200.., z -200..), is submitted in a four-step cycle: the
// full set, the same footprints but taller (retune), every other box (remove), all of them moved
// by a metre (remove + add). The host's own feed is ignored meanwhile. Watch the
// "[feed] rev ... applied" lines. Anything else = off.
std::atomic<bool> g_feedTest{false};

// Bridge thread, once a second.
void pollFeedTest() {
    if (FILE* f = std::fopen("prototype_vehiclemask.txt", "rb"); f != nullptr) {
        unsigned mask = 0;
        if (std::fscanf(f, "%x", &mask) == 1 && mask != 0) g_vehicleMask.store(mask, std::memory_order_relaxed);
        std::fclose(f);
    }
    bool verbose = false;
    if (FILE* f = std::fopen("prototype_obstacle_survey.txt", "rb"); f != nullptr) {
        verbose = std::fgetc(f) == '1';
        std::fclose(f);
    }
    if (g_obstacleVerbose.exchange(verbose) != verbose) {
        BR_LOG_INFO("[obstacle] verdict log %s", verbose ? "on" : "off");
    }
    pollDamageSetting();
    pollWaterSetting();
    pollTimeOfDaySetting();
    pollHealRequest();
    pollStandinRequest();
    pollLabPad();
    pollPeopleTest();
    int n = 0;
    if (FILE* f = std::fopen("prototype_feedtest.txt", "rb"); f != nullptr) {
        if (std::fscanf(f, "%d", &n) != 1) n = 0;
        std::fclose(f);
    }
    if (n <= 0) {
        if (g_feedTest.exchange(false)) storeWorldFeed(0, nullptr, 0);
        return;
    }
    if (n > 256) n = 256;
    g_feedTest.store(true);
    static std::uint32_t phase = 0;
    ++phase;
    const int step = static_cast<int>(phase % 4);
    const int floorCm = static_cast<int>(std::lround(g_guestFloorY.load(std::memory_order_relaxed) * 100.0f));
    std::vector<FeedBox> boxes;
    for (int i = 0; i < n; ++i) {
        if (step == 2 && (i & 1) != 0) continue;
        const int half = step == 1 ? 300 : 200;  // half-height, cm
        boxes.push_back(FeedBox{20000 + (i % 16) * 300 + (step == 3 ? 100 : 0), floorCm + half,
                                -20000 - (i / 16) * 300, 100, half, 100, 0, 10000, 0, 0});
    }
    storeWorldFeed(0x40000000u + phase, boxes.empty() ? nullptr : boxes[0].data(), boxes.size());
}

// --- Keeping Mercer on our ground --------------------------------------------------------------
// In the void there is nothing under our ground but Prototype's sea (y ~ 0), where Mercer cannot
// swim and leaps out again and again. So the Los Santos copy has to sit well above it:
// prototype_floor.txt names a high plane (150), and Mercer, who loads in at street level, is put
// on it once the void is on. The same check is the safety net afterwards: more than kLiftBelow
// under the ground he walks on (the feed's ground box, else the file's plane), he goes back on top.
constexpr float kLiftBelow = 3.0f;  // origin this far under the ground: he is not on it
constexpr float kLiftAbove = 1.3f;  // where his origin goes: just above the ground

void runLiftJob() {
    static std::uint64_t last = 0, quietUntil = 0;
    static int recent = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - last < 500 || now < quietUntil || !g_guestVoid.load(std::memory_order_relaxed)) return;
    // The ground he should be on, and how far it reaches in x/z.
    float ground = 0.0f, cx = 0.0f, cz = 0.0f, hx = 1000.0f, hz = 1000.0f;
    bool fed = false;
    for (const FeedSlot& slot : g_feedSlots) {
        if (!slot.live || slot.box[6] != kFeedGround) continue;
        fed = true;
        ground = (slot.box[1] + slot.box[4]) * 0.01f;
        cx = slot.box[0] * 0.01f;
        cz = slot.box[2] * 0.01f;
        hx = slot.box[3] * 0.01f;
        hz = slot.box[5] * 0.01f;
    }
    if (!fed) {
        const std::uint32_t plane = g_floorCollider.object;
        if (plane == 0 || ((readU32(plane + 0x3C) >> 16) & 1u) == 0) return;
        ground = g_guestFloorY.load(std::memory_order_relaxed);
    }
    const std::uint32_t handle = g_bindingHandle.load(std::memory_order_relaxed);
    const std::uint32_t pm = g_playerMatrix.load(std::memory_order_relaxed);
    float m[16];
    if (handle == 0 || pm < 0x10000u || !safeRead(pm, m, sizeof(m))) return;
    if (m[13] >= ground - kLiftBelow) return;
    // Only over the ground: beyond its edge there is nothing to put him on, and lifting him there
    // just drops him again (seen: 94 lifts in a row past z = 1000, each one a re-anchor in GTA).
    if (std::fabs(m[12] - cx) > hx - 2.0f || std::fabs(m[14] - cz) > hz - 2.0f) return;
    if (now - last > 5000) recent = 0;
    last = now;
    if (++recent > 3) {  // it is not helping: stop for a while instead of ratcheting
        recent = 0;
        quietUntil = now + 30000;
        BR_LOG_WARN("[lift] three lifts did not keep Mercer on the ground at %.2f - pausing for 30 s", ground);
        return;
    }
    float dx = m[0], dz = m[2];
    const float len = std::sqrt(dx * dx + dz * dz);
    if (len < 1e-4f) return;
    const bool ok = callTeleport(handle, m[12], ground + kLiftAbove, m[14], dx / len, 0.0f, dz / len);
    BR_LOG_INFO("[lift] Mercer at y=%.2f was under the ground at %.2f: put back on it -> %s", m[13],
                ground, ok ? "ok" : "FAULTED (caught)");
}

// [jobs]: what the engine-thread jobs cost (the human, 11-28: "prototype is still dropping heavy frames in
// intense fights"). runSimJobs is called from the pad read AND from every world-matrix update - in a fight,
// with bodies, gibs and effects about, that is many times a frame - so it runs at most once every 3 ms.
double jobsNowMs() {
    static LARGE_INTEGER freq{};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}
enum JobPart { kJobFeed, kJobStandin, kJobPeople, kJobGibs, kJobGuns, kJobRest, kJobParts };
const char* const kJobNames[kJobParts] = {"feed", "lab stand-ins", "people", "gibs", "guns", "the rest"};
double g_jobSum[kJobParts] = {}, g_jobMax[kJobParts] = {};
void jobMark(JobPart part, double& from) {
    const double t = jobsNowMs(), d = t - from;
    g_jobSum[part] += d;
    if (d > g_jobMax[part]) g_jobMax[part] = d;
    from = t;
}

// The chase camera left behind (the human, 11-30: "sometimes the camera has to catch up to mercer when we first
// spawn ... I have to wait and jump around until the camera finds mercer"). Moving Mercer into the void world
// (go_Teleport, hundreds of metres) leaves the ChaseCamera's smoothed target and its eye where he was; they then
// creep after him at a few metres a second (seen: "Prototype's camera is 455 m from Mercer", then 162, 152, 142
// ... every 2 s), and GTA shows its own camera until they arrive. Its dump at that moment (0x1B125200, 11-30): the
// follow target +0xE4 at (0, 547.9, 0) = Mercer; the smoothed target +0x16C = +0x190 at (0, 97.8, 0); the eye
// +0x1EC = +0x1F8 = +0x204 at (0, 93.5, 1.0), all the x and z of the target. So when the smoothed target is more
// than kCamCatchUpM from Mercer, the smoothed target and the eye are moved by the same step onto him (the eye
// keeps its place behind him). Only when the layout reads as above (the copies agree, the eye near the smoothed
// target); the camera's own smoothing does the rest. Engine thread.
constexpr float kCamCatchUpM = 30.0f;
constexpr float kCamSettleM = 2.0f;
constexpr std::uint64_t kCamSettleMs = 3000;
constexpr std::uint32_t kCamBoomOffset = 0xCB4;
void runCameraCatchUpJob() {
    const std::uint32_t cam = g_camera.load(std::memory_order_relaxed);
    if (!validCamera(cam)) return;
    float target[3], smooth[2][3], eye[3][3];
    static const std::uint32_t kSmooth[2] = {0x16C, 0x190}, kEye[3] = {0x1EC, 0x1F8, 0x204};
    if (!safeRead(cam + kCameraFocusOffset, target, sizeof(target))) return;
    for (int i = 0; i < 2; ++i) if (!safeRead(cam + kSmooth[i], smooth[i], sizeof(smooth[i]))) return;
    for (int i = 0; i < 3; ++i) if (!safeRead(cam + kEye[i], eye[i], sizeof(eye[i]))) return;
    auto dist = [](const float* a, const float* b) {
        const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    for (const float* v : {target, smooth[0], smooth[1], eye[0], eye[1], eye[2]})
        for (int k = 0; k < 3; ++k) if (!std::isfinite(v[k]) || std::fabs(v[k]) > 100000.0f) return;
    // Its distance behind him (+0xCB4, the eye's +0x204 is the target plus this along the view; ~1.5 - 4.7 m in play)
    // is smoothed by itself: after a Prototype-only restart (12-03) it read -217 m and crept back at ~1.3 m/s while
    // the smoothed target and the first eyes were already on him, so the rendered view stayed hundreds of metres off
    // ("dont see mercer this time"). Put back to the first eye's distance (4 m if that one is off too); seen in the
    // game, set by hand: settled at 4 m within a second and GTA took Prototype's camera again.
    float boom = 0.0f;
    if (safeRead(cam + kCamBoomOffset, &boom, sizeof(boom)) && std::isfinite(boom) && std::fabs(boom) > kCamCatchUpM) {
        float want = dist(eye[0], target);
        if (!(want >= 1.0f && want <= 8.0f)) want = 4.0f;
        const bool wrote = safeWrite(cam + kCamBoomOffset, &want, sizeof(want));
        BR_LOG_INFO("[camera] the chase camera's distance behind him was %.0f m: set to %.1f m%s", boom, want,
                    wrote ? "" : " (the write failed)");
    }
    const float behind = dist(smooth[0], target);
    // After a catch-up it keeps going down to kCamSettleM for kCamSettleMs: the camera's own smoothing pulls each snap
    // part of the way back, and at a spawn he is moved more than once (12-03, after a hospital respawn: 548 -> 499 ->
    // 600 m), so stopping at 30 m left it to creep the rest ("the cameras had to find him again"). Big gaps only
    // start it, so the camera's ordinary lag behind him in play is left alone.
    static std::uint64_t settleUntilMs = 0;
    const std::uint64_t nowMs = GetTickCount64();
    const float threshold = nowMs < settleUntilMs ? kCamSettleM : kCamCatchUpM;
    if (behind <= threshold) return;
    if (behind > kCamCatchUpM) settleUntilMs = nowMs + kCamSettleMs;
    // While the camera moves its copies lag each other: at a spawn (12-03) they were more than 60 m apart while the
    // camera was 188 m behind him, and a check that they agree left it to creep after him ("the camera has to find
    // him"). So each copy is put onto him by itself: both smoothed targets on him, each eye at its own offset from
    // its smoothed target (the eye stays behind him), an offset over kCamCatchUpM taken from the first eye, or 4 m
    // back if that one is off too. The camera's own smoothing (it also keeps a history of targets from +0x324)
    // settles the rest within a few frames (seen 12-03: 617 -> 96 m in six passes after a 600 m teleport).
    float offset[3] = {eye[0][0] - smooth[0][0], eye[0][1] - smooth[0][1], eye[0][2] - smooth[0][2]};
    const float zero[3] = {0.0f, 0.0f, 0.0f};
    if (dist(offset, zero) > kCamCatchUpM) {
        offset[0] = 0.0f;
        offset[1] = 1.0f;
        offset[2] = -4.0f;
    }
    bool ok = true;
    for (int i = 0; i < 2; ++i) ok = safeWrite(cam + kSmooth[i], target, sizeof(target)) && ok;
    for (int i = 0; i < 3; ++i) {
        float own[3] = {eye[i][0] - smooth[i < 2 ? i : 0][0], eye[i][1] - smooth[i < 2 ? i : 0][1],
                        eye[i][2] - smooth[i < 2 ? i : 0][2]};
        const float* use = dist(own, zero) <= kCamCatchUpM ? own : offset;
        float v[3] = {target[0] + use[0], target[1] + use[1], target[2] + use[2]};
        ok = safeWrite(cam + kEye[i], v, sizeof(v)) && ok;
    }
    if (behind > kCamCatchUpM || !ok) BR_LOG_INFO("[camera] the chase camera was %.0f m behind him (smoothed target (%.1f, %.1f, %.1f), Mercer (%.1f, "
                "%.1f, %.1f)): moved onto him%s", behind, smooth[0][0], smooth[0][1], smooth[0][2], target[0], target[1],
                target[2], ok ? "" : " (a write failed)");
}

void runSimJobs() {
    static double lastRunMs = 0.0, saidMs = 0.0;
    static std::uint32_t calls = 0, runs = 0;
    ++calls;
    double from = jobsNowMs();
    if (from - lastRunMs < 3.0) return;
    lastRunMs = from;
    ++runs;
    if (from - saidMs >= 3000.0) {
        if (saidMs > 0.0) {
            char line[768];
            int used = std::snprintf(line, sizeof(line), "[jobs] %u calls, %u runs in 3 s; physics objects at most %u of 512; %u stand-ins made, slowest %.1f ms | avg / max ms:",
                                     calls, runs, g_contextPeak, g_spawnCount, g_spawnMaxMs);
            g_contextPeak = 0;
            g_spawnCount = 0;
            g_spawnMaxMs = 0.0;
            for (int k = 0; k < kJobParts && used < static_cast<int>(sizeof(line)) - 40; ++k) {
                used += std::snprintf(line + used, sizeof(line) - used, " %s %.2f / %.1f;", kJobNames[k], runs ? g_jobSum[k] / runs : 0.0, g_jobMax[k]);
                g_jobSum[k] = g_jobMax[k] = 0.0;
            }
            BR_LOG_INFO("%s", line);
        }
        saidMs = from;
        calls = runs = 0;
    }
    runWallJob();
    runLabGotoJob();
    runVoidWorldJob();
    runColliderJob(g_floorCollider);
    runColliderJob(g_wallCollider);
    runColliderJob(g_boxCollider);
    jobMark(kJobRest, from);
    shedWorldFeed();
    runWorldFeedJob();
    jobMark(kJobFeed, from);
    sayFootingBox();
    runLiftJob();
    runDamageJob();
    runWaterJob();
    runTimeOfDayJob();
    runHealthJob();
    runCameraCatchUpJob();
    jobMark(kJobRest, from);
    runStandinJob();
    jobMark(kJobStandin, from);
    runPeopleJob();
    sayTargets();
    jobMark(kJobPeople, from);
    followGibs();
    jobMark(kJobGibs, from);
    runGunsJob();
    jobMark(kJobGuns, from);
    sayStrikeTeams();
    jobMark(kJobRest, from);
    const int wanted = g_buildingCollisionWanted.load(std::memory_order_relaxed);
    if (wanted < 0) return;
    const std::uint32_t handle = g_bindingHandle.load(std::memory_order_relaxed);
    if (handle == 0) return;  // not verified yet: never send to a guessed object
    if (wanted == g_buildingCollisionApplied && handle == g_buildingCollisionAppliedHandle) return;
    static std::atomic<bool> busy{false};
    if (busy.exchange(true)) return;  // one caller at a time
    const bool ok = callEnableBuildingCollision(handle, wanted);
    g_buildingCollisionApplied = wanted;
    g_buildingCollisionAppliedHandle = handle;
    busy.store(false);
    BR_LOG_INFO("[simjob] go_EnableBuildingCollision(0x%08X, %d) on thread 0x%X -> %s",
                handle, wanted, static_cast<unsigned>(GetCurrentThreadId()),
                ok ? "ok" : "FAULTED (caught)");
}

// Read-only dump of Prototype's static physics world (feature 3 recon): every static
// physics object from the physics manager (0x1128356C, std::vector<PO*> at +0x14) with its
// UID, state, AABB and the raw bytes of each collision object, written to
// prototype_physdump.log. Used offline to find the collider-type field (buildings vs ground).
// Bridge thread; every read goes through safeRead. Triggered by prototype_physdump.txt = "1".
void dumpStaticPhysics() {
    const std::uint32_t mgr = readU32(g_base + (0x1128356Cu - kGhidraBase));
    if (mgr < 0x10000u) { BR_LOG_WARN("[physdump] no physics manager"); return; }
    const std::uint32_t begin = readU32(mgr + 0x14), end = readU32(mgr + 0x18);
    const std::uint32_t count = (end > begin) ? (end - begin) / 4u : 0u;
    FILE* out = std::fopen("prototype_physdump.log", "w");
    if (out == nullptr) return;
    std::fprintf(out, "mgr=0x%08X static=%u\n", mgr, count);
    auto hex = [&](std::uint32_t addr, std::uint32_t n) {
        std::uint8_t b[0x100];
        if (n > sizeof(b) || !safeRead(addr, b, n)) { std::fprintf(out, " <unreadable>"); return; }
        for (std::uint32_t k = 0; k < n; ++k) std::fprintf(out, "%s%02X", (k % 4) ? "" : " ", b[k]);
    };
    std::uint32_t written = 0;
    for (std::uint32_t i = 0; i < count && i < 20000u; ++i) {
        const std::uint32_t po = readU32(begin + i * 4u);
        if (po < 0x10000u) continue;
        float aabb[8] = {};
        safeRead(po + 0x40, aabb, sizeof(aabb));
        const std::uint16_t nco = readU16(po + 0x5C);
        std::fprintf(out, "PO %u at 0x%08X uid=%u state=%u f3e=0x%02X vt=0x%08X aabb=", i, po,
                     readU16(po + 0x22), static_cast<unsigned>(readU16(po + 0x3C) & 3u),
                     static_cast<unsigned>(readU16(po + 0x3E) & 0xFFu), readU32(po));
        for (float v : aabb) std::fprintf(out, "%.2f,", v);
        std::fprintf(out, " nco=%u\n  PO raw:", nco);
        hex(po, 0x80);
        std::fprintf(out, "\n");
        const std::uint32_t arr = readU32(po + 0x54);
        for (std::uint32_t j = 0; j < nco && j < 64u; ++j) {
            const std::uint32_t co = readU32(arr + j * 4u);
            std::fprintf(out, "  CO %u at 0x%08X uid=%u vols=%u raw:", j, co, readU16(co + 0x4A),
                         readU16(co + 0x54));
            hex(co, 0x80);
            std::fprintf(out, "\n");
        }
        ++written;
    }
    std::fclose(out);
    BR_LOG_INFO("[physdump] wrote %u static physics objects (of %u) to prototype_physdump.log",
                written, count);
}

// --- Broad-phase query census (feature 3) ---------------------------------------------------
// Which broad-phase method does the wall-run use? The live sweep-and-prune object (physics
// context 0x11317924 -> +0, vtable 0x10E52074) gets a copy of its vtable whose slots 4..22
// point at generated stubs: `lock inc [counter]; jmp [original]` (arguments untouched, so any
// calling convention works). Per-slot call rates are logged each second; comparing standing
// still with wall-running shows the query.
constexpr int kBpSlots = 24;
constexpr int kBpFirst = 4;
constexpr int kBpLast = 22;
volatile long g_bpCount[kBpSlots] = {};
std::uint32_t g_bpOrig[kBpSlots] = {};
std::uint32_t* g_bpVtableCopy = nullptr;

void installBroadphaseCensus() {
    if (g_bpVtableCopy != nullptr) return;
    const std::uint32_t ctx = readU32(g_base + (0x11317924u - kGhidraBase));
    const std::uint32_t sap = (ctx >= 0x10000u) ? readU32(ctx) : 0;
    const std::uint32_t vt = (sap >= 0x10000u) ? readU32(sap) : 0;
    if (vt != g_base + (0x10E52074u - kGhidraBase)) return;  // not ready / unexpected
    auto* block = static_cast<std::uint32_t*>(
        VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    auto* stubs = static_cast<std::uint8_t*>(
        VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (block == nullptr || stubs == nullptr) return;
    // Slot -1 keeps the RTTI complete-object-locator pointer, so dynamic_cast/typeid on the
    // patched object still works.
    block[0] = readU32(vt - 4);
    std::uint32_t* copy = block + 1;
    for (int i = 0; i < kBpSlots; ++i) copy[i] = readU32(vt + 4u * i);
    for (int i = kBpFirst; i <= kBpLast; ++i) {
        g_bpOrig[i] = copy[i];
        std::uint8_t* s = stubs + i * 16;
        const std::uint32_t counter = reinterpret_cast<std::uint32_t>(&g_bpCount[i]);
        const std::uint32_t orig = reinterpret_cast<std::uint32_t>(&g_bpOrig[i]);
        s[0] = 0xF0; s[1] = 0xFF; s[2] = 0x05; std::memcpy(s + 3, &counter, 4);  // lock inc [counter]
        s[7] = 0xFF; s[8] = 0x25; std::memcpy(s + 9, &orig, 4);                   // jmp [orig]
        copy[i] = reinterpret_cast<std::uint32_t>(s);
    }
    FlushInstructionCache(GetCurrentProcess(), stubs, 0x1000);
    g_bpVtableCopy = copy;
    InterlockedExchange(reinterpret_cast<volatile long*>(sap), static_cast<long>(
        reinterpret_cast<std::uint32_t>(copy)));
    BR_LOG_INFO("[bpq] broad-phase census installed on 0x%08X (slots %d..%d)", sap, kBpFirst,
                kBpLast);
}

void logBroadphaseCensus() {
    if (g_bpVtableCopy == nullptr) return;
    static long last[kBpSlots] = {};
    char line[512];
    int n = std::snprintf(line, sizeof(line), "[bpq] per-second calls:");
    for (int i = kBpFirst; i <= kBpLast && n < static_cast<int>(sizeof(line)) - 16; ++i) {
        const long now = g_bpCount[i];
        if (now != last[i]) n += std::snprintf(line + n, sizeof(line) - n, " s%d=%ld", i, now - last[i]);
        last[i] = now;
    }
    BR_LOG_INFO("%s", line);
}

// Bridge thread (~10 Hz via refreshPlayers): reads the job toggle and logs the survey.
void refreshSimJobs() {
    {
        static std::uint64_t lastBp = 0;
        const std::uint64_t t = GetTickCount64();
        if (t - lastBp >= 1000) {
            lastBp = t;
            installBroadphaseCensus();
            logBroadphaseCensus();
        }
    }
    static bool dumped = false;
    if (!dumped) {
        if (FILE* f = std::fopen("prototype_physdump.txt", "rb"); f != nullptr) {
            const bool want = (std::fgetc(f) == '1');
            std::fclose(f);
            if (want) { dumped = true; dumpStaticPhysics(); }
        }
    }
    static std::uint64_t lastRead = 0, lastSurvey = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - lastRead >= 1000) {
        lastRead = now;
        int wanted = -1;
        if (FILE* f = std::fopen("prototype_buildingcollision.txt", "rb"); f != nullptr) {
            const int c = std::fgetc(f);
            if (c == '0') wanted = 0;
            else if (c == '1') wanted = 1;
            std::fclose(f);
        }
        g_buildingCollisionWanted.store(wanted, std::memory_order_relaxed);
        pollVoidWorldToggle();
        pollColliderToggles();
        pollFeedTest();

        const std::uint32_t bh = bindingHandleForPlayer();
        if (bh != g_bindingHandle.exchange(bh)) {
            BR_LOG_INFO("[simjob] binding handle for Mercer: 0x%08X (tracked 0x%08X, go 0x%08X)%s",
                        bh, g_followHandle.load(std::memory_order_relaxed),
                        g_followObject.load(std::memory_order_relaxed),
                        bh == 0 ? " - NOT VERIFIED, no calls" : "");
        }
    }
    if (now - lastSurvey >= 5000) {
        lastSurvey = now;
        BR_LOG_INFO("[obstacle] calls: evaluate=%ld ctor=%ld wallcache=%ld", g_obstacleEvalCalls,
                    g_obstacleCtorCalls, g_wallGetterCalls);
        BR_LOG_INFO("[threads] worldMatrix=0x%X viewPush=0x%X pad=0x%X bridge=0x%X",
                    g_tidWorldMatrix.load(std::memory_order_relaxed),
                    g_tidViewPush.load(std::memory_order_relaxed),
                    g_xinThread.load(std::memory_order_relaxed),
                    static_cast<unsigned>(GetCurrentThreadId()));
    }
}

void __fastcall HookedWorldMatrix(void* thisPtr, void* /*edx*/, void* matrix) {
    g_tidWorldMatrix.store(static_cast<std::uint32_t>(GetCurrentThreadId()),
                           std::memory_order_relaxed);
    runSimJobs();
    if (thisPtr != nullptr && matrix != nullptr) {
        const std::uint32_t drawable = readU32(reinterpret_cast<std::uintptr_t>(thisPtr));
        const std::uint32_t player = g_playerDrawable.load(std::memory_order_relaxed);

        if (drawable != 0 && player != 0 && drawable == player) {
            float m[16];
            if (safeRead(reinterpret_cast<std::uintptr_t>(matrix), m, sizeof(m))) {
                const std::uint32_t seq = g_posSeq.load(std::memory_order_relaxed);
                g_posSeq.store(seq + 1, std::memory_order_relaxed);  // odd: writing
                g_pos[0] = m[12];
                g_pos[1] = m[13];
                g_pos[2] = m[14];
                g_posValid.store(true, std::memory_order_relaxed);
                g_posSeq.store(seq + 2, std::memory_order_relaxed);  // even: stable

                static std::uint64_t lastLog = 0;
                const std::uint64_t now = GetTickCount64();
                if (now - lastLog >= 1000) {
                    lastLog = now;
                    BR_LOG_INFO("[hook] PLAYER drawable=0x%08X pos=(%.2f,%.2f,%.2f)",
                                drawable, m[12], m[13], m[14]);
                }
            }
        } else if (g_moverLogging.load() && drawable != 0) {
            // Legacy fallback: no player identity yet, trace moving draws.
            float m[16];
            if (safeRead(reinterpret_cast<std::uintptr_t>(matrix), m, sizeof(m))) {
                static std::unordered_map<std::uint32_t, float[3]> last;
                float* prev = last[drawable];
                const bool seen = (prev[0] != 0.0f || prev[1] != 0.0f || prev[2] != 0.0f);
                const float delta = std::fabs(m[12] - prev[0]) + std::fabs(m[13] - prev[1]) +
                                    std::fabs(m[14] - prev[2]);
                static std::uint64_t lastLog = 0;
                const std::uint64_t now = GetTickCount64();
                if (seen && delta > 0.5f && now - lastLog >= 500) {
                    lastLog = now;
                    BR_LOG_INFO("[hook] MOVER drawable=0x%08X pos=(%.2f,%.2f,%.2f) d=%.2f",
                                drawable, m[12], m[13], m[14], delta);
                }
                prev[0] = m[12]; prev[1] = m[13]; prev[2] = m[14];
            }
        }
    }

    if (g_orig != nullptr) {
        g_orig(thisPtr, matrix);
    }
}

// --- Render-view capture (camera-alignment workstream) ---------------------
// 0x106DCE40(view /*ECX*/, xform): copies the camera transform into the live
// render-view object; ECX is that object. Prologue = mov eax,[esp+4]; push esi
// (5 bytes). Capture ECX once, then dump the two 4x4 matrices.
constexpr std::uintptr_t kFnViewPush = 0x106DCE40u;
constexpr std::size_t kPatchLenViewPush = 5;
typedef void(__thiscall* ViewPushFn)(void*, void*);
ViewPushFn g_origViewPush = nullptr;
std::atomic<std::uint32_t> g_viewThis{0};

// Guest render-camera override. The bridge sends GTA's camera world transform mapped
// into Prototype world; we write it into the render-view object (+0x90) IMMEDIATELY
// after the engine pushes its own camera (0x106DCE40), i.e. synchronized to the
// per-frame camera-update lifecycle - not a blind timer. A seqlock keeps the snapshot
// coherent against the bridge thread.
float g_camOverride[16] = {};
std::atomic<bool> g_camOverrideValid{false};
std::atomic<std::uint32_t> g_camOverrideSeq{0};
std::atomic<bool> g_camScoped{false};  // scoped mode: correction lives in the D3D9 layer
std::atomic<bool> g_camXformSub{true}; // feed GTA's xform into the engine's own push (no +0x90 poke)
float g_camVfov = 0.0f;                 // GTA vertical FOV (radians); 0 = don't touch
float g_camAspect = 1.7778f;            // GTA aspect (w/h)

extern "C" void __cdecl noteViewThis(std::uint32_t thisPtr) {
    g_viewThis.store(thisPtr, std::memory_order_relaxed);
    g_tidViewPush.store(static_cast<std::uint32_t>(GetCurrentThreadId()),
                        std::memory_order_relaxed);
}

// Snapshot of the GTA camera transform to hand to the engine's OWN render-view push
// (0x106DCE40) IN PLACE OF its own xform. The engine then runs its full update
// (world -> view -> derived recompute) from GTA's transform, so the render-view object
// stays internally CONSISTENT. The old approach poked +0x90 after the push, leaving +0x50
// and the derived state computed from the engine's own camera (the ragged/inconsistent
// render and the eventual engine crash). Returns nullptr when no override is active, in
// which case the hook passes the engine's original xform.
namespace {
// Affine inverse of a row-major 4x4 (rotation+translation in m[12..14]).
bool invertAffine16(const float m[16], float o[16]) {
    const float a = m[0], b = m[1], c = m[2];
    const float d = m[4], e = m[5], f = m[6];
    const float g = m[8], h = m[9], i = m[10];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (det > -1.0e-9f && det < 1.0e-9f) return false;
    const float id = 1.0f / det;
    o[0] = (e * i - f * h) * id; o[1] = (c * h - b * i) * id; o[2] = (b * f - c * e) * id; o[3] = 0.0f;
    o[4] = (f * g - d * i) * id; o[5] = (a * i - c * g) * id; o[6] = (c * d - a * f) * id; o[7] = 0.0f;
    o[8] = (d * h - e * g) * id; o[9] = (b * g - a * h) * id; o[10] = (a * e - b * d) * id; o[11] = 0.0f;
    const float tx = m[12], ty = m[13], tz = m[14];
    o[12] = -(tx * o[0] + ty * o[4] + tz * o[8]);
    o[13] = -(tx * o[1] + ty * o[5] + tz * o[9]);
    o[14] = -(tx * o[2] + ty * o[6] + tz * o[10]);
    o[15] = 1.0f;
    return true;
}
}  // namespace

extern "C" const float* __cdecl cameraXformForPush() {
    if (!g_camOverrideValid.load(std::memory_order_relaxed)) return nullptr;
    if (g_camScoped.load(std::memory_order_relaxed)) return nullptr;
    if (!g_camXformSub.load(std::memory_order_relaxed)) return nullptr;
    const std::uint32_t s1 = g_camOverrideSeq.load(std::memory_order_acquire);
    if (s1 & 1u) return nullptr;  // a write is in progress
    static float sx[16];
    for (int i = 0; i < 16; ++i) sx[i] = g_camOverride[i];
    if (g_camOverrideSeq.load(std::memory_order_acquire) != s1) return nullptr;  // torn
    for (int i = 0; i < 16; ++i) {
        if (!(sx[i] == sx[i]) || sx[i] > 1.0e6f || sx[i] < -1.0e6f) return nullptr;
    }
    const float l0 = sx[0] * sx[0] + sx[1] * sx[1] + sx[2] * sx[2];
    const float l1 = sx[4] * sx[4] + sx[5] * sx[5] + sx[6] * sx[6];
    const float l2 = sx[8] * sx[8] + sx[9] * sx[9] + sx[10] * sx[10];
    if (l0 < 0.5f || l0 > 1.5f || l1 < 0.5f || l1 > 1.5f || l2 < 0.5f || l2 > 1.5f) return nullptr;
    // NOTE: session 8e baseline (last VERIFIED state) - no mirror. The inside-out ("hollow")
    // render is handled elsewhere; the X-mirror experiment is removed because it introduced a
    // body-rotation drift. To re-enable it, set `prototype_mirror.txt` and reinstate the flip.
    static int s_mirror = -1;
    if (s_mirror < 0) {
        s_mirror = 0;
        if (FILE* f = std::fopen("prototype_mirror.txt", "rb"); f != nullptr) {
            const int c = std::fgetc(f);
            s_mirror = (c == '1') ? 1 : 0;  // opt-in only
            std::fclose(f);
        }
    }
    if (s_mirror) {
        static float mir[16];
        for (int i = 0; i < 16; ++i) mir[i] = sx[i];
        mir[0] = -mir[0]; mir[1] = -mir[1]; mir[2] = -mir[2];
        return mir;
    }
    return sx;
}

// OPTION 1 (slave the guest yaw): force the guest player's BODY yaw to the render camera's
// forward each frame, so Prototype's own look integrator cannot desync Mercer's orientation
// from GTA's camera. The render camera is already set to GTA's (camera override / xform-sub),
// so this binds the body to GTA's view. Movement/anim still come from Prototype's own input.
// Toggle off with `prototype_yawslave.txt` = "0".
extern "C" void __cdecl slaveGuestHeading() {
    static int s_on = -1;
    if (s_on < 0) {
        s_on = 1;
        if (FILE* f = std::fopen("prototype_yawslave.txt", "rb"); f != nullptr) {
            const int c = std::fgetc(f);
            s_on = (c == '0') ? 0 : 1;
            std::fclose(f);
        }
    }
    if (!s_on) return;
    const std::uint32_t view = g_viewThis.load(std::memory_order_relaxed);
    const std::uint32_t pm = g_playerMatrix.load(std::memory_order_relaxed);
    if (view < 0x10000u || pm < 0x10000u) return;
    float cam[16];
    if (!safeRead(static_cast<std::uintptr_t>(view) + 0x90u, cam, sizeof(cam))) return;
    const float fwdX = cam[8], fwdZ = cam[10];  // row2 = camera forward (right,up,fwd)
    if (std::fabs(fwdX) + std::fabs(fwdZ) < 1.0e-4f) return;
    const float target = std::atan2(fwdZ, fwdX);
    float m[16];
    if (!safeRead(pm, m, sizeof(m))) return;
    const float cur = std::atan2(m[2], m[0]);
    float d = target - cur;
    if (d > 3.14159265f) d -= 6.28318531f;
    if (d < -3.14159265f) d += 6.28318531f;
    if (std::fabs(d) < 0.0009f) return;  // already aligned (<~0.05 deg)
    const float c = std::cos(d), s = std::sin(d);
    for (int row = 0; row < 3; ++row) {
        const float a = m[row * 4 + 0];
        const float b = m[row * 4 + 1];
        const float e = m[row * 4 + 2];
        m[row * 4 + 0] = a * c - e * s;
        m[row * 4 + 1] = b;
        m[row * 4 + 2] = a * s + e * c;
    }
    safeWrite(pm, m, sizeof(m));
}

// Called from the naked hook with ECX = the live render-view object.
extern "C" void __cdecl applyCameraOverride(void* view) {
    if (view == nullptr || !g_camOverrideValid.load(std::memory_order_relaxed)) return;
    // Option B: when xform-sub is OFF the engine keeps its own camera; leave the whole view
    // alone (protoCameraFov()/protoCameraXform() report it to GTA instead).
    if (!g_camXformSub.load(std::memory_order_relaxed)) return;
    // Match the guest projection to GTA's so the mask is a 1:1 render of GTA's view
    // (otherwise the guest character is rendered with a different FOV/aspect and the
    // compositor's UV scaling cannot reconcile it). Fields: +0x14 hfov, +0x18 vfov,
    // +0x1C aspect, +0x28 tan(hfov/2), +0x2C tan(vfov/2).
    static int s_fovOff = -1;
    if (s_fovOff < 0) {
        FILE* f = std::fopen("prototype_fovoverride.txt", "rb");
        s_fovOff = 0;
        if (f != nullptr) {
            int c = std::fgetc(f);
            s_fovOff = (c == '0') ? 1 : 0;  // "0" disables the FOV/projection override
            std::fclose(f);
        }
    }
    if (s_fovOff == 0 && g_camVfov > 0.01f) {
        const float vfov = g_camVfov;
        const float aspect = (g_camAspect > 0.1f) ? g_camAspect : 1.7778f;
        const float tanV = std::tan(vfov * 0.5f);
        const float hfov = 2.0f * std::atan(tanV * aspect);
        const float tanH = std::tan(hfov * 0.5f);
        float* f = reinterpret_cast<float*>(reinterpret_cast<std::uintptr_t>(view));
        f[0x14 / 4] = hfov;
        f[0x18 / 4] = vfov;
        f[0x1C / 4] = aspect;
        f[0x28 / 4] = tanH;
        f[0x2C / 4] = tanV;
    }
    // Scoped mode: do NOT touch the engine camera world (that is the crash/streaming
    // source). The character is redirected to GTA's viewpoint via its world matrices.
    if (g_camScoped.load(std::memory_order_relaxed)) return;
    // Xform-substitution mode: the engine's own push already consumed GTA's transform and
    // recomputed +0x50 + derived state consistently, so do NOT poke +0x90 here (that poke
    // is what left the object inconsistent and crashed the engine).
    if (g_camXformSub.load(std::memory_order_relaxed)) return;
    const std::uint32_t s1 = g_camOverrideSeq.load(std::memory_order_acquire);
    if (s1 & 1u) return;  // a write is in progress
    float tmp[16];
    for (int i = 0; i < 16; ++i) tmp[i] = g_camOverride[i];
    if (g_camOverrideSeq.load(std::memory_order_acquire) != s1) return;  // torn
    // Reject non-finite / degenerate transforms (camera transitions, bad alignment):
    // writing a garbage camera into the engine can crash it (observed engine fault).
    for (int i = 0; i < 16; ++i) {
        if (!(tmp[i] == tmp[i]) || tmp[i] > 1.0e6f || tmp[i] < -1.0e6f) return;
    }
    const float l0 = tmp[0] * tmp[0] + tmp[1] * tmp[1] + tmp[2] * tmp[2];
    const float l1 = tmp[4] * tmp[4] + tmp[5] * tmp[5] + tmp[6] * tmp[6];
    const float l2 = tmp[8] * tmp[8] + tmp[9] * tmp[9] + tmp[10] * tmp[10];
    if (l0 < 0.5f || l0 > 1.5f || l1 < 0.5f || l1 > 1.5f || l2 < 0.5f || l2 > 1.5f) return;
    float* dst = reinterpret_cast<float*>(reinterpret_cast<std::uintptr_t>(view) + 0x90);
    for (int i = 0; i < 16; ++i) dst[i] = tmp[i];
}

// 0x106DCE40 is __thiscall(view /*ECX*/, xform /*[esp+4]*/), callee-cleans-stack
// (`ret 4`). The previous call-through broke the stack; this naked wrapper saves the
// stack/registers, runs the ORIGINAL (so the engine's own push completes), then applies
// the override, and returns with `ret 4` so the caller's arg is consumed exactly once.
__declspec(naked) void HookedViewPush() {
    __asm {
        push ebp
        mov  ebp, esp
        push ebx
        push esi
        push edi
        mov  esi, ecx              // esi = view object
        mov  edi, [ebp + 8]        // edi = engine's xform arg (Prototype's own camera)
        push edi
        call noteEngineCamera      // capture Prototype's own camera BEFORE substituting GTA's
        add  esp, 4
        push esi
        call noteViewThis
        add  esp, 4
        call cameraXformForPush    // eax = GTA xform ptr, or 0 -> keep the engine's own
        test eax, eax
        jz   short hv_orig
        mov  edi, eax              // substitute GTA's transform into the engine's own push
hv_orig:
        mov  ecx, esi              // restore ECX = view for the original
        push edi                   // pass xform
        call dword ptr [g_origViewPush]
        pushfd                     // preserve the original's return value + flags:
        push eax                   // the override call clobbers caller-saved regs
        push esi
        call applyCameraOverride
        add  esp, 4
        pop  eax
        popfd
        pop  edi
        pop  esi
        pop  ebx
        pop  ebp
        ret  4
    }
}

void __fastcall HookedResolveOwner(void* thisPtr, void* /*edx*/) {
    if (thisPtr != nullptr) {
        g_ownerFromHook.store(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(thisPtr)),
                              std::memory_order_relaxed);
    }
    if (g_origResolve != nullptr) {
        g_origResolve(thisPtr);
    }
    maybeBootstrap();  // per-frame (main thread): guarded gameplay bootstrap
}

// Reads the temporary button-probe file (one token per update). Recognised
// tokens: A B X Y LB RB LS RS UP DOWN LEFT RIGHT START BACK (buttons) and
// LT/RT (triggers); "none"/empty disables. See section 6 diagnostics.
void maybeReadForcedButton() {
    static std::uint64_t lastMs = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - lastMs < 500) return;
    lastMs = now;

    FILE* file = std::fopen("prototype_inject_button.txt", "r");
    if (file == nullptr) return;
    char buffer[64] = {};
    if (std::fgets(buffer, sizeof(buffer), file) == nullptr) buffer[0] = '\0';
    std::fclose(file);

    std::string token(buffer);
    while (!token.empty() && (token.back() == '\n' || token.back() == '\r' ||
                              token.back() == ' ' || token.back() == '\t')) {
        token.pop_back();
    }
    size_t start = token.find_first_not_of(" \t");
    token = (start == std::string::npos) ? std::string{} : token.substr(start);
    for (char& c : token) c = static_cast<char>(::toupper(static_cast<unsigned char>(c)));

    std::uint16_t buttons = 0;
    std::uint8_t lt = 0, rt = 0;
    bool enable = false;
    if (!token.empty() && token != "NONE" && token != "OFF" && token != "0") {
        enable = true;
        if (token == "A") buttons = kBtnA;
        else if (token == "B") buttons = kBtnB;
        else if (token == "X") buttons = kBtnX;
        else if (token == "Y") buttons = kBtnY;
        else if (token == "LB") buttons = kBtnLeftShoulder;
        else if (token == "RB") buttons = kBtnRightShoulder;
        else if (token == "LS") buttons = kBtnLeftThumb;
        else if (token == "RS") buttons = kBtnRightThumb;
        else if (token == "UP") buttons = kBtnDpadUp;
        else if (token == "DOWN") buttons = kBtnDpadDown;
        else if (token == "LEFT") buttons = kBtnDpadLeft;
        else if (token == "RIGHT") buttons = kBtnDpadRight;
        else if (token == "START") buttons = kBtnStart;
        else if (token == "BACK") buttons = kBtnBack;
        else if (token == "LT") lt = 255;
        else if (token == "RT") rt = 255;
        else enable = false;  // unknown token: leave disabled
    }

    g_forcedButtons.store(buttons, std::memory_order_relaxed);
    g_forcedLT.store(lt, std::memory_order_relaxed);
    g_forcedRT.store(rt, std::memory_order_relaxed);
    g_forceButtons.store(enable, std::memory_order_relaxed);

    const std::uint16_t loggedBits = static_cast<std::uint16_t>(buttons | lt | rt);
    if (loggedBits != g_loggedForced.load(std::memory_order_relaxed)) {
        g_loggedForced.store(loggedBits, std::memory_order_relaxed);
        BR_LOG_INFO("[inject] probe '%s' -> buttons=0x%04X lt=%u rt=%u force=%d",
                    token.c_str(), buttons, static_cast<unsigned>(lt),
                    static_cast<unsigned>(rt), enable ? 1 : 0);
    }
}

std::uint32_t WINAPI HookedXInputGetCapabilities(std::uint32_t index, std::uint32_t flags, void* caps) {
    if (g_xinputCapsOrig == nullptr) return 1167;  // ERROR_DEVICE_NOT_CONNECTED
    const std::uint32_t result = g_xinputCapsOrig(index, flags, caps);
    if (index != 0 || caps == nullptr || result == 0) return result;
    if (!g_virtualPad.load(std::memory_order_relaxed)) {
        if (!g_padActive.load(std::memory_order_relaxed) && !g_labLoaded.load(std::memory_order_relaxed) &&
            !g_labGoOn.load(std::memory_order_relaxed))
            return result;
        g_virtualPad.store(true, std::memory_order_relaxed);
        BR_LOG_INFO("[pad] no pad 0 plugged in: the bridge's own pad 0 stands in for it from now on (%s)",
                    g_padActive.load(std::memory_order_relaxed) ? "the host's input" : "a lab script");
    }
    // XINPUT_CAPABILITIES: a gamepad with every button, full triggers and sticks.
    struct Caps {
        std::uint8_t type, subType;
        std::uint16_t flags;
        XGamepad pad;
        std::uint16_t motorLeft, motorRight;
    };
    static_assert(sizeof(Caps) == 20, "XINPUT_CAPABILITIES layout");
    Caps c{};
    c.type = 1;      // XINPUT_DEVTYPE_GAMEPAD
    c.subType = 1;   // XINPUT_DEVSUBTYPE_GAMEPAD
    c.pad.buttons = 0xF3FF;
    c.pad.lt = c.pad.rt = 0xFF;
    c.pad.lx = c.pad.ly = c.pad.rx = c.pad.ry = static_cast<std::int16_t>(0xFFC0);
    c.motorLeft = c.motorRight = 0xFFFF;
    std::memcpy(caps, &c, sizeof(c));
    return 0;
}

std::uint32_t WINAPI HookedXInputGetState(std::uint32_t index, void* pState) {
    if (g_xinputOrig == nullptr) return 1167;  // ERROR_DEVICE_NOT_CONNECTED
    g_xinputCalls.fetch_add(1, std::memory_order_relaxed);

    // Capture the engine call chain + thread + focus state (diagnostic).
    {
        // The engine is built without frame pointers; log the raw immediate stack so
        // the true return address (p[0]) and caller chain are visible.
        const std::uint32_t* p =
            reinterpret_cast<const std::uint32_t*>(_AddressOfReturnAddress());
        for (int i = 0; i < 12; ++i)
            g_xinStack[i].store(p[i], std::memory_order_relaxed);
        g_xinThread.store(static_cast<std::uint32_t>(GetCurrentThreadId()),
                          std::memory_order_relaxed);
        g_xinFocus.store(readU32(g_base + (kFocusState - kGhidraBase)),
                         std::memory_order_relaxed);
    }

    // Second pump for the engine-thread jobs. The world-matrix hook goes quiet in an empty (void)
    // world, so nothing queued would run - not even "leave the void". The pad update runs every
    // frame on the same main engine thread whatever is loaded.
    if (index == 0) runSimJobs();

    std::uint32_t result = g_xinputOrig(index, pState);
    // A lab script owns pad 0 while it runs, host or no host, pad plugged in or not.
    LabPadNow lab{};
    static bool labOwnsPad = false;
    const bool labOn = index == 0 && pState != nullptr && labPadSample(lab);
    if (labOn) {
        if (result != 0) std::memset(pState, 0, sizeof(XState));
        if (!g_padActive.load(std::memory_order_relaxed)) {
            labOwnsPad = true;
            g_padLX.store(0, std::memory_order_relaxed);
            g_padLY.store(0, std::memory_order_relaxed);
            g_padJump.store(false, std::memory_order_relaxed);
            g_padActive.store(true, std::memory_order_relaxed);
            InterlockedExchange(&g_forcePadActive, 1);
        }
    } else if (labOwnsPad && index == 0) {
        labOwnsPad = false;
        clearGamepadInput();   // a live host sets it again with its next frame
    }
    if (index == 0 && result == 0 && pState != nullptr) {
        // What the real pad sends, once a second (which buttons arrive for glide, air-dash...).
        const auto* real = reinterpret_cast<const XState*>(pState);
        static std::uint16_t seen = 0;
        static std::uint8_t maxLt = 0, maxRt = 0;
        static std::uint64_t lastPadLog = 0;
        seen |= real->pad.buttons;
        if (real->pad.lt > maxLt) maxLt = real->pad.lt;
        if (real->pad.rt > maxRt) maxRt = real->pad.rt;
        const std::uint64_t padNow = GetTickCount64();
        if (padNow - lastPadLog >= 1000) {
            lastPadLog = padNow;
            if (seen != 0 || maxLt > 30 || maxRt > 30) {
                BR_LOG_INFO("[pad] last second: buttons 0x%04X lt %u rt %u (A=1000 B=2000 X=4000 Y=8000 "
                            "LB=0100 RB=0200)", seen, static_cast<unsigned>(maxLt),
                            static_cast<unsigned>(maxRt));
            }
            seen = 0;
            maxLt = maxRt = 0;
        }
        const bool forwarded = g_padActive.load(std::memory_order_relaxed);
        if (!labOn) {
            probeDash(real->pad.buttons, real->pad.rt,
                      forwarded ? g_padLX.load(std::memory_order_relaxed) : real->pad.lx,
                      forwarded ? g_padLY.load(std::memory_order_relaxed) : real->pad.ly);
        }
    }
    if (labOn) probeDash(lab.buttons, lab.rt, lab.lx, lab.ly);   // the lab's presses are measured the same way
    if (index == 0 && result != 0 && pState != nullptr && g_virtualPad.load(std::memory_order_relaxed)) {
        std::memset(pState, 0, sizeof(XState));   // the stand-in pad at rest; the host's input goes on top below
        result = 0;
    }
    // Pad 0 only (a review, 11-29: the host's input was written into every pad index the engine polled).
    if (index == 0 && g_padActive.load(std::memory_order_relaxed) && pState != nullptr) {
        auto* state = reinterpret_cast<XState*>(pState);

        const float moveX = static_cast<float>(g_padLX.load(std::memory_order_relaxed)) / 32767.0f;
        const float moveY = static_cast<float>(g_padLY.load(std::memory_order_relaxed)) / 32767.0f;
        state->pad.lx = static_cast<std::int16_t>(g_padLX.load(std::memory_order_relaxed));
        state->pad.ly = static_cast<std::int16_t>(g_padLY.load(std::memory_order_relaxed));

        // OPTION B: Prototype OWNS the look. Leave the right stick intact so Prototype's own
        // camera controller integrates it (Prototype feel); GTA's camera is driven from
        // Prototype's camera (see the proto->GTA camera path). Enable the old
        // "remove the duplicate look integrator" behaviour with `prototype_camslave.txt` = "1".
        static int s_camSlave = -1;
        if (s_camSlave < 0) {
            s_camSlave = 0;
            if (FILE* f = std::fopen("prototype_camslave.txt", "rb"); f != nullptr) {
                const int c = std::fgetc(f);
                s_camSlave = (c == '1') ? 1 : 0;
                std::fclose(f);
            }
        }
        if (s_camSlave) {
            state->pad.rx = 0;
            state->pad.ry = 0;
        }

        // Buttons: keep the real pad's buttons (physical A/B/X/Y/... pass through),
        // and ADD the GTA-forwarded jump button when the host asks for it. We do NOT
        // clear the physical jump button when the forwarded jump is false: doing so
        // suppressed the player's own A in Prototype (broke direct jump testing).
        // Full Michael->Mercer takeover will rework this path.
        std::uint16_t buttons = state->pad.buttons;
        if (g_forceButtons.load(std::memory_order_relaxed)) {
            buttons &= static_cast<std::uint16_t>(~kAllButtons);
            state->pad.lt = g_forcedLT.load(std::memory_order_relaxed);
            state->pad.rt = g_forcedRT.load(std::memory_order_relaxed);
            buttons |= g_forcedButtons.load(std::memory_order_relaxed);
        }
        if (g_padJump.load(std::memory_order_relaxed)) {
            buttons |= g_jumpButton.load(std::memory_order_relaxed);
        }
        if (labOn) {
            static std::uint32_t labPacket = 0;
            state->packet += ++labPacket;   // a pad at rest keeps its packet number; the script's state is new each time
            buttons = lab.buttons;
            state->pad.lt = lab.lt;
            state->pad.rt = lab.rt;
            state->pad.lx = lab.stick ? lab.lx : 0;
            state->pad.ly = lab.stick ? lab.ly : 0;
            state->pad.rx = lab.look ? lab.rx : 0;
            state->pad.ry = lab.look ? lab.ry : 0;
        }
        // Prototype's web-targets menu opens on the Back/Select button. Swallow it while the
        // bridge is active so it can't desync the composite. Re-enable with
        // `prototype_disable_select.txt` = "0".
        static int s_noSelect = -1;
        if (s_noSelect < 0) {
            s_noSelect = 1;  // default: Select/Back disabled
            if (FILE* f = std::fopen("prototype_disable_select.txt", "rb"); f != nullptr) {
                const int c = std::fgetc(f);
                s_noSelect = (c == '0') ? 0 : 1;
                std::fclose(f);
            }
        }
        if (s_noSelect) { buttons &= static_cast<std::uint16_t>(~kBtnBack); }
        // The real pad's Start opened Prototype's pause menu along with GTA's (the human, 11-30: "pressing the gta
        // pauses prototype aswell and if I unpause fast it makes me have to unpause again to see mercer"). It is
        // GTA's only: GTA's pause menu pauses Prototype's simulation instead (submitHostPause), and F5 opens
        // Prototype's menu. While that F5 menu is open the pad's Start reaches Prototype (it closes it there).
        if (!g_hostMenuOpen.load(std::memory_order_relaxed)) { buttons &= static_cast<std::uint16_t>(~kBtnStart); }
        state->pad.buttons = buttons;

        // Feature 2, slice 1: Mercer's attack buttons -> MELEE events for GTA (pad 0 only, one
        // event per press). X = light attack, Y = heavy attack (Prototype's default layout).
        if (index == 0) {
            static std::uint16_t s_prevButtons = 0;
            const std::uint16_t pressed = static_cast<std::uint16_t>(buttons & ~s_prevButtons);
            s_prevButtons = buttons;
            if (buttons != 0) g_padSeen.store(true, std::memory_order_relaxed);
            if (buttons & (kBtnX | kBtnY | kBtnB)) g_attackButtonMs.store(GetTickCount64(), std::memory_order_relaxed);
            if (buttons & kBtnX) g_fireButtonMs.store(GetTickCount64(), std::memory_order_relaxed);
            if (pressed & kBtnY) g_yPressMs.store(GetTickCount64(), std::memory_order_relaxed);
            // His grab buttons, one event per press. People are his own to grab (the people mirror);
            // the host acts on "grab" for cars and loose objects only, which have no stand-ins yet.
            if (pressed & (kBtnB | kBtnY | kBtnX)) {
                GameEvent grab;
                grab.type = "GRAB";
                grab.attack = (pressed & kBtnB) ? "grab" : (pressed & kBtnY) ? "consume" : "strike";
                hooks::pushGameEvent(grab);
            }
            // With the fight hooks in, the swing itself reports what it hits and how hard
            // (MELEE_VOLUME); the buttons are only the fallback for a build they do not match.
            if ((pressed & (kBtnX | kBtnY)) && !g_fightHooked.load(std::memory_order_relaxed)) {
                GameEvent attack;
                attack.type = "MELEE";
                attack.attack = (pressed & kBtnY) ? "heavy" : "light";
                hooks::pushGameEvent(attack);
                attack.target = static_cast<std::uint32_t>(GetTickCount64());  // press time (latency probe)
                BR_LOG_INFO("[combat] attack button -> MELEE %s t=%u", attack.attack.c_str(), attack.target);
            }
        }
        result = 0;

        static std::uint64_t lastInjectLogMs = 0;
        const std::uint64_t now = GetTickCount64();
        if (now - lastInjectLogMs >= 1000) {
            lastInjectLogMs = now;
            BR_LOG_INFO("[inject] pad lx=%d ly=%d (sem %.2f,%.2f) buttons=0x%04X lt=%u rt=%u "
                        "bgpadForced=%ld",
                        state->pad.lx, state->pad.ly, moveX, moveY, state->pad.buttons,
                        static_cast<unsigned>(state->pad.lt),
                        static_cast<unsigned>(state->pad.rt),
                        InterlockedExchange(&g_padForcedCount, 0));
        }
    }
    // F5 in GTA (ClientFrame.menu_seq): Start on pad 0 for a moment, whatever drives the pad - also with player
    // capture off or no pad plugged in (a pad at rest, then).
    if (index == 0 && pState != nullptr && GetTickCount64() < g_startPulseUntilMs.load(std::memory_order_relaxed)) {
        auto* state = reinterpret_cast<XState*>(pState);
        if (result != 0) {
            std::memset(pState, 0, sizeof(XState));
            result = 0;
        }
        state->pad.buttons |= kBtnStart;
        ++state->packet;   // a new state, so the engine reads the press
    }
    // GTA's pause menu (the human, 12-02: "input paused in prototype while the gta pause screen is up and toggle back
    // when its unpaused"): the pad is GTA's menu's alone meanwhile - Prototype reads pad 0 at rest (its simulation is
    // paused as well, submitHostPause).
    if (index == 0 && pState != nullptr && g_gtaPausedNow.load(std::memory_order_relaxed)) {
        auto* state = reinterpret_cast<XState*>(pState);
        const std::uint32_t packet = result == 0 ? state->packet : 0;
        std::memset(pState, 0, sizeof(XState));
        state->packet = packet;
        result = 0;
    }
    // Actively force the engine focused once injection starts (the earlier unfocus
    // notification fired before we were active; the hook then drops later ones).
    if (g_padActive.load(std::memory_order_relaxed) && g_origFocus != nullptr) {
        if (!g_focusForced.exchange(true)) {
            g_origFocus(1);
            BR_LOG_INFO("hook: forced engine focus on (input active)");
        }
    } else if (!g_padActive.load(std::memory_order_relaxed)) {
        g_focusForced.store(false);
    }
    return result;
}

void __fastcall HookedInputSystemUpdate(void* thisPtr, void* edx) {
    g_inputUpdateCalls.fetch_add(1, std::memory_order_relaxed);
    if (g_origInputUpdate != nullptr) {
        g_origInputUpdate(thisPtr, edx);  // runs the relocated prologue, then the engine tail
    }
}

// Detour for 0x10649D90 (see kFnPadUpdate): flips an inactive pad to active while the
// bridge drives the pad, then continues into the original.
__declspec(naked) void HookedPadUpdate() {
    __asm {
        cmp  dword ptr [g_forcePadActive], 0
        je   short pu_orig
        cmp  byte ptr [esp + 4], 0
        jne  short pu_orig
        mov  byte ptr [esp + 4], 1
        lock inc dword ptr [g_padForcedCount]
pu_orig:
        jmp  dword ptr [g_origPadUpdate]
    }
}

// prototype_bgpad.txt: "0" disables forcing background pad input (re-read ~1 Hz).
bool backgroundPadEnabled() {
    static std::uint64_t lastRead = 0;
    static bool enabled = true;
    const std::uint64_t now = GetTickCount64();
    if (now - lastRead >= 1000) {
        lastRead = now;
        enabled = true;
        if (FILE* f = std::fopen("prototype_bgpad.txt", "rb"); f != nullptr) {
            enabled = (std::fgetc(f) != '0');
            std::fclose(f);
        }
    }
    return enabled;
}

void __cdecl HookedWindowFocus(int focused) {
    // While injecting, keep the engine's input focus active so gameplay input is
    // processed even though GTA holds OS focus.
    if (g_padActive.load(std::memory_order_relaxed) && focused == 0) {
        focused = 1;
    }
    if (g_origFocus != nullptr) {
        g_origFocus(focused);
    }
}

// Installs a jmp detour at `target`, relocating `patchLen` prologue bytes into a
// fresh trampoline. Returns the trampoline (call-through), or nullptr on failure.
void* installInlineHook(std::uintptr_t target, std::size_t patchLen, void* hookFn, void** origOut) {
    auto* trampoline = static_cast<std::uint8_t*>(
        VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (trampoline == nullptr) return nullptr;

    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(target), patchLen, PAGE_EXECUTE_READWRITE, &old)) {
        return nullptr;
    }

    std::memcpy(trampoline, reinterpret_cast<const void*>(target), patchLen);
    trampoline[patchLen] = 0xE9;
    const std::int32_t back = static_cast<std::int32_t>(
        (target + patchLen) - (reinterpret_cast<std::uintptr_t>(trampoline) + patchLen + 5));
    std::memcpy(trampoline + patchLen + 1, &back, 4);

    if (origOut != nullptr) {
        *origOut = trampoline;
        MemoryBarrier();
    }

    std::uint8_t patch[16];
    patch[0] = 0xE9;
    const std::int32_t rel = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(hookFn) - (target + 5));
    std::memcpy(patch + 1, &rel, 4);
    for (std::size_t i = 5; i < patchLen; ++i) patch[i] = 0x90;
    std::memcpy(reinterpret_cast<void*>(target), patch, patchLen);

    VirtualProtect(reinterpret_cast<void*>(target), patchLen, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(target), patchLen);
    return trampoline;
}

// --- Physics broadphase: a chain unlink that cannot hang ---------------------------------------
// Seen 11-28, twice (Prototype PIDs 30168 and 29084, hours into a session): the game thread spun
// forever at 0x1068231A. 0x106822D0 (thiscall, ret 8) unlinks `item` from bucket `bucket` of an
// index-chained table - this+0: the 16-bit "next" array, this+8: the 16-bit bucket heads - and walks
// the chain with no end check, so an item that is not in that bucket's chain is looked for forever.
// Reached from the physics context's remove (0x10657B60 -> 0x10684840 -> 0x10684580), which
// our engine-thread jobs call. Replaced by the same unlink, stopping at the chain's end (0xFFFF) or
// after 65536 steps: the item is then left where it is (logged) and the game goes on.
constexpr std::uintptr_t kFnChainUnlink = 0x106822D0u;
constexpr std::uint8_t kChainUnlinkPrologue[7] = {0x8B, 0x41, 0x08, 0x8B, 0x54, 0x24, 0x04};
void __fastcall SafeChainUnlink(std::uint32_t* self, void* /*edx*/, std::uint32_t bucket, std::uint32_t itemWord) {
    __try {
        const std::uint16_t item = static_cast<std::uint16_t>(itemWord);
        std::uint16_t* next = reinterpret_cast<std::uint16_t*>(self[0]);
        std::uint16_t* head = reinterpret_cast<std::uint16_t*>(self[2]) + bucket;
        std::uint16_t cur = *head;
        if (cur == item) {
            *head = next[cur];
            next[cur] = 0xFFFF;
            return;
        }
        std::uint16_t prev = cur;
        std::uint32_t steps = 0;
        while (cur != item) {
            if (cur == 0xFFFF || ++steps > 0x10000u) {
                g_chainMisses.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            prev = cur;
            cur = next[cur];
        }
        next[prev] = next[cur];
        next[cur] = 0xFFFF;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_chainMisses.fetch_add(1, std::memory_order_relaxed);
    }
}

void installChainGuard() {
    const std::uintptr_t at = g_base + (kFnChainUnlink - kGhidraBase);
    if (std::memcmp(reinterpret_cast<const void*>(at), kChainUnlinkPrologue, sizeof(kChainUnlinkPrologue)) != 0) {
        BR_LOG_WARN("hook: broadphase chain unlink not as expected - left alone");
        return;
    }
    const bool ok = installInlineHook(at, sizeof(kChainUnlinkPrologue), reinterpret_cast<void*>(&SafeChainUnlink), nullptr) != nullptr;
    BR_LOG_INFO("hook: broadphase chain unlink (0x106822D0) replaced by one that stops at the chain's end: %s", ok ? "yes" : "FAILED");
}

void installXInputHook() {
    if (g_base == 0 || g_xinputOrig != nullptr) return;
    auto* iat = reinterpret_cast<XInputGetStateFn*>(g_base + (kXInputGetStateIat - kGhidraBase));
    DWORD old = 0;
    if (!VirtualProtect(iat, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
        BR_LOG_WARN("hook: XInputGetState IAT VirtualProtect failed");
        return;
    }
    g_xinputOrig = *iat;
    *iat = &HookedXInputGetState;
    VirtualProtect(iat, sizeof(void*), old, &old);
    auto* capsIat = reinterpret_cast<XInputGetCapsFn*>(g_base + (kXInputGetCapsIat - kGhidraBase));
    if (VirtualProtect(capsIat, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
        g_xinputCapsOrig = *capsIat;
        *capsIat = &HookedXInputGetCapabilities;
        VirtualProtect(capsIat, sizeof(void*), old, &old);
    }

    // Keep input focused while injecting: drop EngineWindowFocus(0) notifications.
    installInlineHook(g_base + (kFnWindowFocus - kGhidraBase), kPatchLenFocus,
                      reinterpret_cast<void*>(&HookedWindowFocus), reinterpret_cast<void**>(&g_origFocus));
    BR_LOG_INFO("hook: XInputGetState hooked (orig=%p) focusHooked=%d",
                reinterpret_cast<void*>(g_xinputOrig), g_origFocus != nullptr ? 1 : 0);

    // Background pad input: only patch the exact prologue of the pinned build.
    const std::uintptr_t padUpdate = g_base + (kFnPadUpdate - kGhidraBase);
    if (std::memcmp(reinterpret_cast<const void*>(padUpdate), kPadUpdatePrologue,
                    kPatchLenPadUpdate) == 0) {
        // origOut, not the return value: the naked hook jumps through g_origPadUpdate, so it must be set
        // before the jump goes live (a review, 11-29).
        installInlineHook(padUpdate, kPatchLenPadUpdate, reinterpret_cast<void*>(&HookedPadUpdate), &g_origPadUpdate);
    }
    BR_LOG_INFO("hook: pad update (background input) hooked=%d",
                g_origPadUpdate != nullptr ? 1 : 0);

    installObstacleSurvey();
    installFightHooks();
    installMapBoundaryHook();
    installChainGuard();
    installSpikeGroundHook();
}

// --- Crash guard for the engine camera sub-object getter --------------------
// 0x107179D0(obj, selector) -> float. Disassembly shows it reads [obj+0x210] into
// eax, null-checks, then reads [obj+0x210] AGAIN and dereferences the SECOND result
// ([eax+8] for selector==1, [eax+0xc] for selector==0). Under the legacy camera
// override the engine's camera update races this read and the slot can hold garbage
// (observed fault at engine+0x717A04 reading 0x3F800000 - a float used as a pointer).
// Reimplement it: read [obj+0x210] once, validate it looks like a pointer, and fall
// back to the engine's own default (loaded from 0x10D946E0) otherwise.
constexpr std::uintptr_t kFnCamGetterA = 0x10717990u;  // float f(obj)      -> [obj+0x210]+0x10
constexpr std::uintptr_t kFnCamGetterB = 0x107179D0u;  // float f(obj,sel)  -> [obj+0x210]+8/+0xc
constexpr std::uintptr_t kAddrCamGetterDefault = 0x10D946E0u;
float* g_camGetterDefault = nullptr;

// Reads [obj+0x210] exactly once, validating it before use. Returns false (and
// leaves `out` untouched) if the slot is null, looks like a float-as-pointer, or
// faults. Shared by both getter twins.
static bool camSubObject(void* obj, const float** out) {
    if (obj == nullptr) return false;
    std::uint32_t p = 0;
    __try {
        p = *reinterpret_cast<std::uint32_t*>(reinterpret_cast<std::uintptr_t>(obj) + 0x210);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    if (p < 0x10000u || p >= 0x7FFF0000u) return false;  // null / float-as-pointer garbage
    *out = reinterpret_cast<const float*>(p);
    return true;
}

extern "C" float __stdcall HookedCamGetterA(void* obj) {
    const float def = (g_camGetterDefault != nullptr) ? *g_camGetterDefault : 1.0f;
    const float* f = nullptr;
    if (camSubObject(obj, &f)) {
        __try {
            return f[4];  // [eax+0x10]
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    return def;
}

extern "C" float __stdcall HookedCamGetter(void* obj, int selector) {
    const float def = (g_camGetterDefault != nullptr) ? *g_camGetterDefault : 1.0f;
    const float* f = nullptr;
    if (camSubObject(obj, &f)) {
        __try {
            if (selector == 0) return f[3];  // [eax+0xc]
            if (selector == 1) return f[2];  // [eax+8]
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    return def;
}

// Seen with both games (prototype_crash.log, the game thread, right after a thrown car died): a
// read of [0 + 0x68] in 0x106DF620, called by 0x107E8740 with the first field of a drawable
// that had none. 0x106DF620 is `mov eax, [ecx + 0x68]; ret` and twelve bytes of padding, and
// its caller already takes 0 for "nothing there": the same function with a test for a null `this`
// fits in its own place.
void installNullModelGuard() {
    if (g_base == 0) return;
    auto* at = reinterpret_cast<std::uint8_t*>(g_base + (0x106DF620u - kGhidraBase));
    static const std::uint8_t was[16] = {0x8B, 0x41, 0x68, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
    static const std::uint8_t guarded[11] = {0x85, 0xC9,           // test ecx, ecx
                                             0x74, 0x04,           // jz   +4
                                             0x8B, 0x41, 0x68,     // mov  eax, [ecx + 0x68]
                                             0xC3,                 // ret
                                             0x33, 0xC0,           // xor  eax, eax
                                             0xC3};                // ret
    std::uint8_t have[16] = {};
    DWORD old = 0;
    if (!safeRead(reinterpret_cast<std::uintptr_t>(at), have, sizeof(have)) || std::memcmp(have, was, sizeof(was)) != 0 ||
        !VirtualProtect(at, sizeof(was), PAGE_EXECUTE_READWRITE, &old)) {
        BR_LOG_WARN("hook: null-model guard NOT installed (not the bytes of this build, or the page would not open)");
        return;
    }
    std::memcpy(at, guarded, sizeof(guarded));
    VirtualProtect(at, sizeof(was), old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, sizeof(was));
    BR_LOG_INFO("hook: null-model guard installed (0x106DF620 answers 0 for a null object)");
}

void installCameraGetterGuard() {
    if (g_base == 0) return;
    g_camGetterDefault = reinterpret_cast<float*>(g_base + (kAddrCamGetterDefault - kGhidraBase));
    void* trampA = installInlineHook(g_base + (kFnCamGetterA - kGhidraBase), 5,
                                     reinterpret_cast<void*>(&HookedCamGetterA));
    void* trampB = installInlineHook(g_base + (kFnCamGetterB - kGhidraBase), 5,
                                     reinterpret_cast<void*>(&HookedCamGetter));
    BR_LOG_INFO("hook: camera-getter crash guard installed A=%d B=%d default=%p",
                trampA != nullptr ? 1 : 0, trampB != nullptr ? 1 : 0,
                reinterpret_cast<void*>(g_camGetterDefault));
}

}  // namespace

// --- Prototype's OWN camera (option B) -------------------------------------
// Captured before we substitute GTA's camera and sent to GTA so GTA's camera can be driven
// from Prototype's (Prototype owns the look feel; GTA hosts the view).
// Written on the render thread, read by the bridge thread: the same odd/even seqlock as g_camOverrideSeq
// (a review, 11-29: the bridge could send half of one frame's matrix and half of the next).
float g_protoCam[16] = {};
std::atomic<bool> g_protoCamValid{false};
std::atomic<std::uint32_t> g_protoCamSeq{0};

extern "C" void __cdecl noteEngineCamera(const float* m) {
    if (m == nullptr) return;
    g_protoCamSeq.fetch_add(1, std::memory_order_acq_rel);  // odd: writing
    for (int i = 0; i < 16; ++i) g_protoCam[i] = m[i];
    g_protoCamValid.store(true, std::memory_order_relaxed);
    g_protoCamSeq.fetch_add(1, std::memory_order_acq_rel);  // even: done
}

bool protoCameraXform(float out[16]) {
    if (!g_protoCamValid.load(std::memory_order_relaxed)) return false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const std::uint32_t s1 = g_protoCamSeq.load(std::memory_order_acquire);
        if (s1 & 1u) continue;  // a write is in progress
        for (int i = 0; i < 16; ++i) out[i] = g_protoCam[i];
        if (g_protoCamSeq.load(std::memory_order_acquire) == s1) return true;
    }
    return false;  // torn every time: no matrix this frame
}

float protoCameraFov() {
    const std::uint32_t view = g_viewThis.load(std::memory_order_relaxed);
    if (view < 0x10000u) return 0.0f;
    float v0 = 0.0f;
    if (!safeRead(static_cast<std::uintptr_t>(view) + 0x18u, &v0, sizeof(v0))) return 0.0f;
    if (v0 <= 0.01f || v0 >= 3.0f) return 0.0f;
    return v0;
}

void* installRawInlineHook(std::uintptr_t target, std::size_t patchLen, void* hookFn, void** origOut) {
    return installInlineHook(target, patchLen, hookFn, origOut);
}

void setMoverLogging(bool on) { g_moverLogging.store(on); }

void setGamepadInput(float moveX, float moveY, bool jump) {
    auto toAxis = [](float v) -> int {
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        return static_cast<int>(v * 32767.0f);
    };
    g_padLX.store(toAxis(moveX), std::memory_order_relaxed);
    g_padLY.store(toAxis(moveY), std::memory_order_relaxed);
    g_padJump.store(jump, std::memory_order_relaxed);
    g_padActive.store(true, std::memory_order_relaxed);
    InterlockedExchange(&g_forcePadActive, backgroundPadEnabled() ? 1 : 0);
}

void clearGamepadInput() {
    g_padActive.store(false, std::memory_order_relaxed);
    InterlockedExchange(&g_forcePadActive, 0);
}

void setCameraOverride(const float xform[16], bool valid) {
    g_camOverrideSeq.fetch_add(1, std::memory_order_acq_rel);  // odd: writing
    if (xform != nullptr)
        for (int i = 0; i < 16; ++i) g_camOverride[i] = xform[i];
    g_camOverrideValid.store(valid, std::memory_order_relaxed);
    g_camOverrideSeq.fetch_add(1, std::memory_order_acq_rel);  // even: done
}

bool cameraOverrideActive() { return g_camOverrideValid.load(std::memory_order_relaxed); }

namespace {
std::atomic<bool> g_hostFollowsCamera{false};
}  // namespace

void setHostFollowsCamera(bool on) {
    if (g_hostFollowsCamera.exchange(on) != on) {
        BR_LOG_INFO("hook: host camera %s", on ? "FOLLOWS Prototype's camera (no override)"
                                                : "no longer follows Prototype's camera");
    }
}

bool hostFollowsCamera() { return g_hostFollowsCamera.load(std::memory_order_relaxed); }

void requestWallCorrection(float x, float z, std::uint64_t seq) {
    std::lock_guard<std::mutex> lock(g_wallMutex);
    g_wallX = x;
    g_wallZ = z;
    g_wallSeq = seq;
}

void submitHostPeople(bool on, const std::int32_t* rows, std::size_t count) {
    std::lock_guard<std::mutex> lock(g_peopleMutex);
    g_hostPeopleOn = on;
    g_hostPeopleMs = GetTickCount64();
    g_hostPeople.clear();
    if (!on || rows == nullptr) return;
    for (std::size_t i = 0; i < count && i < static_cast<std::size_t>(people::kMax); ++i) {
        const std::int32_t* r = rows + i * 7;
        g_hostPeople.push_back(HostPerson{r[0], {r[1] * 0.01f, r[2] * 0.01f, r[3] * 0.01f}, {r[4] * 0.001f, r[5] * 0.001f}, r[6]});
    }
}

// The disguise as the host hears it. Switching back to Mercer (the human, 12-02: "now I only see it when switching
// back to mercer"): Prototype draws the morph back from the consumed person for ~0.9 s, not through his mesh
// batches; told at once, the host took its disguise body away and showed his own picture, which was that morph. So
// the end goes out once his own body is drawn again (300 ms after the end at the earliest, a stray batch of the
// morph aside), or after 1.5 s: GTA's disguise body stays and the morph stays out of the picture until then.
std::int32_t disguiseNow() {
    static std::int32_t told = 0;
    static std::uint64_t endedMs = 0;
    const std::int32_t now = g_disguiseOut.load(std::memory_order_relaxed);
    if (now != 0 || told == 0) {
        told = now;
        endedMs = 0;
        g_disguiseHeld.store(false, std::memory_order_relaxed);
        return now;
    }
    g_disguiseHeld.store(true, std::memory_order_relaxed);
    const std::uint64_t t = GetTickCount64();
    if (endedMs == 0) endedMs = t;
    const std::uint64_t body = d3d9hook::bodyDrawnMs();
    const bool back = t - endedMs >= 300 && body > endedMs + 300;
    if (back || t - endedMs >= 1500) {
        BR_LOG_INFO("[people] the disguise ends for the host %llu ms after Prototype's (%s)",
                    static_cast<unsigned long long>(t - endedMs), back ? "his body drawn again" : "waited the longest");
        told = 0;
        endedMs = 0;
        g_disguiseHeld.store(false, std::memory_order_relaxed);
        return 0;
    }
    return told;
}

float healthNow() {
    const float health = g_health.load(std::memory_order_relaxed), max = g_healthMax.load(std::memory_order_relaxed);
    return health >= 0.0f && max > 1.0f ? health / max : -1.0f;
}

// His respawn in Los Santos (GTA let its ped die when he was at the bottom of his health): the full bar
// again, by the heal path prototype_heal.txt uses (engine::SetHealthMessage). The first value seen is
// the host's count so far, not a request.
void submitHostHeal(std::uint64_t seq) {
    static std::uint64_t seen = 0;
    static bool first = true;
    if (first) {
        first = false;
        seen = seq;
        return;
    }
    if (seq == seen) return;
    seen = seq;
    if (seq == 0) return;
    g_healPercent.store(100.0f, std::memory_order_relaxed);
    BR_LOG_INFO("[hurt] he respawned in Los Santos: his health back to the full bar");
}

// Prototype's own pause flag: gameflow_IsPaused (0x10836D70, cdecl, no arguments, returns bool in al) reads
// SimulationDriver+0x88 (dynamic_cast of [0x1130DFE0]). Read only. The old hint (Mercer not drawn into his mask
// for 400 ms) was wrong: seen 11-30, his paused game still drew him every frame behind the menu, so the host
// heard "running" 1.5 s after F5 and let GTA go on with Prototype still paused.
constexpr std::uintptr_t kFnGameflowIsPaused = 0x10836D70u;
// gameflow_Pause / gameflow_Unpause (cdecl, no arguments): set / clear that flag (0x10897DC0 on the driver).
constexpr std::uintptr_t kFnGameflowPause = 0x10836D10u, kFnGameflowUnpause = 0x10836D40u;
std::atomic<bool> g_pauseSeen{false};   // the flag has been seen set once (it does follow the pause menu)

int enginePaused() {
    if (g_base == 0) return -1;
    using IsPausedFn = bool(__cdecl*)();
    bool paused = false;
    __try {
        paused = reinterpret_cast<IsPausedFn>(g_base + (kFnGameflowIsPaused - kGhidraBase))();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    static std::atomic<int> said{-1};
    const int now = paused ? 1 : 0;
    if (said.exchange(now) != now) BR_LOG_INFO("[menu] Prototype's gameflow is %s", paused ? "paused" : "running");
    if (paused) g_pauseSeen.store(true, std::memory_order_relaxed);
    return now;
}

// GTA's pause menu pauses Prototype with it (the human, 11-30: "maybe just have it synced"). Called from the bridge
// thread with every ClientFrame; Prototype's own gameflow pause (the console's gameflow_Pause) stops its simulation
// without opening its menu. Only a pause made here is undone here: one Prototype was already in (its F5 menu) is
// left alone. A host gone (inactive frames) lets it go too.
void submitHostPause(bool gtaPaused, bool menuOpen) {
    g_hostMenuOpen.store(menuOpen, std::memory_order_relaxed);
    g_gtaPausedNow.store(gtaPaused, std::memory_order_relaxed);
    static bool pausedByUs = false;
    if (g_base == 0 || gtaPaused == pausedByUs) return;
    using GameflowFn = void(__cdecl*)();
    if (gtaPaused) {
        if (enginePaused() != 0) return;   // already paused (or unreadable): not ours to undo
        __try {
            reinterpret_cast<GameflowFn>(g_base + (kFnGameflowPause - kGhidraBase))();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return;
        }
        pausedByUs = true;
        BR_LOG_INFO("[menu] GTA's pause menu is up: Prototype's simulation paused with it (gameflow_Pause)");
    } else {
        __try {
            reinterpret_cast<GameflowFn>(g_base + (kFnGameflowUnpause - kGhidraBase))();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        pausedByUs = false;
        BR_LOG_INFO("[menu] GTA goes on: Prototype's simulation too (gameflow_Unpause)");
    }
}

// F5 in GTA: Start on Prototype's pad for a moment (its pause menu opens, or closes; g_startPulseUntilMs). No
// Start when Prototype's pause flag already says what the host wants (it opened or closed by itself): the Start
// would only toggle it the wrong way. Until the flag has been seen set once it is not trusted for "running".
void submitHostMenu(std::uint64_t seq, bool wantOpen) {
    static std::uint64_t seen = 0;
    static bool first = true;
    if (first) {
        first = false;
        seen = seq;
        return;
    }
    if (seq == seen) return;
    seen = seq;
    if (seq == 0) return;
    const int paused = enginePaused();
    if ((wantOpen && paused == 1) || (!wantOpen && paused == 0 && g_pauseSeen.load(std::memory_order_relaxed))) {
        BR_LOG_INFO("[menu] the host pressed F5 (%s): Prototype already is, no Start", wantOpen ? "open" : "close");
        return;
    }
    g_startPulseUntilMs.store(GetTickCount64() + 150, std::memory_order_relaxed);
    BR_LOG_INFO("[menu] the host pressed F5 (%s): Start on Prototype's pad", wantOpen ? "open" : "close");
}

void skeletonNow(std::vector<std::int32_t>& out) {
    std::lock_guard<std::mutex> lock(g_peopleMutex);
    out = g_skeletonOut;
}

void posedNow(std::vector<std::vector<std::int32_t>>& out) {
    std::lock_guard<std::mutex> lock(g_peopleMutex);
    out = g_posedOut;
}

void setCutByHost(bool byHost) { g_cutByHost.store(byHost, std::memory_order_relaxed); }

void submitHostGuns(const std::vector<std::vector<std::int32_t>>& guns) {
    std::lock_guard<std::mutex> lock(g_gunsMutex);
    g_hostGuns = guns;
}
void gunNow(std::vector<std::int32_t>& out, std::vector<std::vector<std::int32_t>>& lying) {
    std::lock_guard<std::mutex> lock(g_gunsMutex);
    out = g_gunOut;
    lying = g_gunsLyingOut;
}

void cutNow(std::vector<std::vector<std::int32_t>>& out) {
    std::lock_guard<std::mutex> lock(g_peopleMutex);
    out = g_cutOut;
}

void turnedNow(std::vector<people::TurnRow>& out) {
    std::lock_guard<std::mutex> lock(g_peopleMutex);
    out = g_turnedOut;
}

void skeletonAtDraw(std::vector<std::int32_t>& out) {
    out.clear();
    if (g_disguiseOut.load(std::memory_order_relaxed) == 0 && !g_disguiseHeld.load(std::memory_order_relaxed)) return;
    const std::uint32_t go = g_followObject.load(std::memory_order_relaxed);
    if (go < 0x10000 || !readSkeleton(go, out)) out.clear();
}

unsigned hiddenPlaces(float out[][4], unsigned max) {
    if (g_hiddenPlacesAny.load(std::memory_order_relaxed) == 0) return 0;
    std::lock_guard<std::mutex> lock(g_hiddenPlacesMutex);
    const unsigned n = (std::min)(max, g_hiddenPlaceCount);
    std::memcpy(out, g_hiddenPlaces, n * sizeof(g_hiddenPlaces[0]));
    // Where each car is now, not where it was at the people tick: his vault knocks Prototype's car
    // about between ticks and it was drawn 4 - 8 m from the place kept ("a yellow car from
    // prototype flash in when vaulting across the cars", the human).
    for (unsigned i = 0; i < n; ++i) {
        float m[16];
        if (g_hiddenMatrices[i] >= 0x10000 && safeRead(g_hiddenMatrices[i] + 4, m, sizeof(m)) && std::isfinite(m[12]) &&
            std::isfinite(m[13]) && std::isfinite(m[14])) {
            const float dx = m[12] - out[i][0], dy = m[13] - out[i][1], dz = m[14] - out[i][2];
            if (dx * dx + dy * dy + dz * dz < 30.0f * 30.0f) {
                out[i][0] = m[12];
                out[i][1] = m[13];
                out[i][2] = m[14];
            }
        }
    }
    return n;
}

std::size_t collectPeople(std::int32_t (*out)[11], std::size_t room) {
    std::lock_guard<std::mutex> lock(g_peopleMutex);
    const std::size_t count = (std::min)(room, g_peopleOut.size());
    for (std::size_t i = 0; i < count; ++i) std::memcpy(out[i], g_peopleOut[i].data(), sizeof(out[i]));
    return count;
}

void submitHostDamage(float total) { g_hostDamageTotal.store(total, std::memory_order_relaxed); }

void submitHostClock(bool have, float hours) {
    g_hostClockMin.store(have && std::isfinite(hours) && hours >= 0.0f && hours <= 24.0f
                             ? static_cast<int>(std::lround(hours * 60.0f)) % (24 * 60)
                             : -1,
                         std::memory_order_relaxed);
}

void submitHostWater(bool have, float surfaceY) {
    g_hostWaterCm.store(have && std::isfinite(surfaceY) ? static_cast<int>(std::lround(surfaceY * 100.0f)) : INT_MIN,
                        std::memory_order_relaxed);
}

void submitWorldFeed(std::uint32_t rev, const std::int32_t* boxes, std::size_t count) {
    if (g_feedTest.load(std::memory_order_relaxed)) return;  // the self-test owns the pool
    storeWorldFeed(rev, boxes, count);
}

std::uint32_t worldFeedRev() { return g_feedRev.load(std::memory_order_relaxed); }

bool guestVoidFloor(float& y) {
    const bool fed = g_feedFloor.load(std::memory_order_relaxed);
    y = fed ? g_feedFloorY.load(std::memory_order_relaxed) : g_guestFloorY.load(std::memory_order_relaxed);
    return g_guestVoid.load(std::memory_order_relaxed) &&
           (fed || g_guestFloor.load(std::memory_order_relaxed));
}

void setCameraScoped(bool scoped) { g_camScoped.store(scoped, std::memory_order_relaxed); }
bool cameraScopedActive() { return g_camScoped.load(std::memory_order_relaxed); }

void setCameraXformSub(bool on) { g_camXformSub.store(on, std::memory_order_relaxed); }
bool cameraXformSubActive() { return g_camXformSub.load(std::memory_order_relaxed); }

void setCameraProjection(float vfov_rad, float aspect) {
    g_camVfov = vfov_rad;
    if (aspect > 0.1f && aspect < 5.0f) g_camAspect = aspect;
}

float cameraAspect() { return g_camAspect; }

bool cameraOverrideTransform(float out[16]) {
    if (!g_camOverrideValid.load(std::memory_order_relaxed)) return false;
    const std::uint32_t s1 = g_camOverrideSeq.load(std::memory_order_acquire);
    if (s1 & 1u) return false;
    for (int i = 0; i < 16; ++i) out[i] = g_camOverride[i];
    if (g_camOverrideSeq.load(std::memory_order_acquire) != s1) return false;
    return true;
}

std::uint32_t playerDrawable() { return g_playerDrawable.load(); }

std::uint32_t renderViewObject() { return g_viewThis.load(std::memory_order_relaxed); }

bool cameraWorldMatrix(float out[16]) {
    const std::uint32_t obj = g_viewThis.load(std::memory_order_relaxed);
    if (obj < 0x10000) return false;
    return safeRead(obj + 0x90, out, 16 * sizeof(float));
}

bool engineViewMatrix(float out[16]) {
    const std::uint32_t obj = g_viewThis.load(std::memory_order_relaxed);
    if (obj < 0x10000) return false;
    return safeRead(obj + 0x50, out, 16 * sizeof(float));
}

bool cameraProjectionParams(float& hfov, float& vfov, float& near_clip, float& far_clip,
                            float& aspect) {
    const std::uint32_t obj = g_viewThis.load(std::memory_order_relaxed);
    if (obj < 0x10000) return false;
    float h = 0, v = 0, n = 0, f = 0, asp = 0;
    if (!safeRead(obj + 0x14, &h, 4)) return false;
    if (!safeRead(obj + 0x18, &v, 4)) return false;
    if (!safeRead(obj + 0x20, &n, 4)) return false;
    if (!safeRead(obj + 0x24, &f, 4)) return false;
    if (!safeRead(obj + 0x1C, &asp, 4)) return false;
    hfov = h; vfov = v; near_clip = n; far_clip = f; aspect = asp;
    return true;
}

std::uint32_t playerGameObject() { return g_followObject.load(std::memory_order_relaxed); }

std::uint32_t playerHandle() { return g_followHandle.load(std::memory_order_relaxed); }

void refreshPlayers() {
    if (g_installed.load() == false) return;

    refreshSimJobs();
    maybeReadForcedButton();
    // dumpGameCamerasOnce() and dumpPure3DCameraOnce() (old one-shot diagnostics that read all of the
    // process' memory) are no longer run: the first one was where Prototype died while loading.
    dumpRenderViewOnce();
    dumpViewOnce();

    // --- Drawable identity (GameObjects that do own a Drawable) --------------
    const std::uint32_t drawable = resolvePlayerDrawable();
    const std::uint32_t previous = g_playerDrawable.exchange(drawable);
    // A review, 11-29: g_posValid was never cleared, so with the Drawable gone playerPosition() kept
    // answering its last matrix position instead of falling back. Cleared on every refresh with no
    // Drawable (also catches a render-thread write that raced the exchange above).
    if (drawable == 0) g_posValid.store(false, std::memory_order_relaxed);
    if (drawable != previous) {
        if (drawable != 0) {
            BR_LOG_INFO("[hook] player Drawable resolved 0x%08X", drawable);
        } else if (previous != 0) {
            BR_LOG_WARN("[hook] player Drawable lost (was 0x%08X)", previous);
        }
    }

    // --- ChaseCamera follow target (works for characters, which have no
    //     Drawable attribute) -------------------------------------------------
    std::uint32_t camera = g_camera.load(std::memory_order_relaxed);
    // A new game state (a load finished) starts the scan backoff over, so the camera is not waited for
    // up to a minute after the menus.
    static std::uint32_t scanState = 0;
    const std::uint32_t state = g_curState.load(std::memory_order_relaxed);
    if (state != scanState) {
        scanState = state;
        g_camScanIntervalMs = 1000;
    }
    if (!validCamera(camera) || !cameraFollowValid(camera)) {
        const std::uint64_t now = GetTickCount64();
        if (now - g_lastCamScanMs >= g_camScanIntervalMs) {
            g_lastCamScanMs = now;
            camera = scanForChaseCamera();
            if (camera != 0 && cameraFollowValid(camera)) {
                g_camScanIntervalMs = 1000;  // found: the next loss rescans after 1 s again
            } else {
                g_camScanIntervalMs = g_camScanIntervalMs < 5000 ? 5000
                                    : (g_camScanIntervalMs >= 30000 ? 60000 : g_camScanIntervalMs * 2);
            }
            const std::uint32_t old = g_camera.exchange(camera);
            if (camera != old) {
                BR_LOG_INFO("[hook] ChaseCamera %s 0x%08X",
                            camera ? "located" : "lost", camera);
            }
        } else {
            camera = 0;
        }
    }

    if (validCamera(camera)) {
        float p[3];
        if (safeRead(camera + kCameraFocusOffset, p, sizeof(p))) {
            const std::uint32_t seq = g_camSeq.load(std::memory_order_relaxed);
            g_camSeq.store(seq + 1, std::memory_order_relaxed);
            g_camPos[0] = p[0]; g_camPos[1] = p[1]; g_camPos[2] = p[2];
            g_camValid.store(true, std::memory_order_relaxed);
            g_camSeq.store(seq + 2, std::memory_order_relaxed);

            // One-shot dump of the ChaseCamera instance so the camera's view/
            // projection transform can be located (camera-alignment workstream).
            static std::uint32_t lastDumpCam = 0;
            if (camera != lastDumpCam) {
                lastDumpCam = camera;
                BR_LOG_INFO("[camdump] ChaseCamera 0x%08X:", camera);
                for (std::uint32_t off = 0; off < 0x300; off += 0x30) {
                    BR_LOG_INFO("[camdump] +%03X: %08X %08X %08X %08X %08X %08X %08X %08X "
                                "%08X %08X %08X %08X",
                                off,
                                readU32(camera + off + 0x00), readU32(camera + off + 0x04),
                                readU32(camera + off + 0x08), readU32(camera + off + 0x0C),
                                readU32(camera + off + 0x10), readU32(camera + off + 0x14),
                                readU32(camera + off + 0x18), readU32(camera + off + 0x1C),
                                readU32(camera + off + 0x20), readU32(camera + off + 0x24),
                                readU32(camera + off + 0x28), readU32(camera + off + 0x2C));
                }
            }

            // Velocity from successive timestamped samples (light EMA smoothing).
            const std::uint64_t now = GetTickCount64();
            if (g_havePrevSample) {
                const float dt = static_cast<float>(now - g_prevSampleMs) * 0.001f;
                if (dt > 0.0001f) {
                    const float a = 0.5f;
                    float vx = (p[0] - g_prevSamplePos[0]) / dt;
                    float vy = (p[1] - g_prevSamplePos[1]) / dt;
                    float vz = (p[2] - g_prevSamplePos[2]) / dt;
                    const std::uint32_t vs = g_velSeq.load(std::memory_order_relaxed);
                    g_velSeq.store(vs + 1, std::memory_order_relaxed);
                    g_velocity[0] = g_velocity[0] * (1.0f - a) + vx * a;
                    g_velocity[1] = g_velocity[1] * (1.0f - a) + vy * a;
                    g_velocity[2] = g_velocity[2] * (1.0f - a) + vz * a;
                    g_velValid.store(true, std::memory_order_relaxed);
                    g_velSeq.store(vs + 2, std::memory_order_relaxed);
                }
            }
            g_prevSamplePos[0] = p[0]; g_prevSamplePos[1] = p[1]; g_prevSamplePos[2] = p[2];
            g_prevSampleMs = now;
            g_havePrevSample = true;
        }
    } else {
        g_camValid.store(false, std::memory_order_relaxed);
    }

    // --- Followed GameObject transform (position + heading) -----------------
    // ChaseCamera +0x20 holds the followed GameObject handle; resolve it with
    // the engine's generation rule, then GameObject+0x1C -> Attribute<Matrix>.
    if (validCamera(camera) && g_base != 0) {
        const std::uint32_t table = readU32(g_base + (kHandleTable - kGhidraBase));
        const std::uint32_t handle = readU32(camera + kCameraFollowHandle);
        const std::uint32_t index = handle & 0xFFFFu;
        std::uint32_t go = 0;
        std::uint32_t matAddr = 0;
        float m[16];
        bool ok = false;
        if (table >= 0x10000 && index != 0xFFFFu) {
            const std::uint32_t entry = table + index * 8u;
            const std::uint16_t gen = readU16(entry + 4);
            const std::uint32_t candidate = readU32(entry);
            if (gen == static_cast<std::uint16_t>(handle >> 16) && candidate >= 0x10000) {
                const std::uint32_t attr = readU32(candidate + 0x1C);
                const std::uint32_t matrixVt =
                    static_cast<std::uint32_t>(g_base + (kMatrixAttrVtable - kGhidraBase));
                if (attr >= 0x10000 && readU32(attr) == matrixVt &&
                    safeRead(attr + 0x04, m, sizeof(m))) {
                    go = candidate;
                    matAddr = attr + 0x04u;
                    ok = true;
                }
            }
        }
        if (ok) {
            g_followObject.store(go, std::memory_order_relaxed);
            g_followHandle.store(handle, std::memory_order_relaxed);
            g_playerMatrix.store(matAddr, std::memory_order_relaxed);
            // Matrix is row-major Y-rotation: row0 = (cos, 0, sin) is the forward
            // axis in this engine (validated by the turn test).
            const float heading = std::atan2(m[2], m[0]) * 57.29578f;
            const std::uint32_t seq = g_followSeq.load(std::memory_order_relaxed);
            g_followSeq.store(seq + 1, std::memory_order_relaxed);
            g_followPos[0] = m[12]; g_followPos[1] = m[13]; g_followPos[2] = m[14];
            g_followHeading = heading;
            g_followValid.store(true, std::memory_order_relaxed);
            g_followSeq.store(seq + 2, std::memory_order_relaxed);

            static std::uint32_t lastGo = 0;
            if (go != lastGo) {
                lastGo = go;
                BR_LOG_INFO("[hook] follow GameObject 0x%08X pos=(%.2f,%.2f,%.2f) "
                            "heading=%.1f row0=(%.3f,%.3f,%.3f)",
                            go, m[12], m[13], m[14], heading, m[0], m[1], m[2]);
            }
        } else {
            g_followObject.store(0, std::memory_order_relaxed);
            g_followHandle.store(0, std::memory_order_relaxed);
            g_playerMatrix.store(0, std::memory_order_relaxed);
            g_followValid.store(false, std::memory_order_relaxed);
        }
    } else {
        g_followObject.store(0, std::memory_order_relaxed);
        g_followHandle.store(0, std::memory_order_relaxed);
        g_playerMatrix.store(0, std::memory_order_relaxed);
        g_followValid.store(false, std::memory_order_relaxed);
    }

    static std::uint64_t lastXLog = 0;
    const std::uint64_t xnow = GetTickCount64();
    if (xnow - lastXLog >= 2000) {
        lastXLog = xnow;
        char stack[160] = {};
        int off = 0;
        for (int i = 0; i < 8; ++i) {
            const std::uint32_t a = g_xinStack[i].load(std::memory_order_relaxed);
            if (a == 0) break;
            off += std::snprintf(stack + off, sizeof(stack) - off, "%X ",
                                 a >= static_cast<std::uint32_t>(g_base)
                                     ? (a - static_cast<std::uint32_t>(g_base))
                                     : a);
        }
        BR_LOG_INFO("[hook] xinput calls=%u padActive=%d inputUpdate=%u thread=0x%X "
                    "focus=%u stack(RVA)=%s",
                    g_xinputCalls.load(std::memory_order_relaxed),
                    g_padActive.load(std::memory_order_relaxed) ? 1 : 0,
                    g_inputUpdateCalls.load(std::memory_order_relaxed),
                    g_xinThread.load(std::memory_order_relaxed),
                    g_xinFocus.load(std::memory_order_relaxed), stack);
    }
}

bool playerObjectPosition(Vec3& out) {
    if (!g_followValid.load(std::memory_order_relaxed)) return false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const std::uint32_t s1 = g_followSeq.load(std::memory_order_acquire);
        if (s1 & 1) continue;  // write in progress
        const float x = g_followPos[0], y = g_followPos[1], z = g_followPos[2];
        const std::uint32_t s2 = g_followSeq.load(std::memory_order_acquire);
        if (s1 == s2) {
            out.x = x; out.y = y; out.z = z;
            return true;
        }
    }
    return false;
}

bool playerHeading(float& out) {
    if (!g_followValid.load(std::memory_order_relaxed)) return false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const std::uint32_t s1 = g_followSeq.load(std::memory_order_acquire);
        if (s1 & 1) continue;  // write in progress
        const float h = g_followHeading;
        const std::uint32_t s2 = g_followSeq.load(std::memory_order_acquire);
        if (s1 == s2) {
            out = h;
            return true;
        }
    }
    return false;
}

bool playerVelocity(Vec3& out) {
    if (!g_velValid.load(std::memory_order_relaxed)) return false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const std::uint32_t s1 = g_velSeq.load(std::memory_order_acquire);
        if (s1 & 1) continue;  // write in progress
        const float x = g_velocity[0], y = g_velocity[1], z = g_velocity[2];
        const std::uint32_t s2 = g_velSeq.load(std::memory_order_acquire);
        if (s1 == s2) {
            out.x = x; out.y = y; out.z = z;
            return true;
        }
    }
    return false;
}

bool playerPosition(Vec3& out) {
    // Prefer the render-hook Drawable world matrix when available.
    if (g_posValid.load(std::memory_order_relaxed)) {
        for (int attempt = 0; attempt < 4; ++attempt) {
            const std::uint32_t s1 = g_posSeq.load(std::memory_order_acquire);
            if (s1 & 1) continue;  // write in progress
            const float x = g_pos[0], y = g_pos[1], z = g_pos[2];
            const std::uint32_t s2 = g_posSeq.load(std::memory_order_acquire);
            if (s1 == s2) {
                out.x = x; out.y = y; out.z = z;
                return true;
            }
        }
    }
    // Fall back to the ChaseCamera follow target (character position).
    if (g_camValid.load(std::memory_order_relaxed)) {
        for (int attempt = 0; attempt < 4; ++attempt) {
            const std::uint32_t s1 = g_camSeq.load(std::memory_order_acquire);
            if (s1 & 1) continue;
            const float x = g_camPos[0], y = g_camPos[1], z = g_camPos[2];
            const std::uint32_t s2 = g_camSeq.load(std::memory_order_acquire);
            if (s1 == s2) {
                out.x = x; out.y = y; out.z = z;
                return true;
            }
        }
    }
    return false;
}

// --- Gameplay bootstrap recon hooks (logging + guarded bootstrap) -----------
typedef void(__cdecl* StateRequestFn)(int, int, int);
StateRequestFn g_origStateRequest = nullptr;
void __cdecl HookedStateRequest(int id, int a, int b) {
    const std::uintptr_t ret = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    BR_LOG_INFO("[boot] stateRequest id=%d a=%d b=%d caller=+0x%X", id, a, b,
                static_cast<unsigned>(g_base != 0 ? (ret - g_base) : 0));
    if (g_origStateRequest != nullptr) g_origStateRequest(id, a, b);
}

typedef void(__cdecl* StateCommitFn)();
StateCommitFn g_origStateCommit = nullptr;
void __cdecl HookedStateCommit() {
    if (g_origStateCommit != nullptr) g_origStateCommit();
    if (g_base != 0) {
        const volatile std::uint32_t* p = reinterpret_cast<const volatile std::uint32_t*>(
            g_base + (kGlobalCurState - kGhidraBase));
        const std::uint32_t st = *p;
        g_curState.store(st, std::memory_order_relaxed);
        if (st == kStateFrontEnd && !g_seenFrontend.exchange(true)) {
            g_frontendFirstMs.store(GetTickCount64(), std::memory_order_relaxed);
        }
        BR_LOG_INFO("[boot] stateCommit -> current state id=%u", st);
    }
}

// Reads prototype_bootstrap.txt (missing/0/off = normal startup).
bool bootstrapFileEnabled() {
    FILE* f = std::fopen("prototype_bootstrap.txt", "r");
    if (f == nullptr) return false;
    char b[16] = {};
    if (std::fgets(b, sizeof(b), f) == nullptr) b[0] = '\0';
    std::fclose(f);
    for (char* p = b; *p; ++p)
        if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p + 32);
    return !(b[0] == '0' || std::strstr(b, "off") != nullptr);
}

// sgm_LoadGame handler (SaveGameManager::LoadGame): log + pass through.
typedef void(__fastcall* LoadGameFn)(void* self);
LoadGameFn g_origLoadGame = nullptr;
void __fastcall HookedLoadGame(void* self, void* /*edx*/) {
    const std::uintptr_t ret = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    BR_LOG_INFO("[boot] sgm_LoadGame this=0x%X caller=+0x%X",
                static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(self)),
                static_cast<unsigned>(g_base != 0 ? (ret - g_base) : 0));
    if (g_origLoadGame != nullptr) g_origLoadGame(self);
}

// Called from the per-frame resolver (main thread): issue the guarded bootstrap once.
void maybeBootstrap() {
    if (g_bootstrapDone.load(std::memory_order_relaxed) ||
        !g_seenFrontend.load(std::memory_order_relaxed))
        return;
    static std::uint64_t lastCheck = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - lastCheck < 1000) return;  // ~1 Hz
    lastCheck = now;
    if (!bootstrapFileEnabled()) return;
    if (g_curState.load(std::memory_order_relaxed) != kStateFrontEnd) return;
    const std::uint64_t first = g_frontendFirstMs.load(std::memory_order_relaxed);
    if (first == 0 || now - first < 6000) return;
    g_bootstrapDone.store(true, std::memory_order_relaxed);
    const std::uint32_t mgr =
        *reinterpret_cast<const volatile std::uint32_t*>(g_base + (kGlobalSaveMgr - kGhidraBase));
    BR_LOG_INFO("[boot] BOOTSTRAP: SaveGameManager=0x%X -> sgm_LoadGame + state %u",
                mgr, static_cast<unsigned>(kStateInGame));
    if (mgr != 0 && g_origLoadGame != nullptr)
        g_origLoadGame(reinterpret_cast<void*>(mgr));
    if (g_origStateRequest != nullptr) g_origStateRequest(kStateInGame, 0, 0);
}

// Reads prototype_devmenu.txt (missing/0/off = disabled).
bool devMenuFileEnabled() {
    FILE* f = std::fopen("prototype_devmenu.txt", "r");
    if (f == nullptr) return false;
    char b[16] = {};
    if (std::fgets(b, sizeof(b), f) == nullptr) b[0] = '\0';
    std::fclose(f);
    for (char* p = b; *p; ++p)
        if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p + 32);
    return !(b[0] == '0' || std::strstr(b, "off") != nullptr);
}

// DEV MENU enablement (community method, verified): the engine's build-type string is
// "RAD_FINAL" at kBuildTypeStr. Rewriting it in memory to "RAD_RELEASE" flips the detected
// build type and enables the main-menu DEV MENU / debug features. Process-local + reversible
// (no game file changes). Gated by prototype_devmenu.txt.
void applyBuildTypePatch() {
    if (g_base == 0) return;
    auto* p = reinterpret_cast<unsigned char*>(g_base + (kBuildTypeStr - kGhidraBase));
    char cur[12] = {};
    std::memcpy(cur, p, 11);
    if (std::strncmp(cur, "RAD_FINAL", 9) != 0) {
        BR_LOG_INFO("devmenu: build type already '%s' - no patch", cur);
        return;
    }
    if (!devMenuFileEnabled()) return;
    DWORD old = 0;
    if (!VirtualProtect(p, 11, PAGE_EXECUTE_READWRITE, &old)) {
        BR_LOG_WARN("devmenu: VirtualProtect failed (err=%lu)", GetLastError());
        return;
    }
    std::memcpy(p, "RAD_RELEASE", 11);
    VirtualProtect(p, 11, old, &old);
    BR_LOG_INFO("devmenu: build type patched RAD_FINAL -> RAD_RELEASE at 0x%08X",
                static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(p)));
}

void installWorldMatrixHook() {
    if (g_installed.load()) return;
    g_base = reinterpret_cast<std::uintptr_t>(GetModuleHandleA("prototypeenginef.dll"));
    if (g_base == 0) g_base = reinterpret_cast<std::uintptr_t>(GetModuleHandleA(nullptr));
    if (g_base == 0) {
        BR_LOG_WARN("hook: engine module not found");
        return;
    }
    g_target = g_base + (kFnWorldMatrix - kGhidraBase);

    // A review, 11-29: every original pointer here was assigned from the return value, AFTER the jump was
    // live, so a call in between went through null (the naked view-push hook) or skipped the engine's own
    // function (the checked ones). installInlineHook's origOut sets it before the patch is written.
    g_trampoline = static_cast<std::uint8_t*>(installInlineHook(
        g_target, kPatchLen, reinterpret_cast<void*>(&HookedWorldMatrix), reinterpret_cast<void**>(&g_orig)));
    if (g_trampoline == nullptr) {
        BR_LOG_WARN("hook: world-matrix detour install failed");
        return;
    }

    // Owner-capture detour: 0x10896E40 gets the authoritative controlled-object
    // owner in ECX (Prologue: sub esp,50; push esi; push edi; mov edi,ecx).
    const std::uintptr_t resolveTarget = g_base + (kFnResolveOwner - kGhidraBase);
    void* resolveTramp = installInlineHook(resolveTarget, kPatchLenResolve,
                                           reinterpret_cast<void*>(&HookedResolveOwner),
                                           reinterpret_cast<void**>(&g_origResolve));
    if (resolveTramp != nullptr) {
        BR_LOG_INFO("hook: installed owner-capture detour at 0x%08llX",
                    static_cast<unsigned long long>(resolveTarget));
    } else {
        BR_LOG_WARN("hook: owner-capture detour install failed");
    }

    g_installed.store(true);
    installXInputHook();

    // Focus-gate diagnostic: count InputSystem per-frame updates.
    installInlineHook(g_base + (kFnInputUpdate - kGhidraBase), kPatchLenInputUpdate,
                      reinterpret_cast<void*>(&HookedInputSystemUpdate), reinterpret_cast<void**>(&g_origInputUpdate));
    BR_LOG_INFO("hook: InputSystem update detour installed=%d",
                g_origInputUpdate != nullptr ? 1 : 0);

    // Render-view capture: 0x106DCE40 (ECX = live render-view object).
    installInlineHook(g_base + (kFnViewPush - kGhidraBase), kPatchLenViewPush,
                      reinterpret_cast<void*>(&HookedViewPush), reinterpret_cast<void**>(&g_origViewPush));
    BR_LOG_INFO("hook: render-view push detour installed=%d (orig=%p)",
                g_origViewPush != nullptr ? 1 : 0, reinterpret_cast<void*>(g_origViewPush));

    // Make the engine camera sub-object getter race-safe (legacy override crash at
    // engine+0x717A04).
    installCameraGetterGuard();
    installNullModelGuard();

    // Gameplay-bootstrap recon: GameFlow state request/commit (logging only).
    installInlineHook(g_base + (kFnStateRequest - kGhidraBase), kPatchLenStateRequest,
                      reinterpret_cast<void*>(&HookedStateRequest), reinterpret_cast<void**>(&g_origStateRequest));
    installInlineHook(g_base + (kFnStateCommit - kGhidraBase), kPatchLenStateCommit,
                      reinterpret_cast<void*>(&HookedStateCommit), reinterpret_cast<void**>(&g_origStateCommit));
    BR_LOG_INFO("hook: bootstrap recon stateRequest=%d stateCommit=%d",
                g_origStateRequest != nullptr ? 1 : 0, g_origStateCommit != nullptr ? 1 : 0);

    // sgm_LoadGame handler (SaveGameManager::LoadGame): log + pass through.
    installInlineHook(g_base + (kFnLoadGame - kGhidraBase), kPatchLenLoadGame,
                      reinterpret_cast<void*>(&HookedLoadGame), reinterpret_cast<void**>(&g_origLoadGame));
    BR_LOG_INFO("hook: sgm_LoadGame detour installed=%d", g_origLoadGame != nullptr ? 1 : 0);

    BR_LOG_INFO("hook: installed world-matrix detour at 0x%08llX",
                static_cast<unsigned long long>(g_target));
}

}  // namespace hook
}  // namespace bridge
