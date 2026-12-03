/*
 * world_query.hpp
 * -----------------------------------------------------------------------------
 * GTA-world queries. The remote simulation has no knowledge of GTA's collision,
 * so every question about the world (where is the ground, is there a wall) is
 * answered here from GTA's own data. A failed ground probe is reported as
 * "unavailable" rather than as ground-at-zero, because collision may simply not
 * be streamed in yet.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include "protocol.hpp"

namespace bridge {

struct RayHit {
    bool hit = false;
    Vec3 position;
    Vec3 normal;
    int entity = 0;
};

// Ground height under (x, y), probing from z. Returns false when it cannot be
// determined (collision not streamed, over water, etc.).
bool groundZBelow(float x, float y, float z, float& outGroundZ);

// Synchronous ray cast between two world points. flags select what is hit (-1
// for everything). ignoreEntity is skipped. options: 1 = pass through glass,
// 2 = pass through see-through collision (chain-link, railings, grates),
// 4 = pass through no-collision materials; 7 = all three (GTA's default).
constexpr int kRayIgnoreAll = 7;
constexpr int kRayHitSeeThrough = 4;  // stops on glass and on see-through collision
RayHit castRay(const Vec3& from, const Vec3& to, int ignoreEntity, int flags,
               int options = kRayIgnoreAll);

}  // namespace bridge
