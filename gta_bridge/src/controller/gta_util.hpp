/*
 * gta_util.hpp
 * -----------------------------------------------------------------------------
 * Thin GTA-side helpers. Header stays SDK-free; the implementation is the only
 * place that touches natives.
 * -----------------------------------------------------------------------------
 */
#pragma once

namespace bridge {

// Shows a thefeed notification to the player (used by the F7 toggle).
void notify(const char* text);

}  // namespace bridge
