#include "world_query.hpp"

#include <cmath>

#include "main.h"
#include "natives.h"

namespace bridge {

bool groundZBelow(float x, float y, float z, float& outGroundZ) {
    float ground = 0.0f;
    if (!GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(x, y, z, &ground, FALSE)) {
        return false;  // collision not streamed in yet
    }
    // The native can succeed with 0 when there is nothing solid below.
    if (ground == 0.0f && z > 2.0f) return false;
    outGroundZ = ground;
    return true;
}

RayHit castRay(const Vec3& from, const Vec3& to, int ignoreEntity, int flags, int options) {
    const int handle = WORLDPROBE::_CAST_RAY_POINT_TO_POINT(
        from.x, from.y, from.z, to.x, to.y, to.z, flags, ignoreEntity, options);

    BOOL hit = FALSE;
    Vector3 end{};
    Vector3 normal{};
    Entity entity = 0;
    WORLDPROBE::_GET_RAYCAST_RESULT(handle, &hit, &end, &normal, &entity);

    RayHit result;
    if (hit) {
        result.hit = true;
        result.position = {end.x, end.y, end.z};
        result.normal = {normal.x, normal.y, normal.z};
        result.entity = entity;
    }
    return result;
}

}  // namespace bridge
