/*
 * input_capture.hpp
 * -----------------------------------------------------------------------------
 * Reads the local controller into a ClientFrame and manages input ownership.
 *
 * While Mercer mode is active the controller owns the ped: the conflicting GTA
 * controls are disabled, but the same controls are still *read* (through the
 * DISABLED variants) so their values can be forwarded to the background engine.
 * A small, explicit list is disabled rather than everything.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

#include "protocol.hpp"

namespace bridge {

// Disables the controls Mercer owns for the current frame. Call once per frame
// while active; GTA restores them automatically on frames where it isn't called.
void disableOwnedControls();

// Samples camera, ped transform, controller inputs and the forward wall probe.
ClientFrame captureClientFrame(std::uint64_t seq, bool active);

}  // namespace bridge
