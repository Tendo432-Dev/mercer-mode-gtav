#include "prototype_d3d9.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <intrin.h>
#include <vector>

#include "crash_handler.hpp"   // register SEH probe ranges so the crash log stays clean
#include "frame_export.hpp"    // shared-memory matte transport for the GTA compositor
#include "log.hpp"
#include "prototype_hook.hpp"  // bridge::hook::playerPosition (Mercer foot position)

#ifndef D3DFMT_INTZ
#define D3DFMT_INTZ static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z'))
#endif

namespace bridge {
namespace d3d9hook {
namespace {
// Records the engine function that called a device Draw* (render thread). Logged
// once per unique engine caller so we can static-RE the geometry submission.
// Draw lab tags (render thread): who asked for the prim stream that is being drawn right now.
std::uint32_t g_labPsCaller = 0;    // return address into drawPrimStream's caller
std::uint32_t g_lab3630Caller = 0;  // return address into 0x106F3630's caller

inline void noteGeometryCaller(std::uint32_t ra) {
    static std::uint32_t callers[32] = {0};
    static int count = 0;
    for (int i = 0; i < count; ++i) {
        if (callers[i] == ra) return;
    }
    if (count < 32) {
        callers[count++] = ra;
        const std::uint32_t exe =
            static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(GetModuleHandleA(nullptr)));
        const std::uint32_t eng = static_cast<std::uint32_t>(
            reinterpret_cast<std::uintptr_t>(GetModuleHandleA("prototypeenginef.dll")));
        const std::uint32_t d3d = static_cast<std::uint32_t>(
            reinterpret_cast<std::uintptr_t>(GetModuleHandleA("d3d9.dll")));
        BR_LOG_INFO("d3d9: draw caller raw=0x%08X (exe=0x%08X eng=0x%08X d3d=0x%08X)",
                    ra, exe, eng, d3d);
    }
}

// --- 0x1061FB40 (pure3d::dxContext::drawPrimStream, vtable slot [1]) --------
// Hooked to capture the caller (the pass that iterates primStreams) - a direct
// call relationship, not a heuristic.
using DrawPrimStreamFn = void(__thiscall*)(void*, std::uint32_t, std::uint32_t, std::uint32_t);
DrawPrimStreamFn g_origDrawPrimStream = nullptr;
std::atomic<std::uint32_t> g_psCalls{0};

extern "C" void __cdecl notePrimStreamCaller(std::uint32_t ra) {
    g_labPsCaller = ra;
    g_psCalls.fetch_add(1, std::memory_order_relaxed);
    static std::uint32_t callers[32] = {0};
    static int count = 0;
    for (int i = 0; i < count; ++i) {
        if (callers[i] == ra) return;
    }
    if (count < 32) {
        callers[count++] = ra;
        BR_LOG_INFO("d3d9: drawPrimStream caller=0x%08X", ra);
    }
}

__declspec(naked) void HookedDrawPrimStream() {
    __asm {
        mov eax, [esp]              /* return address into the caller */
        pushad
        push eax
        call notePrimStreamCaller
        add esp, 4
        popad
        jmp dword ptr [g_origDrawPrimStream]
    }
}

// --- 0x106F3630 (generic prim-stream submit / builder -> drawPrimStream) ----
using Func3630 = void(__fastcall*)(void*);
Func3630 g_orig3630 = nullptr;
std::atomic<std::uint32_t> g_f3630Calls{0};

extern "C" void __cdecl note3630(std::uint32_t caller, std::uint32_t builder) {
    g_f3630Calls.fetch_add(1, std::memory_order_relaxed);
    // Dedup by caller; for each unique caller keep the first builder + its fields.
    static std::uint32_t callers[48] = {0};
    static std::uint32_t builders[48] = {0};
    static int count = 0;
    for (int i = 0; i < count; ++i) {
        if (callers[i] == caller) return;
    }
    if (count < 48) {
        callers[count] = caller;
        builders[count] = builder;
        ++count;
        std::uint32_t streamPtr = 0, count10 = 0, owner64 = 0;
        __try {
            streamPtr = *reinterpret_cast<std::uint32_t*>(builder + 0x0c);
            count10 = *reinterpret_cast<std::uint32_t*>(builder + 0x10);
            owner64 = *reinterpret_cast<std::uint32_t*>(builder + 0x64);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        BR_LOG_INFO("d3d9: submit3630 caller=0x%08X builder=0x%08X stream=0x%08X n=0x%08X "
                    "owner64=0x%08X",
                    caller, builder, streamPtr, count10, owner64);
    }
}

// --- 0x10621060 (pure3d::dxContext vtable[5]) batch indexed-mesh draw --------
//   __thiscall(dxContext, int* elementArray, uint count). The hook body lives in
//   the lower block (after g_mode) so it can dump the element and filter it out.
using Func21060 = void(__thiscall*)(void*, void*, unsigned);
Func21060 g_orig21060 = nullptr;
std::atomic<std::uint32_t> g_f21060Calls{0};

void __fastcall Hooked3630(void* builder, void* /*edx*/) {
    g_lab3630Caller = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress()));
    note3630(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())),
             static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(builder)));
    if (g_orig3630 != nullptr) g_orig3630(builder);
}
}  // namespace
}  // namespace d3d9hook
}  // namespace bridge

namespace bridge {
namespace d3d9hook {
namespace {

constexpr std::uintptr_t kGhidraBase = 0x10000000u;
constexpr std::uintptr_t kDeviceGlobal = 0x11276D38u;  // pure3d live IDirect3DDevice9*

// IDirect3DDevice9 vtable indices (d3d9.h order).
constexpr int kVtReset = 16;
constexpr int kVtPresent = 17;
constexpr int kVtSetRenderTarget = 37;
constexpr int kVtClear = 43;
constexpr int kVtSetTransform = 44;
constexpr int kVtGetViewport = 48;
constexpr int kVtDrawPrimitive = 81;
constexpr int kVtDrawIndexedPrimitive = 82;
constexpr int kVtDrawPrimitiveUP = 83;
constexpr int kVtDrawIndexedPrimitiveUP = 84;
constexpr int kVtSetVertexShaderConstantF = 94;
constexpr int kVtSetRenderState = 57;

// Diagnostic mode, toggled at runtime via prototype_diag.txt (no process restart).
//   depth_diag: capture matte+depth but leave Mercer VISIBLE in the main frame.
enum DiagMode {
    kDiagOff = 0,
    kDiagCapture = 1,
    kDiagMercerHidden = 2,
    kDiagMercerMatte = 3,
    kDiagDepthDiag = 4
};

using GetViewportFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DVIEWPORT9*);
using SetRenderStateFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*,
                                              HWND, const RGNDATA*);
using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using SetTransformFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DTRANSFORMSTATETYPE,
                                                   const D3DMATRIX*);
using DrawPrimitiveFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using DrawIndexedPrimitiveFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE,
                                                           INT, UINT, UINT, UINT, UINT);
using SetVertexShaderConstantFFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT,
                                                               const float*, UINT);
using DrawPrimitiveUPFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT,
                                                      const void*, UINT);
using DrawIndexedPrimitiveUPFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE,
                                                             UINT, UINT, UINT, const void*,
                                                             D3DFORMAT, const void*, UINT);
using SetRenderTargetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
using ClearFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR,
                                            float, DWORD);
DrawPrimitiveUPFn g_origDrawPrimitiveUP = nullptr;
SetRenderTargetFn g_origSetRenderTarget = nullptr;
ClearFn g_origClear = nullptr;
DrawIndexedPrimitiveUPFn g_origDrawIndexedPrimitiveUP = nullptr;

// "Mercer active": the current world-matrix constant register holds a translation
// matching Mercer's tracked position. Stays set across all consecutive player
// sub-draws (body + clothes + accessories) until another object overwrites that
// register with a non-matching matrix.
std::atomic<bool> g_mercerActive{false};
std::atomic<std::uint32_t> g_mercerReg{0xFFFFFFFFu};
std::atomic<std::uint32_t> g_mercerMatchCount{0};
std::atomic<std::uint32_t> g_scopedCorrections{0};  // player world matrices redirected
SetVertexShaderConstantFFn g_origSetVSConstF = nullptr;

// Last player world matrix detected in the VS-constant upload (render thread only).
// Used by the transform dump taken at DRAW time (the constants read back inside the
// upload hook are stale; at draw time they are the real ones the shader will use).
float g_lastMatchedM[16] = {};
std::atomic<std::uint32_t> g_lastMatchedMSeq{0};
float g_lastCorrectedM[16] = {};         // M' actually handed to the shader (render thread)
std::atomic<std::uint32_t> g_lastCorrectedSeq{0};
std::atomic<bool> g_scopedDumpPending{false};  // a scoped correction is awaiting its draw
std::atomic<bool> g_xformDump{false};  // prototype_xformdump.txt: log the transform chain
std::atomic<std::uint32_t> g_xformDumps{0};
// Live render viewport aspect (w/h). The engine pairs the render-view hfov we write
// (GTA's) with ITS OWN aspect for the character projection, so the scoped correction
// must scale view-space Y by aspect_gta/aspect_engine to reproduce GTA's projection.
std::atomic<float> g_engineAspect{1.6f};
// Debug probe (prototype_scopedoffset.txt "x,y,z", world units): added to the corrected
// world matrix translation. Used to confirm the mask shader actually consumes c4..c7.
float g_scopedWorldOffset[3] = {0.0f, 0.0f, 0.0f};
// Option 2 probe (prototype_scopecamswap.txt): temporarily point the engine camera world
// (+0x90) at GTA's camera for the duration of the MASK player draw, then restore. Tests
// whether the mask's view is built at draw time (vs precomputed at frame start).
std::atomic<int> g_scopeCamSwap{0};  // 0=off, 1=+0x90 swap, 2=override c0..c3 with GTA VP

// Rigid (row-vector) inverse: rotation rows 0..2, translation row 3.
void mat16_rigidInv(const float m[16], float out[16]) {
    out[0] = m[0]; out[1] = m[4]; out[2] = m[8];   out[3] = 0.0f;
    out[4] = m[1]; out[5] = m[5]; out[6] = m[9];   out[7] = 0.0f;
    out[8] = m[2]; out[9] = m[6]; out[10] = m[10]; out[11] = 0.0f;
    const float tx = m[12], ty = m[13], tz = m[14];
    out[12] = -(tx * out[0] + ty * out[4] + tz * out[8]);
    out[13] = -(tx * out[1] + ty * out[5] + tz * out[9]);
    out[14] = -(tx * out[2] + ty * out[6] + tz * out[10]);
    out[15] = 1.0f;
}

// Builds GTA's world->clip for PROTO world space: inv(G) * P_gta, where G is GTA's
// camera already mapped into Prototype world (cameraOverrideTransform). Uses GTA's
// hfov/vfov (the render-view fields we write) and the engine near/far so the exported
// depth stays consistent with the published GuestPlanes.
bool buildGtaMaskVP(float out[16]) {
    float G[16];
    if (!bridge::hook::cameraOverrideTransform(G)) return false;
    float hf = 0, vf = 0, n = 0.3f, f = 7500.0f, asp = 1.6f;
    if (!bridge::hook::cameraProjectionParams(hf, vf, n, f, asp)) return false;
    const float wx = (hf > 1e-4f) ? (1.0f / std::tan(hf * 0.5f)) : 1.0f;
    const float hy = (vf > 1e-4f) ? (1.0f / std::tan(vf * 0.5f)) : 1.0f;
    const float a = f / (f - n);
    const float b = -(n * f) / (f - n);
    const float P[16] = {wx, 0, 0, 0, 0, hy, 0, 0, 0, 0, a, 1.0f, 0, 0, b, 0};
    float invG[16];
    mat16_rigidInv(G, invG);
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) s += invG[i * 4 + k] * P[k * 4 + j];
            out[i * 4 + j] = s;
        }
    }
    return true;
}

// Latest D3DTS_WORLD matrix (set by the render thread), used to correlate a draw
// with Mercer's tracked world position. Copied under a seqlock for safety.
std::atomic<std::uint32_t> g_worldSeq{0};
float g_worldTranslation[3] = {0.0f, 0.0f, 0.0f};
std::atomic<bool> g_worldValid{false};

std::atomic<std::uint32_t> g_drawPrimCalls{0};
std::atomic<std::uint32_t> g_drawIndexedCalls{0};
std::atomic<std::uint32_t> g_skippedDraws{0};
std::atomic<std::uint32_t> g_worldSets{0};

SetTransformFn g_origSetTransform = nullptr;
DrawPrimitiveFn g_origDrawPrimitive = nullptr;
DrawIndexedPrimitiveFn g_origDrawIndexedPrimitive = nullptr;

std::atomic<bool> g_started{false};
std::atomic<bool> g_hooked{false};
std::atomic<std::uint32_t> g_getViewportCalls{0};
std::atomic<std::uint32_t> g_presentCalls{0};
std::atomic<std::uint32_t> g_captured{0};
std::atomic<std::uint32_t> g_lastThreadId{0};
std::atomic<int> g_mode{kDiagOff};
GetViewportFn g_origGetViewport = nullptr;
SetRenderStateFn g_origSetRenderState = nullptr;
PresentFn g_origPresent = nullptr;
ResetFn g_origReset = nullptr;
// prototype_mattedump.txt "1": the 1 Hz human-readable matte/depth readback (synchronous GPU stall,
// d3d9_mercer.bmp + d3d9_mercer_depth.bmp in the game folder, 3 log lines). Off by default (a review, 11-29).
std::atomic<bool> g_matteDump{false};

// Mercer-matte extraction (mode kDiagMercerMatte): the live device and a dedicated
// colour render target (+ own depth-stencil) that receives ONLY the player's
// elements. The main render target stays Mercer-free. Created by HookedPresent (render thread).
IDirect3DDevice9* g_device = nullptr;
IDirect3DSurface9* g_maskRT = nullptr;
IDirect3DSurface9* g_colorRT = nullptr;  // mask-size downscale of the main frame (shaded colour)
IDirect3DSurface9* g_maskDS = nullptr;
IDirect3DTexture9* g_maskDepthTex = nullptr;  // sampleable depth (depth export)
IDirect3DSurface9* g_depthRT = nullptr;       // readable depth resolve target
D3DFORMAT g_depthFormat = D3DFMT_UNKNOWN;     // mask depth-texture format (INTZ/...)
D3DFORMAT g_depthRtFormat = D3DFMT_A8R8G8B8;  // resolve target format (R32F or ARGB8)
// Coverage bounding boxes (render thread only): matte (g_maskRT alpha/colour) and
// depth (< 1.0). Used to prove matte/depth come from the same frame + are aligned.
std::int32_t g_matteBBox[4] = {-1, -1, -1, -1};
std::int32_t g_depthBBox[4] = {-1, -1, -1, -1};
std::atomic<std::uint32_t> g_depthCovered{0};
std::atomic<std::uint32_t> g_depthOnlySkipped{0};  // shadow/z-prepass player batches not captured
std::atomic<bool> g_maskDirty{false};              // player drawn into the mask this frame
std::uint32_t g_maskW = 0;
std::uint32_t g_maskH = 0;
std::atomic<std::uint32_t> g_matteFrames{0};
std::atomic<std::uint32_t> g_mattePixels{0};
std::atomic<std::uint32_t> g_matteDrawBatches{0};
std::atomic<std::uint32_t> g_depthFrames{0};
std::atomic<float> g_depthMin{1.0f};
std::atomic<float> g_depthMax{0.0f};
std::atomic<std::uint32_t> g_exportFrames{0};

// Camera snapshot taken at the exact moment the player's elements are drawn into the
// mask, so the exported view/projection matches the frame that produced the matte
// (reading +0x90 at Present can instead catch a later pass's camera -> reprojection
// desync). Seqlock keeps the Present thread and the render thread coherent.
std::atomic<std::uint32_t> g_maskCamSeq{0};
std::atomic<bool> g_maskCamValid{false};
float g_maskCamW[16] = {};
float g_maskCamHfov = 0.0f;
float g_maskCamVfov = 0.0f;
float g_maskCamNear = 0.1f;
float g_maskCamFar = 1000.0f;
float g_maskCamAspect = 1.6f;
// His joints as they were when that camera was taken (ServerFrame.skeleton's numbers), published
// with the frame so the host poses the body in step with the camera it shows it from.
constexpr int kMaskSkelMax = 255;
std::int32_t g_maskSkel[kMaskSkelMax] = {};
int g_maskSkelCount = 0;

void captureMaskCamera() {
    float w[16];
    float hf = 0, vf = 0, n = 0.1f, f = 1000.0f, a = 1.6f;
    if (!bridge::hook::cameraWorldMatrix(w)) return;
    if (!bridge::hook::cameraProjectionParams(hf, vf, n, f, a)) return;
    // His joints at this same moment, not at the game tick: the frame is drawn more often than the
    // game ticks, and joints of the tick against the camera of the draw put the body forward and
    // back against the camera (the human: "running forward and having to be pulled back").
    static std::vector<std::int32_t> joints, ticked;
    bridge::hook::skeletonAtDraw(joints);
    {
        // For the log: how the hips move from draw to draw against the camera, and how far the
        // tick's joints are from these.
        static float lastHips[3] = {}, lastCam[3] = {};
        static bool have = false;
        static unsigned draws = 0, still = 0;
        static double hipsSteps = 0.0, camSteps = 0.0, apart = 0.0;
        static std::uint64_t saidMs = 0;
        if (joints.size() >= 3) {
            const float hips[3] = {joints[0] * 0.01f, joints[1] * 0.01f, joints[2] * 0.01f};
            if (have) {
                const float dh = std::sqrt((hips[0] - lastHips[0]) * (hips[0] - lastHips[0]) + (hips[1] - lastHips[1]) * (hips[1] - lastHips[1]) +
                                           (hips[2] - lastHips[2]) * (hips[2] - lastHips[2]));
                const float dc = std::sqrt((w[12] - lastCam[0]) * (w[12] - lastCam[0]) + (w[13] - lastCam[1]) * (w[13] - lastCam[1]) +
                                           (w[14] - lastCam[2]) * (w[14] - lastCam[2]));
                ++draws;
                hipsSteps += dh;
                camSteps += dc;
                if (dh < 0.001f && dc > 0.01f) ++still;
                bridge::hook::skeletonNow(ticked);
                if (ticked.size() >= 3) {
                    const float tx = ticked[0] * 0.01f - hips[0], ty = ticked[1] * 0.01f - hips[1], tz = ticked[2] * 0.01f - hips[2];
                    apart += std::sqrt(tx * tx + ty * ty + tz * tz);
                }
            }
            for (int k = 0; k < 3; ++k) { lastHips[k] = hips[k]; lastCam[k] = w[12 + k]; }
            have = true;
        } else {
            have = false;
        }
        if (draws > 0 && GetTickCount64() - saidMs >= 3000) {
            BR_LOG_INFO("[skel] at the draws: %u draws, his hips moved %.3f m a draw, the camera %.3f m; %u draws with the camera moving and "
                        "his hips not; the tick's hips %.3f m from the draw's",
                        draws, hipsSteps / draws, camSteps / draws, still, apart / draws);
            saidMs = GetTickCount64();
            draws = still = 0;
            hipsSteps = camSteps = apart = 0.0;
        }
    }
    const std::uint32_t s = g_maskCamSeq.load(std::memory_order_relaxed);
    g_maskCamSeq.store(s + 1, std::memory_order_relaxed);  // odd: writing
    std::memcpy(g_maskCamW, w, sizeof(g_maskCamW));
    g_maskCamHfov = hf; g_maskCamVfov = vf; g_maskCamNear = n;
    g_maskCamFar = f; g_maskCamAspect = a;
    g_maskSkelCount = joints.size() <= static_cast<std::size_t>(kMaskSkelMax) ? static_cast<int>(joints.size()) : 0;
    if (g_maskSkelCount > 0) std::memcpy(g_maskSkel, joints.data(), static_cast<std::size_t>(g_maskSkelCount) * 4u);
    g_maskCamValid.store(true, std::memory_order_relaxed);
    g_maskCamSeq.store(s + 2, std::memory_order_relaxed);  // even: done
}

bool snapshotMaskCamera(float w[16], float& hf, float& vf, float& n, float& f, float& a, std::int32_t* skel, int& skelCount) {
    if (!g_maskCamValid.load(std::memory_order_relaxed)) return false;
    const std::uint32_t s1 = g_maskCamSeq.load(std::memory_order_acquire);
    if (s1 & 1u) return false;  // write in progress
    float tw[16];
    std::memcpy(tw, g_maskCamW, sizeof(tw));
    const int skN = g_maskSkelCount;
    if (skN > 0) std::memcpy(skel, g_maskSkel, static_cast<std::size_t>(skN) * 4u);
    float thf = g_maskCamHfov, tvf = g_maskCamVfov, tn = g_maskCamNear,
          tf = g_maskCamFar, ta = g_maskCamAspect;
    if (g_maskCamSeq.load(std::memory_order_acquire) != s1) return false;  // torn
    skelCount = skN;
    std::memcpy(w, tw, sizeof(tw));
    hf = thf; vf = tvf; n = tn; f = tf; a = ta;
    return true;
}

std::uint64_t nowMs() { return GetTickCount64(); }

// Lazily creates/recreates the matte RT + depth at the given size. The depth is a
// sampleable depth TEXTURE so it can be resolved (GPU-side) into a readable colour
// The mask is a screen-space overlay sampled by normalized UV, so it can render and
// transport at reduced resolution. Readback/copy cost scales with pixels and the
// full-res (1920x1200) colour + R32F readback twice per publish was throttling
// Prototype from ~138 fps to ~18 fps. 2 = half res (1/4 the pixels).
constexpr std::uint32_t kMatteDownscale = 2;

// target for depth export. Falls back to a plain D24S8 depth-stencil (no export).
void resetMatteTargets(IDirect3DDevice9* device);  // below

// Every D3DPOOL_DEFAULT resource of the matte; g_maskW = 0 has the next Present make them again.
void releaseMatteTargets() {
    if (g_maskRT != nullptr) { g_maskRT->Release(); g_maskRT = nullptr; }
    if (g_colorRT != nullptr) { g_colorRT->Release(); g_colorRT = nullptr; }
    if (g_maskDS != nullptr) { g_maskDS->Release(); g_maskDS = nullptr; }
    if (g_maskDepthTex != nullptr) { g_maskDepthTex->Release(); g_maskDepthTex = nullptr; }
    if (g_depthRT != nullptr) { g_depthRT->Release(); g_depthRT = nullptr; }
    g_maskW = 0;
    g_maskH = 0;
}

// A size the targets could not be made at, and when to try it again (a review, 11-29: a failure was
// retried every Present). Cleared by a device Reset.
std::uint32_t g_matteFailW = 0, g_matteFailH = 0;
std::uint64_t g_matteRetryMs = 0;
constexpr std::uint64_t kMatteRetryMs = 5000;

bool ensureMatteTargets(std::uint32_t w, std::uint32_t h) {
    if (g_device == nullptr || w == 0 || h == 0) return false;
    if (g_maskRT != nullptr && g_maskW == w && g_maskH == h && g_maskDS != nullptr) return true;
    if (w == g_matteFailW && h == g_matteFailH && nowMs() < g_matteRetryMs) return false;
    releaseMatteTargets();

    HRESULT hrt = g_device->CreateRenderTarget(w, h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0,
                                               FALSE, &g_maskRT, nullptr);
    // Shaded-colour source: the main frame (Mercer left visible) downscaled on the GPU
    // to mask size. The player-only mask RT carries a WHITE coverage matte, so the real
    // colour has to come from the main frame; the mask still supplies the coverage/depth.
    g_device->CreateRenderTarget(w, h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0,
                                 FALSE, &g_colorRT, nullptr);

    // Prefer INTZ (depth sampleable as a texture, depth in .r), then D24S8-as-texture.
    const D3DFORMAT candidates[2] = {D3DFMT_INTZ, D3DFMT_D24S8};
    HRESULT hds = E_FAIL;
    for (D3DFORMAT fmt : candidates) {
        hds = g_device->CreateTexture(w, h, 1, D3DUSAGE_DEPTHSTENCIL, fmt, D3DPOOL_DEFAULT,
                                      &g_maskDepthTex, nullptr);
        if (SUCCEEDED(hds) && g_maskDepthTex != nullptr) {
            g_depthFormat = fmt;
            hds = g_maskDepthTex->GetSurfaceLevel(0, &g_maskDS);
            if (SUCCEEDED(hds) && g_maskDS != nullptr) break;
            g_maskDepthTex->Release();
            g_maskDepthTex = nullptr;
        }
    }
    if (g_maskDS == nullptr) {
        // No depth texture: plain depth-stencil (matte colour still works).
        hds = g_device->CreateDepthStencilSurface(w, h, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0,
                                                  TRUE, &g_maskDS, nullptr);
        g_depthFormat = D3DFMT_UNKNOWN;
    }
    // Resolve target for the depth: prefer full-precision D3DFMT_R32F (verified with
    // IDirect3D9::CheckDeviceFormat before creating), else fall back to A8R8G8B8
    // (depth quantised to 8 bits - the previous limitation).
    g_depthRtFormat = D3DFMT_A8R8G8B8;
    if (SUCCEEDED(hrt) && g_maskRT != nullptr && g_maskDepthTex != nullptr) {
        IDirect3D9* d3d = nullptr;
        D3DDEVICE_CREATION_PARAMETERS cp{};
        D3DDISPLAYMODE dm{};
        g_device->GetCreationParameters(&cp);
        if (SUCCEEDED(g_device->GetDirect3D(&d3d)) && d3d != nullptr) {
            if (SUCCEEDED(d3d->GetAdapterDisplayMode(cp.AdapterOrdinal, &dm))) {
                const HRESULT chk = d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType,
                                                           dm.Format, D3DUSAGE_RENDERTARGET,
                                                           D3DRTYPE_SURFACE, D3DFMT_R32F);
                if (SUCCEEDED(chk)) {
                    g_depthRtFormat = D3DFMT_R32F;
                    BR_LOG_INFO("d3d9: R32F render target SUPPORTED (CheckDeviceFormat ok)");
                } else {
                    BR_LOG_WARN("d3d9: R32F render target unsupported (hr=0x%08X); depth will "
                                "quantise to 8-bit A8R8G8B8",
                                static_cast<unsigned>(chk));
                }
            }
            d3d->Release();
        }
        HRESULT hdepthRt = g_device->CreateRenderTarget(w, h, g_depthRtFormat, D3DMULTISAMPLE_NONE,
                                                        0, FALSE, &g_depthRT, nullptr);
        if (FAILED(hdepthRt) && g_depthRtFormat == D3DFMT_R32F) {
            BR_LOG_WARN("d3d9: R32F CreateRenderTarget failed (hr=0x%08X); falling back to ARGB8",
                        static_cast<unsigned>(hdepthRt));
            g_depthRtFormat = D3DFMT_A8R8G8B8;
            g_device->CreateRenderTarget(w, h, g_depthRtFormat, D3DMULTISAMPLE_NONE, 0, FALSE,
                                         &g_depthRT, nullptr);
        }
    }

    if (FAILED(hrt) || g_maskRT == nullptr || FAILED(hds) || g_maskDS == nullptr) {
        BR_LOG_WARN("d3d9: matte target creation failed (rt=0x%08X ds=0x%08X) %ux%u; next try in %llu ms",
                    static_cast<unsigned>(hrt), static_cast<unsigned>(hds), w, h,
                    static_cast<unsigned long long>(kMatteRetryMs));
        // All of them, not just two (a review, 11-29), and not again at this size for a while.
        releaseMatteTargets();
        g_matteFailW = w;
        g_matteFailH = h;
        g_matteRetryMs = nowMs() + kMatteRetryMs;
        return false;
    }
    g_matteFailW = g_matteFailH = 0;
    g_maskW = w;
    g_maskH = h;
    // Fresh DEFAULT-pool targets hold garbage: clear them before the first draw goes in (a review, 11-29).
    resetMatteTargets(g_device);
    // The publish paths need the readable depth: without it nothing reaches GTA (a review, 11-29).
    static bool s_noDepthSaid = false;
    if (g_depthRT == nullptr && !s_noDepthSaid) {
        s_noDepthSaid = true;
        BR_LOG_WARN("d3d9: no readable depth target (depth texture fmt=0x%08X tex=%d): the matte is drawn but "
                    "frame export to GTA is OFF",
                    static_cast<unsigned>(g_depthFormat), g_maskDepthTex != nullptr ? 1 : 0);
    }
    BR_LOG_INFO("d3d9: matte targets %ux%u (ARGB + depth fmt=0x%08X tex=%d depthRT=%d "
                "depthRtFmt=0x%08X)",
                w, h, static_cast<unsigned>(g_depthFormat),
                g_maskDepthTex != nullptr ? 1 : 0, g_depthRT != nullptr ? 1 : 0,
                static_cast<unsigned>(g_depthRtFormat));
    return true;
}

HRESULT STDMETHODCALLTYPE HookedGetViewport(IDirect3DDevice9* device, D3DVIEWPORT9* viewport) {
    g_getViewportCalls.fetch_add(1, std::memory_order_relaxed);
    g_lastThreadId.store(static_cast<std::uint32_t>(GetCurrentThreadId()),
                         std::memory_order_relaxed);
    if (g_origGetViewport != nullptr) return g_origGetViewport(device, viewport);
    return D3D_OK;
}

// --- Draw lab (prototype_drawlab.txt) ---------------------------------------------------------
// Which of Prototype's draws are the world, and which are Mercer's effects and the HUD? Every
// device draw gets a class: the engine site that asked for it, and two render states.
//   site   0 another module (ours, overlays)   1 mesh batch (0x10621060: depth and
//          shadow passes, and the pass the Mercer mask is taken from)   2 / 17 the single
//          mesh draw (dxContext 0x10623420) inside / outside a mesh batch - 17 is every
//          shaded mesh: Mercer's body, the sky, the far city   3 0x106ED640 (particles)
//          4, 5 scaleformp3d::FlashRenderer (the HUD)   6 another prim-stream caller
//          7 another engine site   8..16 prim-stream submits (0x106F3630) by caller,
//          kLabSubmitSites   18.. submit callers met at run time
//   state  bit 0 = depth test on, bit 1 = alpha blending on
// The file switches the lab on and says what to leave out, read live:
//   on            count only; a table goes to the log every 5 s
//   s10           leave out every draw of site 10        c10.3   only site 10 in state 3
//   mesh40        drop mesh-batch elements further than 40 m from Mercer (mesh0: all but him)
//   clear202020   every full depth clear also clears the colour target to this colour
//   x3            site 3 is not one of Mercer's effects (see "Extras" below)
//   w0 / w1 / w2  which single-mesh draws are the world: none / those whose world matrix is
//                 far from Mercer (default) / those, and any after a non-rigid upload to c0
//   dump1         (any new number) one frame's single-mesh and HUD draws with their state
constexpr int kLabSites = 32;
constexpr int kLabClasses = kLabSites * 4;
constexpr int kLabFirstSubmitSite = 8;
constexpr std::uint32_t kLabSubmitSites[] = {0x107ACC90u, 0x1076EDFDu, 0x10B89733u, 0x108BED1Fu, 0x105A0700u,
                                             0x108FD68Fu, 0x108FD5A8u, 0x102D1464u, 0x102D840Fu};
