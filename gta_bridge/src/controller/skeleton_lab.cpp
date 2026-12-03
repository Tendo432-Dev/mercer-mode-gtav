#include "skeleton_lab.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <windows.h>

#include "main.h"
#include "natives.h"

#include "log.hpp"

namespace bridge {
namespace {

constexpr int kHead = 0x796E, kLeftHand = 0x49D9, kRightFoot = 0xCC4D;   // GTA's bone tags
constexpr std::uint32_t kReach0 = 0x400, kReach1 = 0x300, kReach2 = 0x300;   // bytes searched at each step

bool pointerLike(std::uintptr_t p) { return p > 0x10000 && p < 0x00007FFFFFFFFFFFull && (p & 7) == 0; }

}  // namespace

// Memory is asked about once per region, never read on trust: a fault in GTA is a crash. What
// Windows said of a region holds for 1 - 2 s (by its address, so the regions of one skeleton are
// not all asked again in the same tick): every VirtualQuery in GTA's process is dear (seen: asking
// a held ped's handful of regions anew every tick took 5.7 - 6.6 ms a tick; once a second for all
// of them at once, a 10 - 12 ms tick every second).
bool SkeletonLab::regionAt(std::uintptr_t address, std::size_t size, bool write) {
    const std::uint64_t now = GetTickCount64();
    auto after = std::upper_bound(regions_.begin(), regions_.end(), address,
                                  [](std::uintptr_t a, const Region& region) { return a < region.begin; });
    if (after != regions_.begin()) {
        const Region& region = *(after - 1);
        if (address < region.end) {
            if (now < region.expiresMs) return (write ? region.writable : region.readable) && address + size <= region.end;
            after = regions_.erase(after - 1);
        }
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == 0) return false;
    Region region{};
    region.begin = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
    region.end = region.begin + mbi.RegionSize;
    const DWORD protect = mbi.Protect & 0xFFu;
    region.readable = mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0;
    region.writable = region.readable && (protect == PAGE_READWRITE || protect == PAGE_EXECUTE_READWRITE);
    if (region.end <= address) return false;
    region.expiresMs = now + 1000 + (region.begin >> 12) % 1000;
    regions_.insert(after, region);
    return (write ? region.writable : region.readable) && address + size <= region.end;
}

template <typename T>
bool SkeletonLab::read(std::uintptr_t address, T& out) {
    if (!regionAt(address, sizeof(T), false)) return false;
    std::memcpy(&out, reinterpret_cast<const void*>(address), sizeof(T));
    return true;
}

// {skeleton data, parent matrix, local matrices, object matrices, bone count}: is that what lies
// at `s`? Yes if the object matrices of three bones are where GTA's own native has those bones.
bool SkeletonLab::looksLikeSkeleton(std::uintptr_t s, const int index[3], const float local[3][3], std::uint32_t& count) {
    std::uintptr_t locals = 0, objects = 0;
    if (!read(s + 0x10, locals) || !read(s + 0x18, objects) || !read(s + 0x20, count)) return false;
    if (!pointerLike(locals) || !pointerLike(objects) || count < 20 || count > 512) return false;
    // By what does not depend on which of the natives' vectors is "right" and which "forward"
    // (the first probe assumed, and found nothing on 13 peds): the bones' heights over the ped's
    // origin, and their distances from one another.
    float at[3][3];
    for (int k = 0; k < 3; ++k) {
        if (index[k] < 0 || static_cast<std::uint32_t>(index[k]) >= count) return false;
        if (!regionAt(objects + static_cast<std::uintptr_t>(index[k]) * 0x40 + 0x30, sizeof(at[k]), false)) return false;
        std::memcpy(at[k], reinterpret_cast<const void*>(objects + static_cast<std::uintptr_t>(index[k]) * 0x40 + 0x30), sizeof(at[k]));
        if (!(std::fabs(at[k][2] - local[k][2]) < 0.05f)) return false;
    }
    for (int a = 0; a < 3; ++a) {
        const int b = (a + 1) % 3;
        const auto apart = [](const float* p, const float* q) {
            return std::sqrt((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]));
        };
        if (!(std::fabs(apart(at[a], at[b]) - apart(local[a], local[b])) < 0.04f)) return false;
    }
    return true;
}

