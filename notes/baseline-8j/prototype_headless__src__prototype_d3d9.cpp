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
constexpr int kVtPresent = 17;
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
DrawPrimitiveUPFn g_origDrawPrimitiveUP = nullptr;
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

// Mercer-matte extraction (mode kDiagMercerMatte): the live device and a dedicated
// colour render target (+ own depth-stencil) that receives ONLY the player's
// elements. The main render target stays Mercer-free. Created on device hook.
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

void captureMaskCamera() {
    float w[16];
    float hf = 0, vf = 0, n = 0.1f, f = 1000.0f, a = 1.6f;
    if (!bridge::hook::cameraWorldMatrix(w)) return;
    if (!bridge::hook::cameraProjectionParams(hf, vf, n, f, a)) return;
    const std::uint32_t s = g_maskCamSeq.load(std::memory_order_relaxed);
    g_maskCamSeq.store(s + 1, std::memory_order_relaxed);  // odd: writing
    std::memcpy(g_maskCamW, w, sizeof(g_maskCamW));
    g_maskCamHfov = hf; g_maskCamVfov = vf; g_maskCamNear = n;
    g_maskCamFar = f; g_maskCamAspect = a;
    g_maskCamValid.store(true, std::memory_order_relaxed);
    g_maskCamSeq.store(s + 2, std::memory_order_relaxed);  // even: done
}

