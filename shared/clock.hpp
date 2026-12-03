/*
 * clock.hpp
 * -----------------------------------------------------------------------------
 * System-wide monotonic millisecond clock shared by both bridge processes.
 *
 * GetTickCount64() is identical across processes on the same machine and has a
 * common epoch, so a timestamp taken on the Prototype side can be subtracted
 * from one taken on the GTA side to age state. This is what lets the host carry
 * the newest remote sample forward by its velocity.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

namespace bridge {

std::uint64_t nowMs();

}  // namespace bridge