constexpr int kLabKnownSubmitSites = static_cast<int>(sizeof(kLabSubmitSites) / sizeof(kLabSubmitSites[0]));
const char* const kLabSiteNames[kLabSites] = {
    "other module", "mesh batch", "mesh in batch", "0x106ED640", "Flash slot 26", "Flash slot 18",
    "prim stream ?", "engine ?", "0x107AC550", "ProtoZPass", "BillboardGroup", "MotionTrail",
    "0x105A0330", "0x108FD2E0 b", "0x108FD2E0 a", "0x102D0D10", "0x102D8170", "single mesh"};
constexpr int kSiteBatchElement = 2;
constexpr int kSiteParticles = 3;
constexpr int kSiteLoose = 17;
// What the mesh batch that is being drawn right now holds (render thread).
enum BatchKind { kBatchNone = 0, kBatchPlayer = 1, kBatchNear = 2, kBatchUnsorted = 3 };
int g_batchKind = kBatchNone;
std::atomic<bool> g_labOn{false};
std::atomic<std::uint32_t> g_labSkip[kLabClasses / 32];  // one bit per class
std::atomic<float> g_labMeshReach{-1.0f};                // below 0 = keep every element
std::atomic<std::uint32_t> g_labClear{0xFFFFFFFFu};      // 0xFFFFFFFF = leave clears alone
// Everything below is touched by the render thread only.
struct LabClass {
    std::uint32_t draws, prims, skipped, mirrored, firstOrd, lastOrd;
    std::uint16_t rtW, rtH;
};
LabClass g_labStats[kLabClasses] = {};
std::uint32_t g_labDynSites[kLabSites] = {};  // callers of the sites learned at run time
std::uint32_t g_labOrdinal = 0;               // draws so far in this frame
std::uint32_t g_labFrames = 0;
std::uint32_t g_labMeshKept = 0, g_labMeshDropped = 0;
std::uint32_t g_labEngineBase = 0;
bool g_labZ = true, g_labBlend = false;       // shadow of ZENABLE / ALPHABLENDENABLE
std::uint16_t g_labRtW = 0, g_labRtH = 0;     // render target 0
struct LabClearSeen {
    DWORD flags;
    D3DCOLOR color;
    std::uint16_t rtW, rtH;
    std::uint32_t count;
};
LabClearSeen g_labClears[8] = {};

int labSubmitSite(std::uint32_t caller) {
    for (int i = 0; i < kLabKnownSubmitSites; ++i) {
        if (kLabSubmitSites[i] == caller) return kLabFirstSubmitSite + i;
    }
    for (int i = kSiteLoose + 1; i < kLabSites; ++i) {
        if (g_labDynSites[i] == caller) return i;
        if (g_labDynSites[i] == 0) {
            g_labDynSites[i] = caller;
            BR_LOG_INFO("[lab] site %d = prim-stream submit from 0x%08X", i, caller);
            return i;
        }
    }
    return 6;
}

// The engine site that issued the draw returning to `ra` (the list is above).
int drawSite(std::uint32_t ra) {
    if (g_labEngineBase == 0) {
        g_labEngineBase = static_cast<std::uint32_t>(
            reinterpret_cast<std::uintptr_t>(GetModuleHandleA("prototypeenginef.dll")));
    }
    const std::uint32_t rebase = 0x10000000u - g_labEngineBase;
    const std::uint32_t a = ra + rebase;
    if (a < 0x10001000u || a >= 0x11000000u) return 0;
    if (a == 0x106213C6u) return 1;
    if (a == 0x10623573u) return g_batchKind != kBatchNone ? kSiteBatchElement : kSiteLoose;
    if (a == 0x1061FCA9u || a == 0x1061FCFEu) {  // inside drawPrimStream
        const std::uint32_t from = g_labPsCaller + rebase;
        if (from == 0x106ED8C2u) return 3;
        if (from == 0x1095FEC1u) return 4;
        if (from == 0x1095FA65u) return 5;
        if (from == 0x106F3690u) return labSubmitSite(g_lab3630Caller + rebase);
        return 6;
    }
    return 7;
}

// Counts one draw of `site`. True = the lab file says to leave it out.
bool labCount(int site, std::uint32_t prims) {
    const int c = site * 4 + (g_labZ ? 1 : 0) + (g_labBlend ? 2 : 0);
    LabClass& st = g_labStats[c];
    const std::uint32_t ord = g_labOrdinal++;
    if (st.draws + st.skipped == 0 || ord < st.firstOrd) st.firstOrd = ord;
    if (ord > st.lastOrd) st.lastOrd = ord;
    st.rtW = g_labRtW;
    st.rtH = g_labRtH;
    if (site != 0 && ((g_labSkip[c >> 5].load(std::memory_order_relaxed) >> (c & 31)) & 1u) != 0) {
        ++st.skipped;
        return true;
    }
    ++st.draws;
    st.prims += prims;
    return false;
}

// Frame boundary: every 5 s the table of the classes that drew anything.
void labEndFrame() {
    g_labOrdinal = 0;
    ++g_labFrames;
    static std::uint64_t last = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - last < 5000) return;
    last = now;
    const float n = static_cast<float>(g_labFrames);
    BR_LOG_INFO("[lab] %u frames | mesh elements per frame: %.1f kept, %.1f dropped | skip %08X %08X %08X %08X",
                g_labFrames, g_labMeshKept / n, g_labMeshDropped / n, g_labSkip[0].load(), g_labSkip[1].load(),
                g_labSkip[2].load(), g_labSkip[3].load());
    for (int c = 0; c < kLabClasses; ++c) {
        const LabClass& st = g_labStats[c];
        if (st.draws + st.skipped == 0) continue;
        const char* name = kLabSiteNames[c / 4] != nullptr ? kLabSiteNames[c / 4] : "submit (new)";
        BR_LOG_INFO("[lab] %2d.%d %-16s z%d blend%d: %7.1f draws %9.1f prims %6.1f left out %5.1f mirrored per frame | "
                    "order %u-%u | target %ux%u",
                    c / 4, c % 4, name, c & 1, (c >> 1) & 1, st.draws / n, st.prims / n, st.skipped / n,
                    st.mirrored / n, st.firstOrd, st.lastOrd, st.rtW, st.rtH);
    }
    for (const LabClearSeen& cl : g_labClears) {
        if (cl.count == 0) continue;
        BR_LOG_INFO("[lab] clear flags=%X colour=%08X target %ux%u: %.1f per frame", static_cast<unsigned>(cl.flags),
                    static_cast<unsigned>(cl.color), cl.rtW, cl.rtH, cl.count / n);
    }
    std::memset(g_labStats, 0, sizeof(g_labStats));
    std::memset(g_labClears, 0, sizeof(g_labClears));
    g_labFrames = 0;
    g_labMeshKept = g_labMeshDropped = 0;
}

HRESULT STDMETHODCALLTYPE HookedSetRenderTarget(IDirect3DDevice9* device, DWORD index, IDirect3DSurface9* target) {
    if (index == 0 && target != nullptr) {
        D3DSURFACE_DESC d{};
        if (SUCCEEDED(target->GetDesc(&d))) {
            g_labRtW = static_cast<std::uint16_t>(d.Width);
            g_labRtH = static_cast<std::uint16_t>(d.Height);
        }
    }
    if (g_origSetRenderTarget != nullptr) return g_origSetRenderTarget(device, index, target);
    return D3D_OK;
}

// --- Extras: Mercer's effects and the HUD (prototype_matte_extras.txt, on unless "0") ----------
// The exported frame carries more than Mercer: what his powers throw up and Prototype's HUD.
// Seen with the draw lab in the real game: the sky is a mesh-batch element far from him, the
// far city is drawn by 0x106234C0 outside the mesh batch, and with both left out and the
// scene cleared to black Prototype's frame is Mercer, his effects and the HUD over black.
// So, while Mercer is being drawn in matte mode:
//   * the world is left out of Prototype's own frame: mesh-batch elements further than
//     kWorldReach from him (that pass lays down the depth the shaded pass tests against, so
//     the sky goes with it), single-mesh draws whose world matrix is further than that from
//     him (the far city; his own body is drawn by the same function with his matrix), and
//     the scene clear is black;
//   * the draws that are effects or HUD are issued a second time into the mask target with
//     the blend "destination * (what this draw lets through)". Effects go to the blue channel,
//     the HUD to the green one; both start at 255 (resetMatteTargets). A pixel's blue x green
//     is then exactly how much of the background shows through, which is the alpha that a
//     colour key against the background cannot know (black smoke over black);
//   * composeAndPublish turns colour + that alpha into the frame's extras;
//   * particles of the world are left out as well (the chunk test further down): the city's
//     smoke columns go through the same particle pass as his dust.
// Additive draws (destination factor ONE) let everything through; the colour key finds them.
// Sum of the three axis distances, metres. Was 40: seen 11-28 (both windows recorded during the critical-mass
// Groundspike) - Prototype drew the whole ring, GTA got only the spikes in line with him; a batched spike 25 m
// off on both axes sums to 50 and was left out as world. The void has no world of its own this near.
constexpr float kWorldReach = 40.0f;   // back from 100 (11-28): at 100 Prototype's sky dome counted as near him and was exported over GTA's sky
constexpr std::uint32_t kFxSitesDefault = 0xFFFDFC08u;  // sites 3, 10..16 and 18.. are effects
constexpr std::uint32_t kPlayerSeenMs = 1500;   // 12-02: was 1000; the disguise morph leaves gaps of up to ~970 ms
std::atomic<bool> g_hideWorld{false};                // matte mode with extras on
std::atomic<bool> g_bodyHidden{false};               // the host draws him: his elements are left out
std::atomic<std::uint32_t> g_xDisguiseBody{0};      // single meshes of his own body left out in a disguise
std::atomic<bool> g_menuShown{false};                // Prototype's pause menu is open: the whole picture goes out
std::atomic<std::uint32_t> g_fxSites{kFxSitesDefault};
std::atomic<std::uint32_t> g_xWorldDraws{0}, g_xMeshDropped{0}, g_xMirrored{0};
// Render thread only.
bool g_hideNow = false;                 // g_hideWorld and Mercer drawn in the last kPlayerSeenMs
bool g_mirrorTouched = false;           // the mask target got extras since it was last cleared
std::uint64_t g_lastPlayerBatchMs = 0;  // when Mercer was last drawn into the mask
Vec3 g_lastBodyAt{};                    // where one of his elements was last matched (render thread)
std::uint64_t g_lastBodySeenMs = 0;
std::atomic<std::uint32_t> g_bodyMatchedAlt{0};
std::atomic<std::uint32_t> g_gapFramesSent{0};
std::atomic<std::uint64_t> g_bodyDrawnMsShared{0};   // g_lastPlayerBatchMs for other threads (bodyDrawnMs)    // frames sent without his body in a short gap (kBodyGapSendMs)   // elements matched by his object or his last place, not the camera's point

bool fullSizeTarget() {
    return g_maskW != 0 && g_labRtW / kMatteDownscale == g_maskW && g_labRtH / kMatteDownscale == g_maskH;
}

// Binds the mask target (and its depth) in place of the frame's; the destructor puts the
// frame's target, depth, viewport and scissor back.
struct MaskTargetScope {
    IDirect3DDevice9* device;
    IDirect3DSurface9* rt0 = nullptr;
    IDirect3DSurface9* ds0 = nullptr;
    D3DVIEWPORT9 vp{};
    RECT scissor{};
    explicit MaskTargetScope(IDirect3DDevice9* d) : device(d) {
        device->GetRenderTarget(0, &rt0);
        device->GetDepthStencilSurface(&ds0);
        device->GetViewport(&vp);
        device->GetScissorRect(&scissor);
        device->SetRenderTarget(0, g_maskRT);
        device->SetDepthStencilSurface(g_maskDS);
        D3DVIEWPORT9 v = vp;
        v.X /= kMatteDownscale;
        v.Y /= kMatteDownscale;
        v.Width = v.Width / kMatteDownscale > 0 ? v.Width / kMatteDownscale : 1;
        v.Height = v.Height / kMatteDownscale > 0 ? v.Height / kMatteDownscale : 1;
        device->SetViewport(&v);
        const LONG k = static_cast<LONG>(kMatteDownscale);
        const RECT r = {scissor.left / k, scissor.top / k, scissor.right / k, scissor.bottom / k};
        device->SetScissorRect(&r);
    }
    ~MaskTargetScope() {
        device->SetRenderTarget(0, rt0);
        device->SetDepthStencilSurface(ds0);
        device->SetViewport(&vp);
        device->SetScissorRect(&scissor);
        if (rt0 != nullptr) rt0->Release();
        if (ds0 != nullptr) ds0->Release();
    }
    MaskTargetScope(const MaskTargetScope&) = delete;
    MaskTargetScope& operator=(const MaskTargetScope&) = delete;
};

// A single mesh of his that is kept (the whipfist's cord is a chain of them) is in nobody's
// mask: it is mirrored like an effect so that it has coverage - a dark whip over black cannot
// be keyed. Render thread.
bool g_ownMesh = false;
std::atomic<std::uint32_t> g_xOwnMeshes{0};

// The vertex format of the draw being issued: a number for it (the same in every run) and
// whether it is a skinned one (blend indices / weights; none seen in this game).
bool declTraits(IDirect3DDevice9* device, std::uint32_t* signature) {
    IDirect3DVertexDeclaration9* decl = nullptr;
    if (signature != nullptr) *signature = 0;
    if (FAILED(device->GetVertexDeclaration(&decl)) || decl == nullptr) return false;
    static IDirect3DVertexDeclaration9* s_seen[64];
    static bool s_skinned[64];
    static std::uint32_t s_sig[64];
    static int s_count = 0;
    bool known = false, skinned = false;
    std::uint32_t sig = 2166136261u;
    for (int k = 0; k < s_count; ++k) {
        if (s_seen[k] == decl) {
            known = true;
            skinned = s_skinned[k];
            sig = s_sig[k];
            break;
        }
    }
    if (!known) {
        D3DVERTEXELEMENT9 el[MAXD3DDECLLENGTH + 1];
        UINT n = 0;
        if (SUCCEEDED(decl->GetDeclaration(el, &n))) {
            for (UINT k = 0; k < n && k < MAXD3DDECLLENGTH; ++k) {
                if (el[k].Stream == 0xFF) break;
                if (el[k].Usage == D3DDECLUSAGE_BLENDINDICES || el[k].Usage == D3DDECLUSAGE_BLENDWEIGHT) skinned = true;
                const std::uint8_t bytes[6] = {static_cast<std::uint8_t>(el[k].Stream), static_cast<std::uint8_t>(el[k].Offset),
                                               static_cast<std::uint8_t>(el[k].Offset >> 8), el[k].Type, el[k].Usage,
                                               el[k].UsageIndex};
                for (const std::uint8_t b : bytes) sig = (sig ^ b) * 16777619u;
            }
        }
        if (s_count < 64) {
            s_seen[s_count] = decl;
            s_skinned[s_count] = skinned;
            s_sig[s_count] = sig;
            ++s_count;
        }
    }
    decl->Release();
    if (signature != nullptr) *signature = sig;
    return skinned;
}

// Where the last rigid world matrix uploaded to c0 or c4 puts things (the two registers Mercer's
// own matrix has been seen in). This was the test for single meshes until the whipfist's cord:
// its segments are drawn with no world matrix uploaded at all, so they were judged by the mesh
// before them (seen in the real game). Kept as lab rule 1 / 2 and for the dump.
// Lab: 0 nothing is world; 3 a single mesh is world when its own matrix puts it far from Mercer;
// 1 the same judged by the last rigid matrix uploaded to c0 / c4; 2 as 1, and "no matrix" too.
std::atomic<int> g_worldRule{3};
bool g_worldNear = true;
float g_worldT[3] = {0.0f, 0.0f, 0.0f};
std::uint32_t g_worldReg = 0;
std::uint32_t g_worldUploads = 0;  // rigid uploads seen, for the dump

void noteWorldUpload(std::uint32_t reg, const float* m) {
    const bool rigid = std::fabs(m[15] - 1.0f) < 0.01f && std::fabs(m[3]) + std::fabs(m[7]) + std::fabs(m[11]) < 0.01f;
    if (!rigid) {
        if (reg == 0 && g_worldRule.load(std::memory_order_relaxed) == 2) g_worldNear = false;
        return;
    }
    Vec3 p{};
    if (!bridge::hook::playerPosition(p)) return;
    g_worldT[0] = m[12];
    g_worldT[1] = m[13];
    g_worldT[2] = m[14];
    g_worldReg = reg;
    ++g_worldUploads;
    g_worldNear = std::fabs(m[12] - p.x) + std::fabs(m[13] - p.y) + std::fabs(m[14] - p.z) < kWorldReach;
}

// The single mesh being drawn. 0x10623420 (the function site 17 draws from) starts by handing
// the mesh's own world matrix (mesh + 0x2C, row-major, translation in the fourth row) to
// 0x10615770. That call (0x1062342E) comes here first, so the draw knows its mesh. Seen in the
// real game: the city's pieces have the identity there (their vertices are already in the
// world, 600 m and more from Mercer in the void), the whipfist's segments (916 triangles, half
// a metre across, 27 to 56 draws a frame) have a matrix that puts each one on the cord.
constexpr std::uintptr_t kLooseWorldCall = 0x1062342Eu;  // E8 rel32
constexpr std::uintptr_t kLooseWorldCallee = 0x10615770u;
void* g_looseWorldOrig = nullptr;
const float* g_looseMatrix = nullptr;  // render thread: mesh + 0x2C of the mesh being drawn

__declspec(naked) void HookedLooseWorld() {
    __asm {
        mov eax, dword ptr [esp + 4]
        mov dword ptr [g_looseMatrix], eax
        jmp dword ptr [g_looseWorldOrig]
    }
}

