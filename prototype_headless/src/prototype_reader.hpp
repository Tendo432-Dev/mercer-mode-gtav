/*
 * prototype_reader.hpp
 * -----------------------------------------------------------------------------
 * REAL Prototype integration seam.
 *
 * This reads Alex Mercer's state from the live prototypef.exe / prototypeenginef.dll
 * that the DLL is injected into. Because the addresses are game-version specific
 * and must be found by reverse engineering, they are supplied in a small config
 * file next to the game executable:
 *
 *     ; prototype_headless.ini
 *     [player]
 *     base=engine          ; "engine" (prototypeenginef.dll) or "exe"
 *     chain=0x10,0x24      ; pointer chain to the player state block
 *     pos=0x0              ; Vec3 offset within the block
 *     vel=0xC              ; Vec3 offset within the block
 *     heading=0x18         ; float offset within the block
 *
 * Until that config exists (or the chain cannot be resolved) the reader reports
 * itself UNAVAILABLE and the bridge falls back to the simulated backend, with
 * the source clearly marked in every ServerFrame.
 *
 * ALL reads are validated with VirtualQuery before dereferencing so an incorrect
 * offset cannot crash the game.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "protocol.hpp"

namespace bridge {

// True when prototypeenginef.dll is the build every recorded address belongs to (logged as an error if not).
// Called before anything is hooked; waits up to 30 s for the engine DLL to be loaded.
bool engineBuildIsPinned();

class PrototypeReader {
public:
    // Resolves module bases and loads prototype_headless.ini.
    void initialize();

    bool available() const { return configured_; }
    const std::string& status() const { return status_; }
    std::uintptr_t exeBase() const { return exeBase_; }
    std::uintptr_t engineBase() const { return engineBase_; }
    std::uintptr_t engineImageEnd() const { return engineImageEnd_; }

    // Recon classes requested via prototype_headless.ini (comma-separated).
    const std::vector<std::string>& reconClasses() const { return reconClasses_; }
    int reconDelayMs() const { return reconDelayMs_; }
    int reconScans() const { return reconScans_; }
    int reconIntervalMs() const { return reconIntervalMs_; }

    // When true, the world-matrix render hook is trusted as the continuous
    // position source (source=PROTOTYPE). Requires the resolved GameObject ->
    // Drawable identity to actually match a render broadcast; until then the
    // bridge keeps falling back and reports SIMULATED.
    bool playerCapture() const { return playerCapture_; }

    // Vertical calibration applied to the real position (game units). The follow
    // target is the player root; tune if the feet need adjusting. Default 0.
    float feetOffsetY() const { return feetOffsetY_; }

    // Diagnostic: when true, force a synthetic "forward" gamepad input while
    // Mercer mode is active, independent of the host input. Used to isolate that
    // the engine-level XInput injection (not the physical controller) drives Mercer.
    bool injectTestForward() const { return injectTestForward_; }

    // True if the Prototype window is the foreground window. Prototype pauses
    // when it loses focus, so this is part of the state (kMercerPaused).
    bool foreground() const;

    // Reads live state. Returns false if unavailable/unreadable this frame.
    bool read(MercerState& out, std::uint64_t nowMs);

private:
    static bool readable(std::uintptr_t address, std::size_t size);
    bool resolveChain(std::uintptr_t& outBlock) const;
    void verifyBuild();

    std::uintptr_t exeBase_ = 0;
    std::uintptr_t engineBase_ = 0;
    std::uintptr_t engineImageEnd_ = 0;

    bool configured_ = false;
    std::string status_ = "uninitialized";

    std::vector<std::string> reconClasses_;
    int reconDelayMs_ = 15000;
    int reconScans_ = 9;
    int reconIntervalMs_ = 20000;

    std::vector<std::uintptr_t> chain_;
    bool chainUsesExe_ = false;
    std::uintptr_t offPos_ = 0;
    std::uintptr_t offVel_ = 0;
    std::uintptr_t offHeading_ = 0;

    bool playerCapture_ = true;   // the real Mercer (was false: a release install without the ini lost him, 11-29)
    float feetOffsetY_ = 0.0f;
    bool injectTestForward_ = false;
};

}  // namespace bridge
