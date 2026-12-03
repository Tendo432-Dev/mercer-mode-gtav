/*
 * proto_frame.hpp
 * -----------------------------------------------------------------------------
 * GTA-side reader for Prototype's frame transport, "Local\\ProtoGtaFrame".
 *
 * Layout (little-endian; written by prototype_headless/src/frame_export.cpp):
 *   header (4096)
 *     +0  int  magic "PGTF" (0x46544750)   +4 int version   +8 int header bytes
 *     +12 int  slots                        +16 long stride +24 int maxW +28 maxH
 *     +32 long publish counter (bumped after a completed slot)
 *     +40 int  latest slot (-1 none)        +44 int producer pid
 *   slot descriptor at 256 + 256*i (i < 3: the joints take the header from 1024):
 *     +0 long seq (odd = being written)     +8 long frame       +16 long publish ms
 *     +24 int w  +28 int h  +32 float near  +36 float far  +40 float fov
 *     +44 int flags (1=[0,1] depth, 2=rows bottom-up, 4=reversed Z, 8=cameras coincide,
 *                    16=lit by Prototype's own time of day set to the host's clock)
 *     +48/56/64 double cam x/y/z            +72/76/80 float yaw/pitch/roll
 *     +88 float aspect   +128 float view[16]   +192 float proj[16] (row-major)
 *   slot i data at 4096 + i*stride: colour RGBA8 (w*h*4) then depth float32 (w*h*4)
 *
 * The reader never blocks the producer: it only maps the pagefile-backed view and
 * uses the per-slot seqlock to skip a frame that is mid-write.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

namespace protoframe {

struct Frame {
    const std::uint8_t* colour = nullptr;  // RGBA8, w*h*4, top-down (flags bit1 clear)
    const std::uint8_t* depth = nullptr;   // float32, w*h*4, window depth [0,1], 1 = far
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::int64_t frame_id = 0;
    std::int64_t published = 0;            // header publish counter for this frame
    float near_clip = 0.0f, far_clip = 0.0f, fov = 0.0f;
    int flags = 0;
    double cam_x = 0.0, cam_y = 0.0, cam_z = 0.0;
    float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
    float aspect = 0.0f;
    float view[16] = {0};  // guest view matrix (world->camera), row-major
    float proj[16] = {0};  // guest projection matrix, row-major
    // His joints when this frame's camera was taken (ServerFrame.skeleton's numbers; 0 = none).
    std::int32_t skeleton[255] = {0};
    int skeleton_count = 0;
    // The slot read and its seqlock value then, for unchanged().
    int slot = -1;
    std::int64_t seq = -1;
};

// Opens the mapping if present (idempotent, cheap to call every frame). Returns
// true once the mapping exists. Safe to call when Prototype is not running.
bool open();

// Copies the latest completed frame's descriptor + layer pointers. Returns false
// if there is no mapping, no published frame yet, or the slot was mid-write (the
// caller should retry next frame). `newerThan` (the previous frame's publish
// counter) gates "is this a new frame"; pass -1 to always read the latest.
bool latest(Frame& out, std::int64_t newerThan);

// True while the frame's slot still holds the frame latest() read: its pixels are read in place, so a caller
// that copies them (an upload) calls this after the copy to know the copy is whole.
bool unchanged(const Frame& f);

// Header publish counter (0 before any frame). Useful for stale detection.
std::int64_t published_counter();

// Milliseconds since the last successfully published frame, or -1 if none yet.
// Recomputed at each successful latest() call.
std::int64_t age_ms();

void close();

}  // namespace protoframe
