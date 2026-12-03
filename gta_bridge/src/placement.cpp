#include "placement.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cmath>
#include <cstring>

#include "log.hpp"
#include "main.h"
#include "natives.h"
#include "screen_aspect.hpp"

namespace bridge {
namespace placement {
namespace {

constexpr wchar_t kName[] = L"Local\\ProtoGtaPlacement";
constexpr float kDeg2Rad = 3.14159265f / 180.0f;

HANDLE g_map = nullptr;
Block* g_view = nullptr;

// T_align is a fixed rigid rotation once solved (the axis/yaw convention); only the
// translation tracks the player each tick. Re-solving the yaw every frame from the
// instantaneous GET_ENTITY_HEADING (which swings while a ped moves/turns) spun the
// guest scene, so the rotation is held after the first valid correspondence.
float g_alignR[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
bool g_alignSolved = false;

// Takeover anchoring (see placement.hpp): the held translation and the eased vertical offset.
bool g_anchored = false;
bool g_anchorValid = false;
float g_anchorT[3] = {0.0f, 0.0f, 0.0f};
float g_vOffset = 0.0f;
std::uint32_t g_anchorGeneration = 0;  // counts solved anchors

// Solves the row-vector T_align (P_gta = (P_proto . R) * scale + t) from the logical
// player correspondence. `out_r` is row-major 3x3.
//
// Handedness: Prototype is Direct3D, a LEFT-handed Y-up world; GTA is RIGHT-handed Z-up.
// The axis map is therefore a reflection, Q(x,y,z) = (x, z, y) (det -1), followed by the
// yaw solved from the two headings. The earlier proper rotation (x, -z, y) mirrored the
// guest relative to GTA: the guest camera's screen-right came out as GTA's screen-left,
// which rendered Prototype inside-out under the camera override (SESSION 8j patched it with
// a cull flip) and, with GTA following Prototype's camera, made Mercer appear to rotate and
// move against the world.
//
// Proto forward (from heading = atan2(m[2], m[0])): (cos h, 0, sin h) -> Q -> (cos h, sin h, 0).
// GTA forward (GET_ENTITY_HEADING, CCW from +Y): (-sin h, cos h, 0).
void solveAlign(float proto_heading, float gta_heading, float out_r[9]) {
    const float hp = proto_heading * kDeg2Rad;
    const float hg = gta_heading * kDeg2Rad;

    const float fp_x = std::cos(hp);
    const float fp_y = std::sin(hp);  // Q of proto forward (its y is 0)
    const float fg_x = -std::sin(hg);
    const float fg_y = std::cos(hg);

    // Signed yaw about GTA +Z from the mapped proto forward to the GTA forward.
    const float cross = fp_x * fg_y - fp_y * fg_x;
    const float dot = fp_x * fg_x + fp_y * fg_y;
    const float delta = std::atan2(cross, dot);
    const float c = std::cos(delta), s = std::sin(delta);

    // R = Q then Rz(delta). Rows = images of the proto basis: x -> (c, s, 0),
    // y (up) -> (0, 0, 1), z -> Rz(0, 1) = (-s, c, 0). det = -1.
    out_r[0] = c;  out_r[1] = s;  out_r[2] = 0.0f;
    out_r[3] = 0.0f; out_r[4] = 0.0f; out_r[5] = 1.0f;
    out_r[6] = -s; out_r[7] = c;  out_r[8] = 0.0f;
}

// Maps a point through the (unscaled) rotation R, row-vector.
void applyR(const float r[9], const float p[3], float out[3]) {
    out[0] = p[0] * r[0] + p[1] * r[3] + p[2] * r[6];
    out[1] = p[0] * r[1] + p[1] * r[4] + p[2] * r[7];
    out[2] = p[0] * r[2] + p[1] * r[5] + p[2] * r[8];
}

}  // namespace

void initialize() {
    if (g_view != nullptr) return;
    g_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                               static_cast<DWORD>(sizeof(Block)), kName);
    if (g_map == nullptr) {
        BR_LOG_WARN("placement: CreateFileMapping failed (err=%lu)", GetLastError());
        return;
    }
    g_view = static_cast<Block*>(MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block)));
    if (g_view == nullptr) {
        BR_LOG_WARN("placement: MapViewOfFile failed (err=%lu)", GetLastError());
        CloseHandle(g_map);
        g_map = nullptr;
        return;
    }
    std::memset(g_view, 0, sizeof(Block));
    g_view->magic = kMagic;
    g_view->version = kVersion;
    g_view->near_clip = 0.15f;
    g_view->far_clip = 10000.0f;
    BR_LOG_INFO("placement: block ready (v%u, %u bytes)", kVersion,
                static_cast<unsigned>(sizeof(Block)));
}