// Plain data only: a bad pointer faults and is caught here. Byte by byte through a volatile pointer,
// not memcpy, so a fault's PC is in this function and the crash reporter can skip it by range (a review,
// 11-29; as recon's safeCopy).
bool readBytesAt(const void* from, void* to, std::size_t bytes) {
    __try {
        const volatile std::uint8_t* src = static_cast<const volatile std::uint8_t*>(from);
        std::uint8_t* dst = static_cast<std::uint8_t*>(to);
        for (std::size_t i = 0; i < bytes; ++i) dst[i] = src[i];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Sends one `call rel32` of the engine through `hook`, if it is the call this build has.
bool redirectCall(std::uintptr_t base, std::uintptr_t callAt, std::uintptr_t calleeAt, void* hook, void** original) {
    std::uint8_t* call = reinterpret_cast<std::uint8_t*>(base + (callAt - 0x10000000u));
    const std::uintptr_t callee = base + (calleeAt - 0x10000000u);
    if (call[0] != 0xE8u) return false;
    std::int32_t rel = 0;
    std::memcpy(&rel, call + 1, 4);
    if (reinterpret_cast<std::uintptr_t>(call) + 5 + rel != callee) return false;
    *original = reinterpret_cast<void*>(callee);
    DWORD old = 0;
    if (!VirtualProtect(call + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    rel = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(hook) - (reinterpret_cast<std::uintptr_t>(call) + 5));
    std::memcpy(call + 1, &rel, 4);
    VirtualProtect(call + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    return true;
}

// Where a single mesh's vertices are, read from its vertex buffer: for the meshes whose own
// matrix says nothing (identity, the vertices already in the world). Kept per buffer range and
// read again every 30 frames, or every time once two readings differed (`moving`: the game
// rewrites those vertices). Lab only (`keepbox<reach>`, `dumpfar<n>`).
struct DrawRange {
    INT base;
    UINT count;
};
DrawRange g_drawRange{0, 0};  // render thread: the indexed draw being issued
struct MeshBounds {
    IDirect3DVertexBuffer9* vb;
    std::uint32_t first, count, frame;
    float c[3], r;
    bool valid, moving;
};
MeshBounds g_bounds[1024];
std::uint32_t g_boundsFrame = 1;
std::atomic<float> g_keepBox{0.0f};
constexpr float kBoxMaxRadius = 40.0f;  // larger than this is a piece of the world

// The position element of the vertex format in use: its offset and D3DDECLTYPE; false = none in stream 0.
bool positionElement(IDirect3DDevice9* device, std::uint32_t* offset, std::uint32_t* type) {
    IDirect3DVertexDeclaration9* decl = nullptr;
    if (FAILED(device->GetVertexDeclaration(&decl)) || decl == nullptr) return false;
    static IDirect3DVertexDeclaration9* s_seen[64];
    static std::uint16_t s_offset[64];
    static std::uint8_t s_type[64];  // 0xFF = none
    static int s_count = 0;
    int at = -1;
    for (int k = 0; k < s_count; ++k) {
        if (s_seen[k] == decl) at = k;
    }
    std::uint16_t off = 0;
    std::uint8_t ty = 0xFF;
    if (at >= 0) {
        off = s_offset[at];
        ty = s_type[at];
    } else {
        D3DVERTEXELEMENT9 el[MAXD3DDECLLENGTH + 1];
        UINT n = 0;
        if (SUCCEEDED(decl->GetDeclaration(el, &n))) {
            for (UINT k = 0; k < n && k < MAXD3DDECLLENGTH; ++k) {
                if (el[k].Stream == 0xFF) break;
                if (el[k].Stream == 0 && el[k].Usage == D3DDECLUSAGE_POSITION && el[k].UsageIndex == 0) {
                    off = el[k].Offset;
                    ty = el[k].Type;
                    break;
                }
            }
        }
        if (s_count < 64) {
            s_seen[s_count] = decl;
            s_offset[s_count] = off;
            s_type[s_count] = ty;
            ++s_count;
        }
    }
    decl->Release();
    *offset = off;
    *type = ty;
    return ty != 0xFF;
}

float halfToFloat(std::uint16_t h) {
    const std::uint32_t sign = (h & 0x8000u) << 16, exp = (h >> 10) & 0x1Fu, man = h & 0x3FFu;
    std::uint32_t bits = sign;
    if (exp == 0) {
        if (man == 0) return sign != 0 ? -0.0f : 0.0f;
        return (sign != 0 ? -1.0f : 1.0f) * static_cast<float>(man) * (1.0f / 16777216.0f);  // 2^-24
    }
    bits |= ((exp == 31 ? 255u : exp + 112u) << 23) | (man << 13);
    float f = 0.0f;
    std::memcpy(&f, &bits, 4);
    return f;
}

// Plain data only (the locked bytes): centre and radius of up to 4096 evenly spread vertices.
bool boundsOfVertices(const std::uint8_t* v, std::uint32_t count, std::uint32_t stride, std::uint32_t type, float* c,
                      float* r) {
    __try {
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        const std::uint32_t step = count > 4096 ? count / 4096 : 1;
        for (std::uint32_t i = 0; i < count; i += step) {
            float p[3];
            if (type == D3DDECLTYPE_FLOAT16_4) {
                std::uint16_t h[3];
                std::memcpy(h, v + i * stride, 6);
                for (int k = 0; k < 3; ++k) p[k] = halfToFloat(h[k]);
            } else {
                std::memcpy(p, v + i * stride, 12);
            }
            for (int k = 0; k < 3; ++k) {
                if (p[k] < lo[k]) lo[k] = p[k];
                if (p[k] > hi[k]) hi[k] = p[k];
            }
        }
        float d2 = 0.0f;
        for (int k = 0; k < 3; ++k) {
            c[k] = 0.5f * (lo[k] + hi[k]);
            d2 += (hi[k] - lo[k]) * (hi[k] - lo[k]);
        }
        *r = 0.5f * std::sqrt(d2);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The bounds of the vertices the indexed draw being issued uses, in the mesh's own space;
// nullptr = not known (no float position, the buffer cannot be read).
const MeshBounds* meshBounds(IDirect3DDevice9* device, bool fresh) {
    if (g_drawRange.count == 0) return nullptr;
    std::uint32_t posOffset = 0, posType = 0;
    if (!positionElement(device, &posOffset, &posType)) return nullptr;
    if (posType != D3DDECLTYPE_FLOAT3 && posType != D3DDECLTYPE_FLOAT4 && posType != D3DDECLTYPE_FLOAT16_4) return nullptr;
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT offset = 0, stride = 0;
    if (FAILED(device->GetStreamSource(0, &vb, &offset, &stride)) || vb == nullptr) return nullptr;
    const std::uint32_t first = offset + static_cast<std::uint32_t>(g_drawRange.base) * stride;
    std::uint32_t slot = ((static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(vb)) >> 4) ^ (first * 2654435761u)) & 1023u;
    MeshBounds* b = nullptr;
    for (int k = 0; k < 8 && b == nullptr; ++k) {
        MeshBounds& c = g_bounds[(slot + k) & 1023u];
        if (c.vb == vb && c.first == first && c.count == g_drawRange.count) b = &c;
    }
    const bool known = b != nullptr;
    if (!known) {
        for (int k = 0; k < 8 && b == nullptr; ++k) {
            if (g_bounds[(slot + k) & 1023u].vb == nullptr) b = &g_bounds[(slot + k) & 1023u];
        }
        if (b == nullptr) b = &g_bounds[slot];
        *b = MeshBounds{vb, first, g_drawRange.count, 0, {0.0f, 0.0f, 0.0f}, 0.0f, false, false};
    }
    if (!known || fresh || b->moving || g_boundsFrame - b->frame >= 30) {
        float c[3] = {0.0f, 0.0f, 0.0f}, r = 0.0f;
        void* bytes = nullptr;
        bool ok = false;
        if (stride >= posOffset + 12 &&
            SUCCEEDED(vb->Lock(first, g_drawRange.count * stride, &bytes, D3DLOCK_READONLY)) && bytes != nullptr) {
            ok = boundsOfVertices(static_cast<const std::uint8_t*>(bytes) + posOffset, g_drawRange.count, stride, posType, c, &r);
            vb->Unlock();
        }
        if (ok && b->valid &&
            std::fabs(c[0] - b->c[0]) + std::fabs(c[1] - b->c[1]) + std::fabs(c[2] - b->c[2]) + std::fabs(r - b->r) > 0.01f) {
            b->moving = true;
        }
        b->valid = ok;
        b->frame = g_boundsFrame;
        if (ok) {
            b->c[0] = c[0];
            b->c[1] = c[1];
            b->c[2] = c[2];
            b->r = r;
        }
    }
    vb->Release();
    return b->valid ? b : nullptr;
}

// Is the mesh with this matrix placed near Mercer? The whipfist reaches 30 m.
constexpr float kLooseReach = 60.0f;
bool looseMeshNear(const float* m, const Vec3& p) {
    const float d[3] = {m[12] - p.x, m[13] - p.y, m[14] - p.z};
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < kLooseReach * kLooseReach;
}

// A mesh's bounds put in the world by its matrix (row vectors: v' = v * M).
void boundsInWorld(const MeshBounds& b, const float* m, float* c, float* r) {
    float scale = 0.0f;
    for (int k = 0; k < 3; ++k) {
        c[k] = b.c[0] * m[k] + b.c[1] * m[4 + k] + b.c[2] * m[8 + k] + m[12 + k];
        const float row = std::sqrt(m[k * 4] * m[k * 4] + m[k * 4 + 1] * m[k * 4 + 1] + m[k * 4 + 2] * m[k * 4 + 2]);
        if (row > scale) scale = row;
    }
    *r = b.r * scale;
}

// Particles. The particle pass (the function around 0x106ED640) draws its records in chunks:
// each chunk is copied from the pool ([0x1127EDE0]: records of 0xD4 bytes, the quad's centre
// at +0xC0; the order is the word list whose address is at pool + 0xD2E60) into vertex streams
// and drawn by one drawPrimStream (site 3). Right before the copy it calls 0x10611F30 with the
// chunk's count in ESI and its first place in the list in EBP. That call comes here first, so
// every chunk is known to have something near Mercer or not before it is drawn. Seen in the
// real game: with the world left out, Manhattan's smoke columns (900 m away, 500 m below the
// void floor) still showed as small wisps "coming from the ground".
std::atomic<std::uint32_t> g_xOpaqueMirrored{0};   // opaque near draws mirrored by the catch-all rule (mirrorExtras)
// Sites the catch-all rule may mirror (bit per site). Seen 11-28: with every site, the whole frame came out
// covered (some full-screen opaque depth-writing pass). prototype_drawlab.txt `m<site>` sets bits (lab).
constexpr std::uint32_t kCatchAllDefault = (1u << 1) | (1u << 17);   // mesh batch, single mesh: not the full-screen passes (9 ProtoZPass)
std::atomic<std::uint32_t> g_catchAllSites{kCatchAllDefault};
std::atomic<std::uint32_t> g_xStandInDropped{0};   // meshes and particle chunks left out at his car stand-ins
constexpr std::uintptr_t kParticlePoolGlobal = 0x1127EDE0u;
constexpr std::uintptr_t kParticleChunkCall = 0x106ED645u;    // E8 rel32
constexpr std::uintptr_t kParticleChunkCallee = 0x10611F30u;
constexpr std::uint32_t kParticleRecord = 0xD4u, kParticleListAt = 0xD2E60u;
constexpr float kParticleReach = 60.0f;  // sum of the three axis distances; his dust trails him
bool g_particlesNear = true;             // render thread: the chunk that site 3 draws next
void* g_particleChunkOrig = nullptr;
std::atomic<std::uint32_t> g_xParticleChunks{0};

// Plain data only: a bad pointer faults and is caught here.
bool particleChunkNear(std::uintptr_t poolGlobal, std::uint32_t count, std::uint32_t first, const float* at) {
    __try {
        const std::uint32_t pool = *reinterpret_cast<const std::uint32_t*>(poolGlobal);
        if (pool < 0x10000u) return true;
        const std::uint32_t list = *reinterpret_cast<const std::uint32_t*>(pool + kParticleListAt);
        const std::uint32_t records = kParticleListAt / kParticleRecord;
        if (list < 0x10000u || count > records || first > records) return true;
        const std::uint16_t* order = reinterpret_cast<const std::uint16_t*>(list) + first;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (order[i] >= records) return true;  // not the layout this was read from
            const float* c = reinterpret_cast<const float*>(pool + order[i] * kParticleRecord + 0xC0u);
            if (std::fabs(c[0] - at[0]) + std::fabs(c[1] - at[1]) + std::fabs(c[2] - at[2]) < kParticleReach) return true;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}

// True = every emitter of the chunk lies at one of the places (x, y, z, reach each). Plain data only.
bool particleChunkAtPlaces(std::uintptr_t poolGlobal, std::uint32_t count, std::uint32_t first, const float (*places)[4],
                           unsigned nPlaces) {
    __try {
        const std::uint32_t pool = *reinterpret_cast<const std::uint32_t*>(poolGlobal);
        if (pool < 0x10000u) return false;
        const std::uint32_t list = *reinterpret_cast<const std::uint32_t*>(pool + kParticleListAt);
        const std::uint32_t records = kParticleListAt / kParticleRecord;
        if (list < 0x10000u || count > records || first > records) return false;
        const std::uint16_t* order = reinterpret_cast<const std::uint16_t*>(list) + first;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (order[i] >= records) return false;
            const float* c = reinterpret_cast<const float*>(pool + order[i] * kParticleRecord + 0xC0u);
            bool at = false;
            for (unsigned k = 0; k < nPlaces && !at; ++k) {
                const float dx = c[0] - places[k][0], dy = c[1] - places[k][1], dz = c[2] - places[k][2];
                at = dx * dx + dy * dy + dz * dz < places[k][3] * places[k][3];
            }
            if (!at) return false;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

extern "C" void __cdecl noteParticleChunk(std::uint32_t count, std::uint32_t first) {
    g_particlesNear = true;
    if (!g_hideNow || count == 0) return;
    Vec3 p{};
    if (!bridge::hook::playerPosition(p)) return;
    const float at[3] = {p.x, p.y, p.z};
    g_particlesNear = particleChunkNear(g_labEngineBase + (kParticlePoolGlobal - 0x10000000u), count, first, at);
    if (!g_particlesNear) return;
    // Nor the effects of Prototype's own cars (the human: the glass, the smoke): a chunk whose
    // emitters all lie where a car stand-in is. His own dust goes with it while he is on the car.
    float places[16][4];
    const unsigned nPlaces = bridge::hook::hiddenPlaces(places, 16);
    if (nPlaces != 0 && particleChunkAtPlaces(g_labEngineBase + (kParticlePoolGlobal - 0x10000000u), count, first, places, nPlaces)) {
        g_particlesNear = false;
        g_xStandInDropped.fetch_add(1, std::memory_order_relaxed);
    }
}

__declspec(naked) void HookedParticleChunk() {
    __asm {
        pushad
        pushfd
        push ebp
        push esi
        call noteParticleChunk
        add esp, 8
        popfd
        popad
        jmp dword ptr [g_particleChunkOrig]
    }
}

// Sends the particle pass's call through HookedParticleChunk, if it is the call this build has.
bool installParticleChunkHook(std::uintptr_t base) {
    g_labEngineBase = static_cast<std::uint32_t>(base);
    return redirectCall(base, kParticleChunkCall, kParticleChunkCallee, reinterpret_cast<void*>(&HookedParticleChunk),
                        &g_particleChunkOrig);
}

// The single mesh's matrix: the same for 0x10623420's first call.
bool installLooseWorldHook(std::uintptr_t base) {
    return redirectCall(base, kLooseWorldCall, kLooseWorldCallee, reinterpret_cast<void*>(&HookedLooseWorld),
                        &g_looseWorldOrig);
}

// The car and prop stand-ins' places this frame (render thread; taken at the frame boundary). A single-mesh
// draw centred on one of them is that stand-in's own body: the mesh batch's place test never saw it (the human,
// 11-29: "I keep seeing it it looks like a taxi or something" - Prototype's own car flashing over GTA's).
float g_framePlaces[16][4];
unsigned g_framePlacesN = 0;
std::atomic<std::uint32_t> g_xStandInSingles{0};
constexpr float kStandInCentre = 1.2f;   // m: a car's mesh is drawn at its own matrix

bool atStandIn(const float t[3]) {
    for (unsigned k = 0; k < g_framePlacesN; ++k) {
        const float dx = t[0] - g_framePlaces[k][0], dy = t[1] - g_framePlaces[k][1], dz = t[2] - g_framePlaces[k][2];
        if (dx * dx + dy * dy + dz * dz < kStandInCentre * kStandInCentre) return true;
    }
    return false;
}

// True = this draw is part of the world and is left out.
bool worldDraw(IDirect3DDevice9* device, int site) {
    g_ownMesh = false;
    const int rule = g_worldRule.load(std::memory_order_relaxed);
    if (g_hideNow && site == kSiteParticles && !g_particlesNear && rule != 0) {
        g_xParticleChunks.fetch_add(1, std::memory_order_relaxed);
        if (g_labOn.load(std::memory_order_relaxed)) {
            ++g_labStats[site * 4 + (g_labZ ? 1 : 0) + (g_labBlend ? 2 : 0)].skipped;
        }
        return true;
    }
    if (!g_hideNow || site != kSiteLoose || rule == 0) return false;
    float m[16];
    Vec3 p{};
    const bool own = g_looseMatrix != nullptr && readBytesAt(g_looseMatrix, m, sizeof(m)) && bridge::hook::playerPosition(p);
    // His body while the host draws a disguise (the human, 12-02: "you can also see the disguise npcs standin
    // shortly"): Prototype's morph into the consumed person is drawn as single meshes at his own matrix, kept as
    // near him and mirrored into the picture next to GTA's disguise body. A mesh whose matrix stands at his feet
    // (his object's place or the tracked one: 0.35 m across, 0.3 m up or down) is his body and is left out; a gun
    // in his hand or an effect has a matrix of its own elsewhere.
    if (own && g_bodyHidden.load(std::memory_order_relaxed)) {
        Vec3 o{};
        const bool haveObj = bridge::hook::playerObjectPosition(o);
        const auto atFeet = [&](const Vec3& q) {
            const float dx = m[12] - q.x, dy = m[13] - q.y, dz = m[14] - q.z;
            return dx * dx + dz * dz < 0.35f * 0.35f && std::fabs(dy) < 0.3f;
        };
        if (atFeet(p) || (haveObj && atFeet(o))) {
            g_xDisguiseBody.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
    }
    if (g_framePlacesN != 0) {
        const float t[3] = {own ? m[12] : g_worldT[0], own ? m[13] : g_worldT[1], own ? m[14] : g_worldT[2]};
        const float hx = t[0] - p.x, hy = t[1] - p.y, hz = t[2] - p.z;
        if (atStandIn(t) && (!own || hx * hx + hy * hy + hz * hz > 0.5f * 0.5f)) {   // never his own body
            g_xStandInSingles.fetch_add(1, std::memory_order_relaxed);
            g_xStandInDropped.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
    }
    if (rule != 3 || !own) {
        // Kept as near him by where its uploads were: mirrored like his own meshes too (into the mask
        // with its depth), or a dark one is lost to the colour key. Seen 11-28: with the world filter
        // off (draw lab w0) GTA still got none of the critical-mass Groundspike's near-black spikes.
        if (g_worldNear) {
            g_ownMesh = true;
            return false;
        }
    } else if (looseMeshNear(m, p)) {
        g_ownMesh = true;
        g_xOwnMeshes.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    if (const float reach = g_keepBox.load(std::memory_order_relaxed); reach > 0.0f && own) {
        if (const MeshBounds* b = meshBounds(device, false); b != nullptr) {
            float c[3], r = 0.0f;
            boundsInWorld(*b, m, c, &r);
            const float d = std::sqrt((c[0] - p.x) * (c[0] - p.x) + (c[1] - p.y) * (c[1] - p.y) + (c[2] - p.z) * (c[2] - p.z));
            if (r < kBoxMaxRadius && d - r < reach) {
                g_ownMesh = true;
                g_xOwnMeshes.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
        }
    }
    g_xWorldDraws.fetch_add(1, std::memory_order_relaxed);
    if (g_labOn.load(std::memory_order_relaxed)) {
        ++g_labStats[site * 4 + (g_labZ ? 1 : 0) + (g_labBlend ? 2 : 0)].skipped;
    }
    return true;
}

// Lab: one frame's single-mesh and HUD draws, with what decides their fate.
std::atomic<std::uint32_t> g_dumpAsked{0};
std::uint32_t g_dumpDone = 0;
int g_dumpMesh = 0, g_dumpHud = 0;  // lines left in this frame's dump
std::atomic<std::uint32_t> g_dumpFarAsked{0};  // "dumpfar<n>": every far single mesh of one frame, one by one
std::uint32_t g_dumpFarDone = 0;
int g_dumpFar = 0;

void labDumpDraw(IDirect3DDevice9* device, int site, std::uint32_t prims) {
    if (site == kSiteLoose && g_dumpFar > 0) {
        std::uint32_t mesh[33] = {};
        float m[16] = {};
        Vec3 p{};
        const bool own = g_looseMatrix != nullptr &&
                         readBytesAt(reinterpret_cast<const std::uint8_t*>(g_looseMatrix) - 0x2C, mesh, sizeof(mesh)) &&
                         bridge::hook::playerPosition(p);
        if (own) std::memcpy(m, mesh + 11, sizeof(m));
        const bool ownNear = own && looseMeshNear(m, p);
        if (!ownNear || !g_worldNear) {
            --g_dumpFar;
            std::uint32_t sig = 0;
            declTraits(device, &sig);
            IDirect3DVertexBuffer9* vb = nullptr;
            UINT offset = 0, stride = 0;
            D3DVERTEXBUFFER_DESC d{};
            if (SUCCEEDED(device->GetStreamSource(0, &vb, &offset, &stride)) && vb != nullptr) {
                vb->GetDesc(&d);
                vb->Release();
            }
            IDirect3DVertexShader9* vs = nullptr;
            if (SUCCEEDED(device->GetVertexShader(&vs)) && vs != nullptr) vs->Release();
            float c[3] = {0.0f, 0.0f, 0.0f}, r = -1.0f, away = -1.0f;
            const MeshBounds* b = own ? meshBounds(device, true) : nullptr;
            if (b != nullptr) {
                boundsInWorld(*b, m, c, &r);
                away = std::sqrt((c[0] - p.x) * (c[0] - p.x) + (c[1] - p.y) * (c[1] - p.y) + (c[2] - p.z) * (c[2] - p.z));
            }
            BR_LOG_INFO("[lab] dump far mesh %08X: %u prims %u verts, format %08X stride %u, vb %08X usage %X pool %u | matrix "
                        "t=(%.1f, %.1f, %.1f) near %d, uploads near %d | palette %08X bones %u | box c=(%.1f, %.1f, %.1f) "
                        "r=%.1f moving %d, in the world c=(%.1f, %.1f, %.1f) r=%.1f, %.1f m from Mercer | vs %08X",
                        static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(g_looseMatrix)) - 0x2Cu, prims, g_drawRange.count,
                        sig, stride, static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(vb)), static_cast<unsigned>(d.Usage),
                        static_cast<unsigned>(d.Pool), m[12], m[13], m[14], ownNear ? 1 : 0, g_worldNear ? 1 : 0, mesh[32],
                        mesh[10], b != nullptr ? b->c[0] : 0.0f, b != nullptr ? b->c[1] : 0.0f, b != nullptr ? b->c[2] : 0.0f,
                        b != nullptr ? b->r : -1.0f, b != nullptr && b->moving ? 1 : 0, c[0], c[1], c[2], r, away,
                        static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(vs)));
        }
    }
    if ((site == kSiteLoose || site == kSiteBatchElement) && g_dumpMesh > 0 && (g_worldNear || site == kSiteBatchElement)) {
        --g_dumpMesh;
        BR_LOG_INFO("[lab] dump mesh site %d batch %d prims %u | world c%u t=(%.1f, %.1f, %.1f) near %d upload #%u", site,
                    g_batchKind, prims, g_worldReg, g_worldT[0], g_worldT[1], g_worldT[2], g_worldNear ? 1 : 0, g_worldUploads);
    } else if ((site == 4 || site == 5) && g_dumpHud > 0) {
        --g_dumpHud;
        static const D3DRENDERSTATETYPE kSeen[11] = {D3DRS_COLORWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND,
                                                     D3DRS_DESTBLEND,        D3DRS_STENCILENABLE,    D3DRS_STENCILFUNC,
                                                     D3DRS_STENCILREF,       D3DRS_STENCILPASS,      D3DRS_ALPHATESTENABLE,
                                                     D3DRS_SCISSORTESTENABLE, D3DRS_SEPARATEALPHABLENDENABLE};
        DWORD v[11] = {};
        for (int i = 0; i < 11; ++i) device->GetRenderState(kSeen[i], &v[i]);
        BR_LOG_INFO("[lab] dump hud site %d prims %u | write %X blend %u src %u dst %u | stencil %u func %u ref %u pass %u | "
                    "alphatest %u scissor %u sepalpha %u",
                    site, prims, static_cast<unsigned>(v[0]), static_cast<unsigned>(v[1]), static_cast<unsigned>(v[2]),
                    static_cast<unsigned>(v[3]), static_cast<unsigned>(v[4]), static_cast<unsigned>(v[5]),
                    static_cast<unsigned>(v[6]), static_cast<unsigned>(v[7]), static_cast<unsigned>(v[8]),
                    static_cast<unsigned>(v[9]), static_cast<unsigned>(v[10]));
    }
}

// --- Spike census (the guest asks for it itself, askDrawCensus) ------------------------------
// Does Prototype draw the critical-mass Groundspike's spikes at all, and if so what does the
// matte do with them? On the first GroundSpikeSpawnCluster of a move (none in the last 8 s) four
// frames are counted: at once (the spikes have not grown yet: the baseline), +0.6 s, +1.5 s and
// +3 s. Every draw of such a frame gets a row by its class (site, batch, blend / z / z-write /
// colour write) and fate (left out as world / drawn / drawn and mirrored into the mask); draws
// whose matrix lies within kCensusNear of Mercer are listed one by one.
std::atomic<std::uint64_t> g_censusAskMs{0};
std::uint64_t g_censusTakenFor = 0;   // render thread: the ask the stages below belong to
int g_censusStage = 4;                // next stage to take (4 = none left)
constexpr std::uint64_t kCensusAtMs[4] = {0, 600, 1500, 3000};
bool g_censusFrame = false;
bool g_censusMirrored = false;        // the draw just issued was mirrored (mirrorExtras)
constexpr float kCensusNear = 15.0f;
struct CensusRow {
    std::uint32_t key, draws, prims;
};
CensusRow g_censusRows[128];
int g_censusRowsN = 0;
struct CensusNearDraw {
    int site, batch, fate;
    std::uint32_t prims, vs;
    float t[3], d;
    DWORD blend, z, zw, write;
};
CensusNearDraw g_censusNearDraws[64];
int g_censusNearN = 0;
std::uint32_t g_censusElemKept = 0, g_censusElemDropped = 0, g_censusElemPlayer = 0, g_censusElemNear = 0;

void censusNote(IDirect3DDevice9* device, int site, std::uint32_t prims, int fate) {
    DWORD blend = 0, z = 0, zw = 0, write = 0;
    device->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    device->GetRenderState(D3DRS_ZENABLE, &z);
    device->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
    device->GetRenderState(D3DRS_COLORWRITEENABLE, &write);
    const std::uint32_t s = site < 0 ? 31u : static_cast<std::uint32_t>(site & 31);
    const std::uint32_t key = s | (static_cast<std::uint32_t>(g_batchKind & 3) << 5) | ((blend != 0 ? 1u : 0u) << 7) |
                              ((z != 0 ? 1u : 0u) << 8) | ((zw != 0 ? 1u : 0u) << 9) | (((write & 7u) != 0 ? 1u : 0u) << 10) |
                              (static_cast<std::uint32_t>(fate & 3) << 11);
    int i = 0;
    while (i < g_censusRowsN && g_censusRows[i].key != key) ++i;
    if (i == g_censusRowsN && g_censusRowsN < 128) g_censusRows[g_censusRowsN++] = CensusRow{key, 0, 0};
    if (i < g_censusRowsN) {
        ++g_censusRows[i].draws;
        g_censusRows[i].prims += prims;
    }
    // Where it is: the single mesh's own matrix, else the last world upload.
    float t[3] = {g_worldT[0], g_worldT[1], g_worldT[2]};
    float m[16];
    if (site == kSiteLoose && g_looseMatrix != nullptr && readBytesAt(g_looseMatrix, m, sizeof(m))) {
        t[0] = m[12];
        t[1] = m[13];
        t[2] = m[14];
    }
    Vec3 p{};
    if (!bridge::hook::playerPosition(p) || g_censusNearN >= 64) return;
    const float d = std::sqrt((t[0] - p.x) * (t[0] - p.x) + (t[1] - p.y) * (t[1] - p.y) + (t[2] - p.z) * (t[2] - p.z));
    if (d > kCensusNear || g_batchKind == kBatchPlayer) return;
    IDirect3DVertexShader9* vs = nullptr;
    if (SUCCEEDED(device->GetVertexShader(&vs)) && vs != nullptr) vs->Release();
    g_censusNearDraws[g_censusNearN++] = CensusNearDraw{site, g_batchKind, fate, prims,
        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(vs)), {t[0], t[1], t[2]}, d, blend, z, zw, write};
}

// Frame boundary (Present): logs the frame just counted, then arms the next stage that is due.
void censusEndFrame() {
    if (g_censusFrame) {
        g_censusFrame = false;
        Vec3 p{};
        bridge::hook::playerPosition(p);
        static const char* const kFate[3] = {"left out", "drawn", "drawn+mirrored"};
        BR_LOG_INFO("[census] stage %d (+%llu ms after the first cluster): %d classes; mesh-batch elements kept %u (%u within "
                    "15 m) dropped %u, his %u | Mercer at (%.1f, %.1f, %.1f)",
                    g_censusStage - 1, static_cast<unsigned long long>(kCensusAtMs[g_censusStage - 1]), g_censusRowsN,
                    g_censusElemKept, g_censusElemNear, g_censusElemDropped, g_censusElemPlayer, p.x, p.y, p.z);
        for (int i = 0; i < g_censusRowsN; ++i) {
            const std::uint32_t k = g_censusRows[i].key;
            const int site = static_cast<int>(k & 31);
            const char* name = site < kLabSites && kLabSiteNames[site] != nullptr ? kLabSiteNames[site] : "?";
            BR_LOG_INFO("[census]   site %2d %-16s batch %u blend %u z %u zw %u write %u %-14s: %5u draws %8u prims", site, name,
                        (k >> 5) & 3, (k >> 7) & 1, (k >> 8) & 1, (k >> 9) & 1, (k >> 10) & 1, kFate[(k >> 11) & 3],
                        g_censusRows[i].draws, g_censusRows[i].prims);
        }
        for (int i = 0; i < g_censusNearN; ++i) {
            const CensusNearDraw& n = g_censusNearDraws[i];
            BR_LOG_INFO("[census]   near: site %d batch %d %s, %u prims, vs %08X, blend %lu z %lu zw %lu write %lX, at (%.1f, %.1f, "
                        "%.1f) %.1f m",
                        n.site, n.batch, kFate[n.fate], n.prims, n.vs, n.blend, n.z, n.zw, n.write, n.t[0], n.t[1], n.t[2], n.d);
        }
    }
    const std::uint64_t ask = g_censusAskMs.load(std::memory_order_relaxed);
    if (ask != 0 && ask != g_censusTakenFor) {
        g_censusTakenFor = ask;
        g_censusStage = 0;
    }
    if (g_censusStage < 4 && GetTickCount64() >= g_censusTakenFor + kCensusAtMs[g_censusStage]) {
        ++g_censusStage;
        g_censusFrame = true;
        g_censusRowsN = g_censusNearN = 0;
        g_censusElemKept = g_censusElemDropped = g_censusElemPlayer = g_censusElemNear = 0;
    }
}

// Prototype's radar is never drawn: its HUD draws (Scaleform, sites 4 / 5) are clipped to the frame minus
// the radar's corner, by two scissor rects (above the corner; right of it). Cutting the radar out of the
// finished frame (11-29, three ways) left holes in what it had covered - his tendrils, glows - next to
// GTA's minimap (the human, 11-29: "theres still stuff there"); undrawn, nothing of it covers them.
constexpr float kRadarCorner[2] = {0.26f, 0.62f};   // the corner's right edge and top, as fractions of the view
template <class Draw>
HRESULT drawHud(IDirect3DDevice9* device, int site, Draw&& draw) {
    if (!g_hideNow || (site != 4 && site != 5)) return draw();
    D3DVIEWPORT9 vp{};
    device->GetViewport(&vp);
    if (vp.Width < 64 || vp.Height < 64) return draw();
    DWORD scissorOn = FALSE;
    device->GetRenderState(D3DRS_SCISSORTESTENABLE, &scissorOn);
    RECT old{};
    device->GetScissorRect(&old);
    RECT lim = {static_cast<LONG>(vp.X), static_cast<LONG>(vp.Y), static_cast<LONG>(vp.X + vp.Width),
                static_cast<LONG>(vp.Y + vp.Height)};
    if (scissorOn) {
        lim.left = (std::max)(lim.left, old.left);
        lim.top = (std::max)(lim.top, old.top);
        lim.right = (std::min)(lim.right, old.right);
        lim.bottom = (std::min)(lim.bottom, old.bottom);
    }
    const LONG cutX = static_cast<LONG>(vp.X) + static_cast<LONG>(kRadarCorner[0] * vp.Width);
    const LONG cutY = static_cast<LONG>(vp.Y) + static_cast<LONG>(kRadarCorner[1] * vp.Height);
    const RECT parts[2] = {{lim.left, lim.top, lim.right, (std::min)(lim.bottom, cutY)},
                           {(std::max)(lim.left, cutX), (std::max)(lim.top, cutY), lim.right, lim.bottom}};
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    HRESULT hr = D3D_OK;
    for (const RECT& r : parts) {
        if (r.right <= r.left || r.bottom <= r.top) continue;
        device->SetScissorRect(&r);
        const HRESULT h = draw();
        if (FAILED(h)) hr = h;
    }
    device->SetScissorRect(&old);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, scissorOn);
    return hr;
}

// The draw that was just issued, once more into the mask target if it is an effect or HUD.
template <class Draw>
void mirrorExtras(IDirect3DDevice9* device, int site, Draw&& draw) {
    if (!g_hideNow || site < 1) return;
    DWORD channel = 0;
    // The HUD: Scaleform's two slots. They also draw Prototype's radar (seen 11-29 with the draw lab: with
    // sites 6 / 8 left out the radar stays and the HUD's glow lines show - those two are full-size masks).
    if (site == 4 || site == 5) {
        channel = D3DCOLORWRITEENABLE_GREEN;
    } else if (g_batchKind == kBatchNear || (site == kSiteLoose && g_ownMesh) ||
               (g_batchKind == kBatchNone && ((g_fxSites.load(std::memory_order_relaxed) >> site) & 1u) != 0)) {
        channel = D3DCOLORWRITEENABLE_BLUE;
    } else if (g_batchKind != kBatchPlayer && g_catchAllSites.load(std::memory_order_relaxed) != 0 &&
               ((g_catchAllSites.load(std::memory_order_relaxed) >> site) & 1u) != 0) {
        // Any other opaque, depth-writing draw the world filter kept (it is near him): the critical-mass
        // Groundspike's spikes. Seen 11-28 (the export captured during the move): the spikes drawn
        // near-black over the smoke, alpha 0 there - mirrored by none of the rules above, so neither
        // coverage nor depth, and a dark one is the black background to the colour key. Full-screen
        // passes write no depth; blended draws keep their own rule.
        DWORD blend = 1, write = 0, zOn = 0, zWrite = 0;
        device->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
        device->GetRenderState(D3DRS_COLORWRITEENABLE, &write);
        device->GetRenderState(D3DRS_ZENABLE, &zOn);
        device->GetRenderState(D3DRS_ZWRITEENABLE, &zWrite);
        if (blend != 0 || (write & 0x7u) == 0 || zOn == 0 || zWrite == 0) return;
        channel = D3DCOLORWRITEENABLE_BLUE;
        g_xOpaqueMirrored.fetch_add(1, std::memory_order_relaxed);
    } else {
        return;
    }
    if (g_maskRT == nullptr || g_maskDS == nullptr || !fullSizeTarget()) return;
    static const D3DRENDERSTATETYPE kStates[7] = {D3DRS_COLORWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND,
                                                  D3DRS_DESTBLEND,        D3DRS_SEPARATEALPHABLENDENABLE,
                                                  D3DRS_ZWRITEENABLE,     D3DRS_SRGBWRITEENABLE};
    DWORD old[7] = {};
    for (int i = 0; i < 7; ++i) device->GetRenderState(kStates[i], &old[i]);
    // Does the draw hide the background? Opaque: all of it. Blended: by its destination
    // factor. Additive and the rest, or a draw that writes no colour: not at all - nothing to
    // record, but a HUD draw is still replayed for what it writes to the stencil (Scaleform
    // draws its mask shapes with colour writes off, or with a blend that leaves the colour).
    bool records = (old[0] & 0x7u) != 0;
    DWORD through = D3DBLEND_ZERO;
    if (records && old[1] != 0) {
        const DWORD dst = old[3];
        if (dst == D3DBLEND_INVSRCALPHA || dst == D3DBLEND_INVSRCCOLOR || dst == D3DBLEND_SRCCOLOR ||
            dst == D3DBLEND_SRCALPHA || dst == D3DBLEND_ZERO) {
            through = dst;
        } else {
            records = false;
        }
    }
    if (!records && channel != D3DCOLORWRITEENABLE_GREEN) return;
    {
        MaskTargetScope scope(device);
        if (records) {
            // An opaque effect or near mesh (Groundspike's spikes, his debris) keeps its own depth
            // write, so the export has its own depth: given Mercer's nearest depth instead, GTA's
            // ground in front of that depth hid the spikes below one straight screen row (seen in
            // GTA, 2026-11-26). Blended ones (smoke, sparks) write none and keep his.
            const DWORD zWrite = (channel == D3DCOLORWRITEENABLE_BLUE && old[1] == 0) ? old[5] : FALSE;
            const DWORD mine[7] = {channel, TRUE, D3DBLEND_ZERO, through, FALSE, zWrite, FALSE};
            for (int i = 0; i < 7; ++i) device->SetRenderState(kStates[i], mine[i]);
        } else {
            device->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
        }
        draw();
        if (records) {
            for (int i = 0; i < 7; ++i) device->SetRenderState(kStates[i], old[i]);
        } else {
            device->SetRenderState(D3DRS_COLORWRITEENABLE, old[0]);
        }
        // Scaleform also marks where it put a coloured pixel, in red (cleared to 0, used by nothing else):
        // 255 whatever the draw's blend - the radar is partly additive and records no coverage. In the
        // radar's corner composeAndPublish leaves out exactly those pixels: the radar goes, his effects stay
        // (the human, 11-29: near GTA's minimap "nothing from prototype will show ... tendril devestator").
        if (channel == D3DCOLORWRITEENABLE_GREEN && (old[0] & 0x7u) != 0) {
            // Alpha test off: the radar's soft edges and glow lines are faint texels the test drops, while
            // the real draw still adds their colour (seen 11-29: ring outlines and red lines left over).
            static const D3DRENDERSTATETYPE kMark[7] = {D3DRS_COLORWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND,
                                                        D3DRS_DESTBLEND, D3DRS_BLENDFACTOR, D3DRS_BLENDOP, D3DRS_ALPHATESTENABLE};
            DWORD keep[7] = {};
            for (int i = 0; i < 7; ++i) device->GetRenderState(kMark[i], &keep[i]);
            const DWORD mark[7] = {D3DCOLORWRITEENABLE_RED, TRUE, D3DBLEND_BLENDFACTOR, D3DBLEND_ZERO, 0xFFFFFFFFu, D3DBLENDOP_ADD, FALSE};
            for (int i = 0; i < 7; ++i) device->SetRenderState(kMark[i], mark[i]);
            draw();
            for (int i = 0; i < 7; ++i) device->SetRenderState(kMark[i], keep[i]);
        }
    }
    g_mirrorTouched = true;
    g_censusMirrored = true;
    g_xMirrored.fetch_add(1, std::memory_order_relaxed);
    if (g_labOn.load(std::memory_order_relaxed)) {
        ++g_labStats[site * 4 + (g_labZ ? 1 : 0) + (g_labBlend ? 2 : 0)].mirrored;
    }
}

HRESULT STDMETHODCALLTYPE HookedClear(IDirect3DDevice9* device, DWORD count, const D3DRECT* rects, DWORD flags,
                                      D3DCOLOR color, float z, DWORD stencil) {
    if (g_labOn.load(std::memory_order_relaxed)) {
        for (LabClearSeen& cl : g_labClears) {
            if (cl.count != 0 && (cl.flags != flags || cl.color != color || cl.rtW != g_labRtW || cl.rtH != g_labRtH)) {
                continue;
            }
            cl.flags = flags;
            cl.color = color;
            cl.rtW = g_labRtW;
            cl.rtH = g_labRtH;
            ++cl.count;
            break;
        }
        const std::uint32_t forced = g_labClear.load(std::memory_order_relaxed);
        if (forced != 0xFFFFFFFFu && count == 0 && (flags & D3DCLEAR_ZBUFFER) != 0) {
            flags |= D3DCLEAR_TARGET;
            color = 0xFF000000u | forced;
        }
    }
    if (g_hideNow && count == 0 && fullSizeTarget()) {
        const DWORD scene = D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER;
        if ((flags & scene) == scene) {
            color &= 0xFF000000u;  // the scene starts black: no world, nothing to see behind Mercer
        } else if ((flags & D3DCLEAR_STENCIL) != 0 && (flags & D3DCLEAR_TARGET) == 0 && g_maskRT != nullptr &&
                   g_maskDS != nullptr && g_origClear != nullptr) {
            // The HUD's mask shapes are mirrored into the mask target's stencil, so its clears are too.
            MaskTargetScope scope(device);
            g_origClear(device, 0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, stencil);
        }
    }
    if (g_origClear != nullptr) return g_origClear(device, count, rects, flags, color, z, stencil);
    return D3D_OK;
}

// Global winding fix. When the bridge drives Prototype's camera the fed transform makes the
// ENTIRE guest scene (world + buildings + Mercer) render inside-out. Flipping the engine's cull
// order restores correct front faces for everything at once and does NOT mirror the world, so it
// avoids the body-rotation drift the mirror experiment caused. Only active while the override is.
HRESULT STDMETHODCALLTYPE HookedSetRenderState(IDirect3DDevice9* device, D3DRENDERSTATETYPE state,
                                               DWORD value) {
    // SESSION 8j's fix for the inside-out guest under the camera override. The real cause was
    // a mirrored T_align (left-handed Prototype mapped with a proper rotation); with the
    // reflection in placement.cpp the fed camera has the right handedness, so the flip is now
    // opt-in (prototype_cullflip.txt = "1"), and only while an override is actually armed.
    static int s_cullFlip = -1;
    if (s_cullFlip < 0) {
        s_cullFlip = 0;
        if (FILE* f = std::fopen("prototype_cullflip.txt", "rb"); f != nullptr) {
            s_cullFlip = (std::fgetc(f) == '1') ? 1 : 0;
            std::fclose(f);
        }
    }
    if (state == D3DRS_CULLMODE && s_cullFlip && bridge::hook::cameraOverrideActive()) {
        if (value == D3DCULL_CCW) value = D3DCULL_CW;
        else if (value == D3DCULL_CW) value = D3DCULL_CCW;
    }
    if (state == D3DRS_ZENABLE) g_labZ = (value != D3DZB_FALSE);
    else if (state == D3DRS_ALPHABLENDENABLE) g_labBlend = (value != 0);
    if (g_origSetRenderState != nullptr) return g_origSetRenderState(device, state, value);
    return D3D_OK;
}

// --- Player element identity in the batch mesh draw --------------------------
// Ground-truth vtable (pinned build) to recognise a GameObject pointer inside an
// element even when reference equality to the player is indirect.
constexpr std::uint32_t kGameObjectVtable = 0x10E686C0u;  // engine::GameObject

// Learned element field offset whose float triple is the object's world position
// (observed at byte +0x5C); 0 = not yet learned. Written by the diagnostic scan;
// consumed by the per-element filter.
std::atomic<std::uint32_t> g_playerElementOffset{0};
std::atomic<std::uint32_t> g_playerElementMatches{0};
std::atomic<std::uint32_t> g_playerElementsSkipped{0};
std::atomic<std::uint32_t> g_playerElementBatches{0};
std::atomic<std::uint32_t> g_implausibleBatches{0};  // batches skipped as a mis-match guard

bool readU32At(std::uintptr_t address, std::uint32_t& out) {
    __try {
        out = *reinterpret_cast<const std::uint32_t*>(address);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool readElements(const void* array, unsigned count, std::uint32_t* out) {
    __try {
        for (unsigned i = 0; i < count; ++i) {
            out[i] = *reinterpret_cast<const std::uint32_t*>(
                reinterpret_cast<const std::uint8_t*>(array) + i * 4);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// True if `cand` is the player's GameObject* or raw handle. A Drawable pointer
// only counts when it is the player's known Drawable (the character carries no
// Attribute<Drawable>, so playerDrawable() is usually 0 - do NOT match every
// Drawable by its vtable; that was a false positive).
// The pieces of cut people (setExtraBodies): game thread writes, render thread reads.
constexpr unsigned kExtraBodiesMax = 8;
std::atomic<float> g_extraBodies[kExtraBodiesMax][3];
std::atomic<unsigned> g_extraBodyCount{0};

const char* playerElementKind(std::uint32_t cand, std::uint32_t go, std::uint32_t drawable,
                              std::uint32_t handle) {
    if (go >= 0x10000 && cand == go) return "GAMEOBJECT";
    if (drawable >= 0x10000 && cand == drawable) return "DRAWABLE";
    if (handle != 0 && cand == handle) return "HANDLE";
    std::uint32_t vt = 0;
    if (readU32At(cand, vt)) {
        if (vt == kGameObjectVtable) {
            std::uint32_t ch = 0;
            if (handle != 0 && readU32At(cand + 0x20, ch) && ch == handle)
                return "GAMEOBJECT+handle";
        }
    }
    return nullptr;
}

// Reads a float triple at element+offset and reports whether it matches the
// tracked player position (sum of absolute component deltas < tolerance). The
// elements carry a world-position triple (observed at byte +0x5C).
bool elementPositionMatches(std::uint32_t el, std::uint32_t offset, const Vec3& p,
                            float tolerance, Vec3& out) {
    std::uint32_t b[3] = {0, 0, 0};
    if (!readU32At(static_cast<std::uintptr_t>(el) + offset, b[0]) ||
        !readU32At(static_cast<std::uintptr_t>(el) + offset + 4, b[1]) ||
        !readU32At(static_cast<std::uintptr_t>(el) + offset + 8, b[2])) {
        return false;
    }
    float f[3];
    std::memcpy(f, b, sizeof(f));
    for (float v : f) {
        if (!std::isfinite(v) || std::fabs(v) > 100000.0f) return false;
    }
    out.x = f[0]; out.y = f[1]; out.z = f[2];
    const float d = std::fabs(f[0] - p.x) + std::fabs(f[1] - p.y) + std::fabs(f[2] - p.z);
    return d < tolerance;
}

// Diagnostic: dump the first few full elements and scan ALL elements for the
// player - by GameObject/handle equality, and by the element's own world-position
// triple matching the tracked player position (learns g_playerElementOffset).
void noteMesh21060(std::uint32_t self, std::uint32_t array, unsigned count) {
    g_f21060Calls.fetch_add(1, std::memory_order_relaxed);
    const std::uint32_t playerGo = bridge::hook::playerGameObject();
    const std::uint32_t playerDrawable = bridge::hook::playerDrawable();
    const std::uint32_t playerH = bridge::hook::playerHandle();
    Vec3 playerPos{};
    const bool havePlayerPos = bridge::hook::playerPosition(playerPos);

    static int dumpedBatches = 0;
    const bool dump = dumpedBatches < 3;
    if (dump) {
        ++dumpedBatches;
        BR_LOG_INFO("d3d9: mesh21060 self=0x%08X array=0x%08X count=%u playerGo=0x%08X "
                    "playerDrawable=0x%08X playerHandle=0x%08X",
                    self, array, count, playerGo, playerDrawable, playerH);
    }

    // Multi-offset scan only until the offset is learned (bounded to a few batches).
    // Seen (2026-11-27): a start where the first 64 batches came before his object was known never
    // learnt the offset - nothing of him was drawn in GTA. While it is not known, a new round of
    // scans every 3 s.
    static int scanBatches = 0;
    static std::uint64_t scanRoundMs = 0;
    if (g_playerElementOffset.load(std::memory_order_relaxed) == 0 && scanBatches >= 64) {
        const std::uint64_t now = GetTickCount64();
        if (now - scanRoundMs >= 3000) {
            scanRoundMs = now;
            scanBatches = 0;
        }
    }
    const bool scan = (g_playerElementOffset.load(std::memory_order_relaxed) == 0) &&
                      (scanBatches < 64);
    if (scan) ++scanBatches;

    // GUARD: position-based learning is only meaningful when the tracked player
    // position is a real, non-origin sample. A (0,0,0) read (e.g. at load) makes
    // offset matching succeed for almost every element, so the whole scene would be
    // redirected into the mask RT (world + Mercer vanish). Count matches per
    // candidate offset and accept only the fewest-hit offset (the player element).
    const bool playerPosUsable =
        havePlayerPos &&
        (std::fabs(playerPos.x) + std::fabs(playerPos.y) + std::fabs(playerPos.z) > 0.5f);
    unsigned posHits[21] = {0};  // offsets 0x30..0x80 step 4
    bool learnedExact = false;

    const unsigned dumpN = (count > 2) ? 2 : count;
    for (unsigned i = 0; i < count; ++i) {
        std::uint32_t el = 0;
        if (!readU32At(static_cast<std::uintptr_t>(array) + i * 4, el)) break;

        if (scan && el >= 0x10000) {
            // Direct equality anywhere in the whole element (stride is ~0x12C; the
            // +0x10..+0x60 window was empty, so widen to +0x04..+0x124).
            const std::uintptr_t elp = static_cast<std::uintptr_t>(el);
            for (std::uint32_t off = 0x04; off <= 0x124; off += 4) {
                std::uint32_t cand = 0;
                if (!readU32At(elp + off, cand) || cand < 0x10000) continue;
                const char* kind = playerElementKind(cand, playerGo, playerDrawable, playerH);
                if (kind != nullptr) {
                    g_playerElementMatches.fetch_add(1, std::memory_order_relaxed);
                    g_playerElementOffset.store(off, std::memory_order_relaxed);
                    learnedExact = true;
                    BR_LOG_INFO("d3d9: PLAYER ELEMENT el[%u]=0x%08X +0x%X=0x%08X type=%s",
                                i, el, off, cand, kind);
                }
            }
            // World-position triple match: learn the element offset that carries
            // the object's own world position (observed at byte +0x5C). The player
            // element is the one whose stored position equals the tracked player.
            if (playerPosUsable) {
                for (std::uint32_t off = 0x30; off <= 0x80; off += 4) {
                    Vec3 e{};
                    if (elementPositionMatches(el, off, playerPos, 1.0f, e)) {
                        ++posHits[(off - 0x30) / 4];
                    }
                }
            }
        }

        if (dump && i < dumpN) {
            std::uint32_t f[84] = {0};
            bool ok = true;
            for (unsigned k = 0; k < 74; ++k) {
                if (!readU32At(static_cast<std::uintptr_t>(el) + k * 4, f[k])) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                for (unsigned base = 0; base < 74; base += 12) {
                    const unsigned b = base * 4;  // byte offset label
                    BR_LOG_INFO("d3d9:   el[%u]=0x%08X +%03X=%08X %03X=%08X %03X=%08X "
                                "%03X=%08X %03X=%08X %03X=%08X %03X=%08X %03X=%08X "
                                "%03X=%08X %03X=%08X %03X=%08X %03X=%08X",
                                i, el,
                                b + 0, f[base + 0], b + 4, f[base + 1],
                                b + 8, f[base + 2], b + 12, f[base + 3],
                                b + 16, f[base + 4], b + 20, f[base + 5],
                                b + 24, f[base + 6], b + 28, f[base + 7],
                                b + 32, f[base + 8], b + 36, f[base + 9],
                                b + 40, f[base + 10], b + 44, f[base + 11]);
                }
            }
        }
    }

    // Choose the fewest-hit candidate offset (the player element) and accept it only
    // when the count is small/plausible; a direct pointer match takes precedence.
    if (scan && playerPosUsable && !learnedExact) {
        int best = -1;
        unsigned bestHits = 0;
        for (int k = 0; k < 21; ++k) {
            if (posHits[k] > 0 && (best < 0 || posHits[k] < bestHits)) {
                best = k;
                bestHits = posHits[k];
            }
        }
        if (best >= 0 && bestHits <= 8) {
            const std::uint32_t off = 0x30 + static_cast<std::uint32_t>(best) * 4;
            g_playerElementOffset.store(off, std::memory_order_relaxed);
            g_playerElementMatches.fetch_add(bestHits, std::memory_order_relaxed);
            BR_LOG_INFO("d3d9: PLAYER ELEMENT POS learned offset=+0x%X hits=%u", off, bestHits);
        }
    }
}

// dxContext::vtable[5](dxContext, int* elementArray, uint count) - the original is
// __thiscall; expressed here as __fastcall(this=ECX, scratch=EDX, array, count) so
// the stack/callee-popping layout matches (same trick as Hooked3630). Dumps/matches
// the batch, then in mercer_hidden mode rebuilds the array without the player's
// element(s) and submits the filtered batch. Reversible: only this call site.
void __fastcall Hooked10621060(void* self, void* /*edx*/, void* array, unsigned count) {
    noteMesh21060(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(self)),
                  static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(array)), count);
    // Every submission says what it holds, for the draws it turns into (see BatchKind).
    const auto submit = [&](int kind, void* elementArray, unsigned n) {
        if (g_orig21060 == nullptr) return;
        g_batchKind = kind;
        g_orig21060(self, elementArray, n);
        g_batchKind = kBatchNone;
    };

    const std::uint32_t offset = g_playerElementOffset.load(std::memory_order_relaxed);
    const std::uint32_t playerGo = bridge::hook::playerGameObject();
    const std::uint32_t playerDrawable = bridge::hook::playerDrawable();
    const std::uint32_t playerH = bridge::hook::playerHandle();
    const int mode = g_mode.load(std::memory_order_relaxed);
    const bool hidden = (mode == kDiagMercerHidden) || g_bodyHidden.load(std::memory_order_relaxed);
    const bool matte = (mode == kDiagMercerMatte);
    const bool depthDiag = (mode == kDiagDepthDiag);
    const bool capture = (matte || depthDiag);
    // Capture modes (matte/depth_diag) keep the shaded player in the MAIN frame: the mask
    // RT is a flat WHITE coverage matte, so the real colour is read back from the main
    // frame (downscaled). The mask still provides coverage + the player-only depth.
    const bool keepPlayerVisible = capture;
    Vec3 playerPos{};
    const bool havePlayerPos = bridge::hook::playerPosition(playerPos);
    // Reject a stale (0,0,0) player read: matching element positions against the
    // origin would classify almost the whole batch as the player.
    const bool playerPosUsable =
        havePlayerPos &&
        (std::fabs(playerPos.x) + std::fabs(playerPos.y) + std::fabs(playerPos.z) > 0.5f);

    // Fixed stack buffers (no std::vector / TLS in the render-thread hot path).
    // Batches observed are ~442 elements; 4096 is ample.
    constexpr unsigned kMaxBatch = 4096;
    if ((hidden || capture) && playerPosUsable && offset >= 0x30 && offset <= 0x80 &&
        count > 0 && count <= kMaxBatch) {
        std::uint32_t elements[kMaxBatch];
        std::uint32_t playerEls[kMaxBatch];
        std::uint32_t otherEls[kMaxBatch];
        if (readElements(array, count, elements)) {
            // The element's position is the one the frame was built from, the tracked one is
            // newer: at speed they are apart (seen in the real game: Mercer in the mask on half
            // the frames at 20 m/s with a fixed 1 m). Allow for a few frames of travel.
            float matchReach = 1.0f;
            if (Vec3 v{}; bridge::hook::playerVelocity(v)) {
                matchReach += 0.15f * (std::fabs(v.x) + std::fabs(v.y) + std::fabs(v.z));
                if (matchReach > 8.0f) matchReach = 8.0f;
            }
            // Where else his body may be (the human, 12-02: "the game loses mercer mid disguise transformation and
            // sometimes when he is mid air doing tendril devestator"; the log: `[gone] Mercer not drawn into the mask
            // for 170 frame(s), 969 ms` with nothing left out - no element was within reach of the tracked point,
            // the chase camera's follow point, which such moves carry off his body): his own object's matrix
            // translation, and where his elements were drawn last (kept 600 ms, moved along with every match).
            Vec3 alt[2]{};
            unsigned nAlt = 0;
            if (Vec3 o{}; bridge::hook::playerObjectPosition(o) &&
                std::fabs(o.x - playerPos.x) + std::fabs(o.y - playerPos.y) + std::fabs(o.z - playerPos.z) > 0.5f)
                alt[nAlt++] = o;
            if (g_lastBodySeenMs != 0 && nowMs() - g_lastBodySeenMs < 600 &&
                std::fabs(g_lastBodyAt.x - playerPos.x) + std::fabs(g_lastBodyAt.y - playerPos.y) +
                        std::fabs(g_lastBodyAt.z - playerPos.z) > 0.5f)
                alt[nAlt++] = g_lastBodyAt;
            unsigned np = 0, no = 0;
            for (unsigned i = 0; i < count; ++i) {
                bool isPlayer = false;
                if (elements[i] >= 0x10000) {
                    Vec3 e{};
                    isPlayer = elementPositionMatches(elements[i], offset, playerPos, matchReach, e);
                    for (unsigned a = 0; a < nAlt && !isPlayer; ++a) {
                        if (elementPositionMatches(elements[i], offset, alt[a], matchReach, e)) {
                            isPlayer = true;
                            g_bodyMatchedAlt.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                    if (isPlayer) {
                        g_lastBodyAt = e;
                        g_lastBodySeenMs = nowMs();
                    }
                    if (!isPlayer) {
                        const char* kind =
                            playerElementKind(elements[i], playerGo, playerDrawable, playerH);
                        isPlayer = (kind != nullptr);
                    }
                    // A piece of someone Prototype cut in two: in his picture like him.
                    const unsigned extras = g_extraBodyCount.load(std::memory_order_relaxed);
                    for (unsigned x = 0; x < extras && !isPlayer; ++x) {
                        const Vec3 piece{g_extraBodies[x][0].load(std::memory_order_relaxed),
                                         g_extraBodies[x][1].load(std::memory_order_relaxed),
                                         g_extraBodies[x][2].load(std::memory_order_relaxed)};
                        isPlayer = elementPositionMatches(elements[i], offset, piece, 0.8f, e);
                    }
                }
                if (isPlayer) playerEls[np++] = elements[i];
                else otherEls[no++] = elements[i];
            }
            {
                static unsigned s_plLogs = 0;
                if (np > 0 && s_plLogs < 300) {
                    ++s_plLogs;
                    BR_LOG_INFO("d3d9: player batch count=%u np=%u no=%u offset=+0x%X",
                                count, np, no, offset);
                }
            }
            // The world is left out: elements further than the reach from Mercer (the sky, the
            // city). The draw lab can set its own reach.
            bool thinned = false;
            float reach = g_hideNow ? kWorldReach : -1.0f;
            if (g_labOn.load(std::memory_order_relaxed)) {
                if (const float lab = g_labMeshReach.load(std::memory_order_relaxed); lab >= 0.0f) reach = lab;
            }
            if (reach >= 0.0f) {
                // Nor what lies where one of Prototype's cars stands in for the host's: the host
                // draws its own car there (the engine's own "not visible" does not hold: seen,
                // a hidden car drawn again when he landed on it).
                float places[16][4];
                const unsigned nPlaces = g_hideNow ? bridge::hook::hiddenPlaces(places, 16) : 0;
                unsigned kept = 0;
                for (unsigned i = 0; i < no; ++i) {
                    Vec3 e{};
                    if (reach > 0.0f && elementPositionMatches(otherEls[i], offset, playerPos, reach, e)) {
                        bool standIn = false;
                        float nearMiss = 0.0f;   // kept, but this close to a car's place (for the log)
                        for (unsigned k = 0; k < nPlaces && !standIn; ++k) {
                            const float dx = e.x - places[k][0], dy = e.y - places[k][1], dz = e.z - places[k][2];
                            const float d2 = dx * dx + dy * dy + dz * dz;
                            standIn = d2 < places[k][3] * places[k][3];
                            const float near2 = (places[k][3] + 4.0f) * (places[k][3] + 4.0f);
                            if (!standIn && d2 < near2 && (nearMiss == 0.0f || d2 < nearMiss * nearMiss)) nearMiss = std::sqrt(d2);
                        }
                        if (!standIn && nearMiss > 0.0f) {
                            // "prototype cars flicker on the gta cars when running across them" (the
                            // human): what is drawn just outside a car's hidden reach.
                            static std::uint64_t lastNear = 0;
                            const std::uint64_t t = nowMs();
                            if (t - lastNear >= 500) {
                                lastNear = t;
                                BR_LOG_INFO("d3d9: drawn %.2f m from one of Prototype's cars (outside its hidden reach), at (%.1f, %.1f, "
                                            "%.1f), Mercer at (%.1f, %.1f, %.1f)",
                                            nearMiss, e.x, e.y, e.z, playerPos.x, playerPos.y, playerPos.z);
                            }
                        }
                        if (standIn) {
                            g_xStandInDropped.fetch_add(1, std::memory_order_relaxed);
                            continue;
                        }
                        otherEls[kept++] = otherEls[i];
                    }
                }
                g_labMeshKept += kept;
                g_labMeshDropped += no - kept;
                if (g_censusFrame) {
                    g_censusElemKept += kept;
                    g_censusElemDropped += no - kept;
                    g_censusElemPlayer += np;
                    for (unsigned i = 0; i < kept; ++i) {
                        Vec3 e{};
                        if (elementPositionMatches(otherEls[i], offset, playerPos, kCensusNear, e)) ++g_censusElemNear;
                    }
                }
                g_xMeshDropped.fetch_add(no - kept, std::memory_order_relaxed);
                no = kept;
                thinned = true;
            }
            // The whole batch as the engine asked for it, less what was left out.
            const auto drawBatch = [&]() {
                if (!thinned) {
                    submit(kBatchUnsorted, array, count);
                    return;
                }
                if (np > 0) submit(kBatchPlayer, playerEls, np);
                if (no > 0) submit(kBatchNear, otherEls, no);
            };
            // GUARD: Mercer contributes only a handful of elements (~4), so a batch that
            // classifies a large ABSOLUTE count as the player means the learned offset is
            // wrong and the whole scene would be redirected into the mask RT (world +
            // Mercer vanish). Skip the redirect for THIS batch only - do not clear the
            // learned offset, so one bad batch cannot kill the matte for the rest of the
            // frame. (A fraction test is unsafe: 4/24 of a small batch is legitimate.)
            if (np > 32) {
                g_implausibleBatches.fetch_add(1, std::memory_order_relaxed);
                static std::uint64_t lastWarn = 0;
                const std::uint64_t now = nowMs();
                if (now - lastWarn >= 1000) {
                    lastWarn = now;
                    BR_LOG_WARN("d3d9: mask offset implausible np=%u count=%u offset=+0x%X "
                                "playerPos=(%.2f,%.2f,%.2f)", np, count, offset,
                                playerPos.x, playerPos.y, playerPos.z);
                }
                submit(kBatchUnsorted, array, count);
                return;
            }
            if (np == 0) {  // no player element in this batch
                drawBatch();
                return;
            }
            if (hidden) {
                // Drop the player from the main frame entirely.
                if (capture) {
                    // The host draws him (a disguise): he still counts as seen, so the world
                    // stays left out, and a frame without him still goes out, so the host does
                    // not keep the last one that had him.
                    g_maskDirty.store(true, std::memory_order_relaxed);
                    g_lastPlayerBatchMs = nowMs();
                    // And the camera of this frame, as at his mask draw (main colour pass only):
                    // without it the exported camera stayed the one of his last drawn frame and
                    // GTA's camera, which follows it, stood still while he moved in a disguise
                    // (seen in the real games).
                    DWORD colorWrite = 0xFFFFFFFFu;
                    if (g_device != nullptr) g_device->GetRenderState(D3DRS_COLORWRITEENABLE, &colorWrite);
                    if (colorWrite != 0) captureMaskCamera();
                }
                g_playerElementsSkipped.fetch_add(np, std::memory_order_relaxed);
                g_playerElementBatches.fetch_add(1, std::memory_order_relaxed);
                submit(kBatchNear, no > 0 ? otherEls : nullptr, no);
                return;
            }
            // Capture (mercer_matte / depth_diag). Only the MAIN COLOUR pass may feed
            // the mask: a depth-only/shadow pass has colour writes disabled, so let it
            // draw the player normally into its own target (shadows stay correct) and
            // do NOT redirect it into the mask (that pass previously produced the
            // extra ~128 depth cluster).
            DWORD colorWrite = 0xFFFFFFFFu;
            if (g_device != nullptr) {
                g_device->GetRenderState(D3DRS_COLORWRITEENABLE, &colorWrite);
            }
            if (colorWrite == 0) {
                g_depthOnlySkipped.fetch_add(1, std::memory_order_relaxed);
                drawBatch();
                return;
            }
            // Draw the player into the dedicated mask RT (+ mask depth), everyone else
            // to the main RT (which therefore has no Mercer unless depth_diag).
            if (g_device != nullptr && g_maskRT != nullptr && g_maskDS != nullptr) {
                // Snapshot the camera for THIS mask draw (see snapshotMaskCamera).
                captureMaskCamera();
                IDirect3DSurface9* rt0 = nullptr;
                IDirect3DSurface9* ds0 = nullptr;
                D3DVIEWPORT9 vp0{};
                g_device->GetRenderTarget(0, &rt0);
                g_device->GetDepthStencilSurface(&ds0);
                g_device->GetViewport(&vp0);
                D3DVIEWPORT9 vpMask{0, 0, g_maskW, g_maskH, 0.0f, 1.0f};
                g_device->SetRenderTarget(0, g_maskRT);
                g_device->SetDepthStencilSurface(g_maskDS);
                g_device->SetViewport(&vpMask);
                // Diagnostic (once): why does the player draw flat WHITE into the mask? Log the
                // render state / shader / bound render-target count for the mask draw.
                static bool s_maskStateLogged = false;
                if (!s_maskStateLogged) {
                    s_maskStateLogged = true;
                    DWORD cw = 0, ab = 0, sb = 0, db = 0, ze = 0, zw = 0, zf = 0, cull = 0, sRGB = 0;
                    g_device->GetRenderState(D3DRS_COLORWRITEENABLE, &cw);
                    g_device->GetRenderState(D3DRS_ALPHABLENDENABLE, &ab);
                    g_device->GetRenderState(D3DRS_SRCBLEND, &sb);
                    g_device->GetRenderState(D3DRS_DESTBLEND, &db);
                    g_device->GetRenderState(D3DRS_ZENABLE, &ze);
                    g_device->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
                    g_device->GetRenderState(D3DRS_ZFUNC, &zf);
                    g_device->GetRenderState(D3DRS_CULLMODE, &cull);
                    g_device->GetRenderState(D3DRS_SRGBWRITEENABLE, &sRGB);
                    IDirect3DPixelShader9* ps = nullptr; g_device->GetPixelShader(&ps);
                    IDirect3DVertexShader9* vs = nullptr; g_device->GetVertexShader(&vs);
                    IDirect3DBaseTexture9* t0 = nullptr; g_device->GetTexture(0, &t0);
                    int nrt = 0;
                    for (int ri = 0; ri < 4; ++ri) { IDirect3DSurface9* s = nullptr; if (SUCCEEDED(g_device->GetRenderTarget(ri, &s)) && s) { nrt++; s->Release(); } }
                    BR_LOG_INFO("d3d9: MASK draw state cw=%X ablend=%u src=%u dst=%u z=%u zw=%u zf=%u cull=%u sRGB=%u ps=%p vs=%p tex0=%p mmrt=%d maskFmt=u",
                                (unsigned)cw, (unsigned)ab, (unsigned)sb, (unsigned)db, (unsigned)ze,
                                (unsigned)zw, (unsigned)zf, (unsigned)cull, (unsigned)sRGB,
                                (void*)ps, (void*)vs, (void*)t0, nrt);
                    if (ps) ps->Release();
                    if (vs) vs->Release();
                    if (t0) t0->Release();
                }
                // OPTION 2: swap the engine camera world (+0x90) to GTA's for just this mask
                // draw, then restore. If the mask's view/projection is built at draw time this
                // renders Mercer from GTA's viewpoint without the persistent per-frame camera
                // mutation that races the engine camera update.
                const int camMode = g_scopeCamSwap.load(std::memory_order_relaxed);
                float savedCam90[16];
                bool camSwapped = false;
                float savedVp0[16];
                bool vpSwapped = false;
                if (camMode == 1) {
                    const std::uint32_t viewObj = bridge::hook::renderViewObject();
                    float camG[16];
                    if (viewObj >= 0x10000 && bridge::hook::cameraOverrideTransform(camG)) {
                        float* dst = reinterpret_cast<float*>(
                            static_cast<std::uintptr_t>(viewObj) + 0x90);
                        for (int i = 0; i < 16; ++i) { savedCam90[i] = dst[i]; dst[i] = camG[i]; }
                        camSwapped = true;
                    }
                } else if (camMode == 2 && g_device != nullptr) {
                    float vp[16];
                    if (SUCCEEDED(g_device->GetVertexShaderConstantF(0, savedVp0, 4)) &&
                        buildGtaMaskVP(vp)) {
                        if (SUCCEEDED(g_device->SetVertexShaderConstantF(0, vp, 4))) vpSwapped = true;
                    }
                }
                submit(kBatchPlayer, playerEls, np);
                if (camSwapped) {
                    const std::uint32_t viewObj = bridge::hook::renderViewObject();
                    if (viewObj >= 0x10000) {
                        float* dst = reinterpret_cast<float*>(
                            static_cast<std::uintptr_t>(viewObj) + 0x90);
                        for (int i = 0; i < 16; ++i) dst[i] = savedCam90[i];
                    }
                }
                if (vpSwapped) g_device->SetVertexShaderConstantF(0, savedVp0, 4);
                g_device->SetViewport(&vp0);
                g_device->SetRenderTarget(0, rt0);
                // Null too, as MaskTargetScope does: the pass may have had none (a review, 11-29).
                g_device->SetDepthStencilSurface(ds0);
                if (rt0 != nullptr) rt0->Release();
                if (ds0 != nullptr) ds0->Release();
                g_matteDrawBatches.fetch_add(1, std::memory_order_relaxed);
                g_maskDirty.store(true, std::memory_order_relaxed);
                g_lastPlayerBatchMs = nowMs();
            }
            // Keep the player in the MAIN frame too: it is the colour read-back source.
            if (keepPlayerVisible) submit(kBatchPlayer, playerEls, np);
            submit(kBatchNear, no > 0 ? otherEls : nullptr, no);
            return;
        }
    }

    submit(kBatchUnsorted, array, count);
}

// --- BMP writer (32bpp top-down BGRA) --------------------------------------
void writeBmp32(const char* path, int width, int height, const std::uint8_t* pixels, int pitch) {
    const int rowBytes = width * 4;
    const std::uint32_t imageSize = static_cast<std::uint32_t>(rowBytes * height);
    const std::uint32_t fileSize = 14 + 40 + imageSize;
    FILE* f = std::fopen(path, "wb");
    if (f == nullptr) return;
    std::uint8_t fh[14] = {0};
    fh[0] = 'B'; fh[1] = 'M';
    std::memcpy(fh + 2, &fileSize, 4);
    std::uint32_t off = 14 + 40;
    std::memcpy(fh + 10, &off, 4);
    std::uint8_t info[40] = {0};
    std::int32_t w = width, h = -height;
    std::uint16_t planes = 1, bpp = 32;
    std::memcpy(info + 0, &w, 4);
    std::memcpy(info + 4, &h, 4);
    std::memcpy(info + 12, &planes, 2);
    std::memcpy(info + 14, &bpp, 2);
    std::memcpy(info + 20, &imageSize, 4);
    std::fwrite(fh, 1, sizeof(fh), f);
    std::fwrite(info, 1, sizeof(info), f);
    for (int y = 0; y < height; ++y) {
        std::fwrite(pixels + static_cast<std::size_t>(y) * pitch, 1, rowBytes, f);
    }
    std::fclose(f);
}

void logSurface(const char* tag, const D3DSURFACE_DESC& d) {
    BR_LOG_INFO("d3d9: %s %ux%u fmt=%u pool=%u msaa(type=%u q=%u)", tag, d.Width, d.Height,
                static_cast<unsigned>(d.Format), static_cast<unsigned>(d.Pool),
                static_cast<unsigned>(d.MultiSampleType),
                static_cast<unsigned>(d.MultiSampleQuality));
}

// Reads the current frame (backbuffer) without touching the game's resources:
// GetX only AddRefs and we Release immediately; we never SetRenderTarget/etc.
void captureFrame(IDirect3DDevice9* device) {
    IDirect3DSurface9* backbuffer = nullptr;
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)) ||
        backbuffer == nullptr) {
        return;
    }
    D3DSURFACE_DESC bb{};
    backbuffer->GetDesc(&bb);

    IDirect3DSurface9* depth = nullptr;
    if (SUCCEEDED(device->GetDepthStencilSurface(&depth)) && depth != nullptr) {
        D3DSURFACE_DESC dd{};
        depth->GetDesc(&dd);
        logSurface("depth-stencil", dd);
        depth->Release();
    } else {
        BR_LOG_INFO("d3d9: no depth-stencil surface bound");
    }

    IDirect3DSurface9* rt = nullptr;
    HRESULT hrt = device->GetRenderTarget(0, &rt);
    if (SUCCEEDED(hrt) && rt != nullptr) {
        D3DSURFACE_DESC rd{};
        rt->GetDesc(&rd);
        logSurface("render-target", rd);
        rt->Release();
    }

    D3DVIEWPORT9 vp{};
    if (SUCCEEDED(device->GetViewport(&vp))) {
        BR_LOG_INFO("d3d9: viewport %ux%u x=%u y=%u minZ=%.2f maxZ=%.2f", vp.Width, vp.Height,
                    vp.X, vp.Y, vp.MinZ, vp.MaxZ);
    }
    logSurface("backbuffer", bb);

    if (bb.MultiSampleType != D3DMULTISAMPLE_NONE) {
        BR_LOG_INFO("d3d9: backbuffer is multisampled; GetRenderTargetData not supported");
        backbuffer->Release();
        return;
    }
    if (bb.Format != D3DFMT_X8R8G8B8 && bb.Format != D3DFMT_A8R8G8B8) {
        BR_LOG_INFO("d3d9: backbuffer fmt=%u not BMP-convertible yet", static_cast<unsigned>(bb.Format));
        backbuffer->Release();
        return;
    }

    IDirect3DSurface9* sysmem = nullptr;
    if (SUCCEEDED(device->CreateOffscreenPlainSurface(bb.Width, bb.Height, bb.Format,
                                                      D3DPOOL_SYSTEMMEM, &sysmem, nullptr)) &&
        sysmem != nullptr && SUCCEEDED(device->GetRenderTargetData(backbuffer, sysmem))) {
        D3DLOCKED_RECT locked{};
        if (SUCCEEDED(sysmem->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
            writeBmp32("d3d9_frame.bmp", static_cast<int>(bb.Width), static_cast<int>(bb.Height),
                       static_cast<const std::uint8_t*>(locked.pBits), locked.Pitch);
            g_captured.fetch_add(1, std::memory_order_relaxed);
            BR_LOG_INFO("d3d9: captured frame %ux%u -> d3d9_frame.bmp", bb.Width, bb.Height);
            sysmem->UnlockRect();
        }
        sysmem->Release();
    }
    backbuffer->Release();
}

// --- Mercer matte readback/reset (render thread, at Present) -----------------
// Reads the mask RT back to system memory (validation) and then clears the mask
// RT + its depth-stencil so the NEXT frame accumulates a clean Mercer-only matte.
void readbackMatte(IDirect3DDevice9* device) {
    if (device == nullptr || g_maskRT == nullptr || g_maskW == 0 || g_maskH == 0) return;
    IDirect3DSurface9* sys = nullptr;
    if (SUCCEEDED(device->CreateOffscreenPlainSurface(g_maskW, g_maskH, D3DFMT_A8R8G8B8,
                                                      D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        sys != nullptr && SUCCEEDED(device->GetRenderTargetData(g_maskRT, sys))) {
        D3DLOCKED_RECT lr{};
        if (SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            const std::uint8_t* base = static_cast<const std::uint8_t*>(lr.pBits);
            std::uint32_t alphaPixels = 0, colorPixels = 0;
            std::int32_t minx = 0x7FFFFFFF, miny = 0x7FFFFFFF, maxx = -1, maxy = -1;
            for (std::uint32_t y = 0; y < g_maskH; ++y) {
                const std::uint8_t* row = base + static_cast<std::size_t>(y) * lr.Pitch;
                for (std::uint32_t x = 0; x < g_maskW; ++x) {
                    const std::uint8_t* px = row + static_cast<std::size_t>(x) * 4;
                    const bool covered = (px[3] != 0) || px[0] || px[1] || px[2];
                    if (px[3] != 0) ++alphaPixels;
                    if (px[0] != 0 || px[1] != 0 || px[2] != 0) ++colorPixels;
                    if (covered) {
                        if (static_cast<std::int32_t>(x) < minx) minx = x;
                        if (static_cast<std::int32_t>(x) > maxx) maxx = x;
                        if (static_cast<std::int32_t>(y) < miny) miny = y;
                        if (static_cast<std::int32_t>(y) > maxy) maxy = y;
                    }
                }
            }
            g_matteBBox[0] = minx; g_matteBBox[1] = miny; g_matteBBox[2] = maxx; g_matteBBox[3] = maxy;
            writeBmp32("d3d9_mercer.bmp", static_cast<int>(g_maskW), static_cast<int>(g_maskH),
                       base, static_cast<int>(lr.Pitch));
            g_mattePixels.store(alphaPixels, std::memory_order_relaxed);
            g_matteFrames.fetch_add(1, std::memory_order_relaxed);
            BR_LOG_INFO("d3d9: matte %ux%u alphaPx=%u colorPx=%u bbox=(%d,%d)-(%d,%d) "
                        "-> d3d9_mercer.bmp",
                        g_maskW, g_maskH, alphaPixels, colorPixels, minx, miny, maxx, maxy);
            sys->UnlockRect();
        }
        sys->Release();
    }
}

void resetMatteTargets(IDirect3DDevice9* device) {
    if (device == nullptr || g_maskRT == nullptr || g_maskDS == nullptr) return;
    IDirect3DSurface9* rt0 = nullptr;
    IDirect3DSurface9* ds0 = nullptr;
    device->GetRenderTarget(0, &rt0);
    device->GetDepthStencilSurface(&ds0);
    device->SetRenderTarget(0, g_maskRT);
    device->SetDepthStencilSurface(g_maskDS);
    // Alpha = Mercer's coverage (none); green and blue = how much of the background the HUD
    // and the effects let through (all of it), see mirrorExtras.
    device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                  D3DCOLOR_ARGB(0, 0, 255, 255), 1.0f, 0);
    g_mirrorTouched = false;
    device->SetRenderTarget(0, rt0);
    device->SetDepthStencilSurface(ds0);   // null too, as MaskTargetScope does (a review, 11-29)
    if (rt0 != nullptr) rt0->Release();
    if (ds0 != nullptr) ds0->Release();
}

// GPU-side depth export: after the player-only draws, resolve the sampleable mask
// depth texture into a readable A8R8G8B8 target with a fixed-function fullscreen
// quad (depth ends up replicated in RGB). Depth export only when a depth texture
// was created (g_maskDepthTex).
struct MatteQuadVertex { float x, y, z, w, u, v; };

void resolveDepth(IDirect3DDevice9* device) {
    if (device == nullptr || g_maskDepthTex == nullptr || g_depthRT == nullptr) return;
    // Save every piece of state this pass touches (no render-state leakage).
    IDirect3DSurface9* rt0 = nullptr;
    IDirect3DSurface9* ds0 = nullptr;
    D3DVIEWPORT9 vp0{};
    DWORD fvf0 = 0;
    IDirect3DVertexShader9* vs0 = nullptr;
    IDirect3DPixelShader9* ps0 = nullptr;
    IDirect3DBaseTexture9* tex0 = nullptr;
    DWORD ssMin = 0, ssMag = 0, ssMip = 0;
    DWORD ts0Cop = 0, ts0Ca1 = 0, ts0Aop = 0, ts0Aa1 = 0, ts1Cop = 0, ts1Aop = 0;
    DWORD rsZ = 0, rsLight = 0, rsCull = 0, rsBlend = 0, rsFog = 0, rsStencil = 0;
    // A review, 11-29: the quad also needs these off/full, and DrawPrimitiveUP clears stream 0, so the
    // vertex declaration and stream 0 are put back as well.
    DWORD rsScissor = 0, rsColorWrite = 0, rsAlphaTest = 0, rsSrgb = 0;
    IDirect3DVertexDeclaration9* decl0 = nullptr;
    IDirect3DVertexBuffer9* vb0 = nullptr;
    UINT vbOffset0 = 0, vbStride0 = 0;
    // Our own state goes around the SetRenderState hook (a review, 11-29): through it the cull mode read
    // back (already flipped) was flipped a second time on the way back in.
    const auto setRS = [device](D3DRENDERSTATETYPE state, DWORD value) {
        if (g_origSetRenderState != nullptr) g_origSetRenderState(device, state, value);
        else device->SetRenderState(state, value);
    };
    device->GetRenderTarget(0, &rt0);
    device->GetDepthStencilSurface(&ds0);
    device->GetViewport(&vp0);
    device->GetFVF(&fvf0);
    device->GetVertexDeclaration(&decl0);
    device->GetStreamSource(0, &vb0, &vbOffset0, &vbStride0);
    device->GetVertexShader(&vs0);
    device->GetPixelShader(&ps0);
    device->GetTexture(0, &tex0);
    device->GetSamplerState(0, D3DSAMP_MINFILTER, &ssMin);
    device->GetSamplerState(0, D3DSAMP_MAGFILTER, &ssMag);
    device->GetSamplerState(0, D3DSAMP_MIPFILTER, &ssMip);
    device->GetTextureStageState(0, D3DTSS_COLOROP, &ts0Cop);
    device->GetTextureStageState(0, D3DTSS_COLORARG1, &ts0Ca1);
    device->GetTextureStageState(0, D3DTSS_ALPHAOP, &ts0Aop);
    device->GetTextureStageState(0, D3DTSS_ALPHAARG1, &ts0Aa1);
    device->GetTextureStageState(1, D3DTSS_COLOROP, &ts1Cop);
    device->GetTextureStageState(1, D3DTSS_ALPHAOP, &ts1Aop);
    device->GetRenderState(D3DRS_ZENABLE, &rsZ);
    device->GetRenderState(D3DRS_LIGHTING, &rsLight);
    device->GetRenderState(D3DRS_CULLMODE, &rsCull);
    device->GetRenderState(D3DRS_ALPHABLENDENABLE, &rsBlend);
    device->GetRenderState(D3DRS_FOGENABLE, &rsFog);
    device->GetRenderState(D3DRS_STENCILENABLE, &rsStencil);
    device->GetRenderState(D3DRS_SCISSORTESTENABLE, &rsScissor);
    device->GetRenderState(D3DRS_COLORWRITEENABLE, &rsColorWrite);
    device->GetRenderState(D3DRS_ALPHATESTENABLE, &rsAlphaTest);
    device->GetRenderState(D3DRS_SRGBWRITEENABLE, &rsSrgb);
    // Unbind the depth texture from the DS before sampling it as a texture.
    device->SetDepthStencilSurface(nullptr);
    device->SetRenderTarget(0, g_depthRT);
    D3DVIEWPORT9 vp{0, 0, g_maskW, g_maskH, 0.0f, 1.0f};
    device->SetViewport(&vp);

    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device->SetTexture(0, g_maskDepthTex);
    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    setRS(D3DRS_ZENABLE, FALSE);
    setRS(D3DRS_LIGHTING, FALSE);
    setRS(D3DRS_CULLMODE, D3DCULL_NONE);
    setRS(D3DRS_ALPHABLENDENABLE, FALSE);
    setRS(D3DRS_FOGENABLE, FALSE);
    setRS(D3DRS_STENCILENABLE, FALSE);
    setRS(D3DRS_SCISSORTESTENABLE, FALSE);
    setRS(D3DRS_COLORWRITEENABLE, 0xFu);
    setRS(D3DRS_ALPHATESTENABLE, FALSE);
    setRS(D3DRS_SRGBWRITEENABLE, FALSE);

    const float w = static_cast<float>(g_maskW);
    const float h = static_cast<float>(g_maskH);
    MatteQuadVertex v[4] = {
        {-0.5f, -0.5f, 0.0f, 1.0f, 0.0f, 0.0f},
        {w - 0.5f, -0.5f, 0.0f, 1.0f, 1.0f, 0.0f},
        {-0.5f, h - 0.5f, 0.0f, 1.0f, 0.0f, 1.0f},
        {w - 0.5f, h - 0.5f, 0.0f, 1.0f, 1.0f, 1.0f},
    };
    // The original, not our hooked DrawPrimitiveUP (no draw-lab / extras handling of our own quad).
    if (g_origDrawPrimitiveUP != nullptr) {
        g_origDrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, v, sizeof(MatteQuadVertex));
    } else {
        device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(MatteQuadVertex));
    }

    // Restore state exactly as found.
    device->SetTexture(0, tex0);
    device->SetSamplerState(0, D3DSAMP_MINFILTER, ssMin);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, ssMag);
    device->SetSamplerState(0, D3DSAMP_MIPFILTER, ssMip);
    device->SetTextureStageState(0, D3DTSS_COLOROP, ts0Cop);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, ts0Ca1);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, ts0Aop);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, ts0Aa1);
    device->SetTextureStageState(1, D3DTSS_COLOROP, ts1Cop);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, ts1Aop);
    setRS(D3DRS_ZENABLE, rsZ);
    setRS(D3DRS_LIGHTING, rsLight);
    setRS(D3DRS_CULLMODE, rsCull);
    setRS(D3DRS_ALPHABLENDENABLE, rsBlend);
    setRS(D3DRS_FOGENABLE, rsFog);
    setRS(D3DRS_STENCILENABLE, rsStencil);
    setRS(D3DRS_SCISSORTESTENABLE, rsScissor);
    setRS(D3DRS_COLORWRITEENABLE, rsColorWrite);
    setRS(D3DRS_ALPHATESTENABLE, rsAlphaTest);
    setRS(D3DRS_SRGBWRITEENABLE, rsSrgb);
    // The declaration first, then the FVF if one was set (GetFVF is 0 under a declaration).
    if (decl0 != nullptr) device->SetVertexDeclaration(decl0);
    if (fvf0 != 0) device->SetFVF(fvf0);
    device->SetStreamSource(0, vb0, vbOffset0, vbStride0);
    device->SetVertexShader(vs0);
    device->SetPixelShader(ps0);
    device->SetViewport(&vp0);
    device->SetRenderTarget(0, rt0);
    device->SetDepthStencilSurface(ds0);   // null too (a review, 11-29)
    if (decl0 != nullptr) decl0->Release();
    if (vb0 != nullptr) vb0->Release();
    if (tex0 != nullptr) tex0->Release();
    if (vs0 != nullptr) vs0->Release();
    if (ps0 != nullptr) ps0->Release();
    if (rt0 != nullptr) rt0->Release();
    if (ds0 != nullptr) ds0->Release();
}

// Reads the resolved depth target back. With R32F this is full float precision;
// with ARGB8 it is the old 8-bit path. Logs the float distribution (min/max/range,
// an 8-bucket histogram, covered count), 5 sample points down the bbox centre, and
// the matte/depth bounding boxes for spatial-alignment proof. Background (cleared,
// nothing drawn) is defined as depth == 1.0 and is excluded from "covered".
void readbackDepth(IDirect3DDevice9* device) {
    if (device == nullptr || g_depthRT == nullptr || g_maskW == 0) return;
    const bool isFloat = (g_depthRtFormat == D3DFMT_R32F);
    IDirect3DSurface9* sys = nullptr;
    if (FAILED(device->CreateOffscreenPlainSurface(g_maskW, g_maskH, g_depthRtFormat,
                                                   D3DPOOL_SYSTEMMEM, &sys, nullptr)) ||
        sys == nullptr || FAILED(device->GetRenderTargetData(g_depthRT, sys))) {
        if (sys != nullptr) sys->Release();
        return;
    }
    D3DLOCKED_RECT lr{};
    if (FAILED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        sys->Release();
        return;
    }
    const auto depthAt = [&](std::uint32_t x, std::uint32_t y) -> float {
        const std::uint8_t* row = static_cast<const std::uint8_t*>(lr.pBits) +
                                  static_cast<std::size_t>(y) * lr.Pitch;
        if (isFloat) {
            float d = 0.0f;
            std::memcpy(&d, row + static_cast<std::size_t>(x) * 4, 4);
            return d;
        }
        return static_cast<float>(row[static_cast<std::size_t>(x) * 4 + 2]) * (1.0f / 255.0f);
    };

    std::int32_t minx = 0x7FFFFFFF, miny = 0x7FFFFFFF, maxx = -1, maxy = -1;
    std::uint32_t covered = 0;
    float fmin = 1.0f, fmax = 0.0f;
    std::uint32_t hist[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    for (std::uint32_t y = 0; y < g_maskH; ++y) {
        for (std::uint32_t x = 0; x < g_maskW; ++x) {
            const float d = depthAt(x, y);
            if (d >= 1.0f) continue;  // background / far
            ++covered;
            if (d < fmin) fmin = d;
            if (d > fmax) fmax = d;
            if (static_cast<std::int32_t>(x) < minx) minx = static_cast<std::int32_t>(x);
            if (static_cast<std::int32_t>(x) > maxx) maxx = static_cast<std::int32_t>(x);
            if (static_cast<std::int32_t>(y) < miny) miny = static_cast<std::int32_t>(y);
            if (static_cast<std::int32_t>(y) > maxy) maxy = static_cast<std::int32_t>(y);
        }
    }
    // Histogram bucketed over the OBSERVED range [fmin, fmax] (a [0,1] bucket set
    // would collapse a character's few-percent depth spread into one bucket).
    if (covered > 0) {
        const float rng = (fmax > fmin) ? (fmax - fmin) : 1.0f;
        for (std::uint32_t y = 0; y < g_maskH; ++y) {
            for (std::uint32_t x = 0; x < g_maskW; ++x) {
                const float d = depthAt(x, y);
                if (d >= 1.0f) continue;
                int b = static_cast<int>((d - fmin) / rng * 8.0f);
                if (b < 0) b = 0;
                if (b > 7) b = 7;
                ++hist[b];
            }
        }
    }
    g_depthBBox[0] = minx; g_depthBBox[1] = miny; g_depthBBox[2] = maxx; g_depthBBox[3] = maxy;
    g_depthCovered.store(covered, std::memory_order_relaxed);
    g_depthMin.store(fmin, std::memory_order_relaxed);
    g_depthMax.store(fmax, std::memory_order_relaxed);

    // 5 sample points down the centre column of the covered region.
    float samples[5] = {0, 0, 0, 0, 0};
    if (maxx >= minx && maxy >= miny) {
        const std::uint32_t cx = static_cast<std::uint32_t>((minx + maxx) / 2);
        const std::uint32_t y0 = static_cast<std::uint32_t>(miny);
        const std::uint32_t y4 = static_cast<std::uint32_t>(maxy);
        samples[0] = depthAt(cx, y0);
        samples[1] = depthAt(cx, y0 + (y4 - y0) / 4);
        samples[2] = depthAt(cx, (y0 + y4) / 2);
        samples[3] = depthAt(cx, y4 - (y4 - y0) / 4);
        samples[4] = depthAt(cx, y4);
    }

    // Visual BMP from the depth (contrast-stretched over [fmin, fmax]).
    static std::uint8_t* vis = nullptr;
    static std::size_t visSize = 0;
    const std::size_t need = static_cast<std::size_t>(g_maskW) * g_maskH * 4u;
    if (vis == nullptr || visSize < need) {
        std::free(vis);
        vis = static_cast<std::uint8_t*>(std::malloc(need));
        visSize = need;
    }
    if (vis != nullptr) {
        const float range = (fmax > fmin) ? (fmax - fmin) : 1.0f;
        for (std::uint32_t y = 0; y < g_maskH; ++y) {
            std::uint8_t* dst = vis + static_cast<std::size_t>(y) * g_maskW * 4u;
            for (std::uint32_t x = 0; x < g_maskW; ++x) {
                const float d = depthAt(x, y);
                if (d >= 1.0f) {
                    dst[0] = dst[1] = dst[2] = 0; dst[3] = 0;
                } else {
                    const std::uint8_t v = static_cast<std::uint8_t>(
                        ((d - fmin) / range) * 255.0f + 0.5f);
                    dst[0] = dst[1] = dst[2] = v; dst[3] = 255;
                }
                dst += 4;
            }
        }
        writeBmp32("d3d9_mercer_depth.bmp", static_cast<int>(g_maskW), static_cast<int>(g_maskH),
                   vis, static_cast<int>(g_maskW * 4));
    }

    g_depthFrames.fetch_add(1, std::memory_order_relaxed);
    BR_LOG_INFO("d3d9: depth %s %ux%u covered=%u min=%.6f max=%.6f range=%.6f "
                "hist=[%u %u %u %u %u %u %u %u] samples=[%.4f %.4f %.4f %.4f %.4f]",
                isFloat ? "R32F" : "ARGB8", g_maskW, g_maskH, covered, fmin, fmax, fmax - fmin,
                hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7],
                samples[0], samples[1], samples[2], samples[3], samples[4]);
    BR_LOG_INFO("d3d9: align matteBBox=(%d,%d)-(%d,%d) depthBBox=(%d,%d)-(%d,%d)",
                g_matteBBox[0], g_matteBBox[1], g_matteBBox[2], g_matteBBox[3],
                minx, miny, maxx, maxy);
    sys->UnlockRect();
    sys->Release();
}

// Publishes the matte colour + resolved depth to the shared-memory transport
// ("Local\\ProtoGtaFrame") for the GTA-side compositor.
// SYSTEMMEM staging surfaces for publishMatte, reused across frames (render thread
// only). Creating + releasing three 2.3 MB surfaces every frame was a measurable part
// of the capture cost. Recreated when the device, size or format changes.
IDirect3DDevice9* g_stageDevice = nullptr;
IDirect3DSurface9* g_stageMask = nullptr;   // mask RT readback (coverage in A)
IDirect3DSurface9* g_stageColor = nullptr;  // downscaled main frame readback (shaded RGB)
IDirect3DSurface9* g_stageDepth = nullptr;  // depth resolve readback

IDirect3DSurface9* stagingSurface(IDirect3DDevice9* device, IDirect3DSurface9*& slot,
                                  D3DFORMAT format) {
    if (device != g_stageDevice) {
        for (IDirect3DSurface9** s : {&g_stageMask, &g_stageColor, &g_stageDepth}) {
            if (*s != nullptr) { (*s)->Release(); *s = nullptr; }
        }
        g_stageDevice = device;
    }
    if (slot != nullptr) {
        D3DSURFACE_DESC d{};
        if (SUCCEEDED(slot->GetDesc(&d)) && d.Width == g_maskW && d.Height == g_maskH &&
            d.Format == format) {
            return slot;
        }
        slot->Release();
        slot = nullptr;
    }
    if (FAILED(device->CreateOffscreenPlainSurface(g_maskW, g_maskH, format, D3DPOOL_SYSTEMMEM,
                                                   &slot, nullptr))) {
        slot = nullptr;
    }
    return slot;
}

// Capture-cost telemetry: time spent in resolveDepth + publishMatte, logged ~every 2 s.
std::uint64_t g_publishTicks = 0;
std::uint32_t g_publishCount = 0;

// The camera + flags that belong to one captured matte frame. Captured when the frame
// is copied, so a frame read back later still publishes the pose it was rendered with.
struct FrameCam {
    bool have = false;
    float camW[16] = {};
    float hfov = 0.0f, vfov = 0.0f, nearClip = 0.1f, farClip = 1000.0f, aspect = 1.6f;
    bool scoped = false;
    bool overrideFlag = false;
    float engineAspect = 0.0f;
    std::int32_t skel[kMaskSkelMax] = {};   // his joints with this camera (0 = none)
    int skelCount = 0;
};

FrameCam captureFrameCam() {
    FrameCam c;
    // Prefer the camera captured at the mask draw (same frame as the matte);
    // fall back to the live render-view camera if no snapshot exists.
    c.have = snapshotMaskCamera(c.camW, c.hfov, c.vfov, c.nearClip, c.farClip, c.aspect, c.skel, c.skelCount);
    if (!c.have) {
        c.have = bridge::hook::cameraWorldMatrix(c.camW) &&
                 bridge::hook::cameraProjectionParams(c.hfov, c.vfov, c.nearClip, c.farClip, c.aspect);
        static std::vector<std::int32_t> joints;
        bridge::hook::skeletonNow(joints);
        c.skelCount = joints.size() <= static_cast<std::size_t>(kMaskSkelMax) ? static_cast<int>(joints.size()) : 0;
        if (c.skelCount > 0) std::memcpy(c.skel, joints.data(), static_cast<std::size_t>(c.skelCount) * 4u);
    }
    c.scoped = bridge::hook::cameraScopedActive();
    // "Cameras coincide" (identity warp in the compositor): GTA's camera was fed into the
    // guest (override), or GTA's camera follows this very camera (takeover).
    c.overrideFlag = (bridge::hook::cameraOverrideActive() && !c.scoped) ||
                     bridge::hook::hostFollowsCamera();
    c.engineAspect = g_engineAspect.load(std::memory_order_relaxed);
    return c;
}

// Per-stage capture timing (QPC ticks, render thread), logged with the cost line:
// 0 resolveDepth, 1 queue (GPU copies / readback issue), 2 readback wait (copy + lock),
// 3 hole fill, 4 shared-memory publish.
constexpr int kStages = 5;
std::uint64_t g_stageTicks[kStages] = {};

std::uint64_t qpcNow() {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return static_cast<std::uint64_t>(t.QuadPart);
}

// --- Everything else Prototype draws (prototype_matte_extras.txt, on unless "0") -------------
// In the void world Prototype's frame is Mercer, his effects and the HUD over ONE flat colour
// (the fog: no city, no sky in view). So whatever differs from that colour is something
// Prototype drew, and it goes into the exported frame next to the Mercer mask:
//   * the background colour is the most common colour of the frame (a coarse grid of samples);
//     if nothing fills a quarter of the frame the world is in view and the extras are left out;
//   * a pixel's coverage is the smallest alpha that explains its colour as "something over the
//     background" (colour-to-alpha), and its colour is that something, so glows and sprays
//     keep their soft edges;
//   * these pixels have no depth of their own. Where the HUD drew, and in the HUD's corner
//     where no effect drew, they get depth 0 (always in front); anywhere else Mercer's nearest
//     depth (an effect is hidden by what hides him);
//   * the radar is left out: it is a map of Manhattan.
std::atomic<bool> g_matteExtras{true};
std::atomic<std::uint32_t> g_extraPixels{0};   // extras in the last composed frame
std::atomic<std::uint32_t> g_extraBg{0};       // background colour used (0xRRGGBB), 0 = none
constexpr int kKeyDead = 10;                   // colour steps from the background that are still background
constexpr float kExtraMinAlpha = 0.10f;
constexpr float kCoveredMinAlpha = 0.02f;
// Screen areas, as fractions of the frame (x0, y0, x1, y1).
constexpr float kRadarRect[4] = {0.03f, 0.64f, 0.25f, 0.99f};
constexpr float kHudRect[4] = {0.02f, 0.03f, 0.48f, 0.20f};

// Most common colour of a locked A8R8G8B8 frame (bg = B, G, R). False when no colour fills a
// quarter of the samples.
bool frameBackground(const D3DLOCKED_RECT& lr, std::uint32_t W, std::uint32_t H, float bg[3]) {
    static std::vector<std::uint16_t> hist;
    hist.assign(32768, 0);
    std::uint32_t total = 0, bestBin = 0, bestCount = 0;
    for (std::uint32_t y = 4; y < H; y += 12) {
        const std::uint8_t* row = static_cast<const std::uint8_t*>(lr.pBits) + static_cast<std::size_t>(y) * lr.Pitch;
        for (std::uint32_t x = 4; x < W; x += 12) {
            const std::uint8_t* px = row + x * 4;
            const std::uint32_t bin = (px[0] >> 3) | ((px[1] >> 3) << 5) | ((px[2] >> 3) << 10);
            const std::uint16_t n = ++hist[bin];
            ++total;
            if (n > bestCount) {
                bestCount = n;
                bestBin = bin;
            }
        }
    }
    if (total == 0 || bestCount * 4 < total) return false;
    double sum[3] = {0, 0, 0};
    std::uint32_t n = 0;
    for (std::uint32_t y = 4; y < H; y += 12) {
        const std::uint8_t* row = static_cast<const std::uint8_t*>(lr.pBits) + static_cast<std::size_t>(y) * lr.Pitch;
        for (std::uint32_t x = 4; x < W; x += 12) {
            const std::uint8_t* px = row + x * 4;
            if (((px[0] >> 3) | ((px[1] >> 3) << 5) | ((px[2] >> 3) << 10)) != bestBin) continue;
            sum[0] += px[0];
            sum[1] += px[1];
            sum[2] += px[2];
            ++n;
        }
    }
    for (int c = 0; c < 3; ++c) bg[c] = static_cast<float>(sum[c] / n);
    return true;
}

// Composes the published colour frame from CPU-side copies and publishes it with `cam`.
// colSys: mask readback (coverage in A - the mask RGB is a flat WHITE matte - its RGB is
// replaced in place by the shaded colour). mainSys: the downscaled main frame (Mercer left
// visible in the main pass), or null to keep the mask RGB. depSys: depth.
void composeAndPublish(IDirect3DSurface9* colSys, IDirect3DSurface9* mainSys,
                       IDirect3DSurface9* depSys, const FrameCam& cam) {
    const bool depthIsFloat = (g_depthRtFormat == D3DFMT_R32F);
    const std::uint64_t tFill = qpcNow();
    if (mainSys != nullptr) {
        D3DLOCKED_RECT mr{};
        if (SUCCEEDED(mainSys->LockRect(&mr, nullptr, D3DLOCK_READONLY))) {
            D3DLOCKED_RECT cr0{};
            if (SUCCEEDED(colSys->LockRect(&cr0, nullptr, 0))) {
                const std::uint32_t W = g_maskW, H = g_maskH;
                // 1. Coverage bounding box (mask alpha > 128). Everything outside it is
                //    background, so the hole fill only has to run inside it.
                std::uint32_t x0 = W, y0 = H, x1 = 0, y1 = 0;
                for (std::uint32_t ry = 0; ry < H; ++ry) {
                    const std::uint8_t* arow = static_cast<const std::uint8_t*>(cr0.pBits) +
                                               static_cast<std::size_t>(ry) * cr0.Pitch + 3;
                    for (std::uint32_t rx = 0; rx < W; ++rx) {
                        if (arow[rx * 4] > 128) {
                            if (rx < x0) x0 = rx;
                            if (rx > x1) x1 = rx;
                            if (ry < y0) y0 = ry;
                            if (ry > y1) y1 = ry;
                        }
                    }
                }
                // 2. Flood-fill the OUTSIDE over coverage==0, seeded from the border of the
                //    bbox grown by 1 px (clamped to the frame). That ring is background, so any
                //    route in from the frame edge enters through it: whatever background stays
                //    unreached is an interior hole (a body part the mask pass missed) and is
                //    filled so the silhouette is not see-through. Same result as a whole-frame
                //    fill, at the cost of the bbox instead of the frame.
                const bool any = (x0 <= x1 && y0 <= y1);
                const std::uint32_t ex0 = any ? (x0 > 0 ? x0 - 1 : 0) : 0;
                const std::uint32_t ey0 = any ? (y0 > 0 ? y0 - 1 : 0) : 0;
                const std::uint32_t ex1 = any ? (x1 + 1 < W ? x1 + 1 : W - 1) : 0;
                const std::uint32_t ey1 = any ? (y1 + 1 < H ? y1 + 1 : H - 1) : 0;
                const std::uint32_t EW = ex1 - ex0 + 1, EH = ey1 - ey0 + 1;
                // Scratch buffers reused across frames (render thread only), bbox-sized.
                static std::vector<std::uint8_t> cov;
                static std::vector<std::uint8_t> outside;
                static std::vector<std::uint32_t> stack;
                if (any) {
                    cov.resize(static_cast<std::size_t>(EW) * EH);
                    for (std::uint32_t ry = 0; ry < EH; ++ry) {
                        const std::uint8_t* arow = static_cast<const std::uint8_t*>(cr0.pBits) +
                                                   static_cast<std::size_t>(ey0 + ry) * cr0.Pitch +
                                                   static_cast<std::size_t>(ex0) * 4 + 3;
                        for (std::uint32_t rx = 0; rx < EW; ++rx) {
                            cov[static_cast<std::size_t>(ry) * EW + rx] = (arow[rx * 4] > 128) ? 1 : 0;
                        }
                    }
                    outside.assign(cov.size(), 0);
                    stack.clear();
                    auto pushBg = [&](std::uint32_t x, std::uint32_t y) {
                        const std::size_t i = static_cast<std::size_t>(y) * EW + x;
                        if (!cov[i] && !outside[i]) {
                            outside[i] = 1;
                            stack.push_back(static_cast<std::uint32_t>(i));
                        }
                    };
                    for (std::uint32_t x = 0; x < EW; ++x) { pushBg(x, 0); pushBg(x, EH - 1); }
                    for (std::uint32_t y = 0; y < EH; ++y) { pushBg(0, y); pushBg(EW - 1, y); }
                    while (!stack.empty()) {
                        const std::uint32_t i = stack.back(); stack.pop_back();
                        const std::uint32_t x = i % EW, y = i / EW;
                        if (x > 0) pushBg(x - 1, y);
                        if (x + 1 < EW) pushBg(x + 1, y);
                        if (y > 0) pushBg(x, y - 1);
                        if (y + 1 < EH) pushBg(x, y + 1);
                    }
                }
                // 3. Write: solid (coverage OR interior hole) takes the main-frame RGB. The rest
                //    is either background (blacked out) or one of the extras (see above).
                float bg[3] = {0, 0, 0};
                const bool wantExtras = depthIsFloat && g_matteExtras.load(std::memory_order_relaxed);
                const bool haveBg = wantExtras && frameBackground(mr, W, H, bg);
                D3DLOCKED_RECT zr{};
                const bool depthOpen = haveBg && SUCCEEDED(depSys->LockRect(&zr, nullptr, 0));
                // Mercer's nearest depth in this frame; the last one known while he is out of view.
                static float s_refDepth = 1.0f;
                if (depthOpen && any) {
                    float nearest = 1.0f;
                    for (std::uint32_t ry = 0; ry < EH; ++ry) {
                        const float* z = reinterpret_cast<const float*>(static_cast<const std::uint8_t*>(zr.pBits) +
                                                                        static_cast<std::size_t>(ey0 + ry) * zr.Pitch) + ex0;
                        for (std::uint32_t rx = 0; rx < EW; ++rx) {
                            if (cov[static_cast<std::size_t>(ry) * EW + rx] && z[rx] < nearest) nearest = z[rx];
                        }
                    }
                    if (nearest < 1.0f) s_refDepth = nearest;
                }
                // An effect with no depth of its own (smoke, dust: blended, no z write) takes his
                // depth - except over the ground in front of him. Seen in GTA (Devastators): their
                // smoke ended in a straight line at his feet, because below them the screen shows
                // GTA ground nearer than he is. Where a pixel's ray meets the plane of his feet
                // before reaching his depth, the effect takes that ground point's depth (pulled
                // kGroundPull towards the camera), so GTA's ground no longer hides it while a wall
                // between the camera and him still does.
                constexpr float kGroundPull = 0.4f;
                constexpr float kGroundMinCovered = 0.08f;
                bool groundOk = false;
                float gP0 = 1.0f, gP5 = 1.0f, gA = 0.0f, gB = 0.0f, refZ = 0.0f, gFeet = 0.0f;
                if (depthOpen && cam.have && cam.farClip > cam.nearClip && s_refDepth < 1.0f) {
                    Vec3 feet{};
                    const float tw = std::tan(cam.hfov * 0.5f), th = std::tan(cam.vfov * 0.5f);
                    gP0 = tw > 1e-6f ? 1.0f / tw : 1.0f;
                    gP5 = th > 1e-6f ? 1.0f / th : 1.0f;
                    if (cam.scoped && cam.engineAspect > 0.1f) gP5 = gP0 * cam.engineAspect;
                    gA = cam.farClip / (cam.farClip - cam.nearClip);
                    gB = -(cam.nearClip * cam.farClip) / (cam.farClip - cam.nearClip);
                    // window depth d = gA + gB / z  ->  z = gB / (d - gA)
                    refZ = (s_refDepth - gA) != 0.0f ? gB / (s_refDepth - gA) : 0.0f;
                    groundOk = refZ > cam.nearClip && bridge::hook::playerPosition(feet) && feet.y < cam.camW[13];
                    gFeet = feet.y;
                }
                // The depth of the ground under pixel (rx, ry), or 1 where its ray does not meet
                // the plane of his feet in front of him.
                auto groundDepth = [&](std::uint32_t rx, std::uint32_t ry) -> float {
                    const float vx = ((static_cast<float>(rx) + 0.5f) / static_cast<float>(W) * 2.0f - 1.0f) / gP0;
                    const float vy = (1.0f - (static_cast<float>(ry) + 0.5f) / static_cast<float>(H) * 2.0f) / gP5;
                    const float dirY = vx * cam.camW[1] + vy * cam.camW[5] + cam.camW[9];  // world up per unit forward
                    if (dirY >= -1e-4f) return 1.0f;
                    const float z = (gFeet - cam.camW[13]) / dirY - kGroundPull;
                    if (z >= refZ || z <= cam.nearClip) return 1.0f;
                    return gA + gB / z;
                };
                const int bgI[3] = {static_cast<int>(bg[0] + 0.5f), static_cast<int>(bg[1] + 0.5f),
                                    static_cast<int>(bg[2] + 0.5f)};
                const bool blackBg = depthOpen && bgI[0] <= 2 && bgI[1] <= 2 && bgI[2] <= 2;
                const std::uint32_t radar[4] = {static_cast<std::uint32_t>(kRadarRect[0] * W), static_cast<std::uint32_t>(kRadarRect[1] * H),
                                                static_cast<std::uint32_t>(kRadarRect[2] * W), static_cast<std::uint32_t>(kRadarRect[3] * H)};
                const std::uint32_t hud[4] = {static_cast<std::uint32_t>(kHudRect[0] * W), static_cast<std::uint32_t>(kHudRect[1] * H),
                                              static_cast<std::uint32_t>(kHudRect[2] * W), static_cast<std::uint32_t>(kHudRect[3] * H)};
                std::uint32_t extraCount = 0;
                for (std::uint32_t ry = 0; ry < H; ++ry) {
                    const std::uint8_t* srow = static_cast<const std::uint8_t*>(mr.pBits) +
                                               static_cast<std::size_t>(ry) * mr.Pitch;
                    std::uint8_t* drow = static_cast<std::uint8_t*>(cr0.pBits) +
                                         static_cast<std::size_t>(ry) * cr0.Pitch;
                    float* zrow = depthOpen ? reinterpret_cast<float*>(static_cast<std::uint8_t*>(zr.pBits) +
                                                                       static_cast<std::size_t>(ry) * zr.Pitch)
                                            : nullptr;
                    const bool rowIn = any && ry >= ey0 && ry <= ey1;
                    if (!rowIn && zrow == nullptr) {
                        std::memset(drow, 0, static_cast<std::size_t>(W) * 4);
                        continue;
                    }
                    const bool radarRow = ry >= radar[1] && ry <= radar[3];
                    const bool hudRow = ry >= hud[1] && ry <= hud[3];
                    for (std::uint32_t rx = 0; rx < W; ++rx) {
                        const std::uint8_t* sp = srow + rx * 4;
                        std::uint8_t* dp = drow + rx * 4;
                        // Most of the frame is the black background with nothing drawn over it
                        // (mask pixel untouched since its clear): two pixels per test.
                        if (blackBg && rx + 1 < W && !(rowIn && rx + 1 >= ex0 && rx <= ex1)) {
                            std::uint64_t mask2, main2;
                            std::memcpy(&mask2, dp, 8);
                            std::memcpy(&main2, sp, 8);
                            // ...and no opaque mesh wrote its depth here (seen 11-28: the critical-mass
                            // Groundspike's spikes drawn near-black over the black background were let
                            // through as background - GTA showed the street where the spikes stood).
                            const bool noDepth = zrow == nullptr || (zrow[rx] >= 1.0f && zrow[rx + 1] >= 1.0f);
                            if (noDepth && mask2 == 0x0000FFFF0000FFFFull && (main2 & 0x00F8F8F800F8F8F8ull) == 0) {
                                std::memset(dp, 0, 8);
                                ++rx;
                                continue;
                            }
                        }
                        if (rowIn && rx >= ex0 && rx <= ex1) {
                            const std::size_t i = static_cast<std::size_t>(ry - ey0) * EW + (rx - ex0);
                            if (cov[i] || !outside[i]) {
                                dp[0] = sp[0];
                                dp[1] = sp[1];
                                dp[2] = sp[2];
                                dp[3] = 0xFF;
                                continue;
                            }
                        }
                        // How much of the background the effects (blue) and the HUD (green) drawn
                        // here let through: exact where their draws were mirrored, 255 elsewhere.
                        const std::uint32_t throughFx = dp[0], throughHud = dp[1], radarMark = dp[2];
                        dp[0] = dp[1] = dp[2] = dp[3] = 0;
                        if (zrow == nullptr) continue;
                        // The radar's corner: nothing of the HUD from here (it is a map of
                        // Manhattan) - only where the HUD drew; Mercer and every effect there stay
                        // (was: also every pixel no mirrored effect covered, which cut the additive
                        // ones - tendrils, glows - out of the whole corner).
                        const bool inRadar = radarRow && rx >= radar[0] && rx <= radar[2];
                        if (inRadar && (throughHud < 250 || radarMark > 127)) continue;
                        // An opaque mesh (a spike, debris: see mirrorExtras) wrote its own depth here: it
                        // covers the pixel whatever its colour - a black spike is not the black background.
                        const bool opaqueMesh = zrow[rx] < 1.0f;
                        const float covered = opaqueMesh ? 1.0f : 1.0f - static_cast<float>(throughFx * throughHud) * (1.0f / 65025.0f);
                        const int d0 = sp[0] - bgI[0], d1 = sp[1] - bgI[1], d2 = sp[2] - bgI[2];
                        if (covered < 0.02f && std::abs(d0) <= kKeyDead && std::abs(d1) <= kKeyDead &&
                            std::abs(d2) <= kKeyDead) {
                            continue;
                        }
                        // At least what was drawn over the pixel; more if the colour says so (the
                        // smallest alpha for which colour = background * (1 - a) + something * a).
                        // A channel within the dead zone says nothing: without this a covered
                        // pixel a shade darker than a black background "needed" alpha 1 (seen in
                        // the real game as black bars where the health bar's soft halo is).
                        float a = covered;
                        for (int c = 0; c < 3; ++c) {
                            const float diff = static_cast<float>(sp[c]) - bg[c];
                            if (std::fabs(diff) <= static_cast<float>(kKeyDead)) continue;
                            const float room = diff > 0.0f ? 255.0f - bg[c] : bg[c];
                            const float need = room > 1.0f ? std::fabs(diff) / room : 1.0f;
                            if (need > a) a = need;
                        }
                        // A measured coverage is exact down to a few steps (a cloud fades out
                        // instead of ending at a line); a keyed one needs the margin.
                        if (a < kCoveredMinAlpha || (covered < kCoveredMinAlpha && a < kExtraMinAlpha)) continue;
                        if (a > 1.0f) a = 1.0f;
                        for (int c = 0; c < 3; ++c) {
                            const float v = bg[c] + (static_cast<float>(sp[c]) - bg[c]) / a;
                            dp[c] = static_cast<std::uint8_t>(v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v));
                        }
                        dp[3] = static_cast<std::uint8_t>(a * 255.0f);
                        // In front: where the HUD drew, and in the HUD's corner what only the colour
                        // key found (the health bar's halo). Not an effect or a near mesh there: seen
                        // in GTA, Groundspike's spikes and smoke showed through a wall in that corner.
                        const bool hudCorner = hudRow && rx >= hud[0] && rx <= hud[2] && throughFx >= 250;
                        // Its own depth where it wrote one (an opaque mesh, see mirrorExtras), else his.
                        if (throughHud < 250 || hudCorner) {
                            zrow[rx] = 0.0f;
                        } else if (zrow[rx] >= 1.0f) {
                            // Only where the effect's own draw measured coverage: what only the
                            // colour key found (the faint fill of an additive particle's quad)
                            // showed as pale rectangles over the ground in the first try.
                            const float g = (groundOk && covered >= kGroundMinCovered) ? groundDepth(rx, ry) : 1.0f;
                            zrow[rx] = g < s_refDepth ? g : s_refDepth;
                        }
                        ++extraCount;
                    }
                }
                if (depthOpen) depSys->UnlockRect();
                // Prototype's pause menu (F5 in GTA): it draws as plain picture, none of it Mercer, an effect
                // or a mirrored HUD draw, so the matte left it all out (seen 11-29: "PROTOTYPE PAUSE MENU DOESNT
                // SHOW UP"). While it is open the whole frame goes out, in front of everything (depth 0), at
                // alpha 254 - an extra, not Mercer's own pixels.
                if (g_menuShown.load(std::memory_order_relaxed)) {
                    D3DLOCKED_RECT zm{};
                    const bool zOpen = SUCCEEDED(depSys->LockRect(&zm, nullptr, 0));
                    for (std::uint32_t ry = 0; ry < H; ++ry) {
                        const std::uint8_t* srow = static_cast<const std::uint8_t*>(mr.pBits) + static_cast<std::size_t>(ry) * mr.Pitch;
                        std::uint8_t* drow = static_cast<std::uint8_t*>(cr0.pBits) + static_cast<std::size_t>(ry) * cr0.Pitch;
                        for (std::uint32_t rx = 0; rx < W; ++rx) {
                            drow[rx * 4 + 0] = srow[rx * 4 + 0];
                            drow[rx * 4 + 1] = srow[rx * 4 + 1];
                            drow[rx * 4 + 2] = srow[rx * 4 + 2];
                            drow[rx * 4 + 3] = 254;
                        }
                        if (zOpen && depthIsFloat) {
                            float* z = reinterpret_cast<float*>(static_cast<std::uint8_t*>(zm.pBits) + static_cast<std::size_t>(ry) * zm.Pitch);
                            for (std::uint32_t rx = 0; rx < W; ++rx) z[rx] = 0.0f;
                        }
                    }
                    if (zOpen) depSys->UnlockRect();
                    extraCount = W * H;
                }
                g_extraPixels.store(extraCount, std::memory_order_relaxed);
                g_extraBg.store(haveBg ? (static_cast<std::uint32_t>(bgI[2]) << 16) | (static_cast<std::uint32_t>(bgI[1]) << 8) |
                                             static_cast<std::uint32_t>(bgI[0])
                                       : 0u,
                                std::memory_order_relaxed);
                colSys->UnlockRect();
            }
            mainSys->UnlockRect();
        }
    }
    const std::uint64_t tPub = qpcNow();
    g_stageTicks[3] += tPub - tFill;
    D3DLOCKED_RECT cr{}, dr{};
    if (SUCCEEDED(colSys->LockRect(&cr, nullptr, D3DLOCK_READONLY))) {
        if (SUCCEEDED(depSys->LockRect(&dr, nullptr, D3DLOCK_READONLY))) {
            const float* camW = cam.camW;
            const float hfov = cam.hfov, vfov = cam.vfov, nearClip = cam.nearClip,
                        farClip = cam.farClip, aspect = cam.aspect;
            float view[16] = {0}, proj[16] = {0};
            float cx = 0, cy = 0, cz = 0;
            if (cam.have) {
                const float rx = camW[0], ry = camW[1], rz = camW[2];
                const float ux = camW[4], uy = camW[5], uz = camW[6];
                const float fx = camW[8], fy = camW[9], fz = camW[10];
                const float tx = camW[12], ty = camW[13], tz = camW[14];
                cx = tx; cy = ty; cz = tz;
                // view = inverse of the rigid world transform (row-vector, row-major).
                view[0] = rx; view[1] = ux; view[2] = fx; view[3] = 0.0f;
                view[4] = ry; view[5] = uy; view[6] = fy; view[7] = 0.0f;
                view[8] = rz; view[9] = uz; view[10] = fz; view[11] = 0.0f;
                view[12] = -(rx * tx + ry * ty + rz * tz);
                view[13] = -(ux * tx + uy * ty + uz * tz);
                view[14] = -(fx * tx + fy * ty + fz * tz);
                view[15] = 1.0f;
                // projection (D3D perspective, row-major) from vfov/hfov + near/far.
                const float th = std::tan(vfov * 0.5f);
                const float tw = std::tan(hfov * 0.5f);
                proj[0] = (tw > 1e-6f) ? (1.0f / tw) : 1.0f;
                proj[5] = (th > 1e-6f) ? (1.0f / th) : 1.0f;
                // Scoped mode: the engine pairs the forced hfov with its OWN viewport aspect,
                // so the guest's real vertical scale is aspect_engine * (1/tan(hfov/2)) rather
                // than GTA's vfov. Publish the actual values so the compositor's reprojection
                // (GuestTan) matches the render.
                if (cam.scoped && proj[0] > 1e-6f) {
                    const float ea = cam.engineAspect;
                    if (ea > 0.1f) proj[5] = proj[0] * ea;
                }
                proj[10] = farClip / (farClip - nearClip);
                proj[11] = 1.0f;
                proj[14] = -(nearClip * farClip) / (farClip - nearClip);
                proj[15] = 0.0f;
            }
            const bool ok = bridge::frame_export::publish(
                static_cast<const std::uint8_t*>(cr.pBits), cr.Pitch,
                dr.pBits, dr.Pitch, depthIsFloat, view, proj, cx, cy, cz,
                nearClip, farClip, hfov, aspect, cam.skel, cam.skelCount,
                cam.overrideFlag || g_menuShown.load(std::memory_order_relaxed),   // the menu: laid straight over the screen
                g_maskW, g_maskH);
            if (ok) g_exportFrames.fetch_add(1, std::memory_order_relaxed);
            depSys->UnlockRect();
        }
        colSys->UnlockRect();
    }
    g_stageTicks[4] += qpcNow() - tPub;
}

// Reads the mask / colour / depth render targets back into the cached staging surfaces
// right now (stalls until the copies land) and publishes them with `cam`.
// colorSrc may be null (mask RGB fallback).
void publishFromSurfaces(IDirect3DDevice9* device, IDirect3DSurface9* maskSrc,
                         IDirect3DSurface9* colorSrc, IDirect3DSurface9* depthSrc,
                         const FrameCam& cam) {
    const std::uint64_t t = qpcNow();
    IDirect3DSurface9* colSys = stagingSurface(device, g_stageMask, D3DFMT_A8R8G8B8);
    if (colSys == nullptr || FAILED(device->GetRenderTargetData(maskSrc, colSys))) return;
    IDirect3DSurface9* mainSys = nullptr;
    if (colorSrc != nullptr) {
        mainSys = stagingSurface(device, g_stageColor, D3DFMT_A8R8G8B8);
        if (mainSys != nullptr && FAILED(device->GetRenderTargetData(colorSrc, mainSys))) {
            mainSys = nullptr;
        }
    }
    IDirect3DSurface9* depSys = stagingSurface(device, g_stageDepth, g_depthRtFormat);
    if (depSys == nullptr || FAILED(device->GetRenderTargetData(depthSrc, depSys))) return;
    // The copies complete in order, so once the depth (issued last) can be locked, all
    // three have landed; count that wait as readback time.
    D3DLOCKED_RECT probe{};
    if (SUCCEEDED(depSys->LockRect(&probe, nullptr, D3DLOCK_READONLY))) depSys->UnlockRect();
    g_stageTicks[2] += qpcNow() - t;
    composeAndPublish(colSys, mainSys, depSys, cam);
    // colSys / mainSys / depSys are the cached staging surfaces: not released here.
}

// Synchronous path (prototype_readback.txt = sync, and the fallback): reads this frame's
// targets back immediately, stalling the render thread until the GPU has drained.
void publishMatte(IDirect3DDevice9* device) {
    if (device == nullptr || g_maskRT == nullptr || g_depthRT == nullptr || g_maskW == 0) return;
    if (!bridge::frame_export::active()) return;
    bool colorOk = false;
    IDirect3DSurface9* backbuffer = nullptr;
    if (g_colorRT != nullptr &&
        SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)) &&
        backbuffer != nullptr) {
        colorOk = SUCCEEDED(device->StretchRect(backbuffer, nullptr, g_colorRT, nullptr,
                                                D3DTEXF_LINEAR));
    }
    if (backbuffer != nullptr) backbuffer->Release();
    publishFromSurfaces(device, g_maskRT, colorOk ? g_colorRT : nullptr, g_depthRT,
                        captureFrameCam());
}

// --- Deferred readback ----------------------------------------------------------------
// The universal-modder Minecraft x GTA V passthrough pattern (three slots, asynchronous
// GPU readback). Reading this frame's targets back synchronously stalls the render thread
// until the GPU has finished the frame (~10 ms/frame here). Instead, each frame's
// GPU->CPU copies are QUEUED into one of three slots of SYSTEMMEM surfaces together with
// that frame's camera, and a slot from an earlier frame is only locked once its copies
// have landed. Costs ~1 guest frame of latency; each frame still publishes the camera it
// was rendered with.
// Measured 2026-10-06 (960x600 mask): capture 13 ms -> ~3 ms/frame, Prototype 55 -> 64 fps.
// A GPU-side variant (StretchRect into RT slots + event queries, then GetRenderTargetData
// on a finished slot) gained nothing on this driver: GetRenderTargetData waits for all
// queued work regardless of which surface it reads.
// prototype_readback.txt: "sync" (or "0") = the synchronous path; default deferred.
constexpr int kReadbackSlots = 3;
enum ReadbackMode { kReadbackSync = 0, kReadbackDeferred = 1 };
std::atomic<int> g_readbackMode{kReadbackDeferred};
std::uint32_t g_asyncPublished = 0;
std::uint32_t g_asyncDropped = 0;  // slot overwritten before its copies landed
std::uint32_t g_asyncIdle = 0;     // frames where no earlier slot had landed yet

struct DeferredSlot {
    IDirect3DSurface9* colorRT = nullptr;  // GPU downscale of the backbuffer (copy source)
    IDirect3DSurface9* maskSys = nullptr;
    IDirect3DSurface9* colorSys = nullptr;
    IDirect3DSurface9* depthSys = nullptr;
    bool pending = false;
    bool hasColor = false;
    std::uint64_t seq = 0;
    FrameCam cam;
};
DeferredSlot g_dslots[kReadbackSlots];
IDirect3DDevice9* g_dslotDevice = nullptr;
std::uint32_t g_dslotW = 0;
std::uint32_t g_dslotH = 0;
D3DFORMAT g_dslotDepthFormat = D3DFMT_UNKNOWN;
std::uint64_t g_dslotSeq = 0;
bool g_deferredBroken = false;
// A review, 11-29: one transient failure used to latch the synchronous path for the session. Now the
// slots are made again this long after a failure (and on a device Reset).
std::uint64_t g_deferredRetryMs = 0;
constexpr std::uint64_t kDeferredRetryMs = 5000;

void markDeferredBroken() {
    g_deferredBroken = true;
    g_deferredRetryMs = nowMs() + kDeferredRetryMs;
}

void releaseDeferredSlots() {
    for (DeferredSlot& s : g_dslots) {
        if (s.colorRT != nullptr) s.colorRT->Release();
        if (s.maskSys != nullptr) s.maskSys->Release();
        if (s.colorSys != nullptr) s.colorSys->Release();
        if (s.depthSys != nullptr) s.depthSys->Release();
        s = DeferredSlot{};
    }
    g_dslotDevice = nullptr;
}

bool ensureDeferredSlots(IDirect3DDevice9* device) {
    if (device == g_dslotDevice && g_dslotW == g_maskW && g_dslotH == g_maskH &&
        g_dslotDepthFormat == g_depthRtFormat && g_dslots[0].maskSys != nullptr) {
        return true;
    }
    releaseDeferredSlots();
    for (DeferredSlot& s : g_dslots) {
        if (FAILED(device->CreateRenderTarget(g_maskW, g_maskH, D3DFMT_A8R8G8B8,
                                              D3DMULTISAMPLE_NONE, 0, FALSE, &s.colorRT,
                                              nullptr)) ||
            FAILED(device->CreateOffscreenPlainSurface(g_maskW, g_maskH, D3DFMT_A8R8G8B8,
                                                       D3DPOOL_SYSTEMMEM, &s.maskSys, nullptr)) ||
            FAILED(device->CreateOffscreenPlainSurface(g_maskW, g_maskH, D3DFMT_A8R8G8B8,
                                                       D3DPOOL_SYSTEMMEM, &s.colorSys, nullptr)) ||
            FAILED(device->CreateOffscreenPlainSurface(g_maskW, g_maskH, g_depthRtFormat,
                                                       D3DPOOL_SYSTEMMEM, &s.depthSys, nullptr))) {
            BR_LOG_WARN("d3d9: deferred readback slots unavailable; synchronous readback for %llu ms",
                        static_cast<unsigned long long>(kDeferredRetryMs));
            releaseDeferredSlots();
            markDeferredBroken();
            return false;
        }
    }
    g_dslotDevice = device;
    g_dslotW = g_maskW;
    g_dslotH = g_maskH;
    g_dslotDepthFormat = g_depthRtFormat;
    g_dslotSeq = 0;
    BR_LOG_INFO("d3d9: deferred readback ready: %d slots %ux%u depthFmt=0x%X", kReadbackSlots,
                g_maskW, g_maskH, static_cast<unsigned>(g_depthRtFormat));
    return true;
}

// True once the slot's copies have landed (the depth copy is issued last and copies
// complete in order). Never waits.
bool deferredSlotReady(DeferredSlot& s) {
    D3DLOCKED_RECT lr{};
    if (FAILED(s.depthSys->LockRect(&lr, nullptr, D3DLOCK_READONLY | D3DLOCK_DONOTWAIT))) {
        return false;
    }
    s.depthSys->UnlockRect();
    return true;
}

void publishMatteDeferred(IDirect3DDevice9* device) {
    if (device == nullptr || g_maskRT == nullptr || g_depthRT == nullptr || g_maskW == 0) return;
    if (!bridge::frame_export::active()) return;
    if (g_deferredBroken || !ensureDeferredSlots(device)) {
        publishMatte(device);
        return;
    }

    // 1. Queue this frame's GPU->CPU copies into the oldest slot.
    const std::uint64_t tQueue = qpcNow();
    DeferredSlot& w = g_dslots[g_dslotSeq % kReadbackSlots];
    if (w.pending) {
        w.pending = false;
        ++g_asyncDropped;
    }
    IDirect3DSurface9* backbuffer = nullptr;
    w.hasColor = SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)) &&
                 backbuffer != nullptr &&
                 SUCCEEDED(device->StretchRect(backbuffer, nullptr, w.colorRT, nullptr,
                                               D3DTEXF_LINEAR)) &&
                 SUCCEEDED(device->GetRenderTargetData(w.colorRT, w.colorSys));
    if (backbuffer != nullptr) backbuffer->Release();
    if (FAILED(device->GetRenderTargetData(g_maskRT, w.maskSys)) ||
        FAILED(device->GetRenderTargetData(g_depthRT, w.depthSys))) {
        BR_LOG_WARN("d3d9: deferred readback copy failed; synchronous readback for %llu ms",
                    static_cast<unsigned long long>(kDeferredRetryMs));
        markDeferredBroken();
        publishMatte(device);
        return;
    }
    w.cam = captureFrameCam();
    w.seq = ++g_dslotSeq;
    w.pending = true;
    g_stageTicks[1] += qpcNow() - tQueue;

    // 2. Publish the newest slot from an EARLIER frame whose copies have landed (oldest
    //    first; stop at the first that hasn't, since copies complete in order). The slot
    //    queued just now is skipped: locking it waits for this whole frame on the GPU
    //    (measured ~8.6 ms; the driver doesn't honour DONOTWAIT for it).
    const std::uint64_t tWait = qpcNow();
    DeferredSlot* newest = nullptr;
    const std::uint64_t first =
        (g_dslotSeq > kReadbackSlots) ? g_dslotSeq - kReadbackSlots + 1 : 1;
    for (std::uint64_t s = first; s < g_dslotSeq; ++s) {
        DeferredSlot& r = g_dslots[(s - 1) % kReadbackSlots];
        if (!r.pending || r.seq != s) continue;
        if (!deferredSlotReady(r)) break;
        if (newest != nullptr) newest->pending = false;
        newest = &r;
    }
    g_stageTicks[2] += qpcNow() - tWait;
    if (newest == nullptr) {
        ++g_asyncIdle;
        return;
    }
    newest->pending = false;
    composeAndPublish(newest->maskSys, newest->hasColor ? newest->colorSys : nullptr,
                      newest->depthSys, newest->cam);
    ++g_asyncPublished;
}

