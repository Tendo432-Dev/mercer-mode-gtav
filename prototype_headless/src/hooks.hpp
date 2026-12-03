/*
 * hooks.hpp
 * -----------------------------------------------------------------------------
 * Integration surface between the bridge and the live Prototype 2009 engine.
 *
 * There are two backends:
 *   - PROTOTYPE: real reads from prototypef.exe (via prototype_reader.*), used
 *     when prototype_headless.ini supplies valid offsets.
 *   - SIMULATED: an in-DLL model, used as a fallback / for tests. It is never
 *     presented as real gameplay data; every emitted state is tagged with its
 *     source.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

#include "protocol.hpp"

namespace bridge {
namespace hooks {

void initialize();

// Push the host controller state into Prototype's input/player struct.
// With the real backend this writes into the game once offsets are known.
void applyInputsToEngine(const ClientFrame& frame);

// Read Mercer's current continuous state. `source` reports where it came from.
MercerState readMercerState(std::uint64_t nowMs);

// Drain one queued discrete event (MELEE / TELEPORT / AOE_DAMAGE / ...).
bool pollGameEvent(GameEvent& out);

// Queue a discrete event (used by future engine callbacks).
void pushGameEvent(const GameEvent& event);

// Human-readable backend status for logs.
const char* backendStatus();

}  // namespace hooks
}  // namespace bridge
