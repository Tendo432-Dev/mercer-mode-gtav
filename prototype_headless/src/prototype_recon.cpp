#include "prototype_recon.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "crash_handler.hpp"
#include "log.hpp"

namespace bridge {
namespace recon {
namespace {

// Address-space scanners walk in chunks so a single fault (a region freed
// mid-scan) only costs one chunk instead of the whole walk.
constexpr std::size_t kScanChunk = 0x10000;  // 64 KiB

bool readable(std::uintptr_t address, std::size_t size) {
    if (address == 0) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const std::uintptr_t end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return address + size <= end;
}

// Grabs a chunk of address space under SEH. The engine can free pages
// concurrently with a scan, so a region VirtualQuery reported as committed may
// fault part-way through the walk; returning false lets the caller skip it.
// Deliberately free of objects that need unwinding so __try is allowed.
// Copies dword by dword (callers pass 4-aligned sizes) through a volatile pointer
// instead of memcpy, so a fault's PC lands here and the crash reporter can ignore
// it by range; a fault inside VCRUNTIME's memcpy can't be told apart from a real crash.
bool safeCopy(std::uintptr_t address, void* out, std::size_t size) {
    __try {
        const volatile std::uint32_t* src = reinterpret_cast<const volatile std::uint32_t*>(address);
        std::uint32_t* dst = static_cast<std::uint32_t*>(out);
        for (std::size_t i = 0; i < size / 4; ++i) dst[i] = src[i];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Byte-wise twin of safeCopy for readBytes (any size). A review, 11-29: readBytes did a plain memcpy
// after VirtualQuery, and the engine can free the page in between.
bool safeCopyBytes(std::uintptr_t address, void* out, std::size_t size) {
    __try {
        const volatile std::uint8_t* src = reinterpret_cast<const volatile std::uint8_t*>(address);
        std::uint8_t* dst = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) dst[i] = src[i];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void ignoreSafeCopyFaults() {
    static bool registered = false;
    if (registered) return;
    registered = true;
    bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&safeCopy), 0x80);
    bridge::crash::addIgnoredRange(reinterpret_cast<const void*>(&safeCopyBytes), 0x80);
}

// proto::Foo::Bar -> ".?AVBar@Foo@proto@@"
std::string toMangled(const std::string& namespaced) {
    std::vector<std::string> parts;
    size_t start = 0;
    for (;;) {
        const size_t pos = namespaced.find("::", start);
        if (pos == std::string::npos) {
            parts.push_back(namespaced.substr(start));
            break;
        }
        parts.push_back(namespaced.substr(start, pos - start));
        start = pos + 2;
    }
    std::string out = ".?AV";
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        out += *it;
        out += '@';
    }
    out += '@';
    return out;
}

// Finds the first occurrence of `needle` inside [begin,end) mapped image bytes.
std::uintptr_t findBytes(std::uintptr_t begin, std::uintptr_t end,
                         const char* needle, std::size_t needleLen) {
    std::uintptr_t p = begin;
    while (p < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(p), &mbi, sizeof(mbi)) == 0) break;
        const std::uintptr_t regionStart = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const std::uintptr_t regionEnd = regionStart + mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            const std::uintptr_t scanEnd = regionEnd < end ? regionEnd : end;
            if (scanEnd > regionStart + needleLen) {
                const char* base = reinterpret_cast<const char*>(regionStart);
                const size_t span = static_cast<size_t>(scanEnd - regionStart);
                for (size_t i = 0; i + needleLen <= span; ++i) {
                    if (base[i] == needle[0] && std::memcmp(base + i, needle, needleLen) == 0) {
                        return regionStart + i;
                    }
                }
            }
        }
        p = regionEnd;
    }
    return 0;
}

// Finds every occurrence of a dword equal to `value` inside [begin,end).
std::vector<std::uintptr_t> findDword(std::uintptr_t begin, std::uintptr_t end,
                                      std::uintptr_t value) {
    std::vector<std::uintptr_t> hits;
    std::uintptr_t p = begin;
    while (p < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(p), &mbi, sizeof(mbi)) == 0) break;
        const std::uintptr_t regionStart = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const std::uintptr_t regionEnd = regionStart + mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            const std::uintptr_t scanEnd = regionEnd < end ? regionEnd : end;
            for (std::uintptr_t a = regionStart; a + 4 <= scanEnd; a += 4) {
                if (*reinterpret_cast<const std::uint32_t*>(a) == value) hits.push_back(a);
            }
        }
        p = regionEnd;
    }
    return hits;
}