// A review, 11-29: Reset fails (D3DERR_INVALIDCALL) while any D3DPOOL_DEFAULT resource lives, and
// Prototype then hangs or goes black (alt-tab, resolution change). Everything of ours in that pool goes
// first; HookedPresent makes it again (g_maskW = 0, the slots' device cleared). Render thread.
HRESULT STDMETHODCALLTYPE HookedReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params) {
    releaseMatteTargets();
    releaseDeferredSlots();
    g_deferredBroken = false;
    g_matteFailW = g_matteFailH = 0;
    g_maskDirty.store(false, std::memory_order_relaxed);
    g_mirrorTouched = false;
    const HRESULT hr = g_origReset != nullptr ? g_origReset(device, params) : D3DERR_INVALIDCALL;
    BR_LOG_INFO("d3d9: device Reset hr=0x%08X (matte targets released; made again at the next Present)",
                static_cast<unsigned>(hr));
    return hr;
}

HRESULT STDMETHODCALLTYPE HookedPresent(IDirect3DDevice9* device, const RECT* srcRect,
                                        const RECT* dstRect, HWND hwnd,
                                        const RGNDATA* dirtyRegion) {
    // Frame boundary (render thread). Rendering work only when the diagnostic is on.
    g_presentCalls.fetch_add(1, std::memory_order_relaxed);
    // Track the live viewport aspect (~1 Hz) for the scoped projection reconciliation.
    if (device != nullptr) {
        static std::uint64_t lastVpAspect = 0;
        const std::uint64_t nowVp = nowMs();
        if (nowVp - lastVpAspect >= 1000) {
            lastVpAspect = nowVp;
            D3DVIEWPORT9 vpAsc{};
            if (SUCCEEDED(device->GetViewport(&vpAsc)) && vpAsc.Width > 0 && vpAsc.Height > 0) {
                g_engineAspect.store(static_cast<float>(vpAsc.Width) /
                                         static_cast<float>(vpAsc.Height),
                                     std::memory_order_relaxed);
            }
        }
    }
    if (g_labOn.load(std::memory_order_relaxed)) labEndFrame();
    censusEndFrame();
    // Frames without him (the human, 11-29: the air Tendril Barrage "causes mercer to disappear for a shortwhile"):
    // a run of frames in which his batch was never drawn into the mask, while the matte was on, is logged when it
    // ends, with what the draw filters did meanwhile.
    {
        static std::uint64_t seenAt = 0, goneFromMs = 0;
        static std::uint32_t goneFrames = 0, standIn0 = 0, singles0 = 0, skipped0 = 0, implausible0 = 0, batches0 = 0;
        const bool drawn = g_lastPlayerBatchMs != seenAt;
        seenAt = g_lastPlayerBatchMs;
        g_bodyDrawnMsShared.store(g_lastPlayerBatchMs, std::memory_order_relaxed);
        if (!drawn && g_hideNow) {
            if (goneFrames++ == 0) {
                goneFromMs = nowMs();
                standIn0 = g_xStandInDropped.load(std::memory_order_relaxed);
                singles0 = g_xStandInSingles.load(std::memory_order_relaxed);
                skipped0 = g_playerElementBatches.load(std::memory_order_relaxed);
                implausible0 = g_implausibleBatches.load(std::memory_order_relaxed);
                batches0 = g_matteDrawBatches.load(std::memory_order_relaxed);
            }
        } else if (goneFrames > 0) {
            if (goneFrames >= 3) {
                BR_LOG_INFO("[gone] Mercer not drawn into the mask for %u frame(s), %llu ms | meanwhile: his batches left out "
                            "(disguise) %u, implausible batches %u, mask draws %u, meshes left out at stand-ins %u (single %u); "
                            "places hidden now %u; frames still sent %u",
                            goneFrames, static_cast<unsigned long long>(nowMs() - goneFromMs),
                            g_playerElementBatches.load(std::memory_order_relaxed) - skipped0,
                            g_implausibleBatches.load(std::memory_order_relaxed) - implausible0,
                            g_matteDrawBatches.load(std::memory_order_relaxed) - batches0,
                            g_xStandInDropped.load(std::memory_order_relaxed) - standIn0,
                            g_xStandInSingles.load(std::memory_order_relaxed) - singles0, g_framePlacesN,
                            g_gapFramesSent.exchange(0, std::memory_order_relaxed));
            }
            goneFrames = 0;
        }
    }
    {
        static std::uint64_t lastAltSayMs = 0;
        const std::uint64_t t = nowMs();
        if (t - lastAltSayMs >= 5000) {
            lastAltSayMs = t;
            if (const std::uint32_t n = g_xDisguiseBody.exchange(0, std::memory_order_relaxed); n > 0)
                BR_LOG_INFO("[matte] %u single meshes of his own body left out in 5 s (a disguise the host draws)", n);
            if (const std::uint32_t n = g_bodyMatchedAlt.exchange(0, std::memory_order_relaxed); n > 0)
                BR_LOG_INFO("[matte] %u of his elements in 5 s found by his object or where he was last drawn, not by the "
                            "camera's follow point", n);
        }
    }
    g_framePlacesN = g_hideNow ? bridge::hook::hiddenPlaces(g_framePlaces, 16) : 0;
    g_hideNow = g_hideWorld.load(std::memory_order_relaxed) && nowMs() - g_lastPlayerBatchMs < kPlayerSeenMs;
    g_dumpMesh = g_dumpHud = g_dumpFar = 0;
    ++g_boundsFrame;
    if (const std::uint32_t asked = g_dumpFarAsked.load(std::memory_order_relaxed); asked != g_dumpFarDone) {
        g_dumpFarDone = asked;
        g_dumpFar = 400;
    }
    if (const std::uint32_t asked = g_dumpAsked.load(std::memory_order_relaxed); asked != g_dumpDone) {
        g_dumpDone = asked;
        g_dumpMesh = 90;
        g_dumpHud = 70;
    }
    const int mode = g_mode.load(std::memory_order_relaxed);
    const bool matteMode =
        (mode == kDiagMercerMatte || mode == kDiagDepthDiag || mode == kDiagMercerHidden) && device != nullptr;
    // No target work or readback on a lost device: Reset is due (a review, 11-29).
    const bool deviceOk = (matteMode || g_mirrorTouched) && device != nullptr &&
                          device->TestCooperativeLevel() == D3D_OK;
    // First creation here, on the render thread (a review, 11-29: tryHookDevice made them on the bridge
    // thread while this thread was already in the hooks), and again after a Reset. Sized from the back
    // buffer: the viewport can be another pass's (seen 2026-11-26: 1024x1024, a shadow map; the matte was
    // made that size and no frame was published).
    if (matteMode && deviceOk && g_maskW == 0) {
        IDirect3DSurface9* back = nullptr;
        if (SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && back != nullptr) {
            D3DSURFACE_DESC desc{};
            if (SUCCEEDED(back->GetDesc(&desc)) && desc.Width != 0 && desc.Height != 0) {
                const std::uint32_t mw = desc.Width / kMatteDownscale;
                const std::uint32_t mh = desc.Height / kMatteDownscale;
                if (ensureMatteTargets(mw, mh)) {
                    BR_LOG_INFO("d3d9: mask downscale=%u -> %ux%u (backbuffer %ux%u)", kMatteDownscale, mw, mh,
                                desc.Width, desc.Height);
                }
            }
            back->Release();
        }
    }
    // Keep the mask targets matched to the live render size. The device can be hooked
    // while a transient render target (e.g. the loading screen at a different size) is
    // bound, so re-check the viewport each Present and recreate if it changed.
    if (matteMode && deviceOk && g_maskW != 0) {
        D3DVIEWPORT9 vpNow{};
        if (SUCCEEDED(device->GetViewport(&vpNow)) && vpNow.Width > 0 && vpNow.Height > 0) {
            const std::uint32_t mw = vpNow.Width / kMatteDownscale;
            const std::uint32_t mh = vpNow.Height / kMatteDownscale;
            // Not while that size is backing off after a failure (no log line every Present).
            const bool backingOff = mw == g_matteFailW && mh == g_matteFailH && nowMs() < g_matteRetryMs;
            if ((mw != g_maskW || mh != g_maskH) && !backingOff) {
                BR_LOG_INFO("d3d9: mask resize %ux%u -> %ux%u (viewport %ux%u)",
                            g_maskW, g_maskH, mw, mh, vpNow.Width, vpNow.Height);
                ensureMatteTargets(mw, mh);
            }
        }
    }
    if (mode == kDiagCapture && device != nullptr) {
        static std::uint64_t lastCapture = 0;
        const std::uint64_t now = nowMs();
        if (now - lastCapture >= 2000) {
            lastCapture = now;
            captureFrame(device);
        }
    }
    // A short gap in his body (the human, 12-02: "everything still cuts out during the disguise transformation"; the
    // log: `[gone] Mercer not drawn into the mask for 54 frame(s), 890 ms` at the start and the end of every disguise -
    // the morph is not drawn through his mesh batches): the frame still goes out, with what the mirror drew into it
    // (the morph's effects) and the camera of now, for up to kBodyGapSendMs after he was last drawn. Without it no
    // frame went out, the compositor's 300 ms freshness ran out and the whole of Prototype's layer was switched off.
    constexpr std::uint64_t kBodyGapSendMs = kPlayerSeenMs;
    if (g_hideNow && deviceOk && g_maskRT != nullptr && !g_maskDirty.load(std::memory_order_relaxed) &&
        g_lastPlayerBatchMs != 0 && nowMs() - g_lastPlayerBatchMs < kBodyGapSendMs &&
        (mode == kDiagMercerMatte || mode == kDiagDepthDiag)) {
        captureMaskCamera();
        g_maskDirty.store(true, std::memory_order_relaxed);
        g_gapFramesSent.fetch_add(1, std::memory_order_relaxed);
    }
    // Only touch the mask targets once the player has actually been drawn into the
    // mask this frame. At the main menu `0x10621060` never runs, so nothing is
    // redirected and the Present-side resolve/publish/readback stays off - this was
    // the configuration that faulted prototypef in VCRUNTIME140.
    if ((mode == kDiagMercerMatte || mode == kDiagDepthDiag) && deviceOk &&
        g_maskRT != nullptr &&
        // While Prototype's pause menu is open (F5 in GTA) every frame goes out: paused, he is not drawn into the mask,
        // and only the first frame or two of the menu were published (seen 11-29: "I think it just briefly shows
        // prototype").
        (g_maskDirty.load(std::memory_order_relaxed) || g_menuShown.load(std::memory_order_relaxed))) {
        static std::uint64_t lastTransport = 0;
        static std::uint64_t lastDiag = 0;
        const std::uint64_t now = nowMs();
        // Fast transport path (colour + coverage + float depth) every frame the mask
        // was drawn: the GTA compositor needs the freshest possible feed (the old 33 ms
        // ~30 Hz cap was the observed motion-lag source once the mask was downscaled).
        if (now - lastTransport >= 1) {
            lastTransport = now;
            g_maskDirty.store(false, std::memory_order_relaxed);
            LARGE_INTEGER t0{}, t1{}, freq{};
            QueryPerformanceCounter(&t0);
            resolveDepth(device);   // GPU-side depth resolve into g_depthRT
            g_stageTicks[0] += qpcNow() - static_cast<std::uint64_t>(t0.QuadPart);
            // colour+coverage+depth -> Local\ProtoGtaFrame
            const int rbMode = g_readbackMode.load(std::memory_order_relaxed);
            const char* rbName = "sync";
            if (g_deferredBroken && nowMs() >= g_deferredRetryMs) {
                g_deferredBroken = false;
                releaseDeferredSlots();   // made again by ensureDeferredSlots
                BR_LOG_INFO("d3d9: deferred readback: trying again");
            }
            if (rbMode == kReadbackDeferred && !g_deferredBroken) {
                rbName = "deferred";
                publishMatteDeferred(device);
            } else {
                publishMatte(device);
            }
            QueryPerformanceCounter(&t1);
            g_publishTicks += static_cast<std::uint64_t>(t1.QuadPart - t0.QuadPart);
            ++g_publishCount;
            static std::uint64_t lastCostLog = 0;
            if (now - lastCostLog >= 2000 && g_publishCount > 0) {
                lastCostLog = now;
                QueryPerformanceFrequency(&freq);
                const double msPerTick = 1000.0 / static_cast<double>(freq.QuadPart);
                const double n = static_cast<double>(g_publishCount);
                BR_LOG_INFO("d3d9: publish cost avg=%.2f ms over %u frames (%s: published=%u "
                            "idle=%u dropped=%u) | resolve=%.2f queue=%.2f readback=%.2f "
                            "fill=%.2f publish=%.2f ms",
                            static_cast<double>(g_publishTicks) * msPerTick / n, g_publishCount,
                            rbName, g_asyncPublished, g_asyncIdle, g_asyncDropped,
                            static_cast<double>(g_stageTicks[0]) * msPerTick / n,
                            static_cast<double>(g_stageTicks[1]) * msPerTick / n,
                            static_cast<double>(g_stageTicks[2]) * msPerTick / n,
                            static_cast<double>(g_stageTicks[3]) * msPerTick / n,
                            static_cast<double>(g_stageTicks[4]) * msPerTick / n);
                g_publishTicks = 0;
                g_publishCount = 0;
                g_asyncPublished = 0;
                g_asyncIdle = 0;
                g_asyncDropped = 0;
                for (std::uint64_t& s : g_stageTicks) s = 0;
            }
            // Heavy human-readable diagnostics (BMPs, distribution, histogram) stay
            // at 1 Hz so they don't dominate the frame; opt-in (prototype_mattedump.txt).
            if (g_matteDump.load(std::memory_order_relaxed) && now - lastDiag >= 1000) {
                lastDiag = now;
                readbackMatte(device);
                readbackDepth(device);
            }
            resetMatteTargets(device);
        }
    } else if (g_mirrorTouched && deviceOk && g_maskRT != nullptr) {
        resetMatteTargets(device);  // extras of a frame without Mercer: not sent, not kept
    }
    if (g_origPresent != nullptr) return g_origPresent(device, srcRect, dstRect, hwnd, dirtyRegion);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE HookedSetTransform(IDirect3DDevice9* device,
                                             D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m) {
    if (state == D3DTS_WORLD && m != nullptr) {
        const std::uint32_t s = g_worldSeq.load(std::memory_order_relaxed);
        g_worldSeq.store(s + 1, std::memory_order_relaxed);
        g_worldTranslation[0] = m->_41;
        g_worldTranslation[1] = m->_42;
        g_worldTranslation[2] = m->_43;
        g_worldValid.store(true, std::memory_order_relaxed);
        g_worldSeq.store(s + 2, std::memory_order_relaxed);
        g_worldSets.fetch_add(1, std::memory_order_relaxed);
    }
    if (g_origSetTransform != nullptr) return g_origSetTransform(device, state, m);
    return D3D_OK;
}

// --- Scoped camera override (redirect the player's own world matrices) -------
// Row-major 4x4 multiply (out = a*b); the engine uses the row-vector convention
// (clip = pos * M * V * P), so a RIGHT-multiply on M is what moves an object.
void matMul4r(const float a[16], const float b[16], float out[16]) {
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float v = 0.0f;
            for (int k = 0; k < 4; ++k) v += a[i * 4 + k] * b[k * 4 + j];
            out[i * 4 + j] = v;
        }
    }
}

