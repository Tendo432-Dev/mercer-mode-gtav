/*
 * dllmain.cpp
 * -----------------------------------------------------------------------------
 * Entry point for the injected Prototype background DLL.
 *
 * On DLL_PROCESS_ATTACH a worker thread is created which runs the WebSocket
 * server and frame pump. On detach we only signal a stop; we intentionally do
 * not join or free under the loader lock (the process is shutting down anyway).
 * -----------------------------------------------------------------------------
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include "bridge_server.hpp"
#include "crash_handler.hpp"
#include "log.hpp"
#include "prototype_reader.hpp"

namespace {

bridge::BridgeServer* g_server = nullptr;
HANDLE g_bridgeThread = nullptr;

DWORD WINAPI BridgeThreadProc(LPVOID /*parameter*/) {
    // Another build of the game: nothing is hooked at all (every recorded address would be wrong).
    if (!bridge::engineBuildIsPinned()) return 0;
    // Loaded by the ASI loader at the process start, not injected 5 s into it as before: the hooks begin when the
    // process is as old as they always found it.
    FILETIME created{}, exited{}, kernel{}, user{}, now{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        GetSystemTimeAsFileTime(&now);
        const auto ticks = [](const FILETIME& t) { return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        const unsigned long long ageMs = ticks(now) > ticks(created) ? (ticks(now) - ticks(created)) / 10000ull : 0ull;
        if (ageMs < 8000) {
            BR_LOG_INFO("prototype_headless: loaded %llu ms into the process; starting at 8 s", ageMs);
            Sleep(static_cast<DWORD>(8000 - ageMs));
        }
    }
    if (g_server) {
        g_server->run();
    }
    return 0;
}

// The launcher's marker, written at most kSessionFreshMs before this process started.
bool launchedByBridge() {
    constexpr unsigned long long kSessionFreshMs = 180000;
    WIN32_FILE_ATTRIBUTE_DATA marker{};
    if (!GetFileAttributesExA("prototype_bridge_session.txt", GetFileExInfoStandard, &marker)) return false;
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const auto ticks = [](const FILETIME& t) { return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    const unsigned long long ageMs = (ticks(now) - ticks(marker.ftLastWriteTime)) / 10000ull;
    return ticks(now) >= ticks(marker.ftLastWriteTime) && ageMs <= kSessionFreshMs;
}

}  // namespace

BOOL APIENTRY DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    switch (fdwReason) {
        case DLL_PROCESS_ATTACH: {
            DisableThreadLibraryCalls(hinstDLL);
            // Loaded by an ASI loader every time Prototype starts: only a session the bridge's launcher started
            // (it writes prototype_bridge_session.txt just before) turns anything on; otherwise Prototype runs
            // as it is, untouched.
            if (!launchedByBridge()) break;

            bridge::crash::install();

            bridge::Logger::instance().setMinLevel(bridge::LogLevel::Info);
            bridge::Logger::instance().setFile("prototype_headless.log");
            BR_LOG_INFO("prototype_headless: attached");

            g_server = new bridge::BridgeServer("127.0.0.1", 8080);
            g_bridgeThread = CreateThread(nullptr, 0, BridgeThreadProc, nullptr, 0, nullptr);
            if (g_bridgeThread == nullptr) {
                BR_LOG_ERROR("prototype_headless: CreateThread failed (%lu)", GetLastError());
            }
            break;
        }
        case DLL_PROCESS_DETACH: {
            // Process exit (a review, 11-29): the other threads are already gone, maybe holding the logger's
            // mutex, so take no lock here at all.
            if (lpvReserved != nullptr) break;
            BR_LOG_INFO("prototype_headless: detaching");
            if (g_server) {
                g_server->requestStop();
            }
            break;
        }
        default:
            break;
    }
    return TRUE;
}