void update(std::int64_t frame_id, const float proto_pos[3], float proto_heading,
            bool proto_valid) {
    if (g_view == nullptr) return;

    // Placement target = GTA's own player ped (Michael), so the transported matte
    // overlays the entity the gameplay camera follows.
    const Ped ped = PLAYER::PLAYER_PED_ID();
    if (ped == 0 || !ENTITY::DOES_ENTITY_EXIST(ped)) return;
    const Vector3 mp = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
    const float gta_heading = ENTITY::GET_ENTITY_HEADING(ped);
    const float gta_world[3] = {mp.x, mp.y, mp.z};

    // The camera that actually renders the frame (Universal Modder uses the FINAL
    // RENDERED camera, not the generic gameplay camera - they differ, and the guest
    // render + host depth must use the rendered one). In this SDK the final-rendered
    // natives are the mislabeled `_GET_GAMEPLAY_CAM_COORDS/_ROT`.
    const Vector3 c = CAM::_GET_GAMEPLAY_CAM_COORDS();  // GET_FINAL_RENDERED_CAM_COORD
    const Vector3 r = CAM::_GET_GAMEPLAY_CAM_ROT(2);    // GET_FINAL_RENDERED_CAM_ROT
    const float fov = invoke<float>(0x80EC114669DAEFF4); // GET_FINAL_RENDERED_CAM_FOV
    const float camNear = invoke<float>(0xD0082607100D7193);  // FINAL_RENDERED_CAM_NEAR_CLIP
    const float camFar = invoke<float>(0xDFC8CBC606FDB0FC);   // FINAL_RENDERED_CAM_FAR_CLIP
    int sw = 1920, sh = 1080;
    GRAPHICS::GET_SCREEN_RESOLUTION(&sw, &sh);  // always 1280x720: logged only
    const float aspect = bridge::gta::screenAspect();

    const float pitch = r.x * kDeg2Rad;
    const float yaw = r.z * kDeg2Rad;
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    // GTA forward for the gameplay camera (matches input_capture's ray forward).
    const float F[3] = {-sy * cp, cy * cp, sp};
    // right = normalize(cross(F, worldUp(0,0,1)))
    float R[3] = {F[1], -F[0], 0.0f};
    const float rl = std::sqrt(R[0] * R[0] + R[1] * R[1]);
    if (rl > 1e-6f) { R[0] /= rl; R[1] /= rl; }
    // up = cross(R, F)
    const float U[3] = {R[1] * F[2] - R[2] * F[1], R[2] * F[0] - R[0] * F[2],
                        R[0] * F[1] - R[1] * F[0]};

    const float d[3] = {gta_world[0] - c.x, gta_world[1] - c.y, gta_world[2] - c.z};
    const float xc = d[0] * R[0] + d[1] * R[1] + d[2] * R[2];
    const float yc = d[0] * U[0] + d[1] * U[1] + d[2] * U[2];
    const float zc = d[0] * F[0] + d[1] * F[1] + d[2] * F[2];

    Block b;
    std::memset(&b, 0, sizeof(b));
    b.magic = kMagic;
    b.version = kVersion;
    b.fov = fov;
    b.aspect = aspect;
    b.near_clip = camNear;
    b.far_clip = camFar;
    b.cam_pos[0] = c.x; b.cam_pos[1] = c.y; b.cam_pos[2] = c.z;
    b.cam_rot[0] = r.x; b.cam_rot[1] = r.y; b.cam_rot[2] = r.z;
    b.cam_right[0] = R[0]; b.cam_right[1] = R[1]; b.cam_right[2] = R[2];
    b.cam_up[0] = U[0]; b.cam_up[1] = U[1]; b.cam_up[2] = U[2];
    b.cam_fwd[0] = F[0]; b.cam_fwd[1] = F[1]; b.cam_fwd[2] = F[2];
    const float tanV = std::tan(fov * kDeg2Rad * 0.5f);
    b.tan_half_v = tanV;
    b.tan_half_h = tanV * aspect;
    b.mercer[0] = gta_world[0]; b.mercer[1] = gta_world[1]; b.mercer[2] = gta_world[2];
    b.frame_id = frame_id;
    b.timestamp_ms = static_cast<std::int64_t>(GetTickCount64());
    if (zc > 0.05f) {
        b.screen_u = (xc / zc) / (tanV * aspect) * 0.5f + 0.5f;
        b.screen_v = 0.5f - (yc / zc) / tanV * 0.5f;
        b.depth = zc;
        b.scale = 1.0f;
        b.valid = 1;
    } else {
        b.valid = 0;
        b.scale = 1.0f;
    }

    // GTA's own world->screen for the SAME world point, to validate the custom
    // projection above (do not assume they agree).
    int aw = 0, ah = 0;
    GRAPHICS::_GET_SCREEN_ACTIVE_RESOLUTION(&aw, &ah);
    b.screen_w = sw; b.screen_h = sh; b.active_w = aw; b.active_h = ah;
    float nx = 0.0f, ny = 0.0f;
    const BOOL nok = GRAPHICS::_WORLD3D_TO_SCREEN2D(gta_world[0], gta_world[1],
                                                    gta_world[2], &nx, &ny);
    if (nok) {
        const float uw = (aw > 0) ? static_cast<float>(aw) : static_cast<float>(sw);
        const float uh = (ah > 0) ? static_cast<float>(ah) : static_cast<float>(sh);
        b.native_u = (nx > 1.5f) ? nx / uw : nx;
        b.native_v = (ny > 1.5f) ? ny / uh : ny;
        b.native_valid = 1;
    } else {
        b.native_valid = 0;
    }

    // ---- T_align from the player correspondence -------------------------------
    b.align_scale = 1.0f;
    if (proto_valid) {
        // Solve the rotation once (the axis/yaw convention) and hold it; re-solving
        // every frame from the swinging GET_ENTITY_HEADING spun the guest scene.
        float instR[9];
        solveAlign(proto_heading, gta_heading, instR);
        if (!g_alignSolved) {
            for (int k = 0; k < 9; ++k) g_alignR[k] = instR[k];
            g_alignSolved = true;
            BR_LOG_INFO("[align] solved T_align rotation (held from here)");
        }
        // Translation: t = gta_pos - R(proto_pos). Tracked every tick normally; solved
        // once and held while anchored (takeover), plus the eased vertical offset.
        float rp[3];
        applyR(g_alignR, proto_pos, rp);
        for (int k = 0; k < 9; ++k) b.align_r[k] = g_alignR[k];
        // Prototype reports x = z = 0 before Mercer has spawned/streamed in; anchoring on that
        // placeholder maps the real Mercer far off (observed ~28 m underground).
        const bool placeholder = std::fabs(proto_pos[0]) < 0.01f && std::fabs(proto_pos[2]) < 0.01f;
        if (g_anchored) {
            if (!g_anchorValid && !placeholder) {
                for (int k = 0; k < 3; ++k) g_anchorT[k] = gta_world[k] - rp[k];
                g_vOffset = 0.0f;
                g_anchorValid = true;
                ++g_anchorGeneration;
                BR_LOG_INFO("[align] ANCHORED t=(%.2f,%.2f,%.2f) at proto=(%.2f,%.2f,%.2f) "
                            "gta=(%.2f,%.2f,%.2f)",
                            g_anchorT[0], g_anchorT[1], g_anchorT[2], proto_pos[0],
                            proto_pos[1], proto_pos[2], gta_world[0], gta_world[1],
                            gta_world[2]);
            }
        }
        if (g_anchored && g_anchorValid) {
            b.align_t[0] = g_anchorT[0];
            b.align_t[1] = g_anchorT[1];
            b.align_t[2] = g_anchorT[2] + g_vOffset;
        } else {
            // Not anchored, or still waiting for a real Prototype position: track Michael.
            b.align_t[0] = gta_world[0] - rp[0];
            b.align_t[1] = gta_world[1] - rp[1];
            b.align_t[2] = gta_world[2] - rp[2];
        }
        b.proto_pos[0] = proto_pos[0]; b.proto_pos[1] = proto_pos[1];
        b.proto_pos[2] = proto_pos[2];
        b.proto_heading = proto_heading;
        b.gta_pos[0] = gta_world[0]; b.gta_pos[1] = gta_world[1];
        b.gta_pos[2] = gta_world[2];
        b.gta_heading = gta_heading;
        b.align_valid = 1;
    } else {
        b.align_valid = 0;
    }

    std::memcpy(g_view, &b, sizeof(b));

    // Diagnostic correspondence log (~1 Hz): lets the axis/heading conventions be
    // measured and the residual checked, per the reprojection plan. The instantaneous
    // yaw (`inst_delta`) vs the held one shows whether GET_ENTITY_HEADING is usable.
    static std::uint64_t lastLog = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - lastLog >= 1000) {
        lastLog = now;
        const float* m = b.align_r;
        const float det = m[0] * (m[4] * m[8] - m[5] * m[7]) -
                          m[1] * (m[3] * m[8] - m[5] * m[6]) +
                          m[2] * (m[3] * m[7] - m[4] * m[6]);
        if (b.align_valid) {
            const float hp = proto_heading * kDeg2Rad, hg = gta_heading * kDeg2Rad;
            const float fp_x = std::cos(hp), fp_y = std::sin(hp);  // Q = (x, z, y)
            const float fg_x = -std::sin(hg), fg_y = std::cos(hg);
            const float inst_delta = std::atan2(fp_x * fg_y - fp_y * fg_x,
                                                 fp_x * fg_x + fp_y * fg_y) / kDeg2Rad;
            BR_LOG_INFO("[align] proto=(%.2f,%.2f,%.2f) h=%.1f | gta=(%.2f,%.2f,%.2f) "
                        "h=%.1f inst_delta=%.1f | det=%.3f | campos=(%.1f,%.1f,%.1f) "
                        "fov=%.1f asp=%.2f",
                        b.proto_pos[0], b.proto_pos[1], b.proto_pos[2], b.proto_heading,
                        b.gta_pos[0], b.gta_pos[1], b.gta_pos[2], b.gta_heading, inst_delta,
                        det, b.cam_pos[0], b.cam_pos[1], b.cam_pos[2], b.fov, b.aspect);
        } else {
            BR_LOG_INFO("[align] waiting for Prototype player (proto_valid=0) | "
                        "gta=(%.2f,%.2f,%.2f) h=%.1f",
                        b.gta_pos[0], b.gta_pos[1], b.gta_pos[2], b.gta_heading);
        }
    }
}