// Inverse of a rigid row-vector transform (rotation in rows 0..2, translation in row 3).
void rigidInverse(const float m[16], float out[16]) {
    out[0] = m[0]; out[1] = m[4]; out[2] = m[8];   out[3] = 0.0f;
    out[4] = m[1]; out[5] = m[5]; out[6] = m[9];   out[7] = 0.0f;
    out[8] = m[2]; out[9] = m[6]; out[10] = m[10]; out[11] = 0.0f;
    const float tx = m[12], ty = m[13], tz = m[14];
    out[12] = -(tx * out[0] + ty * out[4] + tz * out[8]);
    out[13] = -(tx * out[1] + ty * out[5] + tz * out[9]);
    out[14] = -(tx * out[2] + ty * out[6] + tz * out[10]);
    out[15] = 1.0f;
}

// C = inv(GTA-camera world) * engine-camera world, so M' = M*C renders the object from
// GTA's viewpoint under the engine's UNCHANGED view/projection. Returns false if the
// cameras are unavailable or the result is non-finite.
bool computeScopedCorrection(float C[16]) {
    // Use the engine's ACTUAL view matrix (render-view +0x50), not inv(cameraWorld +0x90):
    // they differ, and the difference was the ~0.3 m placement offset that broke the depth
    // test. C = V_gta * inv(V_engine) = inv(G) * inv(V_engine); M' = M*C renders from GTA.
    float view[16], gta[16];
    if (!bridge::hook::engineViewMatrix(view)) return false;
    if (!bridge::hook::cameraOverrideTransform(gta)) return false;
    float invG[16], invV[16];
    rigidInverse(gta, invG);
    rigidInverse(view, invV);
    // The engine builds the character projection from the render-view hfov we write
    // (GTA's) paired with ITS OWN viewport aspect, whereas GTA uses aspect_gta. A
    // vertical view-space scale s = aspect_gta/aspect_engine reconciles the two
    // (clip_y = view_y*hy; hy_engine = hfovScale*aspect_engine, hy_gta = hfovScale*
    // aspect_gta). Horizontal and view-space Z (depth) are unchanged.
    float s = 1.0f;
    const float gtaAspect = bridge::hook::cameraAspect();
    const float engAspect = g_engineAspect.load(std::memory_order_relaxed);
    if (gtaAspect > 0.1f && engAspect > 0.1f) s = gtaAspect / engAspect;
    const float S[16] = {1.0f, 0.0f, 0.0f, 0.0f,
                         0.0f, s,    0.0f, 0.0f,
                         0.0f, 0.0f, 1.0f, 0.0f,
                         0.0f, 0.0f, 0.0f, 1.0f};
    float tmpS[16];
    matMul4r(invG, S, tmpS);       // invG * S
    matMul4r(tmpS, invV, C);       // * invV  -> C = invG * S * invV
    for (int i = 0; i < 16; ++i) {
        if (!(C[i] == C[i]) || C[i] > 1.0e6f || C[i] < -1.0e6f) return false;
    }
    return true;
}