bool SkeletonLab::probe(int ped) {
    regions_.clear();
    // A review, 11-29: a chain found before is kept when this ped has none (chain_ and depth_ are only written on
    // a find) - one ped that could not be read had taken posing away from every other one.
    const bool had = found_;
    found_ = false;
    const std::uintptr_t entity = reinterpret_cast<std::uintptr_t>(getScriptHandleBaseAddress(ped));
    if (entity == 0) {
        BR_LOG_WARN("[skel] probe: no address for ped %d", ped);
        found_ = had;
        return false;
    }
    Vector3 right{}, forward{}, up{}, at{};
    ENTITY::GET_ENTITY_MATRIX(ped, reinterpret_cast<Any*>(&right), reinterpret_cast<Any*>(&forward), &up, &at);
    const int tags[3] = {kHead, kLeftHand, kRightFoot};
    int index[3];
    float local[3][3];
    for (int k = 0; k < 3; ++k) {
        index[k] = PED::GET_PED_BONE_INDEX(ped, tags[k]);
        const Vector3 w = PED::GET_PED_BONE_COORDS(ped, tags[k], 0.0f, 0.0f, 0.0f);
        const float d[3] = {w.x - at.x, w.y - at.y, w.z - at.z};
        local[k][0] = d[0] * right.x + d[1] * right.y + d[2] * right.z;
        local[k][1] = d[0] * forward.x + d[1] * forward.y + d[2] * forward.z;
        local[k][2] = d[0] * up.x + d[1] * up.y + d[2] * up.z;
    }
    BR_LOG_INFO("[skel] probe: ped %d at %p; bone indices head %d, left hand %d, right foot %d; in the ped's own space head (%.2f, %.2f, %.2f) "
                "hand (%.2f, %.2f, %.2f) foot (%.2f, %.2f, %.2f)",
                ped, reinterpret_cast<void*>(entity), index[0], index[1], index[2], local[0][0], local[0][1], local[0][2], local[1][0],
                local[1][1], local[1][2], local[2][0], local[2][1], local[2][2]);
    std::uint32_t count = 0;
    std::uint64_t tried = 0;
    for (std::uint32_t o0 = 0; o0 < kReach0 && !found_; o0 += 8) {
        std::uintptr_t p1 = 0;
        if (!read(entity + o0, p1) || !pointerLike(p1)) continue;
        ++tried;
        if (looksLikeSkeleton(p1, index, local, count)) {
            chain_[0] = o0;
            depth_ = 1;
            found_ = true;
            break;
        }
        for (std::uint32_t o1 = 0; o1 < kReach1 && !found_; o1 += 8) {
            std::uintptr_t p2 = 0;
            if (!read(p1 + o1, p2) || !pointerLike(p2)) continue;
            ++tried;
            if (looksLikeSkeleton(p2, index, local, count)) {
                chain_[0] = o0;
                chain_[1] = o1;
                depth_ = 2;
                found_ = true;
                break;
            }
            for (std::uint32_t o2 = 0; o2 < kReach2; o2 += 8) {
                std::uintptr_t p3 = 0;
                if (!read(p2 + o2, p3) || !pointerLike(p3)) continue;
                ++tried;
                if (looksLikeSkeleton(p3, index, local, count)) {
                    chain_[0] = o0;
                    chain_[1] = o1;
                    chain_[2] = o2;
                    depth_ = 3;
                    found_ = true;
                    break;
                }
            }
        }
    }
    if (!found_) {
        BR_LOG_WARN("[skel] probe: no skeleton found behind ped %d (%llu pointers tried, %u regions of memory)%s", ped,
                    static_cast<unsigned long long>(tried), static_cast<unsigned>(regions_.size()),
                    had ? "; the chain found before is kept" : "");
        found_ = had;
        return false;
    }
    bool known = false;
    for (const Chain& c : chains_) {
        known = known || (c.depth == depth_ && c.offsets[0] == chain_[0] && c.offsets[1] == chain_[1] && c.offsets[2] == chain_[2]);
    }
    if (!known) {
        if (chains_.size() >= kMaxChains) chains_.erase(chains_.begin());
        chains_.push_back(Chain{{chain_[0], chain_[1], chain_[2]}, depth_});
    }
    const std::uintptr_t s = skeletonOf(ped);
    std::uintptr_t data = 0, parent = 0, locals = 0, objects = 0;
    read(s, data);
    read(s + 8, parent);
    read(s + 0x10, locals);
    read(s + 0x18, objects);
    BR_LOG_INFO("[skel] probe: FOUND. entity +0x%X%s%s -> skeleton %p: %u bones, data %p, parent matrix %p, locals %p, objects %p (%llu pointers tried)",
                chain_[0], depth_ >= 2 ? " -> +" : "", depth_ >= 2 ? "..." : "", reinterpret_cast<void*>(s), count,
                reinterpret_cast<void*>(data), reinterpret_cast<void*>(parent), reinterpret_cast<void*>(locals),
                reinterpret_cast<void*>(objects), static_cast<unsigned long long>(tried));
    BR_LOG_INFO("[skel] probe: the chain is entity +0x%X, +0x%X, +0x%X (%d steps); %u chain(s) known", chain_[0], chain_[1], chain_[2], depth_,
                static_cast<unsigned>(chains_.size()));
    // The head's matrices, for the layout.
    float m[16] = {}, l[16] = {};
    if (regionAt(objects + static_cast<std::uintptr_t>(index[0]) * 0x40, 0x40, false)) {
        std::memcpy(m, reinterpret_cast<const void*>(objects + static_cast<std::uintptr_t>(index[0]) * 0x40), 0x40);
    }
    if (regionAt(locals + static_cast<std::uintptr_t>(index[0]) * 0x40, 0x40, false)) {
        std::memcpy(l, reinterpret_cast<const void*>(locals + static_cast<std::uintptr_t>(index[0]) * 0x40), 0x40);
    }
    BR_LOG_INFO("[skel] head object matrix: (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f)", m[0], m[1],
                m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
    // What lies behind "data" (the skeleton's fixed part: parents, tags, the bind pose): every
    // pointer in its first 0xA0 bytes, shown both as 16-bit numbers and as a matrix, to be read off
    // the log. Plus the words of the block itself.
    {
        std::uint64_t words[20] = {};
        if (regionAt(data, sizeof(words), false)) std::memcpy(words, reinterpret_cast<const void*>(data), sizeof(words));
        for (int i = 0; i < 20; i += 4) {
            BR_LOG_INFO("[skel] data +0x%02X: %016llX %016llX %016llX %016llX", i * 8, static_cast<unsigned long long>(words[i]),
                        static_cast<unsigned long long>(words[i + 1]), static_cast<unsigned long long>(words[i + 2]),
                        static_cast<unsigned long long>(words[i + 3]));
        }
        for (int i = 0; i < 20; ++i) {
            const std::uintptr_t p = static_cast<std::uintptr_t>(words[i]);
            if (!pointerLike(p) || !regionAt(p, 0x100, false)) continue;
            std::int16_t n[16];
            float f[32];
            std::memcpy(n, reinterpret_cast<const void*>(p), sizeof(n));
            std::memcpy(f, reinterpret_cast<const void*>(p), sizeof(f));
            BR_LOG_INFO("[skel] data +0x%02X -> as numbers: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d", i * 8, n[0], n[1], n[2], n[3], n[4], n[5],
                        n[6], n[7], n[8], n[9], n[10], n[11], n[12], n[13], n[14], n[15]);
            BR_LOG_INFO("[skel] data +0x%02X -> as floats: (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f) | "
                        "(%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f)",
                        i * 8, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11], f[12], f[13], f[14], f[15], f[16], f[17],
                        f[18], f[19], f[20], f[21], f[22], f[23], f[24], f[25], f[26], f[27], f[28], f[29], f[30], f[31]);
        }
        // The bones the bridge will pose, where GTA has them now: index and object matrix.
        const int tags[24] = {0x0, 0x2E28, 0x5C01, 0x60F0, 0x60F1, 0x60F2, 0x9995, 0x796E, 0xFCD9, 0xB1C5, 0xEEEB, 0x49D9,
                              0x29D2, 0x9D4D, 0x6E5C, 0xDEAD, 0xE39F, 0xF9BB, 0x3779, 0x83C, 0xCA72, 0x9000, 0xCC4D, 0x512D};
        for (const int tag : tags) {
            const int bone = PED::GET_PED_BONE_INDEX(ped, tag);
            float b[16] = {};
            if (bone >= 0 && regionAt(objects + static_cast<std::uintptr_t>(bone) * 0x40, 0x40, false)) {
                std::memcpy(b, reinterpret_cast<const void*>(objects + static_cast<std::uintptr_t>(bone) * 0x40), 0x40);
            }
            BR_LOG_INFO("[skel] bone 0x%04X index %d: x (%.2f %.2f %.2f) y (%.2f %.2f %.2f) z (%.2f %.2f %.2f) at (%.2f %.2f %.2f)", tag, bone, b[0],
                        b[1], b[2], b[4], b[5], b[6], b[8], b[9], b[10], b[12], b[13], b[14]);
        }
    }
    BR_LOG_INFO("[skel] head local matrix:  (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f) (%.2f %.2f %.2f %.2f)", l[0], l[1],
                l[2], l[3], l[4], l[5], l[6], l[7], l[8], l[9], l[10], l[11], l[12], l[13], l[14], l[15]);
    return true;
}

