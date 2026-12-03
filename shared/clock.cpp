#include "clock.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace bridge {

std::uint64_t nowMs() {
    return static_cast<std::uint64_t>(GetTickCount64());
}

}  // namespace bridge