// Uploads of VS constants; detects the player's world matrix by its translation.
HRESULT STDMETHODCALLTYPE HookedSetVertexShaderConstantF(IDirect3DDevice9* device,
                                                         UINT startRegister,
                                                         const float* data, UINT vectorCount) {
    const float* upload = data;   // may point at a corrected copy (scoped override)
    float corrBuf[256];
    if (data != nullptr && vectorCount >= 4 && (g_hideNow || g_labOn.load(std::memory_order_relaxed))) {
        for (std::uint32_t reg = 0; reg <= 4; reg += 4) {
            if (reg >= startRegister && reg + 4 <= startRegister + vectorCount) {
                noteWorldUpload(reg, data + (reg - startRegister) * 4);
            }
        }
    }
    if (data != nullptr && vectorCount >= 4) {
        // Camera-alignment diagnostic: capture projection-like 4x4 constant blocks
        // (m[15]==0, m[11]==+/-1, no x/y translation - a D3D perspective projection)
        // once per register. Used to locate the guest camera for reprojection.
        static std::uint8_t projLogged[256] = {0};
        static std::uint8_t rigidLogged[256] = {0};
        const UINT allFloats = vectorCount * 4;
        for (UINT i = 0; i + 16 <= allFloats; i += 4) {
            const UINT reg = startRegister + i / 4;
            if ((reg & 3u) != 0 || reg >= 256) continue;
            const float* m = data + i;
            // Any non-trivial m[15]==0 block: perspective projection OR combined view*projection.
            bool projNonZero = false;
            for (int k = 0; k < 16; ++k) {
                if (m[k] != 0.0f) { projNonZero = true; break; }
            }
            if (projNonZero && std::fabs(m[15]) < 0.01f && !projLogged[reg]) {
                projLogged[reg] = 1;
                BR_LOG_INFO("[proj] c%u: [%.4f %.4f %.4f %.4f] [%.4f %.4f %.4f %.4f] "
                            "[%.4f %.4f %.4f %.4f] [%.4f %.4f %.4f %.4f]",
                            reg, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                            m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
            }
            // Rigid matrix (m[15]==1, orthonormal 3x3): world OR view. Log register +
            // translation so the view (camera position) can be told from world (player).
            if (!rigidLogged[reg] && std::fabs(m[15] - 1.0f) < 0.01f) {
                auto len3 = [](float a, float b, float c) {
                    return std::sqrt(a * a + b * b + c * c);
                };
                const float l0 = len3(m[0], m[1], m[2]);
                const float l1 = len3(m[4], m[5], m[6]);
                const float l2 = len3(m[8], m[9], m[10]);
                const float d01 = m[0] * m[4] + m[1] * m[5] + m[2] * m[6];
                const float d02 = m[0] * m[8] + m[1] * m[9] + m[2] * m[10];
                const float d12 = m[4] * m[8] + m[5] * m[9] + m[6] * m[10];
                const bool trivial =
                    std::fabs(m[0] - 1) < 0.01f && std::fabs(m[5] - 1) < 0.01f &&
                    std::fabs(m[10] - 1) < 0.01f && std::fabs(m[12]) + std::fabs(m[13]) +
                    std::fabs(m[14]) < 0.01f;
                if (!trivial && std::fabs(l0 - 1) < 0.05f && std::fabs(l1 - 1) < 0.05f &&
                    std::fabs(l2 - 1) < 0.05f && std::fabs(d01) < 0.05f &&
                    std::fabs(d02) < 0.05f && std::fabs(d12) < 0.05f) {
                    rigidLogged[reg] = 1;
                    BR_LOG_INFO("[rigid] c%u t=(%.2f,%.2f,%.2f) "
                                "=[%.3f %.3f %.3f][%.3f %.3f %.3f][%.3f %.3f %.3f]",
                                reg, m[12], m[13], m[14],
                                m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]);
                }
            }
        }

        Vec3 p{};
        bool matched = false;
        std::uint32_t matchReg = 0;
        int matchedOff[16];
        int nMatched = 0;
        if (bridge::hook::playerPosition(p)) {
            const UINT floats = vectorCount * 4;
            for (UINT i = 0; i + 16 <= floats; i += 4) {
                const UINT reg = startRegister + i / 4;
                if ((reg & 3u) != 0) continue;  // world matrices are 4-register aligned
                const float* m = data + i;
                if (std::fabs(m[15] - 1.0f) > 0.01f) continue;
                // Proven loose test (either row-major m[12..14] or column-major
                // m[3],[7],[11] translation within 1 unit of Mercer).
                const float rdx = m[12] - p.x, rdy = m[13] - p.y, rdz = m[14] - p.z;
                const float cdx = m[3] - p.x, cdy = m[7] - p.y, cdz = m[11] - p.z;
                if (rdx * rdx + rdy * rdy + rdz * rdz < 1.0f ||
                    cdx * cdx + cdy * cdy + cdz * cdz < 1.0f) {
                    // Prefer the highest matching register (world follows view/proj).
                    matched = true;
                    matchReg = reg;
                    if (nMatched < 16) matchedOff[nMatched++] = static_cast<int>(i);
                    static bool dumpedMatched = false;
                    if (!dumpedMatched) {
                        dumpedMatched = true;
                        const float* mm = data + i;
                        BR_LOG_INFO("[match] reg=%u rowT=(%.2f,%.2f,%.2f) colT=(%.2f,%.2f,%.2f) "
                                    "M=[%.3f %.3f %.3f %.3f][%.3f %.3f %.3f %.3f]"
                                    "[%.3f %.3f %.3f %.3f][%.3f %.3f %.3f %.3f]",
                                    reg, mm[12], mm[13], mm[14], mm[3], mm[7], mm[11],
                                    mm[0], mm[1], mm[2], mm[3], mm[4], mm[5], mm[6], mm[7],
                                    mm[8], mm[9], mm[10], mm[11], mm[12], mm[13], mm[14], mm[15]);
                    }
                }
            }
            if (matched) g_mercerMatchCount.fetch_add(1, std::memory_order_relaxed);
        }
        if (matched) {
            g_mercerActive.store(true, std::memory_order_relaxed);
            g_mercerReg.store(matchReg, std::memory_order_relaxed);
            // Snapshot the matched matrix (all matched offsets) for the draw-time dump.
            for (int j = 0; j < nMatched; ++j) {
                for (int k = 0; k < 16; ++k) g_lastMatchedM[k] = data[matchedOff[j] + k];
            }
            g_lastMatchedMSeq.fetch_add(1, std::memory_order_relaxed);
            // Camera-alignment: at the exact moment the player's world matrix is
            // uploaded, read the live VS constant state (c0..c63) so the view and
            // projection registers for the main pass can be identified. One-shot.
                static bool dumpedVs = false;
            if (!dumpedVs && device != nullptr) {
                dumpedVs = true;
                // Same-instant engine camera world (E), so the view matrix can be located:
                // the engine view V should be inv(E); search the constants below for it.
                float camW[16];
                if (bridge::hook::cameraWorldMatrix(camW)) {
                    BR_LOG_INFO("[vscam] E=[%.4f %.4f %.4f %.4f][%.4f %.4f %.4f %.4f]"
                                "[%.4f %.4f %.4f %.4f][%.4f %.4f %.4f %.4f]",
                                camW[0], camW[1], camW[2], camW[3], camW[4], camW[5], camW[6],
                                camW[7], camW[8], camW[9], camW[10], camW[11], camW[12],
                                camW[13], camW[14], camW[15]);
                }
                static float vsc[256 * 4];
                if (SUCCEEDED(device->GetVertexShaderConstantF(0, vsc, 256))) {
                    for (int blk = 0; blk < 64; ++blk) {
                        const float* m = vsc + blk * 16;
                        bool nz = false;
                        for (int k = 0; k < 16; ++k) {
                            if (m[k] != 0.0f) { nz = true; break; }
                        }
                        if (!nz) continue;
                        BR_LOG_INFO("[vsstate] c%d: [%.4f %.4f %.4f %.4f][%.4f %.4f %.4f %.4f]"
                                    "[%.4f %.4f %.4f %.4f][%.4f %.4f %.4f %.4f]",
                                    blk * 4, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                                    m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
                    }
                }
            }
        } else if (g_mercerActive.load(std::memory_order_relaxed)) {
            // If this upload overwrites Mercer's register (or its matrix block), the
            // player batch is over: another object now owns that register.
            const std::uint32_t ar = g_mercerReg.load(std::memory_order_relaxed);
            if (ar >= startRegister && ar < startRegister + vectorCount) {
                g_mercerActive.store(false, std::memory_order_relaxed);
            }
        }

        // SCOPED OVERRIDE: replace the player's world matrix/matrices with M' = M*C so the
        // character renders from GTA's camera while the ENGINE camera stays untouched
        // (no streaming damage, no camera race). C maps the engine view to the GTA view.
        const UINT uploadFloats = vectorCount * 4;
        if (matched && nMatched > 0 && bridge::hook::cameraScopedActive() &&
            uploadFloats <= 256) {
            float C[16];
            if (computeScopedCorrection(C)) {
                // No extra vertical sink: with the exact C = invG*S*invV the corrected
                // view-space position already matches the legacy 1:1 render (verified
                // numerically). The old kSinkUp=0.9 was compensating a different
                // (non-exact) correction and now only floats the character. Feet height
                // is handled by prototype_feetoffset.txt on the GTA side.
                for (UINT k = 0; k < uploadFloats; ++k) corrBuf[k] = data[k];
                for (int j = 0; j < nMatched; ++j) {
                    float Mo[16];
                    for (int k = 0; k < 16; ++k) Mo[k] = data[matchedOff[j] + k];
                    float M2[16];
                    matMul4r(Mo, C, M2);  // right-multiply (row-vector)
                    M2[12] += g_scopedWorldOffset[0];
                    M2[13] += g_scopedWorldOffset[1];
                    M2[14] += g_scopedWorldOffset[2];
                    for (int k = 0; k < 16; ++k) corrBuf[matchedOff[j] + k] = M2[k];
                    if (j == 0) {
                        for (int k = 0; k < 16; ++k) g_lastCorrectedM[k] = M2[k];
                        g_lastCorrectedSeq.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                upload = corrBuf;
                g_scopedCorrections.fetch_add(1, std::memory_order_relaxed);
                g_scopedDumpPending.store(true, std::memory_order_relaxed);
            }
        }
    }
    if (g_origSetVSConstF != nullptr) {
        return g_origSetVSConstF(device, startRegister, upload, vectorCount);
    }
    return D3D_OK;
}

// --- Transform dump (prototype_xformdump.txt) ------------------------------
// Taken at DRAW time (not in the constant-upload hook, where GetVertexShaderConstantF
// returns the PREVIOUS state): dumps the real VS constants the character shader uses,
// alongside the matched world matrix and the candidate camera transforms. This is the
// decisive read for reconciling the scoped placement with the legacy 1:1 render.
void logMat4(const char* tag, const float m[16]) {
    BR_LOG_INFO("%s [%.4f %.4f %.4f %.4f][%.4f %.4f %.4f %.4f]"
                "[%.4f %.4f %.4f %.4f][%.4f %.4f %.4f %.4f]",
                tag, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
}

void dumpDrawState(IDirect3DDevice9* device) {
    g_xformDumps.fetch_add(1, std::memory_order_relaxed);
    Vec3 p{};
    const bool haveP = bridge::hook::playerPosition(p);
    BR_LOG_INFO("[xform] === player draw === pos have=%d (%.3f,%.3f,%.3f) scoped=%d",
                haveP ? 1 : 0, p.x, p.y, p.z,
                bridge::hook::cameraScopedActive() ? 1 : 0);
    float E[16], V[16], G[16], C[16];
    if (bridge::hook::cameraWorldMatrix(E)) logMat4("[xform] E(+0x90)", E);
    if (bridge::hook::engineViewMatrix(V)) logMat4("[xform] V(+0x50)", V);
    float hf = 0, vf = 0, n = 0, f = 0, a = 0;
    if (bridge::hook::cameraProjectionParams(hf, vf, n, f, a)) {
        BR_LOG_INFO("[xform] proj hfov=%.5f vfov=%.5f near=%.4f far=%.2f aspect=%.5f",
                    hf, vf, n, f, a);
    }
    if (bridge::hook::cameraOverrideTransform(G)) logMat4("[xform] G(gta)", G);
    BR_LOG_INFO("[xform] aspects gta=%.5f engine=%.5f s=%.5f", bridge::hook::cameraAspect(),
                g_engineAspect.load(std::memory_order_relaxed),
                (g_engineAspect.load(std::memory_order_relaxed) > 0.1f)
                    ? bridge::hook::cameraAspect() / g_engineAspect.load(std::memory_order_relaxed)
                    : 1.0f);
    if (computeScopedCorrection(C)) logMat4("[xform] C=invG*S*invV", C);
    logMat4("[xform] M(matched)", g_lastMatchedM);
    logMat4("[xform] Mprime(corrected)", g_lastCorrectedM);
    D3DVIEWPORT9 vp{};
    if (SUCCEEDED(device->GetViewport(&vp))) {
        BR_LOG_INFO("[xform] viewport %ux%u @%u,%u", vp.Width, vp.Height, vp.X, vp.Y);
    }
    DWORD fvf = 0;
    if (SUCCEEDED(device->GetFVF(&fvf))) BR_LOG_INFO("[xform] fvf=0x%08X", static_cast<unsigned>(fvf));
    static float vsc[256 * 4];
    if (SUCCEEDED(device->GetVertexShaderConstantF(0, vsc, 256))) {
        for (int blk = 0; blk < 256; ++blk) {
            const float* m = vsc + blk * 4;
            bool nz = false;
            for (int k = 0; k < 4; ++k) {
                if (m[k] != 0.0f) { nz = true; break; }
            }
            if (nz) {
                BR_LOG_INFO("[xform] c%d = (%.5f, %.5f, %.5f, %.5f)", blk,
                            m[0], m[1], m[2], m[3]);
            }
        }
    }
}

void maybeDumpDrawState(IDirect3DDevice9* device) {
    if (!g_xformDump.load(std::memory_order_relaxed)) return;
    // Prefer the draw immediately following a scoped correction: that is the
    // character pass whose constants we actually want. Fall back to any Merc
    // draw while active. Throttled to 1/s so the log stays readable.
    const bool pending = g_scopedDumpPending.exchange(false, std::memory_order_relaxed);
    if (!pending && !g_mercerActive.load(std::memory_order_relaxed)) return;
    static std::uint64_t last = 0;
    const std::uint64_t now = nowMs();
    if (now - last < 1000) return;
    last = now;
    dumpDrawState(device);
}

HRESULT STDMETHODCALLTYPE HookedDrawPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type,
                                              UINT startVertex, UINT primitiveCount) {
    g_drawPrimCalls.fetch_add(1, std::memory_order_relaxed);
    maybeDumpDrawState(device);
    noteGeometryCaller(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
    int site = -1;
    if (g_hideNow || g_labOn.load(std::memory_order_relaxed)) {
        site = drawSite(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
        if (g_dumpMesh + g_dumpHud + g_dumpFar > 0) labDumpDraw(device, site, primitiveCount);
        if (g_labOn.load(std::memory_order_relaxed) && labCount(site, primitiveCount)) return D3D_OK;
        if (worldDraw(device, site)) {
            if (g_censusFrame) censusNote(device, site, primitiveCount, 0);
            return D3D_OK;
        }
    }
    if (g_mode.load(std::memory_order_relaxed) == kDiagMercerHidden &&
        g_mercerActive.load(std::memory_order_relaxed)) {
        g_skippedDraws.fetch_add(1, std::memory_order_relaxed);
        return D3D_OK;  // reversible: skip only Mercer's submission
    }
    if (g_origDrawPrimitive == nullptr) return D3D_OK;
    const auto draw = [&] { return g_origDrawPrimitive(device, type, startVertex, primitiveCount); };
    const auto drawn = [&] { return drawHud(device, site, draw); };
    g_censusMirrored = false;
    const HRESULT hr = drawn();
    mirrorExtras(device, site, drawn);
    if (g_censusFrame) censusNote(device, site, primitiveCount, g_censusMirrored ? 2 : 1);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookedDrawIndexedPrimitive(IDirect3DDevice9* device,
                                                     D3DPRIMITIVETYPE type, INT baseVertexIndex,
                                                     UINT minVertexIndex, UINT numVertices,
                                                     UINT startIndex, UINT primitiveCount) {
    g_drawIndexedCalls.fetch_add(1, std::memory_order_relaxed);
    maybeDumpDrawState(device);
    noteGeometryCaller(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
    int site = -1;
    g_drawRange = DrawRange{baseVertexIndex + static_cast<INT>(minVertexIndex), numVertices};
    if (g_hideNow || g_labOn.load(std::memory_order_relaxed)) {
        site = drawSite(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
        if (g_dumpMesh + g_dumpHud + g_dumpFar > 0) labDumpDraw(device, site, primitiveCount);
        if (g_labOn.load(std::memory_order_relaxed) && labCount(site, primitiveCount)) return D3D_OK;
        if (worldDraw(device, site)) {
            if (g_censusFrame) censusNote(device, site, primitiveCount, 0);
            return D3D_OK;
        }
    }
    if (g_mode.load(std::memory_order_relaxed) == kDiagMercerHidden &&
        g_mercerActive.load(std::memory_order_relaxed)) {
        g_skippedDraws.fetch_add(1, std::memory_order_relaxed);
        return D3D_OK;
    }
    if (g_origDrawIndexedPrimitive == nullptr) return D3D_OK;
    const auto draw = [&] {
        return g_origDrawIndexedPrimitive(device, type, baseVertexIndex, minVertexIndex, numVertices, startIndex,
                                          primitiveCount);
    };
    const auto drawn = [&] { return drawHud(device, site, draw); };
    g_censusMirrored = false;
    const HRESULT hr = drawn();
    mirrorExtras(device, site, drawn);
    if (g_censusFrame) censusNote(device, site, primitiveCount, g_censusMirrored ? 2 : 1);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookedDrawPrimitiveUP(IDirect3DDevice9* device, D3DPRIMITIVETYPE type,
                                                UINT primitiveCount, const void* vertexData,
                                                UINT vertexStride) {
    g_drawPrimCalls.fetch_add(1, std::memory_order_relaxed);
    noteGeometryCaller(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
    int site = -1;
    if (g_hideNow || g_labOn.load(std::memory_order_relaxed)) {
        site = drawSite(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
        if (g_dumpMesh + g_dumpHud + g_dumpFar > 0) labDumpDraw(device, site, primitiveCount);
        if (g_labOn.load(std::memory_order_relaxed) && labCount(site, primitiveCount)) return D3D_OK;
        if (worldDraw(device, site)) {
            if (g_censusFrame) censusNote(device, site, primitiveCount, 0);
            return D3D_OK;
        }
    }
    if (g_mode.load(std::memory_order_relaxed) == kDiagMercerHidden &&
        g_mercerActive.load(std::memory_order_relaxed)) {
        g_skippedDraws.fetch_add(1, std::memory_order_relaxed);
        return D3D_OK;
    }
    if (g_origDrawPrimitiveUP == nullptr) return D3D_OK;
    const auto draw = [&] { return g_origDrawPrimitiveUP(device, type, primitiveCount, vertexData, vertexStride); };
    const auto drawn = [&] { return drawHud(device, site, draw); };
    g_censusMirrored = false;
    const HRESULT hr = drawn();
    mirrorExtras(device, site, drawn);
    if (g_censusFrame) censusNote(device, site, primitiveCount, g_censusMirrored ? 2 : 1);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookedDrawIndexedPrimitiveUP(
    IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT minVertexIndex, UINT numVertices,
    UINT primitiveCount, const void* indexData, D3DFORMAT indexFormat,
    const void* vertexData, UINT vertexStride) {
    g_drawIndexedCalls.fetch_add(1, std::memory_order_relaxed);
    noteGeometryCaller(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
    int site = -1;
    if (g_hideNow || g_labOn.load(std::memory_order_relaxed)) {
        site = drawSite(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
        if (g_dumpMesh + g_dumpHud + g_dumpFar > 0) labDumpDraw(device, site, primitiveCount);
        if (g_labOn.load(std::memory_order_relaxed) && labCount(site, primitiveCount)) return D3D_OK;
        if (worldDraw(device, site)) {
            if (g_censusFrame) censusNote(device, site, primitiveCount, 0);
            return D3D_OK;
        }
    }
    if (g_mode.load(std::memory_order_relaxed) == kDiagMercerHidden &&
        g_mercerActive.load(std::memory_order_relaxed)) {
        g_skippedDraws.fetch_add(1, std::memory_order_relaxed);
        return D3D_OK;
    }
    if (g_origDrawIndexedPrimitiveUP == nullptr) return D3D_OK;
    const auto draw = [&] {
        return g_origDrawIndexedPrimitiveUP(device, type, minVertexIndex, numVertices, primitiveCount, indexData,
                                            indexFormat, vertexData, vertexStride);
    };
    const auto drawn = [&] { return drawHud(device, site, draw); };
    g_censusMirrored = false;
    const HRESULT hr = drawn();
    mirrorExtras(device, site, drawn);
    if (g_censusFrame) censusNote(device, site, primitiveCount, g_censusMirrored ? 2 : 1);
    return hr;
}

bool inModule(std::uintptr_t addr, std::uintptr_t moduleBase) {
    if (addr == 0 || moduleBase == 0) return false;
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(moduleBase);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(moduleBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    const std::uintptr_t end = moduleBase + nt->OptionalHeader.SizeOfImage;
    return addr >= moduleBase && addr < end;
}

void patchSlot(void** vtable, int index, void* hook, void** origOut) {
    void** slot = &vtable[index];
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return;
    *origOut = *slot;
    *slot = hook;
    VirtualProtect(slot, sizeof(void*), old, &old);
    FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void*));
}

void tryHookDevice(std::uint32_t deviceRaw) {
    if (deviceRaw < 0x10000) return;
    auto* device = reinterpret_cast<IDirect3DDevice9*>(deviceRaw);
    void** vtable = *reinterpret_cast<void***>(device);
    if (vtable == nullptr) return;

    // Windows' app-compat shims (apphelp.dll) may wrap some of the device's methods - seen
    // 2026-11-26: QueryInterface, Release, slots 13 and 16 in apphelp, the rest in d3d9. So: the
    // first three each in d3d9 or apphelp, and most of the first twenty in d3d9.
    const std::uintptr_t d3d9Base = reinterpret_cast<std::uintptr_t>(GetModuleHandleA("d3d9.dll"));
    const std::uintptr_t shimBase = reinterpret_cast<std::uintptr_t>(GetModuleHandleA("apphelp.dll"));
    int inD3d9 = 0, shimmed = 0;
    bool headOk = true;
    for (int i = 0; i < 20; ++i) {
        const auto fn = reinterpret_cast<std::uintptr_t>(vtable[i]);
        const bool d3d9 = inModule(fn, d3d9Base), shim = inModule(fn, shimBase);
        inD3d9 += d3d9;
        shimmed += shim;
        if (i < 3 && !d3d9 && !shim) headOk = false;
    }
    if (!headOk || inD3d9 < 12) {
        BR_LOG_WARN("d3d9: candidate 0x%08X vtable=%p not IDirect3DDevice9 (%d of 20 methods in d3d9, %d in apphelp)", deviceRaw,
                    vtable, inD3d9, shimmed);
        return;
    }
    if (shimmed > 0) {
        BR_LOG_INFO("d3d9: device 0x%08X is wrapped by a Windows compatibility shim (%d of its first 20 methods in apphelp)",
                    deviceRaw, shimmed);
    }

    D3DDEVICE_CREATION_PARAMETERS creation{};
    D3DVIEWPORT9 viewport{};
    D3DCAPS9 caps{};
    device->GetCreationParameters(&creation);
    device->GetViewport(&viewport);
    device->GetDeviceCaps(&caps);
    if (viewport.Width == 0 || viewport.Height == 0) {
        BR_LOG_WARN("d3d9: device 0x%08X viewport not sane; not hooking", deviceRaw);
        return;
    }
    BR_LOG_INFO("d3d9: device 0x%08X vtable=%p vp=%ux%u DeviceType=%u", deviceRaw, vtable,
                viewport.Width, viewport.Height, static_cast<unsigned>(creation.DeviceType));

    // Patch IN PLACE on the per-instance vtable (swapping the vtable pointer crashed).
    patchSlot(vtable, kVtGetViewport, reinterpret_cast<void*>(&HookedGetViewport),
              reinterpret_cast<void**>(&g_origGetViewport));
    patchSlot(vtable, kVtPresent, reinterpret_cast<void*>(&HookedPresent),
              reinterpret_cast<void**>(&g_origPresent));
    // Reset (a review, 11-29): our DEFAULT-pool targets are released before it. Slot 16 may be apphelp's
    // shim (see above); the original we call is then the shim, as the game would have.
    patchSlot(vtable, kVtReset, reinterpret_cast<void*>(&HookedReset), reinterpret_cast<void**>(&g_origReset));
    patchSlot(vtable, kVtSetRenderState, reinterpret_cast<void*>(&HookedSetRenderState),
              reinterpret_cast<void**>(&g_origSetRenderState));
    patchSlot(vtable, kVtSetRenderTarget, reinterpret_cast<void*>(&HookedSetRenderTarget),
              reinterpret_cast<void**>(&g_origSetRenderTarget));
    patchSlot(vtable, kVtClear, reinterpret_cast<void*>(&HookedClear), reinterpret_cast<void**>(&g_origClear));
    // Draw-submission boundary + world-matrix state (Mercer's draw path recon).
    patchSlot(vtable, kVtSetTransform, reinterpret_cast<void*>(&HookedSetTransform),
              reinterpret_cast<void**>(&g_origSetTransform));
    patchSlot(vtable, kVtDrawPrimitive, reinterpret_cast<void*>(&HookedDrawPrimitive),
              reinterpret_cast<void**>(&g_origDrawPrimitive));
    patchSlot(vtable, kVtDrawIndexedPrimitive,
              reinterpret_cast<void*>(&HookedDrawIndexedPrimitive),
              reinterpret_cast<void**>(&g_origDrawIndexedPrimitive));
    patchSlot(vtable, kVtSetVertexShaderConstantF,
              reinterpret_cast<void*>(&HookedSetVertexShaderConstantF),
              reinterpret_cast<void**>(&g_origSetVSConstF));
    patchSlot(vtable, kVtDrawPrimitiveUP, reinterpret_cast<void*>(&HookedDrawPrimitiveUP),
              reinterpret_cast<void**>(&g_origDrawPrimitiveUP));
    patchSlot(vtable, kVtDrawIndexedPrimitiveUP,
              reinterpret_cast<void*>(&HookedDrawIndexedPrimitiveUP),
              reinterpret_cast<void**>(&g_origDrawIndexedPrimitiveUP));

    // Only the device is recorded here (bridge thread). The matte targets are made by HookedPresent on
    // the render thread, which is already in the hooks by now (a review, 11-29: they were made here, the
    // device's methods called from two threads at once).
    g_device = device;

    g_hooked.store(true);
    BR_LOG_INFO("d3d9: patched in place GetViewport(orig=%p) Present(orig=%p)",
                reinterpret_cast<void*>(g_origGetViewport),
                reinterpret_cast<void*>(g_origPresent));
}

void refreshMode() {
    static std::uint64_t last = 0;
    const std::uint64_t now = nowMs();
    if (now - last < 500) return;
    last = now;
    FILE* f = std::fopen("prototype_diag.txt", "r");
    if (f == nullptr) {
        g_mode.store(kDiagOff, std::memory_order_relaxed);
        return;
    }
    char buf[64] = {};
    if (std::fgets(buf, sizeof(buf), f) == nullptr) buf[0] = '\0';
    std::fclose(f);
    for (char* p = buf; *p; ++p) {
        if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p - 'A' + 'a');
    }
    int mode = kDiagOff;
    if (std::strstr(buf, "depth_diag") != nullptr) mode = kDiagDepthDiag;
    else if (std::strstr(buf, "mercer_matte") != nullptr) mode = kDiagMercerMatte;
    else if (std::strstr(buf, "mercer_hidden") != nullptr) mode = kDiagMercerHidden;
    else if (std::strstr(buf, "capture") != nullptr) mode = kDiagCapture;
    g_mode.store(mode, std::memory_order_relaxed);

    // Draw lab: on when the file is there (see the block above the render state hook).
    {
        bool on = false;
        std::uint32_t skip[kLabClasses / 32] = {};
        float reach = -1.0f;
        std::uint32_t clear = 0xFFFFFFFFu;
        std::uint32_t fx = kFxSitesDefault;
        int rule = 3;
        unsigned dump = 0;
        float keepBox = 0.0f;
        std::uint32_t catchAll = 0;   // none named: the default (below)
        if (FILE* fl = std::fopen("prototype_drawlab.txt", "r"); fl != nullptr) {
            char lb[256] = {};
            if (std::fgets(lb, sizeof(lb), fl) != nullptr) {
                on = true;
                for (char* tok = std::strtok(lb, " ,\r\n\t"); tok != nullptr; tok = std::strtok(nullptr, " ,\r\n\t")) {
                    int site = 0, state = 0;
                    float r = 0.0f;
                    unsigned rgb = 0;
                    if (std::sscanf(tok, "keepbox%f", &r) == 1) {
                        keepBox = r;
                    } else if (std::sscanf(tok, "dumpfar%u", &dump) == 1) {
                        g_dumpFarAsked.store(dump, std::memory_order_relaxed);
                    } else if (std::sscanf(tok, "c%d.%d", &site, &state) == 2) {
                        if (site > 0 && site < kLabSites && state >= 0 && state < 4) {
                            skip[(site * 4 + state) >> 5] |= 1u << ((site * 4 + state) & 31);
                        }
                    } else if (std::sscanf(tok, "clear%x", &rgb) == 1) {
                        clear = rgb & 0xFFFFFFu;
                    } else if (std::sscanf(tok, "dump%u", &dump) == 1) {
                        g_dumpAsked.store(dump, std::memory_order_relaxed);
                    } else if (std::sscanf(tok, "w%d", &site) == 1) {
                        if (site >= 0 && site <= 3) rule = site;
                    } else if (std::sscanf(tok, "x%d", &site) == 1) {
                        if (site > 0 && site < kLabSites) fx &= ~(1u << site);
                    } else if (std::sscanf(tok, "s%d", &site) == 1) {
                        if (site > 0 && site < kLabSites) skip[(site * 4) >> 5] |= 0xFu << ((site * 4) & 31);
                    } else if (std::sscanf(tok, "m%d", &site) == 1 && site > 0 && site < 32) {
                        catchAll |= 1u << site;
                    } else if (std::sscanf(tok, "mesh%f", &r) == 1) {
                        reach = r;
                    } else if (std::strcmp(tok, "off") == 0 || std::strcmp(tok, "0") == 0) {
                        on = false;
                    }
                }
            }
            std::fclose(fl);
        }
        bool changed = g_labOn.exchange(on) != on;
        for (int i = 0; i < kLabClasses / 32; ++i) changed |= g_labSkip[i].exchange(skip[i]) != skip[i];
        changed |= g_labMeshReach.exchange(reach) != reach;
        changed |= g_labClear.exchange(clear) != clear;
        changed |= g_fxSites.exchange(fx) != fx;
        changed |= g_worldRule.exchange(rule) != rule;
        changed |= g_keepBox.exchange(keepBox) != keepBox;
        if (catchAll == 0) catchAll = kCatchAllDefault;
        changed |= g_catchAllSites.exchange(catchAll) != catchAll;
        if (changed) {
            BR_LOG_INFO("[lab] %s | skip %08X %08X %08X %08X | mesh reach %.1f | clear %08X | effect sites %08X | "
                        "world rule %d",
                        on ? "on" : "off", skip[0], skip[1], skip[2], skip[3], static_cast<double>(reach), clear, fx,
                        rule);
        }
    }

    // Everything else Prototype draws rides along with the Mercer matte unless this says "0".
    bool extras = true;
    if (FILE* fe = std::fopen("prototype_matte_extras.txt", "r"); fe != nullptr) {
        extras = std::fgetc(fe) != '0';
        std::fclose(fe);
    }
    if (g_matteExtras.exchange(extras) != extras) {
        BR_LOG_INFO("d3d9: matte extras (effects, HUD) -> %s", extras ? "on" : "off");
    }
    g_hideWorld.store(extras && mode == kDiagMercerMatte, std::memory_order_relaxed);
    {
        static std::uint64_t lastExtrasLog = 0;
        if (extras && mode == kDiagMercerMatte && now - lastExtrasLog >= 5000) {
            lastExtrasLog = now;
            BR_LOG_INFO("d3d9: matte extras: %u px over background 0x%06X | in 5 s: %u world draws, %u far mesh "
                        "elements, %u meshes and particle chunks at his car stand-ins (%u of them single meshes centred on one) and %u far particle chunks left out, %u single meshes of his kept, %u effect/HUD "
                        "draws mirrored (%u of them opaque near draws by the catch-all rule)",
                        g_extraPixels.load(std::memory_order_relaxed), g_extraBg.load(std::memory_order_relaxed),
                        g_xWorldDraws.exchange(0), g_xMeshDropped.exchange(0), g_xStandInDropped.exchange(0), g_xStandInSingles.exchange(0), g_xParticleChunks.exchange(0),
                        g_xOwnMeshes.exchange(0), g_xMirrored.exchange(0), g_xOpaqueMirrored.exchange(0));
        }
    }

    // Matte readback path: "sync"/"0" = synchronous; anything else = deferred (default).
    int readback = kReadbackDeferred;
    if (FILE* fr = std::fopen("prototype_readback.txt", "r"); fr != nullptr) {
        char rb[16] = {};
        if (std::fgets(rb, sizeof(rb), fr) != nullptr) {
            for (char* p = rb; *p; ++p) {
                if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p - 'A' + 'a');
            }
            if (rb[0] == '0' || std::strncmp(rb, "sync", 4) == 0) readback = kReadbackSync;
        }
        std::fclose(fr);
    }
    if (g_readbackMode.exchange(readback) != readback) {
        BR_LOG_INFO("d3d9: readback mode -> %s", readback == kReadbackSync ? "sync" : "deferred");
    }

    // The 1 Hz matte/depth dump (BMPs + log lines, a synchronous stall): only when this file says "1".
    bool matteDump = false;
    if (FILE* fd = std::fopen("prototype_mattedump.txt", "r"); fd != nullptr) {
        matteDump = std::fgetc(fd) == '1';
        std::fclose(fd);
    }
    if (g_matteDump.exchange(matteDump) != matteDump) {
        BR_LOG_INFO("d3d9: matte dump (d3d9_mercer*.bmp, 1 Hz) -> %s", matteDump ? "on" : "off");
    }

    // Independent of the mask mode: transform dump of the player draw (xform_dump).
    bool xdump = false;
    if (FILE* fx = std::fopen("prototype_xformdump.txt", "r"); fx != nullptr) {
        char xb[16] = {};
        if (std::fgets(xb, sizeof(xb), fx) != nullptr) {
            for (char* p = xb; *p; ++p) {
                if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p - 'A' + 'a');
            }
            xdump = (xb[0] == '1' || std::strstr(xb, "on") != nullptr ||
                     std::strstr(xb, "1") != nullptr);
        }
        std::fclose(fx);
    }
    g_xformDump.store(xdump, std::memory_order_relaxed);

    // Scoped world-offset probe (debug): "x,y,z" floats, world units.
    float off[3] = {0.0f, 0.0f, 0.0f};
    if (FILE* fo = std::fopen("prototype_scopedoffset.txt", "r"); fo != nullptr) {
        char ob[64] = {};
        if (std::fgets(ob, sizeof(ob), fo) != nullptr) {
            std::sscanf(ob, "%f,%f,%f", &off[0], &off[1], &off[2]);
        }
        std::fclose(fo);
    }
    g_scopedWorldOffset[0] = off[0];
    g_scopedWorldOffset[1] = off[1];
    g_scopedWorldOffset[2] = off[2];

    // Mask-view probe: 0=off, 1=+0x90 swap, 2=override c0..c3 with GTA's VP.
    int camswap = 0;
    if (FILE* fc = std::fopen("prototype_scopecamswap.txt", "r"); fc != nullptr) {
        char cb[16] = {};
        if (std::fgets(cb, sizeof(cb), fc) != nullptr) {
            for (char* p = cb; *p; ++p) {
                if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p - 'A' + 'a');
            }
            if (cb[0] == '1' || std::strstr(cb, "cam") != nullptr) camswap = 1;
            else if (cb[0] == '2' || std::strstr(cb, "vp") != nullptr) camswap = 2;
        }
        std::fclose(fc);
    }
    g_scopeCamSwap.store(camswap, std::memory_order_relaxed);
}

}  // namespace

void install() {
    if (g_started.exchange(true)) return;
    // These helpers deliberately fault on bad pointers and recover via SEH; tell the
    // crash reporter to ignore faults at these PCs (they are not crashes). Register
    // before the draw hooks go in: the render thread starts probing right away, while
    // the first poll() can be seconds late behind the recon scan in refreshPlayers().
    bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&readU32At), 0x80);
    bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&readElements), 0x80);
    bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&particleChunkNear), 0x100);
    // The other probes that read possibly stale memory under __try (a review, 11-29). Lengths cover each
    // function's body (estimates; a reported fault inside one of them means its range is too short).
    bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&readBytesAt), 0x80);
    bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&particleChunkAtPlaces), 0x140);
    bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&note3630), 0x100);
    bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&boundsOfVertices), 0x200);
    BR_LOG_INFO("d3d9: device probe armed (global=0x%08llX)",
                static_cast<unsigned long long>(kDeviceGlobal));
    bridge::frame_export::initialize();
    // Hook the verified geometry submission (pure3d::dxContext::drawPrimStream) to
    // learn the pass that iterates our primStreams.
    const std::uintptr_t base =
        reinterpret_cast<std::uintptr_t>(GetModuleHandleA("prototypeenginef.dll"));
    if (base != 0) {
        // origOut: the original is set before the jump goes live (a review, 11-29: set from the return value, a
        // call on the render thread during installation would have jumped through null).
        hook::installRawInlineHook(base + (0x1061FB40u - 0x10000000u), 8, reinterpret_cast<void*>(&HookedDrawPrimStream),
                                   reinterpret_cast<void**>(&g_origDrawPrimStream));
        BR_LOG_INFO("d3d9: drawPrimStream hook installed=%d",
                    g_origDrawPrimStream != nullptr ? 1 : 0);
        hook::installRawInlineHook(base + (0x106F3630u - 0x10000000u), 6, reinterpret_cast<void*>(&Hooked3630),
                                   reinterpret_cast<void**>(&g_orig3630));
        BR_LOG_INFO("d3d9: submit3630 hook installed=%d", g_orig3630 != nullptr ? 1 : 0);
        hook::installRawInlineHook(base + (0x10621060u - 0x10000000u), 5, reinterpret_cast<void*>(&Hooked10621060),
                                   reinterpret_cast<void**>(&g_orig21060));
        BR_LOG_INFO("d3d9: mesh21060 hook installed=%d", g_orig21060 != nullptr ? 1 : 0);
        BR_LOG_INFO("d3d9: particle chunk hook installed=%d", installParticleChunkHook(base) ? 1 : 0);
        BR_LOG_INFO("d3d9: single mesh matrix hook installed=%d", installLooseWorldHook(base) ? 1 : 0);
    }
}