bool isExecutableModuleAddress(std::uintptr_t imageBase, std::uintptr_t address) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.AllocationBase != reinterpret_cast<LPVOID>(imageBase)) return false;
    return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

}  // namespace

std::vector<std::uintptr_t> findVtables(std::uintptr_t imageBase, std::uintptr_t imageEnd,
                                        const std::string& namespacedClass) {
    std::vector<std::uintptr_t> vtables;
    const std::string mangled = toMangled(namespacedClass);
    BR_LOG_INFO("recon: class '%s' -> '%s'", namespacedClass.c_str(), mangled.c_str());

    // 1. Locate the RTTI type descriptor name string.
    std::uintptr_t nameAddr = 0;
    std::uintptr_t searchFrom = imageBase;
    for (int i = 0; i < 16; ++i) {
        nameAddr = findBytes(searchFrom, imageEnd, mangled.c_str(), mangled.size());
        if (nameAddr == 0) break;
        // Some binaries contain the descriptor name more than once; accept the
        // first and let the COL validation below decide.
        break;
    }
    if (nameAddr == 0) {
        BR_LOG_WARN("recon: RTTI name not found for '%s'", namespacedClass.c_str());
        return vtables;
    }
    // MSVC type_info: vfptr then the decorated name. Try both plausible offsets.
    for (int delta : {4, 8}) {
        const std::uintptr_t typeInfo = nameAddr - delta;
        if (!readable(typeInfo, 4)) continue;
        const std::vector<std::uintptr_t> refs = findDword(imageBase, imageEnd, typeInfo);
        for (std::uintptr_t ref : refs) {
            // ref should be the pTypeDescriptor field of a COL (at +12).
            const std::uintptr_t col = ref - 12;
            if (!readable(col, 20)) continue;
            const std::uint32_t sig = *reinterpret_cast<const std::uint32_t*>(col);
            if (sig > 1) continue;  // 0 expected on x86
            const std::uint32_t ptd = *reinterpret_cast<const std::uint32_t*>(col + 12);
            if (ptd != typeInfo) continue;
            // Find the vtable: a dword pointing at this COL, vtable = that + 4.
            const std::vector<std::uintptr_t> colRefs = findDword(imageBase, imageEnd, col);
            for (std::uintptr_t cr : colRefs) {
                const std::uintptr_t vt = cr + 4;
                if (!readable(vt, 4)) continue;
                const std::uint32_t first = *reinterpret_cast<const std::uint32_t*>(vt);
                if (isExecutableModuleAddress(imageBase, first)) {
                    vtables.push_back(vt);
                }
            }
        }
    }
    // De-duplicate.
    std::sort(vtables.begin(), vtables.end());
    vtables.erase(std::unique(vtables.begin(), vtables.end()), vtables.end());
    BR_LOG_INFO("recon: found %u vtable(s) for '%s'",
                static_cast<unsigned>(vtables.size()), namespacedClass.c_str());
    for (std::uintptr_t vt : vtables) {
        BR_LOG_INFO("recon:   vtable @ 0x%08llX", static_cast<unsigned long long>(vt));
    }
    return vtables;
}

