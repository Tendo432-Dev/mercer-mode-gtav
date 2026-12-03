#pragma once
// GTA's picture aspect (width / height), for the projection Prototype renders Mercer with.
//
// Not GET_SCREEN_RESOLUTION: it always says 1280x720 (seen 2026-10, MODLOG: screen 1280x720, active
// 2560x1440), so every monitor came out 16:9 and on a 16:10, 21:9 or 32:9 screen Mercer would be drawn
// with the wrong projection. _GET_SCREEN_ASPECT_RATIO(FALSE) is the aspect GTA renders with (it follows
// GTA's own Aspect Ratio setting); the active resolution is the fallback.

#include "natives.h"

namespace bridge::gta {

inline float screenAspect() {
    const float a = GRAPHICS::_GET_SCREEN_ASPECT_RATIO(FALSE);
    if (a > 0.5f && a < 8.0f) return a;
    int w = 0, h = 0;
    GRAPHICS::_GET_SCREEN_ACTIVE_RESOLUTION(&w, &h);
    if (w > 0 && h > 0) return static_cast<float>(w) / static_cast<float>(h);
    return 16.0f / 9.0f;
}

}  // namespace bridge::gta