void poll() {
    refreshMode();
    if (g_hooked.load(std::memory_order_relaxed)) {
        static std::uint64_t last = 0;
        const std::uint64_t now = nowMs();
        if (now - last >= 2000) {
            last = now;
            BR_LOG_INFO("d3d9: Present=%u drawPrim=%u drawIdx=%u mercerMatches=%u mercerReg=%u "
                        "scopedCorr=%u active=%d skipped=%u mode=%d lastRenderThread=%u | mesh21060=%u "
                        "playerOff=0x%X elMatches=%u elSkipped=%u elBatches=%u playerGo=0x%08X "
                        "| matteFrames=%u mattePx=%u matteBatches=%u maskRT=%d depthTexFmt=0x%X "
                        "depthRtFmt=0x%X depthFrames=%u depthCovered=%u depthMin=%.5f "
                        "depthMax=%.5f exportFrames=%u depthOnlySkipped=%u | scoped=%d xdumps=%u",
                        g_presentCalls.load(std::memory_order_relaxed),
                        g_drawPrimCalls.load(std::memory_order_relaxed),
                        g_drawIndexedCalls.load(std::memory_order_relaxed),
                        g_mercerMatchCount.load(std::memory_order_relaxed),
                        g_mercerReg.load(std::memory_order_relaxed),
                        g_scopedCorrections.load(std::memory_order_relaxed),
                        g_mercerActive.load(std::memory_order_relaxed) ? 1 : 0,
                        g_skippedDraws.load(std::memory_order_relaxed),
                        g_mode.load(std::memory_order_relaxed),
                        g_lastThreadId.load(std::memory_order_relaxed),
                        g_f21060Calls.load(std::memory_order_relaxed),
                        g_playerElementOffset.load(std::memory_order_relaxed),
                        g_playerElementMatches.load(std::memory_order_relaxed),
                        g_playerElementsSkipped.load(std::memory_order_relaxed),
                        g_playerElementBatches.load(std::memory_order_relaxed),
                        bridge::hook::playerGameObject(),
                        g_matteFrames.load(std::memory_order_relaxed),
                        g_mattePixels.load(std::memory_order_relaxed),
                        g_matteDrawBatches.load(std::memory_order_relaxed),
                        g_maskRT != nullptr ? 1 : 0,
                        static_cast<unsigned>(g_depthFormat),
                        static_cast<unsigned>(g_depthRtFormat),
                        g_depthFrames.load(std::memory_order_relaxed),
                        g_depthCovered.load(std::memory_order_relaxed),
                        static_cast<double>(g_depthMin.load(std::memory_order_relaxed)),
                        static_cast<double>(g_depthMax.load(std::memory_order_relaxed)),
                        g_exportFrames.load(std::memory_order_relaxed),
                        g_depthOnlySkipped.load(std::memory_order_relaxed),
                        bridge::hook::cameraScopedActive() ? 1 : 0,
                        g_xformDumps.load(std::memory_order_relaxed));
        }
        return;
    }
    const std::uintptr_t base =
        reinterpret_cast<std::uintptr_t>(GetModuleHandleA("prototypeenginef.dll"));
    if (base == 0) return;
    const auto device = *reinterpret_cast<std::uint32_t*>(base + (kDeviceGlobal - kGhidraBase));
    if (device < 0x10000) return;
    tryHookDevice(device);
}

