/*
 * prototype_d3d9.hpp
 * -----------------------------------------------------------------------------
 * Direct3D 9 device access for Prototype (2009).
 *
 * The engine's pure3d layer wraps Direct3DCreate9 and stores the created
 * IDirect3DDevice9* in a global (engine+0x276D38). Rather than hooking the
 * generic D3D9 entry points (which did not reach the real device), this module:
 *   1. reads that global,
 *   2. validates it is a real IDirect3DDevice9 (GetDeviceCaps/GetViewport),
 *   3. copies the device's vtable and swaps the device's vtable pointer to the
 *      copy (never modifying shared D3D9 memory),
 *   4. intercepts a safe diagnostic method (GetViewport) to confirm calls
 *      originate from the game's render thread.
 *
 * Present/EndScene interception and Mercer masking come later.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

namespace bridge {
namespace d3d9hook {

// Installs bookkeeping and begins polling for the live device (idempotent).
void install();

// Polls for the engine's device and performs the one-time hook. Safe to call
// from the bridge thread (no rendering work here).
void poll();

// True = his body is left out of the picture (the host draws him itself); effects and HUD stay.
void setBodyHidden(bool hidden);
// Prototype's pause menu is open (ClientFrame.menu_open): the whole picture is published, in front.
void setMenuShown(bool shown);
// When his body (his mesh batch, shown or left out for a disguise) was last drawn; 0 = not yet. Any thread.
std::uint64_t bodyDrawnMs();

// Where the pieces of the people Prototype cut in two are (its world, up to 8): their draws go into
// his picture like his own (the matte otherwise leaves them out with the rest of the world).
void setExtraBodies(const float (*positions)[3], unsigned count);

// Lab: the critical-mass Groundspike was seen; counts every draw of four frames over the next 3 s
// into the log ("[census]"). A second ask within 8 s is ignored.
void askDrawCensus();

}  // namespace d3d9hook
}  // namespace bridge
