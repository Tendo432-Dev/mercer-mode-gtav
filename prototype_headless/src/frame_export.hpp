/*
 * frame_export.hpp
 * -----------------------------------------------------------------------------
 * Prototype-side frame transport for the GTA compositor workstream.
 *
 * Publishes the isolated Mercer matte (colour + coverage in RGBA8) and the
 * resolved depth (float32, metres-ish) into a pagefile-backed Win32 file
 * mapping, "Local\\ProtoGtaFrame". A GTA-side ReShade add-on opens the same
 * mapping read-only and composites Mercer into GTA.
 *
 * Layout (little-endian), mirroring the Minecraft x GTA passthrough example's
 * "MCPassthroughFrame" conventions so the same reader/shader patterns apply:
 *
 *   header (4096 bytes)
 *     +0  int  magic "PGTF"    +4 int version (1)   +8 int header bytes (4096)
 *     +12 int  slot count (3)  +16 long stride      +24 int max width
 *     +28 int  max height      +32 long publish counter (after each completed slot)
 *     +40 int  latest slot (-1: none)               +44 int Prototype pid
 *   slot descriptor at 256 + 128 * i:
 *     +0  long  seq (odd while being written)  +8 long frame number
 *     +16 long  publish time (ms)              +24 int width   +28 int height
 *     +32 float near clip                      +36 float far clip
 *     +40 float vertical fov (deg)             +44 int flags
 *                1 = depth in [0,1] (zZeroToOne), 2 = rows bottom-up,
 *                4 = reversed Z (near = 1), 8 = cameras coincide,
 *                16 = lit by Prototype's own time of day set to the host's clock
 *     +48 double camera x +56 y +64 z
 *     +72 float yaw +76 pitch +80 roll
 *   his joints of slot i at 1024 + 1024 * i (inside the header): +0 int count (0 = none, else
 *     skeleton::kJointCount * kNumbersPerJoint), then that many int32 - ServerFrame.skeleton's
 *     numbers, taken when this slot's camera was (so the host poses a body in step with it)
 *   slot i data at 4096 + i * stride, two layers of width*height*4 bytes:
 *     colour RGBA8 (R,G,B,coverage) then depth float32 (view depth, inf = empty)
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

namespace bridge {
namespace frame_export {

// Creates the mapping (idempotent). False if it could not be created.
bool initialize();

// True once the mapping exists.
bool active();

// Publishes one matte frame from CPU buffers. `colour_bgra` is the mask RT
// (A8R8G8B8, top-down as D3D9 readback gives it). `depth` is the resolved depth
// target: with `depth_is_float` it is D3DFMT_R32F float32 (published verbatim, no
// quantisation); otherwise it is A8R8G8B8 with depth in the R channel (converted
// to float32 on the way). Pitches are in bytes. The colour is swizzled to RGBA8
// (coverage in A). Returns true if a slot was written. Render-thread safe.
// `view` and `proj` are optional 16-float row-major matrices (guest camera); pass
// nullptr to leave them zero. `cam_x/y/z` is the camera world position, `aspect`
// the projection aspect. All are written into the slot descriptor.
// `camera_override` sets descriptor flag bit 8: the guest render camera was driven
// to GTA's, so the compositor should use an identity warp (no host-camera reprojection).
bool publish(const std::uint8_t* colour_bgra, int colour_pitch,
             const void* depth, int depth_pitch, bool depth_is_float,
             const float* view, const float* proj,
             float cam_x, float cam_y, float cam_z,
             float near_clip, float far_clip, float fov, float aspect,
             const std::int32_t* skeleton, int skeleton_count,
             bool camera_override,
             std::uint32_t width, std::uint32_t height);

// Descriptor flag bit 16 on every frame published from now on: Prototype's own time of day
// follows the host's clock (prototype_timeofday.txt), so Mercer already wears Prototype's
// light for that hour and the compositor leaves out its own clock prior. Any thread.
void setLitByOwnClock(bool on);

}  // namespace frame_export
}  // namespace bridge
