#include "frame_export.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>

#include "log.hpp"

namespace bridge {
namespace frame_export {
namespace {

constexpr wchar_t kName[] = L"Local\\ProtoGtaFrame";
constexpr std::uint32_t kMagic = 0x46544750u;  // 'P','G','T','F'
constexpr int kVersion = 1;
constexpr int kHeader = 4096;
constexpr int kSlots = 3;
constexpr int kSlotDesc = 256;
constexpr int kSlotDescBytes = 256;  // extended: +128 view[16], +192 proj[16]
constexpr int kSkelBase = 1024;     // his joints per slot, in the header after the descriptors
constexpr int kSkelBytes = 1024;
constexpr int kSkelMax = (kSkelBytes - 4) / 4;
static_assert(kSkelBase + kSkelBytes * kSlots <= kHeader, "the joints must fit in the header");
constexpr std::uint32_t kMaxW = 2560;
constexpr std::uint32_t kMaxH = 1440;
constexpr std::uint64_t kLayerMax = static_cast<std::uint64_t>(kMaxW) * kMaxH * 4u;
constexpr std::uint64_t kStride = kLayerMax * 2u;  // colour RGBA8 + depth float32
constexpr std::uint64_t kMappingSize = kHeader + kStride * kSlots;

HANDLE g_mapping = nullptr;
std::uint8_t* g_view = nullptr;
std::atomic<bool> g_active{false};
std::atomic<bool> g_tried{false};
int g_slotNext = 0;
std::uint64_t g_publishCounter = 0;

// Flag bits (slot descriptor +44), matching the example's convention.
constexpr int kFlagDepthZeroToOne = 1;
constexpr int kFlagRowsBottomUp = 2;
constexpr int kFlagReversedZ = 4;
constexpr int kFlagCameraOverride = 8;  // guest rendered from GTA's camera
constexpr int kFlagLitByOwnClock = 16;  // Prototype's time of day follows the host's clock
std::atomic<bool> g_litByOwnClock{false};

void put32(std::uint8_t* p, std::int32_t v) { std::memcpy(p, &v, 4); }
void put64(std::uint8_t* p, std::int64_t v) { std::memcpy(p, &v, 8); }
void putf(std::uint8_t* p, float v) { std::memcpy(p, &v, 4); }
void putd(std::uint8_t* p, double v) { std::memcpy(p, &v, 8); }
std::int64_t get64(const std::uint8_t* p) {
    std::int64_t v = 0;
    std::memcpy(&v, p, 8);
    return v;
}
void put64Fence(std::uint8_t* p, std::int64_t v) {
    put64(p, v);
    MemoryBarrier();
}

}  // namespace

bool initialize() {
    if (g_active.load(std::memory_order_relaxed)) return true;
    if (g_tried.exchange(true)) return false;

    g_mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                   static_cast<DWORD>(kMappingSize >> 32),
                                   static_cast<DWORD>(kMappingSize & 0xFFFFFFFFu), kName);
    if (g_mapping == nullptr) {
        BR_LOG_WARN("frame_export: CreateFileMapping failed (err=%lu)", GetLastError());
        return false;
    }
    g_view = static_cast<std::uint8_t*>(MapViewOfFile(g_mapping, FILE_MAP_ALL_ACCESS, 0, 0,
                                                       static_cast<SIZE_T>(kMappingSize)));
    if (g_view == nullptr) {
        BR_LOG_WARN("frame_export: MapViewOfFile failed (err=%lu)", GetLastError());
        CloseHandle(g_mapping);
        g_mapping = nullptr;
        return false;
    }

    std::memset(g_view, 0, static_cast<std::size_t>(kHeader));
    put32(g_view + 0, static_cast<std::int32_t>(kMagic));
    put32(g_view + 4, kVersion);
    put32(g_view + 8, kHeader);
    put32(g_view + 12, kSlots);
    put64(g_view + 16, static_cast<std::int64_t>(kStride));
    put32(g_view + 24, static_cast<std::int32_t>(kMaxW));
    put32(g_view + 28, static_cast<std::int32_t>(kMaxH));
    put32(g_view + 40, -1);
    put32(g_view + 44, static_cast<std::int32_t>(GetCurrentProcessId()));

