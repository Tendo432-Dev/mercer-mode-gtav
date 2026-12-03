// Half of a ped left out of GTA's own drawing: see draw_cut.hpp.

#include "draw_cut.hpp"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

#include "main.h"
#include "natives.h"

#include "log.hpp"

namespace bridge {
namespace drawcut {
namespace {

// ---- pattern scan over GTA5.exe's executable sections, in memory --------------------------------
struct Pattern {
    std::vector<int> bytes;   // -1 = any
};
Pattern parse(const char* text) {
    Pattern p;
    for (const char* c = text; *c != 0;) {
        while (*c == ' ') ++c;
        if (*c == 0) break;
        if (*c == '?') {
            p.bytes.push_back(-1);
            while (*c == '?') ++c;
        } else {
            p.bytes.push_back(static_cast<int>(std::strtoul(c, nullptr, 16)));
            while (*c != ' ' && *c != 0) ++c;
        }
    }
    return p;
}

struct Range {
    std::uint8_t* begin;
    std::size_t size;
};
std::vector<Range> executableSections() {
    std::vector<Range> out;
    auto* base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    if (base == nullptr) return out;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if ((sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0) continue;
        out.push_back({base + sec->VirtualAddress, sec->Misc.VirtualSize});
    }
    return out;
}

// All matches (at most `max`), each checked readable first.
std::vector<std::uint8_t*> find(const char* text, int max = 8) {
    const Pattern p = parse(text);
    std::vector<std::uint8_t*> hits;
    if (p.bytes.empty()) return hits;
    for (const Range& r : executableSections()) {
        // Walk the section by committed, readable regions.
        std::uint8_t* at = r.begin;
        const std::uint8_t* end = r.begin + r.size;
        while (at < end) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(at, &mbi, sizeof(mbi)) == 0) break;
            std::uint8_t* regionEnd = static_cast<std::uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
            if (regionEnd > end) regionEnd = const_cast<std::uint8_t*>(end);
            const bool readable = mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0;
            if (readable && regionEnd - at >= static_cast<std::ptrdiff_t>(p.bytes.size())) {
                const std::size_t n = p.bytes.size();
                const int first = p.bytes[0];
                for (std::uint8_t* s = at; s + n <= regionEnd; ++s) {
                    if (first >= 0 && *s != first) continue;
                    bool ok = true;
                    for (std::size_t k = 1; k < n && ok; ++k) ok = p.bytes[k] < 0 || s[k] == p.bytes[k];
                    if (ok) {
                        hits.push_back(s);
                        if (static_cast<int>(hits.size()) >= max) return hits;
                    }
                }
            }
            at = regionEnd;
        }
    }
    return hits;
}

std::uint8_t* callTarget(std::uint8_t* call) {
    if (call == nullptr || call[0] != 0xE8) return nullptr;
    std::int32_t rel = 0;
    std::memcpy(&rel, call + 1, 4);
    return call + 5 + rel;
}

// A 12-byte jump to `to`, placed within reach of a rel32 from `near`.
std::uint8_t* stubNear(std::uint8_t* site, void* to) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const std::uintptr_t gran = si.dwAllocationGranularity;
    const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(site) & ~(gran - 1);
    for (std::uintptr_t step = 1; step < 0x8000; ++step) {
        for (int sign = -1; sign <= 1; sign += 2) {
            const std::uintptr_t want = start + static_cast<std::intptr_t>(sign) * static_cast<std::intptr_t>(step * gran);
            auto* mem = static_cast<std::uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(want), 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (mem == nullptr) continue;
            const std::intptr_t dist = mem - (site + 5);
            if (dist > INT32_MAX || dist < INT32_MIN) {
                VirtualFree(mem, 0, MEM_RELEASE);
                continue;
            }
            mem[0] = 0x48;
            mem[1] = 0xB8;   // mov rax, imm64
            const std::uint64_t target = reinterpret_cast<std::uint64_t>(to);
            std::memcpy(mem + 2, &target, 8);
            mem[10] = 0xFF;
            mem[11] = 0xE0;   // jmp rax
            FlushInstructionCache(GetCurrentProcess(), mem, 12);
            return mem;
        }
    }
    return nullptr;
}

