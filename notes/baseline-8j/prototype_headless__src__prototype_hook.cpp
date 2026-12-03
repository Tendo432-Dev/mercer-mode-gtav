#include "prototype_hook.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "log.hpp"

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



bool safeRead(std::uintptr_t address, void* out, std::size_t size) {
    if (address == 0) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    const std::uintptr_t end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (address + size > end) return false;
    std::memcpy(out, reinterpret_cast<const void*>(address), size);
    return true;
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
                std::memcpy(buffer.data(), reinterpret_cast<const void*>(base + off), chunk);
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
                std::memcpy(buffer.data(), reinterpret_cast<const void*>(base + off), chunk);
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
                std::memcpy(buffer.data(), reinterpret_cast<const void*>(base + off), chunk);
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

// Dump the live render-view object captured by HookedViewPush (periodic, with the
// player position for same-frame correlation).
void dumpViewOnce() {
    static std::uint64_t lastMs = 0;
    const std::uint32_t obj = g_viewThis.load(std::memory_order_relaxed);
    if (obj < 0x10000) return;
    const std::uint64_t now = GetTickCount64();
    if (now - lastMs < 2000) return;
    lastMs = now;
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
    if (drawableVt < 0x10000000u || drawableVt > 0x11424000u) return 0;
    return drawable;
}

void __fastcall HookedWorldMatrix(void* thisPtr, void* /*edx*/, void* matrix) {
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

    std::uint32_t result = g_xinputOrig(index, pState);
    if (g_padActive.load(std::memory_order_relaxed) && pState != nullptr) {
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
        state->pad.buttons = buttons;
        result = 0;

        static std::uint64_t lastInjectLogMs = 0;
        const std::uint64_t now = GetTickCount64();
        if (now - lastInjectLogMs >= 1000) {
            lastInjectLogMs = now;
            BR_LOG_INFO("[inject] pad lx=%d ly=%d (sem %.2f,%.2f) buttons=0x%04X lt=%u rt=%u",
                        state->pad.lx, state->pad.ly, moveX, moveY, state->pad.buttons,
                        static_cast<unsigned>(state->pad.lt),
                        static_cast<unsigned>(state->pad.rt));
        }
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
void* installInlineHook(std::uintptr_t target, std::size_t patchLen, void* hookFn) {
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

    // Keep input focused while injecting: drop EngineWindowFocus(0) notifications.
    g_origFocus = reinterpret_cast<EngineFocusFn>(installInlineHook(
        g_base + (kFnWindowFocus - kGhidraBase), kPatchLenFocus,
        reinterpret_cast<void*>(&HookedWindowFocus)));
    BR_LOG_INFO("hook: XInputGetState hooked (orig=%p) focusHooked=%d",
                reinterpret_cast<void*>(g_xinputOrig), g_origFocus != nullptr ? 1 : 0);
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
float g_protoCam[16] = {};
std::atomic<bool> g_protoCamValid{false};

extern "C" void __cdecl noteEngineCamera(const float* m) {
    if (m == nullptr) return;
    for (int i = 0; i < 16; ++i) g_protoCam[i] = m[i];
    g_protoCamValid.store(true, std::memory_order_relaxed);
}

bool protoCameraXform(float out[16]) {
    if (!g_protoCamValid.load(std::memory_order_relaxed)) return false;
    for (int i = 0; i < 16; ++i) out[i] = g_protoCam[i];
    return true;
}

float protoCameraFov() {
    const std::uint32_t view = g_viewThis.load(std::memory_order_relaxed);
    if (view < 0x10000u) return 0.0f;
    float v0 = 0.0f;
    if (!safeRead(static_cast<std::uintptr_t>(view) + 0x18u, &v0, sizeof(v0))) return 0.0f;
    if (v0 <= 0.01f || v0 >= 3.0f) return 0.0f;
    return v0;
}

void* installRawInlineHook(std::uintptr_t target, std::size_t patchLen, void* hookFn) {
    return installInlineHook(target, patchLen, hookFn);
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
}

void clearGamepadInput() { g_padActive.store(false, std::memory_order_relaxed); }

void setCameraOverride(const float xform[16], bool valid) {
    g_camOverrideSeq.fetch_add(1, std::memory_order_acq_rel);  // odd: writing
    if (xform != nullptr)
        for (int i = 0; i < 16; ++i) g_camOverride[i] = xform[i];
    g_camOverrideValid.store(valid, std::memory_order_relaxed);
    g_camOverrideSeq.fetch_add(1, std::memory_order_acq_rel);  // even: done
}

bool cameraOverrideActive() { return g_camOverrideValid.load(std::memory_order_relaxed); }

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

    maybeReadForcedButton();
    dumpGameCamerasOnce();
    dumpRenderViewOnce();
    dumpPure3DCameraOnce();
    dumpViewOnce();

    // --- Drawable identity (GameObjects that do own a Drawable) --------------
    const std::uint32_t drawable = resolvePlayerDrawable();
    const std::uint32_t previous = g_playerDrawable.exchange(drawable);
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
    if (!validCamera(camera) || !cameraFollowValid(camera)) {
        const std::uint64_t now = GetTickCount64();
        if (now - g_lastCamScanMs >= 1000) {
            g_lastCamScanMs = now;
            camera = scanForChaseCamera();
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

    g_trampoline = static_cast<std::uint8_t*>(
        installInlineHook(g_target, kPatchLen, reinterpret_cast<void*>(&HookedWorldMatrix)));
    if (g_trampoline == nullptr) {
        BR_LOG_WARN("hook: world-matrix detour install failed");
        return;
    }
    g_orig = reinterpret_cast<TargetFn>(g_trampoline);

    // Owner-capture detour: 0x10896E40 gets the authoritative controlled-object
    // owner in ECX (Prologue: sub esp,50; push esi; push edi; mov edi,ecx).
    const std::uintptr_t resolveTarget = g_base + (kFnResolveOwner - kGhidraBase);
    void* resolveTramp = installInlineHook(resolveTarget, kPatchLenResolve,
                                           reinterpret_cast<void*>(&HookedResolveOwner));
    if (resolveTramp != nullptr) {
        g_origResolve = reinterpret_cast<ResolveOwnerFn>(resolveTramp);
        BR_LOG_INFO("hook: installed owner-capture detour at 0x%08llX",
                    static_cast<unsigned long long>(resolveTarget));
    } else {
        BR_LOG_WARN("hook: owner-capture detour install failed");
    }

    g_installed.store(true);
    installXInputHook();

    // Focus-gate diagnostic: count InputSystem per-frame updates.
    g_origInputUpdate = reinterpret_cast<InputUpdateFn>(installInlineHook(
        g_base + (kFnInputUpdate - kGhidraBase), kPatchLenInputUpdate,
        reinterpret_cast<void*>(&HookedInputSystemUpdate)));
    BR_LOG_INFO("hook: InputSystem update detour installed=%d",
                g_origInputUpdate != nullptr ? 1 : 0);

    // Render-view capture: 0x106DCE40 (ECX = live render-view object).
    g_origViewPush = reinterpret_cast<ViewPushFn>(installInlineHook(
        g_base + (kFnViewPush - kGhidraBase), kPatchLenViewPush,
        reinterpret_cast<void*>(&HookedViewPush)));
    BR_LOG_INFO("hook: render-view push detour installed=%d (orig=%p)",
                g_origViewPush != nullptr ? 1 : 0, reinterpret_cast<void*>(g_origViewPush));

    // Make the engine camera sub-object getter race-safe (legacy override crash at
    // engine+0x717A04).
    installCameraGetterGuard();

    // Gameplay-bootstrap recon: GameFlow state request/commit (logging only).
    g_origStateRequest = reinterpret_cast<StateRequestFn>(installInlineHook(
        g_base + (kFnStateRequest - kGhidraBase), kPatchLenStateRequest,
        reinterpret_cast<void*>(&HookedStateRequest)));
    g_origStateCommit = reinterpret_cast<StateCommitFn>(installInlineHook(
        g_base + (kFnStateCommit - kGhidraBase), kPatchLenStateCommit,
        reinterpret_cast<void*>(&HookedStateCommit)));
    BR_LOG_INFO("hook: bootstrap recon stateRequest=%d stateCommit=%d",
                g_origStateRequest != nullptr ? 1 : 0, g_origStateCommit != nullptr ? 1 : 0);

    // sgm_LoadGame handler (SaveGameManager::LoadGame): log + pass through.
    g_origLoadGame = reinterpret_cast<LoadGameFn>(installInlineHook(
        g_base + (kFnLoadGame - kGhidraBase), kPatchLenLoadGame,
        reinterpret_cast<void*>(&HookedLoadGame)));
    BR_LOG_INFO("hook: sgm_LoadGame detour installed=%d", g_origLoadGame != nullptr ? 1 : 0);

    BR_LOG_INFO("hook: installed world-matrix detour at 0x%08llX",
                static_cast<unsigned long long>(g_target));
}

}  // namespace hook
}  // namespace bridge