    g_active.store(true, std::memory_order_release);
    BR_LOG_INFO("frame_export: shared memory '%ls' ready (%llu bytes, %ux%u max, %d slots)",
                kName, static_cast<unsigned long long>(kMappingSize), kMaxW, kMaxH, kSlots);
    return true;
}

bool active() { return g_active.load(std::memory_order_acquire); }

bool publish(const std::uint8_t* colour_bgra, int colour_pitch,
             const void* depth, int depth_pitch, bool depth_is_float,
             const float* view, const float* proj,
             float cam_x, float cam_y, float cam_z,
             float near_clip, float far_clip, float fov, float aspect,
             const std::int32_t* skeleton, int skeleton_count,
             bool camera_override,
             std::uint32_t width, std::uint32_t height) {
    if (!g_active.load(std::memory_order_acquire) || g_view == nullptr) return false;
    if (colour_bgra == nullptr || depth == nullptr || width == 0 || height == 0) return false;
    if (static_cast<std::uint64_t>(width) * height * 4u > kLayerMax) {
        // Mercer's picture is half Prototype's resolution, so this is a Prototype set above 5120x2880 (as
        // many pixels): say so once, else Mercer just never shows.
        static std::atomic<bool> told{false};
        if (!told.exchange(true))
            BR_LOG_WARN("frame_export: %ux%u is more than the shared frame holds (%ux%u): set Prototype's "
                        "resolution to 5120x2880 or less", width, height, kMaxW, kMaxH);
        return false;
    }

    const int slot = g_slotNext;
    g_slotNext = (g_slotNext + 1) % kSlots;
    std::uint8_t* desc = g_view + kSlotDesc + kSlotDescBytes * slot;

    std::int64_t seq = get64(desc);
    if (seq & 1) ++seq;             // ensure even
    put64Fence(desc, seq + 1);      // odd: writing

    std::uint8_t* base = g_view + kHeader + kStride * slot;
    std::uint8_t* outColour = base;
    std::uint8_t* outDepth = base + static_cast<std::size_t>(width) * height * 4u;

    // Colour: A8R8G8B8 (B,G,R,A) -> RGBA8. Alpha acts as coverage.
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint8_t* src = colour_bgra + static_cast<std::size_t>(y) * colour_pitch;
        std::uint8_t* dst = outColour + static_cast<std::size_t>(y) * width * 4u;
        for (std::uint32_t x = 0; x < width; ++x) {
            dst[0] = src[2];  // R
            dst[1] = src[1];  // G
            dst[2] = src[0];  // B
            dst[3] = src[3];  // A (coverage)
            src += 4;
            dst += 4;
        }
    }

    // Depth layer = float32 in [0, 1], 0 = near, 1 = far/background.
    if (depth_is_float) {
        // R32F: publish verbatim, no quantisation.
        for (std::uint32_t y = 0; y < height; ++y) {
            const std::uint8_t* src = static_cast<const std::uint8_t*>(depth) +
                                      static_cast<std::size_t>(y) * depth_pitch;
            std::memcpy(outDepth + static_cast<std::size_t>(y) * width * 4u, src,
                        static_cast<std::size_t>(width) * 4u);
        }
    } else {
        // A8R8G8B8 with depth in R (0 near .. 255 far) -> float32.
        for (std::uint32_t y = 0; y < height; ++y) {
            const std::uint8_t* src = static_cast<const std::uint8_t*>(depth) +
                                      static_cast<std::size_t>(y) * depth_pitch;
            std::uint8_t* dst = outDepth + static_cast<std::size_t>(y) * width * 4u;
            for (std::uint32_t x = 0; x < width; ++x) {
                const float d = static_cast<float>(src[2]) * (1.0f / 255.0f);
                std::memcpy(dst, &d, 4);
                src += 4;
                dst += 4;
            }
        }
    }

    put64(desc + 8, static_cast<std::int64_t>(g_publishCounter + 1));  // frame number
    put64(desc + 16, static_cast<std::int64_t>(GetTickCount64()));
    put32(desc + 24, static_cast<std::int32_t>(width));
    put32(desc + 28, static_cast<std::int32_t>(height));
    putf(desc + 32, near_clip);
    putf(desc + 36, far_clip);
    putf(desc + 40, fov);
    put32(desc + 44, kFlagDepthZeroToOne | (camera_override ? kFlagCameraOverride : 0) |
                         (g_litByOwnClock.load(std::memory_order_relaxed) ? kFlagLitByOwnClock : 0));  // top-down, not reversed
    putd(desc + 48, static_cast<double>(cam_x));
    putd(desc + 56, static_cast<double>(cam_y));
    putd(desc + 64, static_cast<double>(cam_z));
    putf(desc + 72, 0.0f);  // yaw
    putf(desc + 76, 0.0f);  // pitch
    putf(desc + 80, 0.0f);  // roll
    put32(desc + 84, 0);
    putf(desc + 88, aspect);
    putf(desc + 92, 0.0f);
    putf(desc + 96, 0.0f);
    putf(desc + 100, 0.0f);
    for (int k = 0; k < 16; ++k) putf(desc + 128 + k * 4, view ? view[k] : 0.0f);
    for (int k = 0; k < 16; ++k) putf(desc + 192 + k * 4, proj ? proj[k] : 0.0f);
    // His joints of this frame, in the header's spare room (see frame_export.hpp).
    {
        std::uint8_t* joints = g_view + kSkelBase + kSkelBytes * slot;
        const int n = (skeleton != nullptr && skeleton_count > 0 && skeleton_count <= kSkelMax) ? skeleton_count : 0;
        if (n > 0) std::memcpy(joints + 4, skeleton, static_cast<std::size_t>(n) * 4u);
        put32(joints, n);
    }

    MemoryBarrier();
    put64Fence(desc, seq + 2);           // even: complete
    put32(g_view + 40, slot);
    MemoryBarrier();
    put64Fence(g_view + 32, static_cast<std::int64_t>(++g_publishCounter));
    return true;
}

void setLitByOwnClock(bool on) { g_litByOwnClock.store(on, std::memory_order_relaxed); }

}  // namespace frame_export
}  // namespace bridge
