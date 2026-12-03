/*
 * guest_launcher.hpp
 * -----------------------------------------------------------------------------
 * Starting GTA starts the rest: once story mode is running and no guest is there, the plugin
 * runs the project's own start script for Prototype and the injected bridge
 * (scripts\Start-Bridge.ps1 -SkipGtaLaunch -NoStoryModeWait -NoDeploy), hidden.
 *
 * gta_autostart.txt in the GTA folder holds the script's full path; Start-Bridge.ps1 writes it
 * the first time it runs. Absent, empty or "0" = GTA starts nothing.
 *
 * Never in a network session, never before story mode gameplay, never while a start script is
 * already at work or a Prototype is already running, three times a GTA session at most.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

namespace bridge {

class GuestLauncher {
public:
    // Every tick. `storyMode` = story mode gameplay has been detected; `connected` = the link to
    // the guest is up.
    void tick(bool storyMode, bool connected, std::uint64_t nowMs);

private:
    static constexpr std::uint64_t kCheckMs = 2000;
    static constexpr std::uint64_t kDownBeforeStartMs = 5000;   // no link this long before we start a guest
    static constexpr std::uint64_t kBetweenStartsMs = 120000;
    static constexpr int kStartsMax = 3;

    std::uint64_t checkMs_ = 0;
    std::uint64_t downSinceMs_ = 0;
    std::uint64_t startedMs_ = 0;
    int starts_ = 0;
    bool saidOff_ = false;
    void* process_ = nullptr;   // the start script we ran, while it runs
};

}  // namespace bridge