namespace {
void matMul4(const float a[16], const float b[16], float out[16]) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float v = 0.0f;
            for (int k = 0; k < 4; ++k) v += a[i * 4 + k] * b[k * 4 + j];
            out[i * 4 + j] = v;
        }
}
bool affineInv(const float m[16], float out[16]) {
    const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6];
    const float g = m[8], h = m[9], i = m[10];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (std::fabs(det) < 1e-9f) return false;
    const float inv = 1.0f / det;
    out[0] = (e * i - f * h) * inv; out[1] = (c * h - b * i) * inv; out[2] = (b * f - c * e) * inv; out[3] = 0.0f;
    out[4] = (f * g - d * i) * inv; out[5] = (a * i - c * g) * inv; out[6] = (c * d - a * f) * inv; out[7] = 0.0f;
    out[8] = (d * h - e * g) * inv; out[9] = (b * g - a * h) * inv; out[10] = (a * e - b * d) * inv; out[11] = 0.0f;
    const float tx = m[12], ty = m[13], tz = m[14];
    out[12] = -(tx * out[0] + ty * out[4] + tz * out[8]);
    out[13] = -(tx * out[1] + ty * out[5] + tz * out[9]);
    out[14] = -(tx * out[2] + ty * out[6] + tz * out[10]);
    out[15] = 1.0f;
    return true;
}
}  // namespace