void setExtraBodies(const float (*positions)[3], unsigned count) {
    if (count > kExtraBodiesMax) count = kExtraBodiesMax;
    for (unsigned i = 0; i < count; ++i)
        for (int k = 0; k < 3; ++k) g_extraBodies[i][k].store(positions[i][k], std::memory_order_relaxed);
    if (g_extraBodyCount.exchange(count) != count)
        BR_LOG_INFO("d3d9: %u piece(s) of cut people drawn in his picture", count);
}

void askDrawCensus() {
    const std::uint64_t now = GetTickCount64();
    const std::uint64_t last = g_censusAskMs.load(std::memory_order_relaxed);
    if (last != 0 && now - last < 8000) return;
    g_censusAskMs.store(now, std::memory_order_relaxed);
}

std::uint64_t bodyDrawnMs() { return g_bodyDrawnMsShared.load(std::memory_order_relaxed); }

void setMenuShown(bool shown) {
    if (g_menuShown.exchange(shown) != shown) {
        BR_LOG_INFO("d3d9: Prototype's pause menu %s", shown ? "open: its whole picture is published, in front" : "closed: the matte again");
    }
}

void setBodyHidden(bool hidden) {
    if (g_bodyHidden.exchange(hidden) != hidden) {
        BR_LOG_INFO("d3d9: his body is %s", hidden ? "left out of the picture (the host draws him)" : "drawn again");
    }
}

}  // namespace d3d9hook
}  // namespace bridge
