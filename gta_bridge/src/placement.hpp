/*
 * placement.hpp
 * -----------------------------------------------------------------------------
 * GTA-side placement + world-alignment block for the compositor.
 *
 * The GTA bridge publishes, in the named shared block "Local\\ProtoGtaPlacement":
 *   - the gameplay camera (position, orthonormal basis, fov/aspect/near/far);
 *   - the rigid transform T_align (P_gta = T_align * P_proto) solved from the
 *     logical player correspondence (Prototype player root/heading <-> GTA
 *     PLAYER_PED_ID/heading);
 *   - the raw correspondence used (for diagnostics / residuals).
 *
 * ProtoCompositor.asi reads it to reproject Prototype's matte into GTA. Version 2
 * adds the camera basis + T_align (v1 was the screen-space impostor point only).
 *
 * The impostor point (screen_u/v/depth) is kept as a fallback and diagnostic.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

namespace bridge {
namespace placement {

constexpr std::uint32_t kMagic = 0x50544750u;  // 'PGTP'
constexpr std::uint32_t kVersion = 2;

// T_align: row-vector convention. A point in Prototype world maps to GTA world by
//   p_gta = (p_proto . R) * scale + t
// where R is the 3x3 in `align_r` (row-major) and t is `align_t`.
struct Block {
    std::uint32_t magic;         // 0
    std::uint32_t version;       // 4
    std::int32_t valid;          // 8   impostor point valid
    std::int32_t align_valid;    // 12  T_align valid
    std::int64_t frame_id;       // 16
    std::int64_t timestamp_ms;   // 24

    // Impostor placement (GTA's player ped projected through the gameplay camera).
    float screen_u;              // 32
    float screen_v;              // 36
    float depth;                 // 40  view-space forward distance (m)
    float fov;                   // 44  GTA vertical FOV (degrees)
    float aspect;                // 48  width / height
    float near_clip;             // 52
    float far_clip;              // 56

    float cam_pos[3];            // 60,64,68
    float cam_rot[3];            // 72,76,80  GET_GAMEPLAY_CAM_ROT(2): x=pitch,y=roll,z=yaw
    float mercer[3];             // 84,88,92  GTA player world position (placement target)
    float scale;                 // 96
    float native_u;              // 100
    float native_v;              // 104
    std::int32_t native_valid;   // 108
    std::int32_t screen_w;       // 112
    std::int32_t screen_h;       // 116
    std::int32_t active_w;       // 120
    std::int32_t active_h;       // 124

    // Gameplay camera basis (world space, orthonormal). Screen x = +right,
    // screen y = +up, forward = into the scene. tan_half_* are tan(fov/2).
    float cam_right[3];          // 128,132,136
    float cam_up[3];             // 140,144,148
    float cam_fwd[3];            // 152,156,160
    float tan_half_v;            // 164
    float tan_half_h;            // 168
    float align_scale;           // 172  uniform scale (1 unless proven otherwise)

    // T_align rigid transform (see above).
    float align_r[9];            // 176..208  row-major 3x3
    float align_t[3];            // 212,216,220

    // Player correspondence actually used to solve T_align (diagnostics).
    float proto_pos[3];          // 224,228,232
    float proto_heading;         // 236
    float gta_pos[3];            // 240,244,248
    float gta_heading;           // 252
};

static_assert(sizeof(Block) == 256, "placement::Block layout must stay 256 bytes");

void initialize();
// Reads GTA's player ped + gameplay camera, solves T_align against the supplied
// Prototype player state, and publishes the block. `proto_pos`/`proto_heading`
// come from the guest's MercerState; `proto_valid` gates align_valid. Safe every
// script tick; no-op until initialize() succeeded.
void update(std::int64_t frame_id, const float proto_pos[3], float proto_heading,
            bool proto_valid);
void shutdown();

// Out = GTA gameplay-camera world transform mapped into Prototype world (row-major,
// row-vector): out = gtaCamWorld * inv(T_align). The guest writes its render camera to
// this so it renders Mercer from GTA's exact viewpoint. False if T_align is unavailable.
bool cameraToProto(float out[16]);

// Option B: maps Prototype's OWN camera world transform (row-major, from
// ServerFrame.proto_camera_xform) into GTA world. Fills out_pos and out_rot (GTA Euler
// pitch,roll,yaw in degrees). Drives GTA's scripted camera from Prototype's camera.
bool protoCameraToGta(const float protoCam[16], float out_pos[3], float out_rot[3]);

// --- Takeover anchoring ------------------------------------------------------------------
// Default (not anchored): T_align's translation tracks GTA's player every tick, pinning the
// guest onto Michael. Anchored (takeover): T_align is solved once - rotation and translation,
// from where both characters stand - and then held, so Prototype's world has a fixed
// placement in Los Santos and GTA's ped is driven to Mercer instead. A vertical offset
// (eased toward GTA's ground by the movement controller) is added to the translation.
void setAnchored(bool on);
// Re-solves the anchor at the next valid sample (e.g. after the link or Prototype restarts).
void reanchor();
// True once the anchor has been solved (protoToGta is then meaningful).
bool anchoredReady();
// Goes up each time an anchor is solved: whatever was derived from the old one is stale.
std::uint32_t anchorGeneration();
float verticalOffset();
void setVerticalOffset(float metres);
// Maps a Prototype world point / heading into GTA through the current T_align.
bool protoToGta(const float proto_pos[3], float out_gta[3]);
// Inverse of protoToGta (R is orthonormal, so its inverse is its transpose).
bool gtaToProto(const float gta_pos[3], float out_proto[3]);
float protoHeadingToGta(float proto_heading_deg);

}  // namespace placement
}  // namespace bridge