bool snapshotMaskCamera(float w[16], float& hf, float& vf, float& n, float& f, float& a) {
    if (!g_maskCamValid.load(std::memory_order_relaxed)) return false;
    const std::uint32_t s1 = g_maskCamSeq.load(std::memory_order_acquire);
    if (s1 & 1u) return false;  // write in progress
    float tw[16];
    std::memcpy(tw, g_maskCamW, sizeof(tw));
    float thf = g_maskCamHfov, tvf = g_maskCamVfov, tn = g_maskCamNear,
          tf = g_maskCamFar, ta = g_maskCamAspect;
    if (g_maskCamSeq.load(std::memory_order_acquire) != s1) return false;  // torn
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
bool ensureMatteTargets(std::uint32_t w, std::uint32_t h) {
    if (g_device == nullptr || w == 0 || h == 0) return false;
    if (g_maskRT != nullptr && g_maskW == w && g_maskH == h && g_maskDS != nullptr) return true;
    if (g_maskRT != nullptr) { g_maskRT->Release(); g_maskRT = nullptr; }
    if (g_colorRT != nullptr) { g_colorRT->Release(); g_colorRT = nullptr; }
    if (g_maskDS != nullptr) { g_maskDS->Release(); g_maskDS = nullptr; }
    if (g_maskDepthTex != nullptr) { g_maskDepthTex->Release(); g_maskDepthTex = nullptr; }
    if (g_depthRT != nullptr) { g_depthRT->Release(); g_depthRT = nullptr; }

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
        BR_LOG_WARN("d3d9: matte target creation failed (rt=0x%08X ds=0x%08X) %ux%u",
                    static_cast<unsigned>(hrt), static_cast<unsigned>(hds), w, h);
        if (g_maskRT != nullptr) { g_maskRT->Release(); g_maskRT = nullptr; }
        if (g_maskDS != nullptr) { g_maskDS->Release(); g_maskDS = nullptr; }
        return false;
    }
    g_maskW = w;
    g_maskH = h;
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

// Global winding fix. When the bridge drives Prototype's camera the fed transform makes the
// ENTIRE guest scene (world + buildings + Mercer) render inside-out. Flipping the engine's cull
// order restores correct front faces for everything at once and does NOT mirror the world, so it
// avoids the body-rotation drift the mirror experiment caused. Only active while the override is.
HRESULT STDMETHODCALLTYPE HookedSetRenderState(IDirect3DDevice9* device, D3DRENDERSTATETYPE state,
                                               DWORD value) {
    if (state == D3DRS_CULLMODE &&
        (bridge::hook::cameraOverrideActive() || bridge::hook::cameraXformSubActive())) {
        if (value == D3DCULL_CCW) value = D3DCULL_CW;
        else if (value == D3DCULL_CW) value = D3DCULL_CCW;
    }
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
    static int scanBatches = 0;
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

    const std::uint32_t offset = g_playerElementOffset.load(std::memory_order_relaxed);
    const std::uint32_t playerGo = bridge::hook::playerGameObject();
    const std::uint32_t playerDrawable = bridge::hook::playerDrawable();
    const std::uint32_t playerH = bridge::hook::playerHandle();
    const int mode = g_mode.load(std::memory_order_relaxed);
    const bool hidden = (mode == kDiagMercerHidden);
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
            unsigned np = 0, no = 0;
            for (unsigned i = 0; i < count; ++i) {
                bool isPlayer = false;
                if (elements[i] >= 0x10000) {
                    Vec3 e{};
                    isPlayer = elementPositionMatches(elements[i], offset, playerPos, 1.0f, e);
                    if (!isPlayer) {
                        const char* kind =
                            playerElementKind(elements[i], playerGo, playerDrawable, playerH);
                        isPlayer = (kind != nullptr);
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
                if (g_orig21060 != nullptr) g_orig21060(self, array, count);
                return;
            }
            if (np == 0) {  // no player element in this batch
                if (g_orig21060 != nullptr) g_orig21060(self, array, count);
                return;
            }
            if (hidden) {
                // Drop the player from the main frame entirely.
                g_playerElementsSkipped.fetch_add(np, std::memory_order_relaxed);
                g_playerElementBatches.fetch_add(1, std::memory_order_relaxed);
                if (g_orig21060 != nullptr) {
                    g_orig21060(self, no > 0 ? otherEls : nullptr, no);
                }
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
                if (g_orig21060 != nullptr) g_orig21060(self, array, count);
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
                if (g_orig21060 != nullptr) g_orig21060(self, playerEls, np);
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
                if (ds0 != nullptr) g_device->SetDepthStencilSurface(ds0);
                if (rt0 != nullptr) rt0->Release();
                if (ds0 != nullptr) ds0->Release();
                g_matteDrawBatches.fetch_add(1, std::memory_order_relaxed);
                g_maskDirty.store(true, std::memory_order_relaxed);
            }
            if (g_orig21060 != nullptr) {
                if (keepPlayerVisible) {
                    // Keep the player in the MAIN frame too: it is the colour read-back source.
                    g_orig21060(self, playerEls, np);
                }
                g_orig21060(self, no > 0 ? otherEls : nullptr, no);
            }
            return;
        }
    }

    if (g_orig21060 != nullptr) g_orig21060(self, array, count);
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
    device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                  D3DCOLOR_ARGB(0, 0, 0, 0), 1.0f, 0);
    device->SetRenderTarget(0, rt0);
    if (ds0 != nullptr) device->SetDepthStencilSurface(ds0);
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
    device->GetRenderTarget(0, &rt0);
    device->GetDepthStencilSurface(&ds0);
    device->GetViewport(&vp0);
    device->GetFVF(&fvf0);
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
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);

    const float w = static_cast<float>(g_maskW);
    const float h = static_cast<float>(g_maskH);
    MatteQuadVertex v[4] = {
        {-0.5f, -0.5f, 0.0f, 1.0f, 0.0f, 0.0f},
        {w - 0.5f, -0.5f, 0.0f, 1.0f, 1.0f, 0.0f},
        {-0.5f, h - 0.5f, 0.0f, 1.0f, 0.0f, 1.0f},
        {w - 0.5f, h - 0.5f, 0.0f, 1.0f, 1.0f, 1.0f},
    };
    device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(MatteQuadVertex));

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
    device->SetRenderState(D3DRS_ZENABLE, rsZ);
    device->SetRenderState(D3DRS_LIGHTING, rsLight);
    device->SetRenderState(D3DRS_CULLMODE, rsCull);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, rsBlend);
    device->SetRenderState(D3DRS_FOGENABLE, rsFog);
    device->SetRenderState(D3DRS_STENCILENABLE, rsStencil);
    device->SetFVF(fvf0);
    device->SetVertexShader(vs0);
    device->SetPixelShader(ps0);
    device->SetViewport(&vp0);
    device->SetRenderTarget(0, rt0);
    if (ds0 != nullptr) device->SetDepthStencilSurface(ds0);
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
void publishMatte(IDirect3DDevice9* device) {
    if (device == nullptr || g_maskRT == nullptr || g_depthRT == nullptr || g_maskW == 0) return;
    if (!bridge::frame_export::active()) return;
    IDirect3DSurface9* colSys = nullptr;
    IDirect3DSurface9* depSys = nullptr;
    const bool depthIsFloat = (g_depthRtFormat == D3DFMT_R32F);
    // Colour = the mask RT (for its coverage in A - the mask RGB is a flat WHITE matte)
    // with the RGB replaced by the MAIN frame's shaded colour (Mercer left visible in the
    // main pass, GPU-downscaled into g_colorRT). Fallback: mask RGB if the copy fails.
    bool colourReady = false;
    IDirect3DSurface9* mainSys = nullptr;
    IDirect3DSurface9* backbuffer = nullptr;
    if (SUCCEEDED(device->CreateOffscreenPlainSurface(g_maskW, g_maskH, D3DFMT_A8R8G8B8,
                                                      D3DPOOL_SYSTEMMEM, &colSys, nullptr)) &&
        colSys != nullptr && SUCCEEDED(device->GetRenderTargetData(g_maskRT, colSys))) {
        colourReady = true;
        if (g_colorRT != nullptr &&
            SUCCEEDED(device->CreateOffscreenPlainSurface(g_maskW, g_maskH, D3DFMT_A8R8G8B8,
                                                          D3DPOOL_SYSTEMMEM, &mainSys, nullptr)) &&
            mainSys != nullptr &&
            SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)) &&
            backbuffer != nullptr &&
            SUCCEEDED(device->StretchRect(backbuffer, nullptr, g_colorRT, nullptr, D3DTEXF_LINEAR)) &&
            SUCCEEDED(device->GetRenderTargetData(g_colorRT, mainSys))) {
            D3DLOCKED_RECT mr{};
            if (SUCCEEDED(mainSys->LockRect(&mr, nullptr, D3DLOCK_READONLY))) {
                D3DLOCKED_RECT cr0{};
                if (SUCCEEDED(colSys->LockRect(&cr0, nullptr, 0))) {
                    const std::uint32_t W = g_maskW, H = g_maskH;
                    // 1. coverage = mask alpha.
                    std::vector<std::uint8_t> cov(static_cast<std::size_t>(W) * H);
                    for (std::uint32_t ry = 0; ry < H; ++ry) {
                        const std::uint8_t* arow = static_cast<const std::uint8_t*>(cr0.pBits) +
                                                   static_cast<std::size_t>(ry) * cr0.Pitch + 3;
                        for (std::uint32_t rx = 0; rx < W; ++rx) {
                            cov[static_cast<std::size_t>(ry) * W + rx] = (arow[rx * 4] > 128) ? 1 : 0;
                        }
                    }
                    // 2. Flood-fill the OUTSIDE from the frame border over coverage==0; whatever
                    //    background remains is an interior hole (a body part the mask pass missed)
                    //    and must be filled so the silhouette is not see-through.
                    std::vector<std::uint8_t> outside(cov.size(), 0);
                    std::vector<std::uint32_t> stack;
                    stack.reserve(cov.size() / 8);
                    auto pushBg = [&](std::uint32_t x, std::uint32_t y) {
                        const std::size_t i = static_cast<std::size_t>(y) * W + x;
                        if (!cov[i] && !outside[i]) {
                            outside[i] = 1;
                            stack.push_back(static_cast<std::uint32_t>(i));
                        }
                    };
                    for (std::uint32_t x = 0; x < W; ++x) { pushBg(x, 0); pushBg(x, H - 1); }
                    for (std::uint32_t y = 0; y < H; ++y) { pushBg(0, y); pushBg(W - 1, y); }
                    while (!stack.empty()) {
                        const std::uint32_t i = stack.back(); stack.pop_back();
                        const std::uint32_t x = i % W, y = i / W;
                        if (x > 0) pushBg(x - 1, y);
                        if (x + 1 < W) pushBg(x + 1, y);
                        if (y > 0) pushBg(x, y - 1);
                        if (y + 1 < H) pushBg(x, y + 1);
                    }
                    // 3. Write: solid (coverage OR interior hole) takes the main-frame RGB; the
                    //    rest is blacked out -> a clean Mercer-only published colour frame.
                    for (std::uint32_t ry = 0; ry < H; ++ry) {
                        const std::uint8_t* srow = static_cast<const std::uint8_t*>(mr.pBits) +
                                                   static_cast<std::size_t>(ry) * mr.Pitch;
                        std::uint8_t* drow = static_cast<std::uint8_t*>(cr0.pBits) +
                                             static_cast<std::size_t>(ry) * cr0.Pitch;
                        for (std::uint32_t rx = 0; rx < W; ++rx) {
                            const std::size_t i = static_cast<std::size_t>(ry) * W + rx;
                            const bool solid = cov[i] || !outside[i];
                            drow[rx * 4 + 0] = solid ? srow[rx * 4 + 0] : 0;
                            drow[rx * 4 + 1] = solid ? srow[rx * 4 + 1] : 0;
                            drow[rx * 4 + 2] = solid ? srow[rx * 4 + 2] : 0;
                            drow[rx * 4 + 3] = solid ? 0xFF : 0;
                        }
                    }
                    colSys->UnlockRect();
                }
                mainSys->UnlockRect();
            }
        }
    }
    if (backbuffer != nullptr) backbuffer->Release();
    if (mainSys != nullptr) mainSys->Release();
    if (colourReady &&
        SUCCEEDED(device->CreateOffscreenPlainSurface(g_maskW, g_maskH, g_depthRtFormat,
                                                      D3DPOOL_SYSTEMMEM, &depSys, nullptr)) &&
        depSys != nullptr && SUCCEEDED(device->GetRenderTargetData(g_depthRT, depSys))) {
        D3DLOCKED_RECT cr{}, dr{};
        if (SUCCEEDED(colSys->LockRect(&cr, nullptr, D3DLOCK_READONLY)) &&
            SUCCEEDED(depSys->LockRect(&dr, nullptr, D3DLOCK_READONLY))) {
            // Derive the guest view + projection from the recovered camera.
            float camW[16];
            float hfov = 0.0f, vfov = 0.0f, nearClip = 0.1f, farClip = 1000.0f, aspect = 1.6f;
            float view[16] = {0}, proj[16] = {0};
            float cx = 0, cy = 0, cz = 0;
            // Prefer the camera captured at the mask draw (same frame as the matte);
            // fall back to the live render-view camera if no snapshot exists.
            const bool haveCam =
                snapshotMaskCamera(camW, hfov, vfov, nearClip, farClip, aspect) ||
                (bridge::hook::cameraWorldMatrix(camW) &&
                 bridge::hook::cameraProjectionParams(hfov, vfov, nearClip, farClip, aspect));
            if (haveCam) {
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
                if (bridge::hook::cameraScopedActive() && proj[0] > 1e-6f) {
                    const float ea = g_engineAspect.load(std::memory_order_relaxed);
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
                nearClip, farClip, hfov, aspect,
                (bridge::hook::cameraOverrideActive() && !bridge::hook::cameraScopedActive()),
                g_maskW, g_maskH);
            if (ok) g_exportFrames.fetch_add(1, std::memory_order_relaxed);
            depSys->UnlockRect();
            colSys->UnlockRect();
        }
    }
    if (colSys != nullptr) colSys->Release();
    if (depSys != nullptr) depSys->Release();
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
    const int mode = g_mode.load(std::memory_order_relaxed);
    // Keep the mask targets matched to the live render size. The device can be hooked
    // while a transient render target (e.g. the loading screen at a different size) is
    // bound, so re-check the viewport each Present and recreate if it changed.
    if ((mode == kDiagMercerMatte || mode == kDiagDepthDiag || mode == kDiagMercerHidden) &&
        device != nullptr) {
        D3DVIEWPORT9 vpNow{};
        if (SUCCEEDED(device->GetViewport(&vpNow)) && vpNow.Width > 0 && vpNow.Height > 0) {
            const std::uint32_t mw = vpNow.Width / kMatteDownscale;
            const std::uint32_t mh = vpNow.Height / kMatteDownscale;
            if (mw != g_maskW || mh != g_maskH) {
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
    // Only touch the mask targets once the player has actually been drawn into the
    // mask this frame. At the main menu `0x10621060` never runs, so nothing is
    // redirected and the Present-side resolve/publish/readback stays off - this was
    // the configuration that faulted prototypef in VCRUNTIME140.
    if ((mode == kDiagMercerMatte || mode == kDiagDepthDiag) && device != nullptr &&
        g_maskRT != nullptr && g_maskDirty.load(std::memory_order_relaxed)) {
        static std::uint64_t lastTransport = 0;
        static std::uint64_t lastDiag = 0;
        const std::uint64_t now = nowMs();
        // Fast transport path (colour + coverage + float depth) every frame the mask
        // was drawn: the GTA compositor needs the freshest possible feed (the old 33 ms
        // ~30 Hz cap was the observed motion-lag source once the mask was downscaled).
        if (now - lastTransport >= 1) {
            lastTransport = now;
            g_maskDirty.store(false, std::memory_order_relaxed);
            resolveDepth(device);   // GPU-side depth resolve into g_depthRT
            publishMatte(device);   // colour+coverage+depth -> Local\ProtoGtaFrame
            // Heavy human-readable diagnostics (BMPs, distribution, histogram) stay
            // at 1 Hz so they don't dominate the frame.
            if (now - lastDiag >= 1000) {
                lastDiag = now;
                readbackMatte(device);
                readbackDepth(device);
            }
            resetMatteTargets(device);
        }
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
    if (g_mode.load(std::memory_order_relaxed) == kDiagMercerHidden &&
        g_mercerActive.load(std::memory_order_relaxed)) {
        g_skippedDraws.fetch_add(1, std::memory_order_relaxed);
        return D3D_OK;  // reversible: skip only Mercer's submission
    }
    if (g_origDrawPrimitive != nullptr) return g_origDrawPrimitive(device, type, startVertex, primitiveCount);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE HookedDrawIndexedPrimitive(IDirect3DDevice9* device,
                                                     D3DPRIMITIVETYPE type, INT baseVertexIndex,
                                                     UINT minVertexIndex, UINT numVertices,
                                                     UINT startIndex, UINT primitiveCount) {
    g_drawIndexedCalls.fetch_add(1, std::memory_order_relaxed);
    maybeDumpDrawState(device);
    noteGeometryCaller(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
    if (g_mode.load(std::memory_order_relaxed) == kDiagMercerHidden &&
        g_mercerActive.load(std::memory_order_relaxed)) {
        g_skippedDraws.fetch_add(1, std::memory_order_relaxed);
        return D3D_OK;
    }
    if (g_origDrawIndexedPrimitive != nullptr) {
        return g_origDrawIndexedPrimitive(device, type, baseVertexIndex, minVertexIndex,
                                          numVertices, startIndex, primitiveCount);
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE HookedDrawPrimitiveUP(IDirect3DDevice9* device, D3DPRIMITIVETYPE type,
                                                UINT primitiveCount, const void* vertexData,
                                                UINT vertexStride) {
    g_drawPrimCalls.fetch_add(1, std::memory_order_relaxed);
    noteGeometryCaller(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
    if (g_mode.load(std::memory_order_relaxed) == kDiagMercerHidden &&
        g_mercerActive.load(std::memory_order_relaxed)) {
        g_skippedDraws.fetch_add(1, std::memory_order_relaxed);
        return D3D_OK;
    }
    if (g_origDrawPrimitiveUP != nullptr) {
        return g_origDrawPrimitiveUP(device, type, primitiveCount, vertexData, vertexStride);
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE HookedDrawIndexedPrimitiveUP(
    IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT minVertexIndex, UINT numVertices,
    UINT primitiveCount, const void* indexData, D3DFORMAT indexFormat,
    const void* vertexData, UINT vertexStride) {
    g_drawIndexedCalls.fetch_add(1, std::memory_order_relaxed);
    noteGeometryCaller(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress())));
    if (g_mode.load(std::memory_order_relaxed) == kDiagMercerHidden &&
        g_mercerActive.load(std::memory_order_relaxed)) {
        g_skippedDraws.fetch_add(1, std::memory_order_relaxed);
        return D3D_OK;
    }
    if (g_origDrawIndexedPrimitiveUP != nullptr) {
        return g_origDrawIndexedPrimitiveUP(device, type, minVertexIndex, numVertices,
                                            primitiveCount, indexData, indexFormat, vertexData,
                                            vertexStride);
    }
    return D3D_OK;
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

    const std::uintptr_t d3d9Base = reinterpret_cast<std::uintptr_t>(GetModuleHandleA("d3d9.dll"));
    if (!inModule(reinterpret_cast<std::uintptr_t>(vtable[0]), d3d9Base) ||
        !inModule(reinterpret_cast<std::uintptr_t>(vtable[1]), d3d9Base) ||
        !inModule(reinterpret_cast<std::uintptr_t>(vtable[2]), d3d9Base)) {
        BR_LOG_WARN("d3d9: candidate 0x%08X vtable=%p not IDirect3DDevice9", deviceRaw, vtable);
        return;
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
    patchSlot(vtable, kVtSetRenderState, reinterpret_cast<void*>(&HookedSetRenderState),
              reinterpret_cast<void**>(&g_origSetRenderState));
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

    g_device = device;
    const std::uint32_t mw = viewport.Width / kMatteDownscale;
    const std::uint32_t mh = viewport.Height / kMatteDownscale;
    ensureMatteTargets(mw, mh);
    BR_LOG_INFO("d3d9: mask downscale=%u -> %ux%u (backbuffer %ux%u)", kMatteDownscale, mw, mh,
                viewport.Width, viewport.Height);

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
    BR_LOG_INFO("d3d9: device probe armed (global=0x%08llX)",
                static_cast<unsigned long long>(kDeviceGlobal));
    bridge::frame_export::initialize();
    // Hook the verified geometry submission (pure3d::dxContext::drawPrimStream) to
    // learn the pass that iterates our primStreams.
    const std::uintptr_t base =
        reinterpret_cast<std::uintptr_t>(GetModuleHandleA("prototypeenginef.dll"));
    if (base != 0) {
        g_origDrawPrimStream = reinterpret_cast<DrawPrimStreamFn>(hook::installRawInlineHook(
            base + (0x1061FB40u - 0x10000000u), 8,
            reinterpret_cast<void*>(&HookedDrawPrimStream)));
        BR_LOG_INFO("d3d9: drawPrimStream hook installed=%d",
                    g_origDrawPrimStream != nullptr ? 1 : 0);
        g_orig3630 = reinterpret_cast<Func3630>(hook::installRawInlineHook(
            base + (0x106F3630u - 0x10000000u), 6,
            reinterpret_cast<void*>(&Hooked3630)));
        BR_LOG_INFO("d3d9: submit3630 hook installed=%d", g_orig3630 != nullptr ? 1 : 0);
        g_orig21060 = reinterpret_cast<Func21060>(hook::installRawInlineHook(
            base + (0x10621060u - 0x10000000u), 5,
            reinterpret_cast<void*>(&Hooked10621060)));
        BR_LOG_INFO("d3d9: mesh21060 hook installed=%d", g_orig21060 != nullptr ? 1 : 0);
    }
}

void poll() {
    // These helpers deliberately fault on bad pointers and recover via SEH; tell
    // the crash reporter to ignore faults at these PCs (they are not crashes).
    static bool crashRangesRegistered = false;
    if (!crashRangesRegistered) {
        crashRangesRegistered = true;
        bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&readU32At), 0x80);
        bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&readElements), 0x80);
    }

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

}  // namespace d3d9hook
}  // namespace bridge

