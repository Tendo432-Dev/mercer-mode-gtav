/*
 * ProtoCompositor.asi - GTA V side of the Prototype passthrough.
 *
 * A ReShade add-on (header-only API, registered at runtime) that reads Prototype's
 * frame transport "Local\\ProtoGtaFrame" and uploads it into the PROTOCOLOR /
 * PROTODEPTH textures consumed by ProtoPassthrough.fx.
 *
 * Stage 1: flat overlay only - no depth test, no reprojection. GTA gameplay is not
 * modified; the effect is a pure passthrough until a frame is available and the
 * diagnostic file enables it.
 *
 * Runtime diagnostic: a file "proto_compositor.txt" next to GTA5.exe, re-read ~2 Hz.
 *   (missing) / off        -> passthrough (ProtoActive = false)
 *   color                  -> raw Mercer colour composited by coverage
 *   matte                  -> raw coverage
 *   bbox                   -> darkened GTA + coverage + frame outline
 *   depth                  -> depth tint
 *
 * Lighting passthrough: a file "proto_lighting.txt" next to GTA5.exe, re-read ~2 Hz
 * (absent = off). `<mode> [strength] [reference]`, mode = off / on (auto) / screen /
 * clock / split / debug - see ProtoPassthrough.fx "Lighting passthrough". The GTA
 * bridge's "Local\\ProtoGtaLighting" block (gta_bridge/src/scene_light.hpp) gives the
 * clock / weather / interior prior; Mercer's own mean luminance in the guest frame is
 * measured here on every new frame.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "reshade.hpp"
#include "proto_frame.hpp"

using namespace reshade::api;

namespace {

constexpr const char* kEffect = "ProtoPassthrough.fx";
std::atomic<bool> g_registered{false};
HMODULE g_module = nullptr;

struct Layer {
    resource tex = {0};
    resource_view srv = {0};
};
Layer g_colour, g_depth;
std::uint32_t g_width = 0, g_height = 0;
bool g_hasFrame = false;
// Last uploaded frame's camera data. The warp must be rebuilt every GTA frame from
// THIS (constant between guest publishes) plus the live T_align - using the per-tick
// `latest()` result made ProtoReproject flip off on non-new frames (flicker).
protoframe::Frame g_lastFrame;
bool g_haveLastFrame = false;
std::int64_t g_lastPublished = -1;
std::int64_t g_lastDiagMs = 0;
std::uint64_t g_lastFrameMs = 0;  // last time a NEW frame was read (restart detection)
std::atomic<bool> g_activeWanted{false};
std::atomic<int> g_debug{0};

std::uint64_t nowMs() { return GetTickCount64(); }

// --- Placement block (impostor point + camera basis + T_align) --------------
// Written by the GTA bridge (gta_bridge/src/placement.cpp); read-only here.
// Must match placement::Block exactly (256 bytes, version 2).
struct PlacementBlock {
    std::uint32_t magic;         // 0
    std::uint32_t version;       // 4
    std::int32_t valid;          // 8
    std::int32_t align_valid;    // 12
    std::int64_t frame_id;       // 16
    std::int64_t timestamp_ms;   // 24
    float screen_u, screen_v, depth, fov, aspect, near_clip, far_clip;  // 32..56
    float cam_pos[3];            // 60
    float cam_rot[3];            // 72
    float mercer[3];             // 84
    float scale;                 // 96
    float native_u, native_v;    // 100,104
    std::int32_t native_valid;   // 108
    std::int32_t screen_w, screen_h, active_w, active_h;  // 112..124
    float cam_right[3];          // 128
    float cam_up[3];             // 140
    float cam_fwd[3];            // 152
    float tan_half_v;            // 164
    float tan_half_h;            // 168
    float align_scale;           // 172
    float align_r[9];            // 176..208
    float align_t[3];            // 212
    float proto_pos[3];          // 224
    float proto_heading;         // 236
    float gta_pos[3];            // 240
    float gta_heading;           // 252
};
static_assert(sizeof(PlacementBlock) == 256, "PlacementBlock layout must match placement::Block");
constexpr wchar_t kPlacementName[] = L"Local\\ProtoGtaPlacement";
constexpr std::uint32_t kPlacementMagic = 0x50544750u;

// --- Small row-vector 4x4 helpers -------------------------------------------
// Row-vector convention: p' = p * M, translation in M[3][0..2].
void matMul(const float a[16], const float b[16], float out[16]) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) s += a[i * 4 + k] * b[k * 4 + j];
            out[i * 4 + j] = s;
        }
}

// Inverse of an affine row-vector transform (last column 0,0,0,1).
bool affineInverse(const float m[16], float out[16]) {
    const float a = m[0], b = m[1], c = m[2];
    const float d = m[4], e = m[5], f = m[6];
    const float g = m[8], h = m[9], i = m[10];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (std::fabs(det) < 1e-9f) return false;
    const float inv = 1.0f / det;
    out[0] = (e * i - f * h) * inv;  out[1] = (c * h - b * i) * inv;  out[2] = (b * f - c * e) * inv;  out[3] = 0.0f;
    out[4] = (f * g - d * i) * inv;  out[5] = (a * i - c * g) * inv;  out[6] = (c * d - a * f) * inv;  out[7] = 0.0f;
    out[8] = (d * h - e * g) * inv;  out[9] = (b * g - a * h) * inv;  out[10] = (a * e - b * d) * inv; out[11] = 0.0f;
    const float tx = m[12], ty = m[13], tz = m[14];
    out[12] = -(tx * out[0] + ty * out[4] + tz * out[8]);
    out[13] = -(tx * out[1] + ty * out[5] + tz * out[9]);
    out[14] = -(tx * out[2] + ty * out[6] + tz * out[10]);
    out[15] = 1.0f;
    return true;
}

// Warp uniforms: guest-cam-space point for a GTA-camera-space point p is
//   pm = (dot(p, WarpC0), dot(p, WarpC1), dot(p, WarpC2)) + WarpT
float g_warpC0[3] = {1, 0, 0}, g_warpC1[3] = {0, 1, 0}, g_warpC2[3] = {0, 0, 1};
float g_warpT[3] = {0, 0, 0};
bool g_reprojectValid = false;
HANDLE g_placeMap = nullptr;
const PlacementBlock* g_place = nullptr;

const PlacementBlock* placement() {
    if (g_place != nullptr) return g_place;
    if (g_placeMap == nullptr)
        g_placeMap = OpenFileMappingW(FILE_MAP_READ, FALSE, kPlacementName);
    if (g_placeMap == nullptr) return nullptr;
    g_place = static_cast<const PlacementBlock*>(
        MapViewOfFile(g_placeMap, FILE_MAP_READ, 0, 0, sizeof(PlacementBlock)));
    if (g_place != nullptr && g_place->magic != kPlacementMagic) {
        UnmapViewOfFile(const_cast<PlacementBlock*>(g_place));
        g_place = nullptr;
    }
    return g_place;
}

// --- Scene lighting block (GTA clock / weather / interior) -------------------
// Written by the GTA bridge (gta_bridge/src/scene_light.cpp); read-only here.
// Must match scenelight::Block exactly (64 bytes, version 1).
struct LightingBlock {
    std::uint32_t magic;         // 0
    std::uint32_t version;       // 4
    std::int64_t timestamp_ms;   // 8
    float clock_hours;           // 16
    float cloud;                 // 20
    float fog;                   // 24
    float snow;                  // 28
    float rain;                  // 32
    std::int32_t interior;       // 36
    std::uint32_t weather_prev;  // 40
    std::uint32_t weather_next;  // 44
    float weather_mix;           // 48
    std::int32_t valid;          // 52
    std::uint32_t seq;           // 56
    std::uint32_t hide_guest;    // 60  1 = GTA's pause menu is up: draw nothing of Prototype
    float sun_dir[3];            // 64 (v2) towards GTA's sun, GTA world
    float sun_shadow;            // 76 (v2) how hard a shadow it casts, 0..1
};
static_assert(sizeof(LightingBlock) == 80, "LightingBlock layout must match scenelight::Block");
constexpr wchar_t kLightingName[] = L"Local\\ProtoGtaLighting";
constexpr std::uint32_t kLightingMagic = 0x4C544750u;  // 'PGTL'
constexpr std::uint32_t kLightingVersion = 2;
HANDLE g_lightMap = nullptr;
const LightingBlock* g_light = nullptr;
std::uint64_t g_lastLightOpenMs = 0;

// The block lives as long as the GTA plugin (same process); it may appear after us,
// so a missing one is looked for again once a second.
const LightingBlock* lighting() {
    if (g_light != nullptr) return g_light;
    const std::uint64_t now = GetTickCount64();
    if (now - g_lastLightOpenMs < 1000) return nullptr;
    g_lastLightOpenMs = now;
    if (g_lightMap == nullptr)
        g_lightMap = OpenFileMappingW(FILE_MAP_READ, FALSE, kLightingName);
    if (g_lightMap == nullptr) return nullptr;
    g_light = static_cast<const LightingBlock*>(
        MapViewOfFile(g_lightMap, FILE_MAP_READ, 0, 0, sizeof(LightingBlock)));
    if (g_light != nullptr &&
        (g_light->magic != kLightingMagic || g_light->version != kLightingVersion)) {
        UnmapViewOfFile(const_cast<LightingBlock*>(g_light));
        g_light = nullptr;
    }
    return g_light;
}

// proto_lighting.txt: mode (0 off, 1 auto, 2 screen, 3 clock, 4 split, 5 debug),
// strength 0..1 and the screen reference luminance (linear). Defaults: off, 1, 0.12.
std::atomic<int> g_lightMode{0};
std::atomic<float> g_lightStrength{1.0f};
std::atomic<float> g_lightReference{0.12f};
const char* const kLightModeNames[] = {"off", "auto", "screen", "clock", "split", "debug"};

// Mercer's own mean linear luminance in the guest frame (his body only: alpha 255
// and a real depth - the HUD has depth 0, effects have lower alpha) and the share
// of the frame he covers. The shader softens Prototype's own shading around it.
float g_bodyLuma = 0.0f;
float g_bodyShare = 0.0f;

void measureBody(const protoframe::Frame& f) {
    static float lut[256];
    static bool lutReady = false;
    if (!lutReady) {
        for (int i = 0; i < 256; ++i) lut[i] = std::pow(static_cast<float>(i) / 255.0f, 2.2f);
        lutReady = true;
    }
    if (f.colour == nullptr || f.depth == nullptr || f.width == 0 || f.height == 0) return;
    constexpr std::uint32_t kStride = 3;  // every 3rd pixel of every 3rd row is plenty
    const float* depth = reinterpret_cast<const float*>(f.depth);
    double sum = 0.0;
    std::uint32_t body = 0, total = 0;
    for (std::uint32_t y = 0; y < f.height; y += kStride) {
        const std::uint8_t* row = f.colour + static_cast<std::size_t>(y) * f.width * 4u;
        const float* drow = depth + static_cast<std::size_t>(y) * f.width;
        for (std::uint32_t x = 0; x < f.width; x += kStride) {
            ++total;
            const std::uint8_t* px = row + static_cast<std::size_t>(x) * 4u;
            if (px[3] != 255 || !(drow[x] > 1e-6f) || !(drow[x] < 1.0f)) continue;
            sum += 0.2126f * lut[px[0]] + 0.7152f * lut[px[1]] + 0.0722f * lut[px[2]];
            ++body;
        }
    }
    g_bodyShare = total > 0 ? static_cast<float>(body) / static_cast<float>(total) : 0.0f;
    if (body >= 32) {
        const float mean = static_cast<float>(sum / body);
        // Eased so one frame of a bright power does not jump the whole grade.
        g_bodyLuma = (g_bodyLuma <= 0.0f) ? mean : g_bodyLuma + (mean - g_bodyLuma) * 0.2f;
    }
}

// Motion-trajectory alignment (robust yaw). Both characters are driven by the same
// controller, so their ground tracks have the same SHAPE; a 2D Procrustes fit of the
// up-mapped Prototype track to the GTA track gives the world yaw (and any uniform
// scale) - stable, unlike headings or the (orbit-sensitive) player->camera vectors.
struct MotionAlign {
    float q[90][2] = {};   // up-mapped proto horizontal (x, -z)
    float g[90][2] = {};   // GTA horizontal (x, y)
    int count = 0;
    float lastPx = 0.0f, lastPz = 0.0f;
    bool haveLast = false;
    float delta = 0.0f;
    float scale = 1.0f;
    bool valid = false;
};
MotionAlign g_motion;

void motionAddSample(const PlacementBlock& pl) {
    const float px = pl.proto_pos[0], pz = pl.proto_pos[2];
    if (g_motion.haveLast) {
        const float dx = px - g_motion.lastPx, dz = pz - g_motion.lastPz;
        if (dx * dx + dz * dz < 0.25f) return;  // need ~0.5 m between samples
    }
    g_motion.lastPx = px;
    g_motion.lastPz = pz;
    g_motion.haveLast = true;

    const int idx = g_motion.count < 90 ? g_motion.count : (g_motion.count % 90);
    g_motion.q[idx][0] = px;
    g_motion.q[idx][1] = -pz;
    g_motion.g[idx][0] = pl.gta_pos[0];
    g_motion.g[idx][1] = pl.gta_pos[1];
    if (g_motion.count < 90) g_motion.count++;

    if (g_motion.count < 6) return;
    float mqx = 0, mqy = 0, mgx = 0, mgy = 0;
    for (int i = 0; i < g_motion.count; ++i) {
        mqx += g_motion.q[i][0]; mqy += g_motion.q[i][1];
        mgx += g_motion.g[i][0]; mgy += g_motion.g[i][1];
    }
    mqx /= g_motion.count; mqy /= g_motion.count;
    mgx /= g_motion.count; mgy /= g_motion.count;
    float a = 0, b = 0, norm = 0, spread = 0;
    for (int i = 0; i < g_motion.count; ++i) {
        const float qx = g_motion.q[i][0] - mqx, qy = g_motion.q[i][1] - mqy;
        const float gx = g_motion.g[i][0] - mgx, gy = g_motion.g[i][1] - mgy;
        a += qx * gx + qy * gy;
        b += qx * gy - qy * gx;
        norm += qx * qx + qy * qy;
        spread += gx * gx + gy * gy;
    }
    // Require a real spread and a good correlation (cos > ~0.5), else keep the last.
    if (norm > 1.0f && spread > 1.0f && (a * a + b * b) > 0.25f * norm * spread) {
        g_motion.delta = std::atan2(b, a);
        g_motion.scale = std::sqrt(a * a + b * b) / norm;
        g_motion.valid = true;
    }
}

// Builds the GTA-camera-space -> guest-camera-space warp from the guest view/proj
// (frame), the GTA camera basis (placement), and T_align (placement):
//   W = inv(V_host) * inv(T_align) * V_guest   (row-vector convention)
bool computeReprojection(const protoframe::Frame& f, const PlacementBlock& pl) {
    motionAddSample(pl);
    // Camera override active (descriptor flag bit 8, set by the guest): the guest
    // rendered from the (mapped) GTA camera, so reprojecting through the LIVE GTA
    // camera is wrong while moving - the published guest frame lags by its frame
    // interval, so W would be inv(V_host_now)*V_host_then (the motion smear). Use an
    // identity warp instead: a straight overlay in the guest's own camera.
    constexpr int kFlagCameraOverride = 8;
    if (f.flags & kFlagCameraOverride) {
        g_warpC0[0] = 1.0f; g_warpC0[1] = 0.0f; g_warpC0[2] = 0.0f;
        g_warpC1[0] = 0.0f; g_warpC1[1] = 1.0f; g_warpC1[2] = 0.0f;
        g_warpC2[0] = 0.0f; g_warpC2[1] = 0.0f; g_warpC2[2] = 1.0f;
        g_warpT[0] = 0.0f;  g_warpT[1] = 0.0f;  g_warpT[2] = 0.0f;
        return true;
    }
    // Host view (world -> GTA camera), columns = basis, row 3 = translation.
    const float* R = pl.cam_right;
    const float* U = pl.cam_up;
    const float* F = pl.cam_fwd;
    const float* cp = pl.cam_pos;
    float Vh[16] = {
        R[0], U[0], F[0], 0.0f,
        R[1], U[1], F[1], 0.0f,
        R[2], U[2], F[2], 0.0f,
        -(cp[0] * R[0] + cp[1] * R[1] + cp[2] * R[2]),
        -(cp[0] * U[0] + cp[1] * U[1] + cp[2] * U[2]),
        -(cp[0] * F[0] + cp[1] * F[1] + cp[2] * F[2]), 1.0f};

    // T_align (proto world -> GTA world), row-vector, taken VERBATIM from the bridge.
    // The guest render camera is driven to gtaCamWorld * inv(A) using the SAME A, so the
    // warp W = inv(V_h)*inv(A)*V_g becomes identity and the matte aligns exactly (the yaw
    // value no longer matters).
    const float A[16] = {
        pl.align_r[0], pl.align_r[1], pl.align_r[2], 0.0f,
        pl.align_r[3], pl.align_r[4], pl.align_r[5], 0.0f,
        pl.align_r[6], pl.align_r[7], pl.align_r[8], 0.0f,
        pl.align_t[0], pl.align_t[1], pl.align_t[2], 1.0f};

    // Guest view (proto world -> guest camera), row-major from the frame.
    float Vg[16];
    for (int k = 0; k < 16; ++k) Vg[k] = f.view[k];

    float invVh[16], invA[16], tmp[16], W[16];
    if (!affineInverse(Vh, invVh) || !affineInverse(A, invA)) return false;
    matMul(invVh, invA, tmp);   // gta_cam -> proto world
    matMul(tmp, Vg, W);         // -> guest camera

    // Columns for the shader dot products (row-vector: pm.x = dot(p, col0) + t.x).
    g_warpC0[0] = W[0];  g_warpC0[1] = W[4];  g_warpC0[2] = W[8];
    g_warpC1[0] = W[1];  g_warpC1[1] = W[5];  g_warpC1[2] = W[9];
    g_warpC2[0] = W[2];  g_warpC2[1] = W[6];  g_warpC2[2] = W[10];
    g_warpT[0] = W[12];  g_warpT[1] = W[13];  g_warpT[2] = W[14];
    return true;
}


// Matte coverage bounding box in the current frame (UV), recomputed ~1 Hz.
float g_matteCenter[2] = {0.5f, 0.5f};
float g_matteHalf[2] = {0.25f, 0.25f};
std::uint64_t g_lastBoundsMs = 0;
void updateMatteBounds(const protoframe::Frame& f) {
    const std::uint64_t now = nowMs();
    if (now - g_lastBoundsMs < 1000) return;
    g_lastBoundsMs = now;
    int minx = static_cast<int>(f.width), miny = static_cast<int>(f.height), maxx = -1, maxy = -1;
    for (std::uint32_t y = 0; y < f.height; ++y) {
        const std::uint8_t* row = f.colour + static_cast<std::size_t>(y) * f.width * 4u;
        for (std::uint32_t x = 0; x < f.width; ++x) {
            const std::uint8_t* px = row + static_cast<std::size_t>(x) * 4u;
            if (px[3] != 0 || px[0] || px[1] || px[2]) {
                if (static_cast<int>(x) < minx) minx = x;
                if (static_cast<int>(x) > maxx) maxx = x;
                if (static_cast<int>(y) < miny) miny = y;
                if (static_cast<int>(y) > maxy) maxy = y;
            }
        }
    }
    if (maxx >= minx && maxy >= miny) {
        g_matteCenter[0] = float(minx + maxx) * 0.5f / float(f.width);
        g_matteCenter[1] = float(miny + maxy) * 0.5f / float(f.height);
        g_matteHalf[0] = float(maxx - minx) * 0.5f / float(f.width);
        g_matteHalf[1] = float(maxy - miny) * 0.5f / float(f.height);
    }
}

void refreshDiag() {
    const std::uint64_t now = nowMs();
    if (now - static_cast<std::uint64_t>(g_lastDiagMs) < 500) return;
    g_lastDiagMs = static_cast<std::int64_t>(now);

    FILE* f = std::fopen("proto_compositor.txt", "r");
    if (f == nullptr) {
        g_activeWanted.store(false, std::memory_order_relaxed);
        return;
    }
    char buf[64] = {};
    if (std::fgets(buf, sizeof(buf), f) == nullptr) buf[0] = '\0';
    std::fclose(f);
    for (char* p = buf; *p; ++p) {
        if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p - 'A' + 'a');
    }
    int debug = 0;
    bool active = true;
    if (std::strstr(buf, "off") != nullptr || buf[0] == '\0') active = false;
    else if (std::strstr(buf, "guest_reproject_debug") != nullptr ||
             std::strstr(buf, "reproject_debug") != nullptr) debug = 5;
    else if (std::strstr(buf, "guest_reproject") != nullptr ||
             std::strstr(buf, "reproject") != nullptr) debug = 4;
    else if (std::strstr(buf, "hostdepth") != nullptr) debug = 6;
    else if (std::strstr(buf, "mercerdepth") != nullptr) debug = 7;
    else if (std::strstr(buf, "depthdiff") != nullptr) debug = 8;
    else if (std::strstr(buf, "matte") != nullptr) debug = 1;
    else if (std::strstr(buf, "bbox") != nullptr) debug = 2;
    else if (std::strstr(buf, "depth") != nullptr) debug = 3;
    g_debug.store(debug, std::memory_order_relaxed);
    g_activeWanted.store(active, std::memory_order_relaxed);

    // Lighting passthrough toggle: `<mode> [strength] [reference]`; absent = on (auto), `off` = off
    // (seen 11-28: with Prototype's clock on GTA's, he sits in GTA's daylight - on by default since).
    int lightMode = 1;
    float strength = 1.0f, reference = 0.12f;
    if (FILE* lf = std::fopen("proto_lighting.txt", "r")) {
        char lbuf[96] = {};
        if (std::fgets(lbuf, sizeof(lbuf), lf) == nullptr) lbuf[0] = '\0';
        std::fclose(lf);
        for (char* p = lbuf; *p; ++p)
            if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p - 'A' + 'a');
        char word[32] = {};
        float a = -1.0f, b = -1.0f;
        const int n = std::sscanf(lbuf, "%31s %f %f", word, &a, &b);
        if (n >= 1) {
            lightMode = 0;
            if (std::strcmp(word, "on") == 0 || std::strcmp(word, "1") == 0 ||
                std::strcmp(word, "auto") == 0) lightMode = 1;
            else if (std::strcmp(word, "screen") == 0) lightMode = 2;
            else if (std::strcmp(word, "clock") == 0) lightMode = 3;
            else if (std::strcmp(word, "split") == 0) lightMode = 4;
            else if (std::strcmp(word, "debug") == 0) lightMode = 5;
        }
        if (n >= 2 && a >= 0.0f) strength = a > 1.0f ? 1.0f : a;
        if (n >= 3 && b > 0.005f) reference = b > 1.0f ? 1.0f : b;
    }
    if (lightMode != g_lightMode.load(std::memory_order_relaxed)) {
        char msg[96];
        std::snprintf(msg, sizeof(msg), "ProtoCompositor: lighting passthrough %s",
                      kLightModeNames[lightMode]);
        reshade::log::message(reshade::log::level::info, msg);
    }
    g_lightMode.store(lightMode, std::memory_order_relaxed);
    g_lightStrength.store(strength, std::memory_order_relaxed);
    g_lightReference.store(reference, std::memory_order_relaxed);
}

// Lighting passthrough uniforms: the toggle, GTA's clock prior and Mercer's own
// luminance. The screen-side measurement of GTA's light runs in the effect itself.
void setLightingUniforms(effect_runtime* runtime) {
    auto find = [&](const char* name) { return runtime->find_uniform_variable(kEffect, name); };
    const int mode = g_lightMode.load(std::memory_order_relaxed);
    if (const effect_uniform_variable v = find("LightMode"); v.handle != 0)
        runtime->set_uniform_value_int(v, mode);
    if (const effect_uniform_variable v = find("LightStrength"); v.handle != 0)
        runtime->set_uniform_value_float(v, g_lightStrength.load(std::memory_order_relaxed));
    if (const effect_uniform_variable v = find("LightReference"); v.handle != 0)
        runtime->set_uniform_value_float(v, g_lightReference.load(std::memory_order_relaxed));
    if (const effect_uniform_variable v = find("GuestBodyLuma"); v.handle != 0)
        runtime->set_uniform_value_float(v, g_bodyLuma, g_bodyShare);
    // Descriptor flag 16: Prototype's own time of day already follows GTA's clock
    // (prototype_timeofday.txt = host), so his colour carries Prototype's light for the hour.
    constexpr int kFlagLitByOwnClock = 16;
    const bool ownClock = g_haveLastFrame && (g_lastFrame.flags & kFlagLitByOwnClock) != 0;
    if (const effect_uniform_variable v = find("GuestOwnClock"); v.handle != 0)
        runtime->set_uniform_value_bool(v, ownClock);

    // The prior counts only while the plugin keeps it fresh (it samples at 4 Hz).
    const LightingBlock* lb = lighting();
    LightingBlock l = {};
    if (lb != nullptr) std::memcpy(&l, lb, sizeof(l));
    const std::uint64_t now = nowMs();
    const bool hostValid = lb != nullptr && l.valid != 0 && l.timestamp_ms > 0 &&
                           now - static_cast<std::uint64_t>(l.timestamp_ms) < 3000;
    if (const effect_uniform_variable v = find("LightHostValid"); v.handle != 0)
        runtime->set_uniform_value_bool(v, hostValid);
    if (hostValid) {
        if (const effect_uniform_variable v = find("LightClock"); v.handle != 0)
            runtime->set_uniform_value_float(v, l.clock_hours);
        if (const effect_uniform_variable v = find("LightWeather"); v.handle != 0)
            runtime->set_uniform_value_float(v, l.cloud, l.fog, l.snow, l.rain);
        if (const effect_uniform_variable v = find("LightInterior"); v.handle != 0)
            runtime->set_uniform_value_float(v, l.interior != 0 ? 1.0f : 0.0f);
    }
    // Mercer's shadow: GTA's sun in GTA's camera space (x right, y up, z forward - the shader's rays),
    // from the placement block's camera axes; w = how hard a shadow (0 = none).
    float sunView[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (const PlacementBlock* pl = placement(); hostValid && pl != nullptr && pl->valid != 0) {
        const float* s = l.sun_dir;
        sunView[0] = s[0] * pl->cam_right[0] + s[1] * pl->cam_right[1] + s[2] * pl->cam_right[2];
        sunView[1] = s[0] * pl->cam_up[0] + s[1] * pl->cam_up[1] + s[2] * pl->cam_up[2];
        sunView[2] = s[0] * pl->cam_fwd[0] + s[1] * pl->cam_fwd[1] + s[2] * pl->cam_fwd[2];
        sunView[3] = l.sun_shadow;
    }
    if (const effect_uniform_variable v = find("SunView"); v.handle != 0)
        runtime->set_uniform_value_float(v, sunView[0], sunView[1], sunView[2], sunView[3]);

    static std::uint64_t lastLog = 0;
    if (mode != 0 && now - lastLog >= 5000) {
        lastLog = now;
        char msg[288];
        std::snprintf(msg, sizeof(msg),
                      "ProtoCompositor: light %s strength=%.2f ref=%.3f | host %s clock=%.2f "
                      "cloud=%.2f fog=%.2f snow=%.2f rain=%.2f interior=%d | his body luma=%.3f "
                      "(%.1f%% of the frame)%s",
                      kLightModeNames[mode], g_lightStrength.load(), g_lightReference.load(),
                      hostValid ? "fresh" : "none", l.clock_hours, l.cloud, l.fog, l.snow, l.rain,
                      l.interior, g_bodyLuma, g_bodyShare * 100.0f,
                      ownClock ? " | Prototype's own time of day follows GTA's clock" : "");
        reshade::log::message(reshade::log::level::info, msg);
    }
}

void destroyLayers(device* dev) {
    for (Layer* l : {&g_colour, &g_depth}) {
        if (l->srv.handle != 0) dev->destroy_resource_view(l->srv);
        if (l->tex.handle != 0) dev->destroy_resource(l->tex);
        *l = Layer();
    }
    g_width = g_height = 0;
    g_hasFrame = false;
    g_haveLastFrame = false;
}

bool createLayers(device* dev, std::uint32_t w, std::uint32_t h) {
    const resource_usage usage = resource_usage::shader_resource | resource_usage::copy_dest;
    auto make = [&](Layer& l, format fmt) -> bool {
        if (!dev->create_resource(resource_desc(w, h, 1, 1, fmt, 1, memory_heap::default_, usage),
                                  nullptr, resource_usage::shader_resource, &l.tex))
            return false;
        return dev->create_resource_view(l.tex, resource_usage::shader_resource,
                                         resource_view_desc(fmt), &l.srv);
    };
    if (!make(g_colour, format::r8g8b8a8_unorm) || !make(g_depth, format::r32_float)) {
        destroyLayers(dev);
        return false;
    }
    return true;
}

void bind(effect_runtime* runtime) {
    runtime->update_texture_bindings("PROTOCOLOR", g_colour.srv, g_colour.srv);
    runtime->update_texture_bindings("PROTODEPTH", g_depth.srv, g_depth.srv);
}

void upload(effect_runtime* runtime, const protoframe::Frame& f) {
    device* dev = runtime->get_device();
    if (f.width != g_width || f.height != g_height) {
        destroyLayers(dev);
        if (!createLayers(dev, f.width, f.height)) return;
        g_width = f.width;
        g_height = f.height;
        bind(runtime);
        char msg[96];
        std::snprintf(msg, sizeof(msg), "ProtoCompositor: layers %ux%u created",
                      g_width, g_height);
        reshade::log::message(reshade::log::level::info, msg);
    }
    const std::size_t layer = static_cast<std::size_t>(f.width) * f.height * 4u;
    subresource_data data;
    data.row_pitch = f.width * 4u;
    data.slice_pitch = static_cast<std::uint32_t>(layer);
    data.data = const_cast<std::uint8_t*>(f.colour);
    dev->update_texture_region(data, g_colour.tex, 0);
    data.data = const_cast<std::uint8_t*>(f.depth);
    dev->update_texture_region(data, g_depth.tex, 0);
    g_hasFrame = true;
}

void on_begin_effects(effect_runtime* runtime, command_list*, resource_view, resource_view) {
    refreshDiag();

    if (!protoframe::open()) {
        // Prototype not running: clean passthrough.
        if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, "ProtoActive");
            v.handle != 0)
            runtime->set_uniform_value_bool(v, false);
        return;
    }

    protoframe::Frame f;
    // The pixels are uploaded straight from the shared slot, after latest()'s seqlock check: the slot's sequence is
    // read again after the upload, and a frame the producer started overwriting meanwhile is not taken (the latest
    // one is tried again, twice at most). If none comes through whole, the torn upload is not shown.
    bool got = protoframe::latest(f, g_lastPublished);
    bool torn = false;
    for (int attempt = 0; got; ++attempt) {
        upload(runtime, f);
        if (protoframe::unchanged(f)) break;
        torn = true;
        if (attempt == 2 || !protoframe::latest(f, g_lastPublished)) got = false;
    }
    if (torn) {
        static std::uint64_t lastTornLog = 0;
        const std::uint64_t nowt = nowMs();
        if (nowt - lastTornLog >= 5000) {
            lastTornLog = nowt;
            reshade::log::message(reshade::log::level::info,
                                  got ? "ProtoCompositor: a frame was overwritten while uploading; re-read"
                                      : "ProtoCompositor: frames kept being overwritten while uploading; holding off");
        }
        if (!got) g_hasFrame = false;
    }
    if (got) {
        g_lastPublished = f.published;
        g_lastFrameMs = nowMs();
        g_lastFrame = f;  // cached camera/near/far for the per-frame warp
        g_haveLastFrame = true;
        updateMatteBounds(f);
        if (g_lightMode.load(std::memory_order_relaxed) != 0) measureBody(f);
        // Verification: log the transported guest camera (once a second).
        static std::uint64_t lastCamLog = 0;
        const std::uint64_t nowc = nowMs();
        if (nowc - lastCamLog >= 1000) {
            lastCamLog = nowc;
            char msg[256];
            std::snprintf(msg, sizeof(msg),
                          "ProtoCompositor: camera pos=(%.2f,%.2f,%.2f) hfov=%.3f aspect=%.3f "
                          "near=%.2f far=%.0f | view.t=(%.2f,%.2f,%.2f) view[15]=%.2f "
                          "proj00=%.3f proj11=%.3f proj14=%.1f proj15=%.2f",
                          f.cam_x, f.cam_y, f.cam_z, f.fov, f.aspect, f.near_clip, f.far_clip,
                          f.view[12], f.view[13], f.view[14], f.view[15], f.proj[0], f.proj[5],
                          f.proj[14], f.proj[15]);
            reshade::log::message(reshade::log::level::info, msg);
        }
    } else {
        // No new frame. Prototype may have restarted: a crashed producer's section
        // survives only through our cached view, so we would read it forever. Drop
        // the view after a couple of seconds and re-open the (new) named mapping.
        const std::uint64_t now = nowMs();
        if (g_lastFrameMs == 0) g_lastFrameMs = now;
        if (now - g_lastFrameMs > 2000) {
            protoframe::close();
            g_lastPublished = -1;
            g_lastFrameMs = 0;
            g_hasFrame = false;
            g_haveLastFrame = false;
            reshade::log::message(reshade::log::level::info,
                                  "ProtoCompositor: producer stale, reopening frame mapping");
        }
    }

    const std::int64_t age = protoframe::age_ms();
    // The Prototype exporter pushes a frame ~30 Hz; tolerate a few dropped frames
    // before falling back to passthrough.
    const bool fresh = age >= 0 && age < 300;
    // GTA's pause menu (the human, 11-30: "i dont want mercer to be visible on the pause screen"): the GTA plugin
    // sets hide_guest in the lighting block while it is up; honoured only while that block is fresh.
    bool hiddenByHost = false;
    if (const LightingBlock* lb = lighting(); lb != nullptr) {
        const std::int64_t stamp = lb->timestamp_ms;
        hiddenByHost = *reinterpret_cast<const volatile std::uint32_t*>(&lb->hide_guest) == 1u && stamp > 0 &&
                       nowMs() - static_cast<std::uint64_t>(stamp) < 3000;
    }
    static bool saidHidden = false;
    if (hiddenByHost != saidHidden) {
        saidHidden = hiddenByHost;
        reshade::log::message(reshade::log::level::info, hiddenByHost ? "ProtoCompositor: GTA is paused - Prototype hidden"
                                                                      : "ProtoCompositor: GTA goes on - Prototype shown again");
    }
    const bool on = g_activeWanted.load(std::memory_order_relaxed) && g_hasFrame && fresh && !hiddenByHost;

    if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, "ProtoActive");
        v.handle != 0)
        runtime->set_uniform_value_bool(v, on);
    if (!on) return;

    if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, "ProtoDebug");
        v.handle != 0)
        runtime->set_uniform_value_int(v, g_debug.load(std::memory_order_relaxed));
    if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, "ProtoSize");
        v.handle != 0)
        runtime->set_uniform_value_float(v, static_cast<float>(g_width),
                                         static_cast<float>(g_height));
    if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, "ProtoAge");
        v.handle != 0)
        runtime->set_uniform_value_float(v, static_cast<float>(age));
    if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, "ProtoNearFar");
        v.handle != 0)
        runtime->set_uniform_value_float(v, g_lastFrame.near_clip, g_lastFrame.far_clip);
    // Frame id normalised into ~[0,1) (mod 1024) purely for a latency/age readout. Both from the frame on screen
    // (g_lastFrame): `f` is empty on GTA frames without a new guest frame.
    if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, "ProtoFrameId");
        v.handle != 0)
        runtime->set_uniform_value_float(v, static_cast<float>(g_lastFrame.frame_id & 1023) / 1024.0f);

    setLightingUniforms(runtime);

    // --- Impostor placement (scaffolding) -----------------------------------
    const PlacementBlock* pl = placement();
    const bool placeValid = pl != nullptr && pl->valid != 0;
    if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, "ProtoValid");
        v.handle != 0)
        runtime->set_uniform_value_bool(v, placeValid);
    if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, "ProtoMatteCenter");
        v.handle != 0)
        runtime->set_uniform_value_float(v, g_matteCenter[0], g_matteCenter[1]);
    if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, "ProtoMatteHalf");
        v.handle != 0)
        runtime->set_uniform_value_float(v, g_matteHalf[0], g_matteHalf[1]);
    if (placeValid) {
        if (const effect_uniform_variable v =
                runtime->find_uniform_variable(kEffect, "ProtoScreenUV");
            v.handle != 0)
            runtime->set_uniform_value_float(v, pl->screen_u, pl->screen_v);
        auto set1 = [&](const char* name, float a) {
            if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, name);
                v.handle != 0)
                runtime->set_uniform_value_float(v, a);
        };
        set1("ProtoDepth", pl->depth);
        set1("ProtoFov", pl->fov);
        set1("ProtoAspect", pl->aspect);
        set1("ProtoScale", pl->scale);
        set1("ProtoLatency",
             static_cast<float>(nowMs() - static_cast<std::uint64_t>(pl->timestamp_ms)));
        if (const effect_uniform_variable v =
                runtime->find_uniform_variable(kEffect, "ProtoNativeValid");
            v.handle != 0)
            runtime->set_uniform_value_bool(v, pl->native_valid != 0);
        if (const effect_uniform_variable v =
                runtime->find_uniform_variable(kEffect, "ProtoNativeUV");
            v.handle != 0)
            runtime->set_uniform_value_float(v, pl->native_u, pl->native_v);
    }

    // --- Guest-depth reprojection (T_align + guest camera + GTA camera) -------
    // W = inv(V_host) * inv(T_align) * V_guest maps a GTA camera-space point to the
    // guest camera. The effect ray-marches GTA pixels through W to find the guest
    // surface (no host depth needed for this intermediate stage).
    bool reprojectOk = false;
    if (g_haveLastFrame && pl != nullptr && pl->align_valid != 0)
        reprojectOk = computeReprojection(g_lastFrame, *pl);
    g_reprojectValid = reprojectOk;
    if (const effect_uniform_variable v =
            runtime->find_uniform_variable(kEffect, "ProtoReproject");
        v.handle != 0)
        runtime->set_uniform_value_bool(v, reprojectOk);
    if (reprojectOk) {
        const protoframe::Frame& gf = g_lastFrame;
        auto set3 = [&](const char* name, const float xyz[3]) {
            if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, name);
                v.handle != 0)
                runtime->set_uniform_value_float(v, xyz[0], xyz[1], xyz[2]);
        };
        set3("WarpC0", g_warpC0);
        set3("WarpC1", g_warpC1);
        set3("WarpC2", g_warpC2);
        set3("WarpT", g_warpT);
        auto set2 = [&](const char* name, float a, float b) {
            if (const effect_uniform_variable v = runtime->find_uniform_variable(kEffect, name);
                v.handle != 0)
                runtime->set_uniform_value_float(v, a, b);
        };
        set2("HostTan", pl->tan_half_h, pl->tan_half_v);
        set2("GuestTan", (gf.proj[0] > 1e-6f) ? 1.0f / gf.proj[0] : 1.0f,
             (gf.proj[5] > 1e-6f) ? 1.0f / gf.proj[5] : 1.0f);
        set2("GuestPlanes", gf.near_clip, gf.far_clip);
        // GTA's gameplay near/far for host-depth occlusion (ReShade DepthBuffer).
        set2("HostPlanes", pl->near_clip, pl->far_clip);

        static std::uint64_t lastMotionLog = 0;
        const std::uint64_t nowm = nowMs();
        if (nowm - lastMotionLog >= 1000) {
            lastMotionLog = nowm;
            char m2[128];
            std::snprintf(m2, sizeof(m2),
                          "ProtoCompositor: motion yaw=%.1f deg scale=%.3f valid=%d n=%d",
                          g_motion.delta * 57.29578f, g_motion.scale,
                          g_motion.valid ? 1 : 0, g_motion.count);
            reshade::log::message(reshade::log::level::info, m2);
        }

        // Verification: where the guest camera and the anchor land in GTA world.
        static std::uint64_t lastWarpLog = 0;
        const std::uint64_t noww = nowMs();
        if (noww - lastWarpLog >= 1000) {
            lastWarpLog = noww;
            const float s = (pl->align_scale > 1e-6f) ? pl->align_scale : 1.0f;
            auto mapP = [&](float px, float py, float pz, float o[3]) {
                o[0] = (px * pl->align_r[0] + py * pl->align_r[3] + pz * pl->align_r[6]) * s + pl->align_t[0];
                o[1] = (px * pl->align_r[1] + py * pl->align_r[4] + pz * pl->align_r[7]) * s + pl->align_t[1];
                o[2] = (px * pl->align_r[2] + py * pl->align_r[5] + pz * pl->align_r[8]) * s + pl->align_t[2];
            };
            float gcam[3], anchorNew[3];
            mapP(static_cast<float>(gf.cam_x), static_cast<float>(gf.cam_y),
                 static_cast<float>(gf.cam_z), gcam);
            mapP(pl->proto_pos[0], pl->proto_pos[1], pl->proto_pos[2], anchorNew);
            char msg[320];
            std::snprintf(msg, sizeof(msg),
                          "ProtoCompositor: reproject guestCamGta=(%.1f,%.1f,%.1f) "
                          "gtaCam=(%.1f,%.1f,%.1f) | anchorNew=(%.1f,%.1f,%.1f) "
                          "gtaPlayer=(%.1f,%.1f,%.1f) | hostTan=(%.3f,%.3f) "
                          "guestTan=(%.3f,%.3f) planes=(%.2f,%.0f)",
                          gcam[0], gcam[1], gcam[2], pl->cam_pos[0], pl->cam_pos[1],
                          pl->cam_pos[2], anchorNew[0], anchorNew[1], anchorNew[2],
                          pl->gta_pos[0], pl->gta_pos[1], pl->gta_pos[2],
                          pl->tan_half_h, pl->tan_half_v, 1.0f / gf.proj[0],
                          1.0f / gf.proj[5], gf.near_clip, gf.far_clip);
            reshade::log::message(reshade::log::level::info, msg);
        }
    }
}

void on_reloaded_effects(effect_runtime* runtime) {
    if (g_width != 0) bind(runtime);
}

void on_destroy_effect_runtime(effect_runtime* runtime) {
    destroyLayers(runtime->get_device());
}

bool tryRegister() {
    if (g_registered.load()) return true;
    if (!reshade::register_addon(g_module)) return false;
    reshade::register_event<reshade::addon_event::reshade_begin_effects>(on_begin_effects);
    reshade::register_event<reshade::addon_event::reshade_reloaded_effects>(on_reloaded_effects);
    reshade::register_event<reshade::addon_event::destroy_effect_runtime>(on_destroy_effect_runtime);
    g_registered.store(true);
    reshade::log::message(reshade::log::level::info, "ProtoCompositor: registered with ReShade");
    return true;
}

std::atomic<bool> g_stop{false};
DWORD WINAPI registerThread(LPVOID) {
    // ReShade may load after us (both are .asi loaded by the ASI loader): retry. Still failing after 30 s, it says
    // why once (and keeps trying): no ReShade with add-ons in GTA, or one older than the add-on API built against.
    constexpr int kWarnAfter = 150;  // tries, 200 ms apart
    for (int tries = 1; !g_stop.load(); ++tries) {
        if (tryRegister()) return 0;
        if (tries == kWarnAfter) {
            char msg[320];
            std::snprintf(msg, sizeof(msg),
                          "ProtoCompositor: ReShade did not accept the add-on (built for add-on API %d, "
                          "ReShade 6.8). Install ReShade 6.8 or newer, the version with full add-on support "
                          "(reshade.me); until then Mercer is not drawn.",
                          RESHADE_API_VERSION);
            OutputDebugStringA(msg);
            OutputDebugStringA("\n");
            // ReShade's log only when ReShade is in the process (the logging call is looked up there once).
            const HMODULE rs = reshade::internal::get_reshade_module_handle();
            if (rs != nullptr && GetProcAddress(rs, "ReShadeLogMessage") != nullptr)
                reshade::log::message(reshade::log::level::warning, msg);
        }
        Sleep(200);
    }
    return 0;
}

}  // namespace

extern "C" BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
        HANDLE h = CreateThread(nullptr, 0, registerThread, nullptr, 0, nullptr);
        if (h != nullptr) CloseHandle(h);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop.store(true);
        if (g_registered.exchange(false)) reshade::unregister_addon(g_module);
        protoframe::close();
        if (g_light != nullptr) UnmapViewOfFile(const_cast<LightingBlock*>(g_light));
        if (g_lightMap != nullptr) CloseHandle(g_lightMap);
        g_light = nullptr;
        g_lightMap = nullptr;
    }
    return TRUE;
}
