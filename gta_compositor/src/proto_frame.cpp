#include "proto_frame.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>

namespace protoframe {
namespace {

constexpr wchar_t kName[] = L"Local\\ProtoGtaFrame";
constexpr std::uint32_t kMagic = 0x46544750u;  // 'P','G','T','F'
constexpr int kVersion = 1;  // must match frame_export.cpp; bump both when the layout changes
constexpr int kHeader = 4096;
constexpr int kSlotDesc = 256;
constexpr int kSlotDescBytes = 256;  // extended descriptor (camera view/proj)
constexpr int kSkelBase = 1024;      // his joints per slot, in the header after the descriptors
constexpr int kSkelBytes = 1024;
// The joint blocks (1024 + 1024*slot) fill the header after three descriptors: a fourth slot's descriptor
// and joints would overlap them, so a header claiming more slots is not ours to read.
constexpr int kMaxSlots = (kHeader - kSkelBase) / kSkelBytes;
static_assert(kSlotDesc + kSlotDescBytes * kMaxSlots <= kSkelBase, "the descriptors must end before the joints");

HANDLE g_mapping = nullptr;
const std::uint8_t* g_view = nullptr;
std::size_t g_viewSize = 0;
int g_slots = 0;
std::int64_t g_stride = 0;
std::uint32_t g_maxW = 0, g_maxH = 0;
std::int64_t g_lastPublishMs = -1;
std::int64_t g_ageMs = -1;

template <typename T>
T rd(const std::uint8_t* p) {
    T v;
    std::memcpy(&v, p, sizeof(T));
    return v;
}

}  // namespace

bool open() {
    if (g_view != nullptr) return true;
    // Open the header first to learn the size, then map the whole thing.
    HANDLE probe = OpenFileMappingW(FILE_MAP_READ, FALSE, kName);
    if (probe == nullptr) return false;
    const std::uint8_t* hdr =
        static_cast<const std::uint8_t*>(MapViewOfFile(probe, FILE_MAP_READ, 0, 0, kHeader));
    if (hdr == nullptr || rd<std::uint32_t>(hdr) != kMagic) {
        if (hdr != nullptr) UnmapViewOfFile(hdr);
        CloseHandle(probe);
        return false;
    }
    // Reject an incompatible producer instead of misreading it (a stale or newer
    // prototype_headless.dll with a different layout).
    const int version = rd<std::int32_t>(hdr + 4);
    const int slots = rd<std::int32_t>(hdr + 12);
    const std::int64_t stride = rd<std::int64_t>(hdr + 16);
    const std::uint32_t maxW = rd<std::uint32_t>(hdr + 24);
    const std::uint32_t maxH = rd<std::uint32_t>(hdr + 28);
    UnmapViewOfFile(hdr);
    if (version != kVersion || slots <= 0 || slots > kMaxSlots || maxW == 0 || maxH == 0 ||
        stride < static_cast<std::int64_t>(maxW) * maxH * 8) {
        CloseHandle(probe);
        return false;
    }
    g_slots = slots;
    g_stride = stride;
    g_maxW = maxW;
    g_maxH = maxH;
    const std::size_t full = static_cast<std::size_t>(kHeader) +
                             static_cast<std::size_t>(stride) * static_cast<std::size_t>(slots);
    g_view = static_cast<const std::uint8_t*>(MapViewOfFile(probe, FILE_MAP_READ, 0, 0, full));
    CloseHandle(probe);  // the view keeps the mapping alive
    if (g_view == nullptr) return false;
    g_viewSize = full;
    return true;
}

bool latest(Frame& out, std::int64_t newerThan) {
    if (g_view == nullptr) return false;
    const std::int64_t published = rd<std::int64_t>(g_view + 32);
    if (published == 0) return false;
    if (newerThan >= 0 && published <= newerThan) return false;
    const std::int32_t slot = rd<std::int32_t>(g_view + 40);
    if (slot < 0 || slot >= g_slots) return false;

    const std::uint8_t* desc = g_view + kSlotDesc + kSlotDescBytes * slot;
    const std::int64_t seq = rd<std::int64_t>(desc);
    if (seq & 1) return false;  // mid-write; try next frame
    out.slot = slot;
    out.seq = seq;

    out.width = rd<std::uint32_t>(desc + 24);
    out.height = rd<std::uint32_t>(desc + 28);
    if (out.width == 0 || out.height == 0 || out.width > g_maxW || out.height > g_maxH) return false;
    out.frame_id = rd<std::int64_t>(desc + 8);
    out.published = published;
    out.near_clip = rd<float>(desc + 32);
    out.far_clip = rd<float>(desc + 36);
    out.fov = rd<float>(desc + 40);
    out.flags = rd<std::int32_t>(desc + 44);
    out.cam_x = rd<double>(desc + 48);
    out.cam_y = rd<double>(desc + 56);
    out.cam_z = rd<double>(desc + 64);
    out.yaw = rd<float>(desc + 72);
    out.pitch = rd<float>(desc + 76);
    out.roll = rd<float>(desc + 80);
    out.aspect = rd<float>(desc + 88);
    for (int k = 0; k < 16; ++k) out.view[k] = rd<float>(desc + 128 + k * 4);
    for (int k = 0; k < 16; ++k) out.proj[k] = rd<float>(desc + 192 + k * 4);
    {
        const std::uint8_t* joints = g_view + kSkelBase + kSkelBytes * slot;
        const std::int32_t n = rd<std::int32_t>(joints);
        out.skeleton_count = (n > 0 && n <= 255) ? n : 0;
        for (int k = 0; k < out.skeleton_count; ++k) out.skeleton[k] = rd<std::int32_t>(joints + 4 + k * 4);
    }

    const std::uint8_t* base =
        g_view + kHeader + static_cast<std::size_t>(g_stride) * static_cast<std::size_t>(slot);
    const std::size_t layer = static_cast<std::size_t>(out.width) * out.height * 4u;
    out.colour = base;
    out.depth = base + layer;

    if (rd<std::int64_t>(desc) != seq) return false;  // overwritten mid-read
    g_lastPublishMs = rd<std::int64_t>(desc + 16);
    return true;
}

bool unchanged(const Frame& f) {
    if (g_view == nullptr || f.slot < 0 || f.slot >= g_slots) return false;
    return rd<std::int64_t>(g_view + kSlotDesc + kSlotDescBytes * f.slot) == f.seq;
}

std::int64_t published_counter() {
    if (g_view == nullptr) return 0;
    return rd<std::int64_t>(g_view + 32);
}

std::int64_t age_ms() {
    if (g_lastPublishMs < 0) return -1;
    return static_cast<std::int64_t>(GetTickCount64()) - g_lastPublishMs;
}

void close() {
    if (g_view != nullptr) {
        UnmapViewOfFile(g_view);
        g_view = nullptr;
    }
    g_viewSize = 0;
    g_slots = 0;
    g_stride = 0;
    g_maxW = g_maxH = 0;
    g_lastPublishMs = -1;
    g_ageMs = -1;
}

}  // namespace protoframe