// The skeleton of a ped by the chain the probe found; 0 if it does not hold for this ped.
std::uintptr_t SkeletonLab::skeletonOf(int ped) {
    if (!found_) return 0;
    const std::uintptr_t entity = reinterpret_cast<std::uintptr_t>(getScriptHandleBaseAddress(ped));
    if (entity == 0) return 0;
    for (const Chain& c : chains_) {
        std::uintptr_t p = entity;
        bool ok = true;
        for (int step = 0; step < c.depth && ok; ++step) {
            std::uintptr_t next = 0;
            ok = read(p + c.offsets[step], next) && pointerLike(next);
            p = next;
        }
        std::uint32_t count = 0;
        // And its parent table starts at the root (-1), so a chain that lands on something else for this ped is
        // passed over for the next one.
        std::uintptr_t data = 0, parents = 0;
        std::int16_t root = 0;
        if (ok && p != 0 && read(p + 0x20, count) && count >= 20 && count <= 512 && read(p, data) && pointerLike(data) &&
            read(data + 0x38, parents) && pointerLike(parents) && read(parents, root) && root == -1)
            return p;
    }
    return 0;
}

void SkeletonLab::turn(int ped, std::uint64_t nowMs) {
    regions_.clear();   // memory comes and goes: asked again every tick
    const std::uintptr_t s = skeletonOf(ped);
    const int index = PED::GET_PED_BONE_INDEX(ped, tag_);
    std::uintptr_t locals = 0, objects = 0;
    std::uint32_t count = 0;
    if (s == 0 || index < 0 || !read(s + 0x10, locals) || !read(s + 0x18, objects) || !read(s + 0x20, count) ||
        static_cast<std::uint32_t>(index) >= count) {
        if (nowMs - saidMs_ > 2000) {
            saidMs_ = nowMs;
            BR_LOG_WARN("[skel] turn: no skeleton or no such bone for ped %d (skeleton %p, bone index %d)", ped, reinterpret_cast<void*>(s), index);
        }
        return;
    }
    const float c = std::cos(degrees_ * 0.0174533f), sn = std::sin(degrees_ * 0.0174533f);
    int wrote = 0;
    for (int pass = 0; pass < 2; ++pass) {
        const bool object = pass == 0;
        if ((object && what_ == 'l') || (!object && what_ == 'o')) continue;
        const std::uintptr_t at = (object ? objects : locals) + static_cast<std::uintptr_t>(index) * 0x40;
        if (!regionAt(at, 0x30, true)) continue;
        float* m = reinterpret_cast<float*>(at);
        for (int axis = 0; axis < 3; ++axis) {   // the three axis vectors, turned about z
            const float x = m[axis * 4], y = m[axis * 4 + 1];
            m[axis * 4] = x * c - y * sn;
            m[axis * 4 + 1] = x * sn + y * c;
        }
        ++wrote;
    }
    if (nowMs - saidMs_ > 2000) {
        saidMs_ = nowMs;
        BR_LOG_INFO("[skel] turn: ped %d bone 0x%X (index %d of %u) turned %.0f degrees in %d of its matrices this tick", ped, tag_, index, count,
                    degrees_, wrote);
    }
}

