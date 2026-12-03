#include "prototype_reader.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "log.hpp"

namespace bridge {
namespace {

// The decompilation project's pinned engine build. Addresses are only valid for
// exactly this DLL.
constexpr const char* kPinnedEngineSha256 =
    "d331be205bdde99897952ee88261ab7e63c5c65e36a4660e2a367886a3537071";

std::string sha256File(const char* path) {
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectSize = 0, hashLength = 0, cb = 0;
    std::string result;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize),
                          sizeof(objectSize), &cb, 0) == 0 &&
        BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLength),
                          sizeof(hashLength), &cb, 0) == 0) {
        std::vector<UCHAR> object(objectSize);
        std::vector<UCHAR> digest(hashLength);
        if (BCryptCreateHash(alg, &hash, object.data(), objectSize, nullptr, 0, 0) == 0) {
            std::vector<BYTE> buffer(1 << 20);
            DWORD read = 0;
            while (ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) && read > 0) {
                BCryptHashData(hash, buffer.data(), read, 0);
            }
            if (BCryptFinishHash(hash, digest.data(), hashLength, 0) == 0) {
                char hex[4];
                for (UCHAR b : digest) {
                    std::snprintf(hex, sizeof(hex), "%02x", b);
                    result += hex;
                }
            }
            BCryptDestroyHash(hash);
        }
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    CloseHandle(file);
    return result;
}

std::string trim(std::string s) {
    const char* ws = " \t\r\n";
    const size_t b = s.find_first_not_of(ws);
    if (b == std::string::npos) return {};
    const size_t e = s.find_last_not_of(ws);
    return s.substr(b, e - b + 1);
}

std::uintptr_t parseHex(const std::string& text) {
    return static_cast<std::uintptr_t>(std::strtoull(text.c_str(), nullptr, 16));
}

// Parses "0x10,0x24,0x0" into {0x10,0x24,0x0}. Empty on failure.
std::vector<std::uintptr_t> parseChain(const std::string& text) {
    std::vector<std::uintptr_t> chain;
    std::stringstream ss(text);
    std::string part;
    while (std::getline(ss, part, ',')) {
        part = trim(part);
        if (part.empty()) continue;
        chain.push_back(parseHex(part));
    }
    return chain;
}

std::uintptr_t moduleBase(const char* name) {
    HMODULE module = name ? GetModuleHandleA(name) : GetModuleHandleA(nullptr);
    return reinterpret_cast<std::uintptr_t>(module);
}

}  // namespace

void PrototypeReader::initialize() {
    exeBase_ = moduleBase(nullptr);  // the injecting process (prototypef.exe)
    engineBase_ = moduleBase("prototypeenginef.dll");

    BR_LOG_INFO("reader: module bases exe=0x%llX engine=0x%llX",
                static_cast<unsigned long long>(exeBase_),
                static_cast<unsigned long long>(engineBase_));

    if (engineBase_ != 0) {
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(engineBase_);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
            auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(engineBase_ + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) {
                engineImageEnd_ = engineBase_ + nt->OptionalHeader.SizeOfImage;
            }
        }
        BR_LOG_INFO("reader: engine image [0x%llX, 0x%llX)",
                    static_cast<unsigned long long>(engineBase_),
                    static_cast<unsigned long long>(engineImageEnd_));
    }
    verifyBuild();

    // Look for the config next to the current working directory.
    std::ifstream file("prototype_headless.ini");
    if (!file.is_open()) {
        status_ = "UNAVAILABLE (no prototype_headless.ini)";
        configured_ = false;
        BR_LOG_WARN("reader: %s - using SIMULATED backend", status_.c_str());
        return;
    }

    std::string line;
    while (std::getline(file, line)) {
        // Strip comments.
        const size_t hash = line.find_first_of(";#");
        if (hash != std::string::npos) line = line.substr(0, hash);
        line = trim(line);
        if (line.empty() || line[0] == '[') continue;

        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));

        if (key == "base") {
            chainUsesExe_ = (value == "exe");
        } else if (key == "chain") {
            chain_ = parseChain(value);
        } else if (key == "pos") {
            offPos_ = parseHex(value);
        } else if (key == "vel") {
            offVel_ = parseHex(value);
        } else if (key == "heading") {
            offHeading_ = parseHex(value);
        } else if (key == "recon") {
            std::stringstream classes(value);
            std::string cls;
            while (std::getline(classes, cls, ',')) {
                cls = trim(cls);
                if (!cls.empty()) reconClasses_.push_back(cls);
            }
        } else if (key == "recon_delay_ms") {
            reconDelayMs_ = static_cast<int>(std::strtol(value.c_str(), nullptr, 10));
        } else if (key == "recon_scans") {
            reconScans_ = static_cast<int>(std::strtol(value.c_str(), nullptr, 10));
        } else if (key == "recon_interval_ms") {
            reconIntervalMs_ = static_cast<int>(std::strtol(value.c_str(), nullptr, 10));
        } else if (key == "player_capture") {
            playerCapture_ = (value == "1" || value == "true" || value == "yes");
        } else if (key == "feet_offset_y") {
            feetOffsetY_ = static_cast<float>(std::strtod(value.c_str(), nullptr));
        } else if (key == "inject_test") {
            injectTestForward_ = (value == "forward");
        }
    }

    if (!chain_.empty() && (chainUsesExe_ ? exeBase_ : engineBase_) != 0) {
        configured_ = true;
        status_ = "AVAILABLE (prototype_headless.ini)";
        BR_LOG_INFO("reader: REAL backend configured (base=%s chain=%u entries)",
                    chainUsesExe_ ? "exe" : "engine", static_cast<unsigned>(chain_.size()));
    } else {
        configured_ = false;
        status_ = "UNAVAILABLE (incomplete prototype_headless.ini)";
        BR_LOG_WARN("reader: %s - using SIMULATED backend", status_.c_str());
    }
}