bool redirectCall(std::uint8_t* call, std::uint8_t* stub) {
    const std::intptr_t rel = stub - (call + 5);
    if (rel > INT32_MAX || rel < INT32_MIN) return false;
    DWORD old = 0;
    if (!VirtualProtect(call, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    const std::int32_t r = static_cast<std::int32_t>(rel);
    std::memcpy(call + 1, &r, 4);
    VirtualProtect(call, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    return true;
}

// ---- the hook --------------------------------------------------------------------------------------
using CopyOffFn = std::int64_t(__fastcall*)(void*, void*, int, void*, int, std::int64_t, std::uint8_t, std::uint8_t, short, short, float);
using FragCacheOfFn = void*(__fastcall*)(void*);
CopyOffFn g_copyOff = nullptr;
FragCacheOfFn g_fragCacheOf = nullptr;
std::atomic<bool> g_installed{false};

struct Slot {
    std::atomic<void*> frag{nullptr};
    std::atomic<int> cutBone{-1};       // SKEL_Spine1's index in this ped's skeleton
    std::atomic<int> keepUpper{0};
    std::atomic<int> vertical{0};
    // A vertical half: the clavicle and thigh of the kept side and of the dropped side.
    std::atomic<int> clavKeep{-1}, clavDrop{-1}, thighKeep{-1}, thighDrop{-1};
};
// A review, 11-29: two sets of places. setHalves fills the one the render thread is not reading and publishes it
// with one store (which set, and how many) - written in place, a draw could see one ped's frag with another's bones.
Slot g_slots[2][kMax];
std::atomic<int> g_published{0};   // (set << 16) | count
constexpr int setOf(int published) { return (published >> 16) & 1; }
constexpr int countOf(int published) { return published & 0xFFFF; }
std::atomic<unsigned> g_cutDraws{0};

constexpr int kBonesMax = 256;

// The ped's fragCache, before GTA copies its matrices for drawing: the hidden half's bones get
// no axes and the seam's place. Render-side thread; guarded against bad memory.
void cutHalf(std::uint8_t* frag, int cut, bool keepUpper) {
    __try {
        const std::uint8_t* skel = *reinterpret_cast<std::uint8_t**>(frag + 0x00);
        int count = *reinterpret_cast<int*>(frag + 0x20);
        if (skel == nullptr || count < 2 || count > kBonesMax || cut <= 0 || cut >= count) return;
        const std::uint16_t* parent = *reinterpret_cast<std::uint16_t* const*>(skel + 0x38);
        if (parent == nullptr) return;
        bool under[kBonesMax];
        for (int b = 0; b < count; ++b) {
            const int p = parent[b] == 0xFFFF ? -1 : parent[b];
            under[b] = b == cut || (p >= 0 && p < b && under[p]);
        }
        const int pc = parent[cut] == 0xFFFF ? -1 : parent[cut];
        const int seam = keepUpper ? cut : (pc >= 0 ? pc : cut);
        for (const int off : {0x10, 0x18}) {
            float* m = *reinterpret_cast<float**>(frag + off);
            if (m == nullptr) continue;
            // Only a set of real bone matrices: the seam's x axis about a unit long.
            const float* s = m + seam * 16;
            const float len = s[0] * s[0] + s[1] * s[1] + s[2] * s[2];
            if (!(len > 0.25f && len < 2.25f)) continue;
            const float sx = s[12], sy = s[13], sz = s[14];
            for (int b = 1; b < count; ++b) {
                if (under[b] == keepUpper) continue;   // kept
                float* o = m + b * 16;
                for (int k = 0; k < 12; ++k) o[k] = 0.0f;
                o[12] = sx;
                o[13] = sy;
                o[14] = sz;
            }
        }
        g_cutDraws.fetch_add(1, std::memory_order_relaxed);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// A vertical half: the dropped side's arm (from its clavicle) and leg (from its thigh) fold into the
// body - no axes, at their parent's place - and every bone of the middle (root, pelvis, spine, neck,
// head and what hangs from them, not the limbs) is drawn half as wide across the body and moved a
// quarter of the hips' width to the kept side. The body's sideways axis: from the dropped thigh to the
// kept one. A linear squash cannot cut the mesh at the middle; half as wide on the kept side is what a
// bone can do (the human, 11-27: Prototype cuts down the middle as well as at the waist).
void cutSide(std::uint8_t* frag, int clavKeep, int clavDrop, int thighKeep, int thighDrop) {
    __try {
        const std::uint8_t* skel = *reinterpret_cast<std::uint8_t**>(frag + 0x00);
        const int count = *reinterpret_cast<int*>(frag + 0x20);
        if (skel == nullptr || count < 2 || count > kBonesMax) return;
        if (clavKeep <= 0 || clavKeep >= count || clavDrop <= 0 || clavDrop >= count || thighKeep <= 0 || thighKeep >= count ||
            thighDrop <= 0 || thighDrop >= count)
            return;
        const std::uint16_t* parent = *reinterpret_cast<std::uint16_t* const*>(skel + 0x38);
        if (parent == nullptr) return;
        // 0 middle, 1 kept limb, 2 dropped limb
        std::uint8_t part[kBonesMax];
        for (int b = 0; b < count; ++b) {
            const int p = parent[b] == 0xFFFF ? -1 : parent[b];
            if (b == clavKeep || b == thighKeep) part[b] = 1;
            else if (b == clavDrop || b == thighDrop) part[b] = 2;
            else part[b] = (p >= 0 && p < b) ? part[p] : 0;
        }
        const int clavAnchor = parent[clavDrop] == 0xFFFF ? 0 : parent[clavDrop];
        const int thighAnchor = parent[thighDrop] == 0xFFFF ? 0 : parent[thighDrop];
        for (int off = 0x10; off <= 0x18; off += 8) {
            float* m = *reinterpret_cast<float**>(frag + off);
            if (m == nullptr) continue;
            const float* tk = m + thighKeep * 16;
            const float* td = m + thighDrop * 16;
            const float len = tk[0] * tk[0] + tk[1] * tk[1] + tk[2] * tk[2];
            if (!(len > 0.25f && len < 2.25f)) continue;
            float L[3] = {tk[12] - td[12], tk[13] - td[13], tk[14] - td[14]};
            const float width = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
            if (width < 0.05f || width > 1.0f) continue;
            for (int k = 0; k < 3; ++k) L[k] /= width;
            const float c[3] = {(tk[12] + td[12]) * 0.5f, (tk[13] + td[13]) * 0.5f, (tk[14] + td[14]) * 0.5f};
            const float kSquash = 0.5f;          // the part of the width taken away
            const float shift = width * 0.25f;   // toward the kept side
            // The middle, squashed (axes and place), before the dropped limbs take their anchors' places.
            for (int b = 0; b < count; ++b) {
                if (part[b] != 0) continue;
                float* o = m + b * 16;
                for (int r = 0; r < 3; ++r) {
                    float* row = o + r * 4;
                    const float d = row[0] * L[0] + row[1] * L[1] + row[2] * L[2];
                    for (int k = 0; k < 3; ++k) row[k] -= kSquash * d * L[k];
                }
                float* t = o + 12;
                const float d = (t[0] - c[0]) * L[0] + (t[1] - c[1]) * L[1] + (t[2] - c[2]) * L[2];
                for (int k = 0; k < 3; ++k) t[k] += -kSquash * d * L[k] + shift * L[k];
            }
            // The dropped arm and leg: no axes, at the (squashed) bone they hang from.
            for (int b = 1; b < count; ++b) {
                if (part[b] != 2) continue;
                bool arm = false;
                for (int a = b; a > 0 && a < count; a = parent[a] == 0xFFFF ? 0 : parent[a]) {
                    if (a == clavDrop) {
                        arm = true;
                        break;
                    }
                    if (a == thighDrop) break;
                }
                const float* at = m + (arm ? clavAnchor : thighAnchor) * 16;
                const float px = at[12], py = at[13], pz = at[14];
                float* o = m + b * 16;
                for (int k = 0; k < 12; ++k) o[k] = 0.0f;
                o[12] = px;
                o[13] = py;
                o[14] = pz;
            }
        }
        g_cutDraws.fetch_add(1, std::memory_order_relaxed);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

std::int64_t __fastcall copyOffHook(void* frag, void* buffer, int a3, void* modelInfo, int a5, std::int64_t a6, std::uint8_t a7,
                                    std::uint8_t a8, short startBone, short lastSibling, float drawScale) {
    const int published = g_published.load(std::memory_order_acquire);
    const Slot* slots = g_slots[setOf(published)];
    const int n = countOf(published);
    for (int i = 0; i < n && i < kMax; ++i) {
        if (slots[i].frag.load(std::memory_order_relaxed) != frag) continue;
        if (slots[i].vertical.load(std::memory_order_relaxed) != 0)
            cutSide(static_cast<std::uint8_t*>(frag), slots[i].clavKeep.load(std::memory_order_relaxed),
                    slots[i].clavDrop.load(std::memory_order_relaxed), slots[i].thighKeep.load(std::memory_order_relaxed),
                    slots[i].thighDrop.load(std::memory_order_relaxed));
        else
            cutHalf(static_cast<std::uint8_t*>(frag), slots[i].cutBone.load(std::memory_order_relaxed),
                    slots[i].keepUpper.load(std::memory_order_relaxed) != 0);
        break;
    }
    return g_copyOff(frag, buffer, a3, modelInfo, a5, a6, a7, a8, startBone, lastSibling, drawScale);
}

}  // namespace

bool installed() { return g_installed.load(); }

bool install() {
    if (g_installed.load()) return true;
    // The call sites of CopyOffMatrixSet (fragCache::DrawSkeleton), as Dismemberment Ultimate v1.5 finds them.
    std::vector<std::uint8_t*> calls;
    const auto a = find("0F 18 ? 48 8B CA", 2);
    const auto b = find("44 88 44 24 ? 45 8B C4", 2);
    const auto c = find("41 0F 44 C5 48 8B D7", 2);
    const auto f = find("0F BA 77 ? ? 44 8B D3", 2);
    BR_LOG_INFO("[drawcut] patterns: CopyOffMatrixSet #1 %zu, #2 %zu, #3 %zu, getEntityFragCache %zu (hits)", a.size(), b.size(), c.size(), f.size());
    if (a.empty() || b.empty() || c.empty() || f.empty()) {
        BR_LOG_WARN("[drawcut] a pattern is missing: no hook (GTA's look for cut people stays off)");
        return false;
    }
    calls = {a[0] + 0x170, b[0] - 0x9B, b[0] + 0x0B, b[0] + 0x7D, c[0] + 0x13};
    std::int32_t rel = 0;
    std::memcpy(&rel, f[0] - 4, 4);
    g_fragCacheOf = reinterpret_cast<FragCacheOfFn>(f[0] + rel);
    std::uint8_t* target = callTarget(calls[0]);
    int same = 0;
    for (std::uint8_t* call : calls) {
        std::uint8_t* t = callTarget(call);
        BR_LOG_INFO("[drawcut]   call site %p: %s -> %p", static_cast<void*>(call), t != nullptr ? "a call" : "NOT a call", static_cast<void*>(t));
        if (t != nullptr && t == target) ++same;
    }
    if (target == nullptr || same < 2) {
        BR_LOG_WARN("[drawcut] the call sites do not agree on one function: no hook");
        return false;
    }
    g_copyOff = reinterpret_cast<CopyOffFn>(target);
    int hooked = 0;
    for (std::uint8_t* call : calls) {
        if (callTarget(call) != target) continue;
        std::uint8_t* stub = stubNear(call, reinterpret_cast<void*>(&copyOffHook));
        if (stub != nullptr && redirectCall(call, stub)) ++hooked;
    }
    g_installed.store(hooked > 0);
    BR_LOG_INFO("[drawcut] CopyOffMatrixSet at %p: %d of %zu call sites hooked; getEntityFragCache at %p", static_cast<void*>(target), hooked,
                calls.size(), reinterpret_cast<void*>(g_fragCacheOf));
    return hooked > 0;
}

void setHalves(const Half* halves, int count, bool* ready) {
    if (ready != nullptr)
        for (int i = 0; i < count; ++i) ready[i] = false;
    if (!g_installed.load()) return;
    if (count > kMax) count = kMax;
    // The set the render thread is not reading (the script thread is the only writer).
    const int set = setOf(g_published.load(std::memory_order_relaxed)) ^ 1;
    Slot* slots = g_slots[set];
    int n = 0;
    for (int i = 0; i < count; ++i) {
        const Ped ped = halves[i].ped;
        if (ped == 0 || !ENTITY::DOES_ENTITY_EXIST(ped)) continue;
        void* entity = reinterpret_cast<void*>(getScriptHandleBaseAddress(ped));
        if (entity == nullptr) continue;
        void* frag = nullptr;
        __try {
            frag = g_fragCacheOf(entity);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            frag = nullptr;
        }
        const int cut = PED::GET_PED_BONE_INDEX(ped, 0x60F0);   // SKEL_Spine1
        if (frag == nullptr || cut <= 0) continue;
        slots[n].cutBone.store(cut, std::memory_order_relaxed);
        slots[n].keepUpper.store(halves[i].keepUpper ? 1 : 0, std::memory_order_relaxed);
        // GTA's tags: clavicles L FCD9 / R 29D2, thighs L E39F / R CA72.
        const bool left = halves[i].keepLeft;
        slots[n].clavKeep.store(PED::GET_PED_BONE_INDEX(ped, left ? 0xFCD9 : 0x29D2), std::memory_order_relaxed);
        slots[n].clavDrop.store(PED::GET_PED_BONE_INDEX(ped, left ? 0x29D2 : 0xFCD9), std::memory_order_relaxed);
        slots[n].thighKeep.store(PED::GET_PED_BONE_INDEX(ped, left ? 0xE39F : 0xCA72), std::memory_order_relaxed);
        slots[n].thighDrop.store(PED::GET_PED_BONE_INDEX(ped, left ? 0xCA72 : 0xE39F), std::memory_order_relaxed);
        slots[n].vertical.store(halves[i].vertical ? 1 : 0, std::memory_order_relaxed);
        slots[n].frag.store(frag, std::memory_order_relaxed);
        if (ready != nullptr) ready[i] = true;
        ++n;
    }
    for (int i = n; i < kMax; ++i) slots[i].frag.store(nullptr, std::memory_order_relaxed);
    g_published.store((set << 16) | n, std::memory_order_release);
}

unsigned takeCutDraws() { return g_cutDraws.exchange(0); }

}  // namespace drawcut
}  // namespace bridge