std::vector<std::uintptr_t> findInstances(const std::vector<std::uintptr_t>& vtables,
                                          std::size_t maxInstances) {
    std::vector<std::uintptr_t> instances;
    if (vtables.empty()) return instances;
    ignoreSafeCopyFaults();

    std::uintptr_t address = 0x10000;
    const std::uintptr_t limit = 0x7FFF0000;
    std::vector<std::uint32_t> buffer(kScanChunk / 4);
    std::uint32_t* words = buffer.data();
    while (address < limit && instances.size() < maxInstances) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == 0) break;
        const std::uintptr_t regionStart = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const std::uintptr_t regionEnd = regionStart + mbi.RegionSize;
        const bool scannable = mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
                               (mbi.Protect == PAGE_READWRITE || mbi.Protect == PAGE_READONLY ||
                                mbi.Protect == PAGE_WRITECOPY || mbi.Protect == PAGE_EXECUTE_READWRITE);
        if (scannable) {
            for (std::uintptr_t a = regionStart; a + 4 <= regionEnd && instances.size() < maxInstances;) {
                std::size_t n = static_cast<std::size_t>(regionEnd - a);
                if (n > kScanChunk) n = kScanChunk;
                n &= ~static_cast<std::size_t>(3);
                if (n < 4) break;
                if (safeCopy(a, words, n)) {
                    for (std::size_t i = 0; i + 4 <= n && instances.size() < maxInstances; i += 4) {
                        const std::uint32_t first = words[i / 4];
                        for (std::uintptr_t vt : vtables) {
                            if (first == vt) { instances.push_back(a + i); break; }
                        }
                    }
                }
                a += n;
            }
        }
        address = regionEnd;
    }
    return instances;
}

std::vector<Instance> findInstancesNamed(
    const std::vector<std::pair<std::uintptr_t, std::string>>& vtables,
    std::size_t maxInstances) {
    std::vector<Instance> found;
    if (vtables.empty()) return found;
    ignoreSafeCopyFaults();

    std::unordered_map<std::uint32_t, const std::string*> lookup;
    for (const auto& entry : vtables) {
        lookup[static_cast<std::uint32_t>(entry.first)] = &entry.second;
    }

    std::uintptr_t address = 0x10000;
    const std::uintptr_t limit = 0x7FFF0000;
    std::vector<std::uint32_t> buffer(kScanChunk / 4);
    std::uint32_t* words = buffer.data();
    while (address < limit && found.size() < maxInstances) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == 0) break;
        const std::uintptr_t regionStart = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const std::uintptr_t regionEnd = regionStart + mbi.RegionSize;
        const bool scannable = mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
                               (mbi.Protect == PAGE_READWRITE || mbi.Protect == PAGE_READONLY ||
                                mbi.Protect == PAGE_WRITECOPY || mbi.Protect == PAGE_EXECUTE_READWRITE);
        if (scannable) {
            for (std::uintptr_t a = regionStart; a + 4 <= regionEnd && found.size() < maxInstances;) {
                std::size_t n = static_cast<std::size_t>(regionEnd - a);
                if (n > kScanChunk) n = kScanChunk;
                n &= ~static_cast<std::size_t>(3);
                if (n < 4) break;
                if (safeCopy(a, words, n)) {
                    for (std::size_t i = 0; i + 4 <= n && found.size() < maxInstances; i += 4) {
                        const std::uint32_t first = words[i / 4];
                        auto it = lookup.find(first);
                        if (it != lookup.end()) {
                            found.push_back(Instance{*it->second, a + i, first});
                        }
                    }
                }
                a += n;
            }
        }
        address = regionEnd;
    }
    return found;
}

void logInstance(const char* label, std::uintptr_t object) {
    BR_LOG_INFO("recon: instance [%s] @ 0x%08llX", label,
                static_cast<unsigned long long>(object));
    // Hex dump the first 0x60 bytes.
    char line[256];
    int n = 0;
    for (int row = 0; row < 6; ++row) {
        n = std::snprintf(line, sizeof(line), "   +%02X:", row * 16);
        for (int col = 0; col < 16 && n < static_cast<int>(sizeof(line)) - 4; ++col) {
            const std::uintptr_t a = object + row * 16 + col;
            unsigned char b = readable(a, 1) ? *reinterpret_cast<unsigned char*>(a) : 0;
            n += std::snprintf(line + n, sizeof(line) - n, " %02X", b);
        }
        BR_LOG_INFO("%s", line);
    }
    // Look for plausible float triples in the first 0x80 bytes.
    for (int off = 0; off + 12 <= 0x80; off += 4) {
        const std::uintptr_t a = object + off;
        if (!readable(a, 12)) break;
        const float x = *reinterpret_cast<const float*>(a);
        const float y = *reinterpret_cast<const float*>(a + 4);
        const float z = *reinterpret_cast<const float*>(a + 8);
        const bool finite = std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
        const bool sane = std::fabs(x) < 20000.0f && std::fabs(y) < 20000.0f && std::fabs(z) < 20000.0f;
        const bool nonzero = std::fabs(x) > 0.001f || std::fabs(y) > 0.001f || std::fabs(z) > 0.001f;
        if (finite && sane && nonzero) {
            BR_LOG_INFO("   possible vec3 @ +0x%02X = (%.3f, %.3f, %.3f)", off, x, y, z);
        }
    }
}