bool PrototypeReader::foreground() const {
    HWND fg = GetForegroundWindow();
    if (fg == nullptr) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

bool PrototypeReader::readable(std::uintptr_t address, std::size_t size) {
    if (address == 0) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const std::uintptr_t regionEnd =
        reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return address + size <= regionEnd;
}

bool PrototypeReader::resolveChain(std::uintptr_t& outBlock) const {
    std::uintptr_t p = chainUsesExe_ ? exeBase_ : engineBase_;
    if (p == 0 || chain_.empty()) return false;

    for (size_t i = 0; i + 1 < chain_.size(); ++i) {
        if (!readable(p + chain_[i], sizeof(std::uintptr_t))) return false;
        p = *reinterpret_cast<std::uintptr_t*>(p + chain_[i]);
    }
    const std::uintptr_t block = p + chain_.back();
    if (!readable(block, sizeof(Vec3))) return false;
    outBlock = block;
    return true;
}

bool PrototypeReader::read(MercerState& out, std::uint64_t nowMs) {
    if (!configured_) return false;

    std::uintptr_t block = 0;
    if (!resolveChain(block)) return false;

    if (!readable(block + offPos_, sizeof(Vec3))) return false;
    out.position = *reinterpret_cast<Vec3*>(block + offPos_);

    if (offVel_ != 0 && readable(block + offVel_, sizeof(Vec3))) {
        out.velocity = *reinterpret_cast<Vec3*>(block + offVel_);
    }
    if (offHeading_ != 0 && readable(block + offHeading_, sizeof(float))) {
        out.heading = *reinterpret_cast<float*>(block + offHeading_);
    }

    out.type = "mercer_state";
    out.source = source::kPrototype;
    out.sample_ms = nowMs;
    out.flags = kMercerGrounded;
    if (!foreground()) out.flags |= kMercerPaused;  // Prototype pauses unfocused
    return true;
}

bool engineBuildIsPinned() {
    char enginePath[MAX_PATH] = {};
    for (int i = 0; i < 300 && GetModuleHandleA("prototypeenginef.dll") == nullptr; ++i) Sleep(100);   // loaded early: wait
    if (HMODULE engineModule = GetModuleHandleA("prototypeenginef.dll")) GetModuleFileNameA(engineModule, enginePath, MAX_PATH);
    const std::string engineHash = sha256File(enginePath);
    if (!engineHash.empty() && engineHash == kPinnedEngineSha256) return true;
    BR_LOG_ERROR("build: this prototypeenginef.dll (sha256=%s) is not the build the bridge was made for (%s): every engine "
                 "address it uses would be wrong, so it stays off and Prototype runs unmodified",
                 engineHash.empty() ? "unreadable" : engineHash.c_str(), kPinnedEngineSha256);
    return false;
}

void PrototypeReader::verifyBuild() {
    char exePath[MAX_PATH] = {};
    if (HMODULE exeModule = GetModuleHandleA(nullptr)) {
        GetModuleFileNameA(exeModule, exePath, MAX_PATH);
    }
    char enginePath[MAX_PATH] = {};
    if (HMODULE engineModule = GetModuleHandleA("prototypeenginef.dll")) {
        GetModuleFileNameA(engineModule, enginePath, MAX_PATH);
    }

    const std::string exeHash = sha256File(exePath);
    const std::string engineHash = sha256File(enginePath);
    BR_LOG_INFO("build: prototypef.exe       sha256=%s", exeHash.c_str());
    BR_LOG_INFO("build: prototypeenginef.dll sha256=%s", engineHash.c_str());
    if (!engineHash.empty() && engineHash == kPinnedEngineSha256) {
        BR_LOG_INFO("build: engine MATCHES the pinned decomp build - recorded addresses are valid");
    } else {
        BR_LOG_WARN("build: engine does NOT match the pinned decomp build - recorded addresses are SUSPECT");
    }
}

}  // namespace bridge