void SkeletonLab::tick(int ped, std::uint64_t nowMs) {
    if (nowMs - readMs_ >= 2000) {
        readMs_ = nowMs;
        char line[128] = {};
        if (FILE* f = std::fopen("gta_skel.txt", "r"); f != nullptr) {
            if (std::fgets(line, sizeof(line), f) == nullptr) line[0] = '\0';
            std::fclose(f);
        }
        std::string text = line;
        while (!text.empty() && (text.back() == '\r' || text.back() == '\n' || text.back() == ' ')) text.pop_back();
        if (text != command_) {
            command_ = text;
            probedPed_ = 0;
            what_ = 0;
            char kind = 0;
            unsigned tag = 0;
            float degrees = 0.0f;
            if (std::sscanf(text.c_str(), "turn %c %x %f", &kind, &tag, &degrees) == 3 && (kind == 'o' || kind == 'l' || kind == 'b')) {
                what_ = kind;
                tag_ = static_cast<int>(tag);
                degrees_ = degrees;
            }
            BR_LOG_INFO("[skel] gta_skel.txt: \"%s\"", text.c_str());
        }
    }
    if (command_.empty() || ped == 0 || !ENTITY::DOES_ENTITY_EXIST(ped) || !ENTITY::IS_ENTITY_A_PED(ped)) return;
    // Either command needs the chain; a new ped is probed once.
    if (ped != probedPed_ && (!found_ || command_ == "probe")) {
        probedPed_ = ped;
        probe(ped);
    }
    if (what_ != 0 && found_) turn(ped, nowMs);
}

}  // namespace bridge