bool cameraToProto(float out[16]) {
    if (g_view == nullptr) return false;
    const Block& b = *g_view;
    if (b.align_valid == 0) return false;
    const float* Rr = b.cam_right;
    const float* Uu = b.cam_up;
    const float* Ff = b.cam_fwd;
    const float Wc[16] = {Rr[0], Rr[1], Rr[2], 0.0f, Uu[0], Uu[1], Uu[2], 0.0f,
                          Ff[0], Ff[1], Ff[2], 0.0f,
                          b.cam_pos[0], b.cam_pos[1], b.cam_pos[2], 1.0f};
    const float s = (b.align_scale > 1e-6f) ? b.align_scale : 1.0f;
    const float* r = b.align_r;
    const float A[16] = {r[0] * s, r[1] * s, r[2] * s, 0.0f,
                         r[3] * s, r[4] * s, r[5] * s, 0.0f,
                         r[6] * s, r[7] * s, r[8] * s, 0.0f,
                         b.align_t[0], b.align_t[1], b.align_t[2], 1.0f};
    float iA[16];
    if (!affineInv(A, iA)) return false;
    matMul4(Wc, iA, out);
    return true;
}

bool protoCameraToGta(const float protoCam[16], float out_pos[3], float out_rot[3]) {
    if (g_view == nullptr) return false;
    const Block& b = *g_view;
    if (b.align_valid == 0) return false;
    const float s = (b.align_scale > 1e-6f) ? b.align_scale : 1.0f;
    const float* Rr = b.align_r;
    // Camera position (row 3) mapped into GTA: p_g = (p_p . R) * s + t
    const float pp[3] = {protoCam[12], protoCam[13], protoCam[14]};
    float mp[3];
    applyR(Rr, pp, mp);
    out_pos[0] = mp[0] * s + b.align_t[0];
    out_pos[1] = mp[1] * s + b.align_t[1];
    out_pos[2] = mp[2] * s + b.align_t[2];
    // Camera forward = row 2 (rows are right, up, fwd). Map into GTA, then derive Euler.
    const float fp[3] = {protoCam[8], protoCam[9], protoCam[10]};
    float fg[3];
    applyR(Rr, fp, fg);
    const float len = std::sqrt(fg[0] * fg[0] + fg[1] * fg[1] + fg[2] * fg[2]);
    if (len < 1e-6f) return false;
    fg[0] /= len; fg[1] /= len; fg[2] /= len;
    float cz = fg[2];
    if (cz > 1.0f) cz = 1.0f;
    if (cz < -1.0f) cz = -1.0f;
    const float kRad2Deg = 57.29578f;
    out_rot[0] = std::asin(cz) * kRad2Deg;            // pitch
    out_rot[1] = 0.0f;                                // roll
    out_rot[2] = std::atan2(-fg[0], fg[1]) * kRad2Deg; // yaw (matches F=(-sy*cp, cy*cp, sp))
    return true;
}