std::string classNameFromVtable(std::uintptr_t imageBase, std::uintptr_t imageEnd,
                                std::uintptr_t vtable) {
    if (vtable < imageBase || vtable >= imageEnd) return {};
    if (!readable(vtable - 4, 4)) return {};
    const std::uint32_t col = *reinterpret_cast<const std::uint32_t*>(vtable - 4);
    if (col < imageBase || col >= imageEnd) return {};
    if (!readable(col, 16)) return {};
    const std::uint32_t ptd = *reinterpret_cast<const std::uint32_t*>(col + 12);
    if (ptd < imageBase || ptd >= imageEnd) return {};
    for (int delta : {4, 8}) {
        const std::uintptr_t nameAddr = ptd + delta;
        if (!readable(nameAddr, 4)) continue;
        const char* s = reinterpret_cast<const char*>(nameAddr);
        if (s[0] == '.' && s[1] == '?' && s[2] == 'A' && s[3] == 'V') {
            return std::string(s);
        }
    }
    return {};
}

void dumpVtables(std::uintptr_t imageBase, std::uintptr_t imageEnd,
                 std::uintptr_t start, std::size_t size) {
    BR_LOG_INFO("recon: dumping vtables in [0x%08llX, 0x%08llX)",
                static_cast<unsigned long long>(start),
                static_cast<unsigned long long>(start + size));
    for (std::size_t off = 0; off + 4 <= size; off += 4) {
        const std::uintptr_t a = start + off;
        if (!readable(a, 4)) continue;
        const std::uint32_t value = *reinterpret_cast<const std::uint32_t*>(a);
        const std::string name = classNameFromVtable(imageBase, imageEnd, value);
        if (!name.empty()) {
            BR_LOG_INFO("recon:   object? @ 0x%08llX (+0x%X) vtable=0x%08X class=%s",
                        static_cast<unsigned long long>(a), static_cast<unsigned>(off),
                        value, name.c_str());
        }
    }
}

std::vector<std::uintptr_t> findPointersInto(std::uintptr_t imageBase,
                                             std::uintptr_t imageEnd,
                                             std::uintptr_t lo, std::uintptr_t hi) {
    std::vector<std::uintptr_t> hits;
    std::uintptr_t p = imageBase;
    while (p < imageEnd) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(p), &mbi, sizeof(mbi)) == 0) break;
        const std::uintptr_t regionStart = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const std::uintptr_t regionEnd = regionStart + mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            const std::uintptr_t scanEnd = regionEnd < imageEnd ? regionEnd : imageEnd;
            for (std::uintptr_t a = regionStart; a + 4 <= scanEnd; a += 4) {
                const std::uint32_t v = *reinterpret_cast<const std::uint32_t*>(a);
                if (v >= lo && v <= hi) hits.push_back(a);
            }
        }
        p = regionEnd;
    }
    return hits;
}

std::uintptr_t findContainingObject(std::uintptr_t behaviour,
                                    std::uint32_t objectVtable,
                                    std::size_t maxBack) {
    const std::uintptr_t start = behaviour > maxBack ? behaviour - maxBack : 0;
    std::uintptr_t best = 0;
    for (std::uintptr_t a = start; a + 4 <= behaviour; a += 4) {
        if (!readable(a, 4)) continue;
        if (*reinterpret_cast<const std::uint32_t*>(a) == objectVtable) {
            best = a;  // nearest preceding object start
        }
    }
    return best;
}

bool readBytes(std::uintptr_t address, void* out, std::size_t size) {
    if (!readable(address, size)) return false;
    ignoreSafeCopyFaults();
    return safeCopyBytes(address, out, size);
}

}  // namespace recon
}  // namespace bridge
