#include "guest_launcher.hpp"

#include <cstdio>
#include <cstring>
#include <string>

#include <windows.h>
#include <tlhelp32.h>

#include "main.h"
#include "natives.h"

#include "log.hpp"

namespace bridge {
namespace {

// Held by scripts\Start-Bridge.ps1 for as long as it runs, whoever ran it.
constexpr wchar_t kStartScriptMutex[] = L"Local\\ProtoGtaBridgeStart";

bool processRuns(const wchar_t* exe) {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry)) {
        found = _wcsicmp(entry.szExeFile, exe) == 0;
    }
    CloseHandle(snapshot);
    return found;
}

bool startScriptRuns() {
    const HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, kStartScriptMutex);
    if (mutex == nullptr) return false;
    CloseHandle(mutex);
    return true;
}

// The script's path from gta_autostart.txt; empty = GTA starts nothing.
std::wstring scriptPath() {
    char line[1024] = {};
    if (FILE* f = std::fopen("gta_autostart.txt", "rb"); f != nullptr) {
        if (std::fgets(line, sizeof(line), f) == nullptr) line[0] = '\0';
        std::fclose(f);
    }
    std::string text = line;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF) text.erase(0, 3);   // a UTF-8 mark
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n' || text.back() == ' ' || text.back() == '"')) text.pop_back();
    while (!text.empty() && (text.front() == ' ' || text.front() == '"')) text.erase(0, 1);
    if (text.size() < 4 || text == "0") return {};
    wchar_t wide[1024] = {};
    if (MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide, 1024) == 0) return {};
    return GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES ? std::wstring(wide) : std::wstring();
}

std::wstring quotedForPowerShell(const std::wstring& text) {
    std::wstring out = L"'";
    for (const wchar_t c : text) {
        out += c;
        // A review, 11-29: PowerShell takes the curly single quotes (U+2018 - U+201B) for ' as well.
        if (c == L'\'' || c == L'‘' || c == L'’' || c == L'‚' || c == L'‛') out += c;
    }
    return out + L"'";
}

}  // namespace

void GuestLauncher::tick(bool storyMode, bool connected, std::uint64_t nowMs) {
    if (connected || !storyMode) {
        downSinceMs_ = 0;
        return;
    }
    if (downSinceMs_ == 0) downSinceMs_ = nowMs;
    if (nowMs - checkMs_ < kCheckMs) return;
    checkMs_ = nowMs;
    if (nowMs - downSinceMs_ < kDownBeforeStartMs) return;

    if (process_ != nullptr) {
        if (WaitForSingleObject(static_cast<HANDLE>(process_), 0) == WAIT_TIMEOUT) return;   // still at work
        DWORD code = 0;
        GetExitCodeProcess(static_cast<HANDLE>(process_), &code);
        CloseHandle(static_cast<HANDLE>(process_));
        process_ = nullptr;
        BR_LOG_INFO("[autostart] the start script ended (exit code %lu); its output is in gta_autostart.log",
                    static_cast<unsigned long>(code));
    }
    if (starts_ >= kStartsMax || (startedMs_ != 0 && nowMs - startedMs_ < kBetweenStartsMs)) return;
    // Single-player only: nothing is started from a network session.
    if (NETWORK::NETWORK_IS_SESSION_STARTED() || NETWORK::NETWORK_IS_IN_SESSION()) return;
    if (startScriptRuns() || processRuns(L"prototypef.exe")) return;

    const std::wstring script = scriptPath();
    if (script.empty()) {
        if (!saidOff_) BR_LOG_INFO("[autostart] off: no gta_autostart.txt with the path of scripts\\Start-Bridge.ps1 (run that script once)");
        saidOff_ = true;
        return;
    }
    wchar_t here[MAX_PATH] = {};
    GetCurrentDirectoryW(MAX_PATH, here);
    std::wstring command = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -Command \"& " +
                           quotedForPowerShell(script) + L" -SkipGtaLaunch -NoStoryModeWait -NoDeploy *> " +
                           quotedForPowerShell(std::wstring(here) + L"\\gta_autostart.log") + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION made{};
    startedMs_ = nowMs;
    ++starts_;
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &made)) {
        BR_LOG_WARN("[autostart] could not run the start script (error %lu)", static_cast<unsigned long>(GetLastError()));
        return;
    }
    CloseHandle(made.hThread);
    process_ = made.hProcess;
    BR_LOG_INFO("[autostart] story mode is up and no guest is running: started Prototype and the bridge (start %d of %d, script PID %lu)",
                starts_, kStartsMax, static_cast<unsigned long>(made.dwProcessId));
}

}  // namespace bridge