void setAnchored(bool on) {
    if (on == g_anchored) return;
    g_anchored = on;
    g_anchorValid = false;  // solve a fresh anchor on the next valid sample
    g_vOffset = 0.0f;
    BR_LOG_INFO("[align] anchoring %s", on ? "ON (takeover)" : "OFF (tracking GTA player)");
}

void reanchor() {
    if (!g_anchored) return;
    g_anchorValid = false;
    g_vOffset = 0.0f;
    BR_LOG_INFO("[align] re-anchor requested");
}

bool anchoredReady() { return g_anchored && g_anchorValid && g_alignSolved; }

std::uint32_t anchorGeneration() { return g_anchorGeneration; }

float verticalOffset() { return g_vOffset; }

void setVerticalOffset(float metres) { g_vOffset = metres; }

bool protoToGta(const float proto_pos[3], float out_gta[3]) {
    if (!anchoredReady()) return false;
    float rp[3];
    applyR(g_alignR, proto_pos, rp);
    out_gta[0] = rp[0] + g_anchorT[0];
    out_gta[1] = rp[1] + g_anchorT[1];
    out_gta[2] = rp[2] + g_anchorT[2] + g_vOffset;
    return true;
}

bool gtaToProto(const float gta_pos[3], float out_proto[3]) {
    if (!anchoredReady()) return false;
    // p_gta = p_proto . R + t  =>  p_proto = (p_gta - t) . R^T, i.e. dot with each row of R.
    const float d[3] = {gta_pos[0] - g_anchorT[0], gta_pos[1] - g_anchorT[1],
                        gta_pos[2] - g_anchorT[2] - g_vOffset};
    for (int i = 0; i < 3; ++i) {
        out_proto[i] = d[0] * g_alignR[i * 3 + 0] + d[1] * g_alignR[i * 3 + 1] +
                       d[2] * g_alignR[i * 3 + 2];
    }
    return true;
}

float protoHeadingToGta(float proto_heading_deg) {
    // Proto forward (cos h, 0, sin h) through R; GTA heading of forward (fx, fy) is
    // atan2(-fx, fy) (GTA forward = (-sin h, cos h)), the convention solveAlign uses.
    const float h = proto_heading_deg * kDeg2Rad;
    const float f[3] = {std::cos(h), 0.0f, std::sin(h)};
    float g[3];
    applyR(g_alignR, f, g);
    return std::atan2(-g[0], g[1]) / kDeg2Rad;
}

void shutdown() {
    if (g_view != nullptr) {
        UnmapViewOfFile(g_view);
        g_view = nullptr;
    }
    if (g_map != nullptr) {
        CloseHandle(g_map);
        g_map = nullptr;
    }
}

}  // namespace placement
}  // namespace bridge
