#include "movement.hpp"

#include "main.h"
#include "natives.h"

#include "log.hpp"
#include "math.hpp"
#include "placement.hpp"
#include "world_query.hpp"

#include <cmath>

namespace bridge {

void MovementController::reset() {
    initialised_ = false;
    lastFrameResynced_ = false;
    resyncCount_ = 0;
    offset_ = {0.0f, 0.0f, 0.0f};
}

void MovementController::reanchor(int ped, const MercerState& state) {
    if (ped == 0 || !ENTITY::DOES_ENTITY_EXIST(ped)) return;
    const Vector3 current = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
    offset_ = horizontal(Vec3{current.x, current.y, current.z} - state.position);
    initialised_ = true;
}

void MovementController::apply(int ped, const MercerState& state,
                               std::uint64_t nowMs, float /*frameDt*/) {
    lastFrameResynced_ = false;
    if (ped == 0 || !ENTITY::DOES_ENTITY_EXIST(ped)) return;

    const Vector3 currentWorld = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
    const Vec3 current = {currentWorld.x, currentWorld.y, currentWorld.z};

    ENTITY::SET_ENTITY_MAX_SPEED(ped, kMaxSpeed);

    if (!initialised_) {
        // First state after enabling/reconnecting: capture the offset and hold
        // position. We deliberately do NOT move the ped to the remote position.
        offset_ = horizontal(current - state.position);
        initialised_ = true;
        BR_LOG_INFO("movement: anchored (offset %.1f, %.1f)", offset_.x, offset_.y);
        return;
    }

    // Carry the newest sample forward, then apply the host<->remote offset.
    const float age = clampf(static_cast<float>(nowMs - state.sample_ms) * 0.001f,
                             0.0f, kMaxCarry);
    const Vec3 desired = state.position + offset_ + state.velocity * age;
    const Vec3 error = desired - current;
    const float horizontalError = length2(error);

    if (horizontalError > kReanchorDistance) {
        // Genuine desync, not normal motion: re-anchor to where the ped is
        // rather than dragging it. Logged separately from locomotion.
        offset_ = horizontal(current - state.position);
        lastFrameResynced_ = true;
        ++resyncCount_;
        BR_LOG_WARN("movement: re-anchored (error %.2fm, count %d)", horizontalError, resyncCount_);
        return;
    }

    // Velocity command = remote velocity + a bounded correction toward the
    // carried-forward target. Horizontal only; vertical stays with GTA physics.
    const Vec3 correction = horizontal(error) * kCorrectionRate;
    Vec3 command = state.velocity + correction;
    const float speed = length2(command);
    if (speed > kMaxSpeed) command = command * (kMaxSpeed / speed);

    const float verticalVelocity = ENTITY::GET_ENTITY_VELOCITY(ped).z;
    ENTITY::SET_ENTITY_VELOCITY(ped, command.x, command.y, verticalVelocity);
}

namespace {

// First map hit (flag 1 = GTA's world geometry) along `from`->`to` at the given heights.
RayHit wallHit(const Vec3& from, const Vec3& to, int ped, const float heights[2]) {
    RayHit best;
    float bestD = 1e9f;
    for (int i = 0; i < 2; ++i) {
        const Vec3 a{from.x, from.y, from.z + heights[i]};
        const Vec3 b{to.x, to.y, to.z + heights[i]};
        const RayHit h = castRay(a, b, ped, 1);
        if (!h.hit) continue;
        const float d = length2(h.position - a);
        if (d < bestD) { bestD = d; best = h; }
    }
    return best;
}

}  // namespace

void MovementController::filterMoveAgainstWall(Vec2& move, float cameraYawDeg,
                                               std::uint64_t nowMs) const {
    if (!following_ || !havePlaced_ || lastWallMs_ == 0 || nowMs - lastWallMs_ > kWallForgetMs) {
        return;
    }
    // Touching = within a body radius (+ slack) of the last wall's plane.
    const float gap = (placed_.x - lastWallPoint_.x) * lastWallNormal_.x +
                      (placed_.y - lastWallPoint_.y) * lastWallNormal_.y;
    if (gap > kWallRadius + kWallContactSlack) return;
    // Stick -> world (GTA, horizontal): camera forward F = (-sin yaw, cos yaw), right = F x Z.
    const float yaw = cameraYawDeg * kDeg2Rad;
    const float fx = -std::sin(yaw), fy = std::cos(yaw);
    const float rx = fy, ry = -fx;
    float wx = rx * move.x + fx * move.y;
    float wy = ry * move.x + fy * move.y;
    const float d = wx * lastWallNormal_.x + wy * lastWallNormal_.y;  // < 0 = into the wall
    if (d >= 0.0f) return;
    wx -= lastWallNormal_.x * d;
    wy -= lastWallNormal_.y * d;
    move.x = wx * rx + wy * ry;
    move.y = wx * fx + wy * fy;
}

bool MovementController::takeWallCorrection(Vec3& protoPos) {
    if (!wallPending_) return false;
    wallPending_ = false;
    protoPos = wallProto_;
    return true;
}

void MovementController::follow(int ped, const MercerState& state, std::uint64_t nowMs,
                                float frameDt, bool walls, bool feed, float feedFloorY,
                                bool feedGroundKnown, float feedGroundZ) {
    if (ped == 0 || !ENTITY::DOES_ENTITY_EXIST(ped)) return;
    if (!placement::anchoredReady()) return;  // anchor solves on the next placement update

    if (following_ && ped != followedPed_) {
        following_ = false;  // player ped replaced (death/respawn): set up the new one
        BR_LOG_INFO("[follow] player ped changed (%d -> %d)", followedPed_, ped);
        // A review, 11-29: the old one (a character switch leaves it in the street) is not left frozen without ragdoll.
        if (followedPed_ != 0 && ENTITY::DOES_ENTITY_EXIST(followedPed_)) {
            ENTITY::FREEZE_ENTITY_POSITION(followedPed_, FALSE);
            PED::SET_PED_CAN_RAGDOLL(followedPed_, TRUE);
        }
    }
    if (!following_) {
        followedPed_ = ped;
        havePlaced_ = false;  // no wall check against a stale spot
        wallPending_ = false;
        haveLastProto_ = false;
        recoverUntilMs_ = nowMs + kRecoverWindowMs;
        noGroundSinceMs_ = 0;
        following_ = true;
        unsettledMs_ = nowMs;
        // Ped root height above its ground (GTA ped coords are ~1 m above the feet).
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
        float gz = 0.0f;
        pedHeight_ = 1.0f;
        if (GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(p.x, p.y, p.z + 1.0f, &gz, FALSE)) {
            // GTA's people stand with their root about 1 m over their feet. A ped still settling (just placed by a
            // respawn) measured 1.30 and he floated 0.3 m over the ground from then on (seen 11-29: "he is floating
            // slightly above the ground"); a measure far from that is not taken.
            const float measured = p.z - gz;
            pedHeight_ = measured >= 0.9f && measured <= 1.1f ? measured : 1.0f;
        }
        ENTITY::FREEZE_ENTITY_POSITION(ped, TRUE);
        PED::SET_PED_CAN_RAGDOLL(ped, FALSE);
        BR_LOG_INFO("[follow] start: ped root %.2f m above ground", pedHeight_);
    }

    // A big jump in Prototype (spawn, level load, respawn, debug teleport) would fling the GTA
    // ped across the map; re-anchor instead so Mercer carries on from where the ped stands.
    if (haveLastProto_) {
        const Vec3 d = state.position - lastProto_;
        if (std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) > kJumpReanchor) {
            BR_LOG_WARN("[follow] Prototype position jumped %.0f m - re-anchoring",
                        std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));
            lastProto_ = state.position;
            havePlaced_ = false;
            recoverUntilMs_ = nowMs + kRecoverWindowMs;
            placement::reanchor();
            return;
        }
    }
    lastProto_ = state.position;
    haveLastProto_ = true;

    // Carry the newest sample forward (latency), in Prototype space, then map into GTA.
    const float age = clampf(static_cast<float>(nowMs - state.sample_ms) * 0.001f,
                             0.0f, kMaxCarry);
    const Vec3 carried = state.position + state.velocity * age;
    const float proto[3] = {carried.x, carried.y, carried.z};
    float g[3];
    if (!placement::protoToGta(proto, g)) return;

    // Settled = Prototype's vertical speed (Y-up) has stayed low for a moment.
    if (std::fabs(state.velocity.y) > kSettleSpeed) unsettledMs_ = nowMs;
    const bool settled = nowMs - unsettledMs_ >= kSettleMs;
    // Prototype's street level (Manhattan's streets are essentially flat): the lowest height
    // Mercer has settled at. Only on the street does his GTA height follow Los Santos' ground;
    // above it (climbing, wall-running, a Manhattan roof) his real height is kept, instead of
    // being pulled back down to the LS street ("glued to the ground").
    if (settled && (!haveStreetY_ || state.position.y < streetY_)) {
        streetY_ = state.position.y;
        haveStreetY_ = true;
    }
    const bool onStreet = feed ? state.position.y <= feedFloorY + kFeedStreetBand
                               : haveStreetY_ && state.position.y <= streetY_ + kStreetBand;

    // Los Santos walls: GTA's buildings aren't in Prototype's physics, so check the move
    // against GTA's map here and hold Mercer off the wall (sliding along it), then send the
    // corrected spot back so Prototype puts him there too.
    if (walls && havePlaced_) {
        const Vec3 want{g[0], g[1], g[2]};
        Vec3 move = want - placed_;
        move.z = 0.0f;
        const float dist = length2(move);
        if (dist > 0.01f) {
            const float heights[2] = {kChestHeight, kKneeHeight};
            const Vec3 dir = move * (1.0f / dist);
            const Vec3 probeTo = want + dir * kWallRadius;
            const RayHit hit = wallHit(placed_, Vec3{probeTo.x, probeTo.y, want.z}, ped, heights);
            if (hit.hit) {
                Vec3 n{hit.normal.x, hit.normal.y, 0.0f};
                const float nl = length2(n);
                n = (nl > 1e-3f) ? n * (1.0f / nl) : dir * -1.0f;
                // Stop a body radius off the wall, then try sliding the rest along it.
                Vec3 stop{hit.position.x + n.x * kWallRadius, hit.position.y + n.y * kWallRadius,
                          want.z};
                Vec3 rest = want - stop;
                rest.z = 0.0f;
                const float into = rest.x * n.x + rest.y * n.y;
                const Vec3 slide{stop.x + rest.x - n.x * into, stop.y + rest.y - n.y * into,
                                 want.z};
                const RayHit slideHit = wallHit(stop, slide, ped, heights);
                const Vec3 c = slideHit.hit ? stop : slide;
                lastWallPoint_ = hit.position;
                lastWallNormal_ = n;
                lastWallMs_ = nowMs;
                g[0] = c.x;
                g[1] = c.y;
                const float moved = length2(Vec3{want.x - c.x, want.y - c.y, 0.0f});
                if (moved > kMinCorrection) {
                    float proto[3];
                    if (placement::gtaToProto(g, proto)) {
                        wallProto_ = Vec3{proto[0], proto[1], proto[2]};
                        wallPending_ = true;
                    }
                }
                static std::uint64_t lastWallLog = 0;
                if (nowMs - lastWallLog >= 500) {
                    lastWallLog = nowMs;
                    BR_LOG_INFO("[walls] blocked: want=(%.1f,%.1f) -> (%.1f,%.1f) normal=(%.2f,%.2f) "
                                "corr=%.2fm%s", want.x, want.y, c.x, c.y, n.x, n.y, moved,
                                slideHit.hit ? "" : " (slid)");
                }
            }
        }
    }
    float gz = 0.0f;
    bool haveGround = false;
    if (feed) {
        // On the guest's ground the anchor follows GTA's ground, eased and speed-limited so
        // neither Mercer nor the camera snaps. Which ground: GTA's own probe, when it finds some
        // close to his feet (exact, and right on terraces and steps the feed's grid is too coarse
        // for). Beyond that reach the probe is not trusted: it sees through some
        // interior floors and, from under the terrain, finds whatever lies deeper (that once
        // pulled the anchor 30 m down). Under a roof the grid knows nothing: he stays level.
        // A difference beyond kFeedFollowMax downwards is a ledge: the feed drops the guest's
        // ground and he falls. Upwards it means he is buried (no box was there yet): he comes up.
        haveGround = feedGroundKnown;
        gz = feedGroundZ;
        if (haveGround && onStreet) {
            // One source at a time, or the anchor flips between two heights frame by frame: GTA's
            // probe does all the fine following; the grid only says "he is buried" (its ground is
            // well above him and GTA has no floor at his feet), and then he comes up.
            float nz = 0.0f, gap = 0.0f;
            if (GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(g[0], g[1], g[2] + 0.6f, &nz, FALSE) != 0 &&
                std::fabs(nz - (g[2] - pedHeight_)) <= kFeedNativeBand) {
                gz = nz;
                gap = gz + pedHeight_ - g[2];
                // Downwards only while his feet are on the plane - not by his vertical speed: at
                // a sprint Prototype reports enough of it to count as "not settled", and then a
                // road going downhill left him running level in the air until the feed dropped
                // the ground and he fell, again and again (seen in the real game; the human:
                // "running down sloped roads hell keep running straight for a moment then
                // fall repeatedly"). A jump takes his feet off the plane at once.
                const bool onPlane = state.position.y <= feedFloorY + kFeedPlaneBand;
                if (gap < 0.0f && !settled && !onPlane) gap = 0.0f;
            } else if (settled && gz + pedHeight_ - g[2] > kFeedNativeBand) {
                // Where GTA's probe is no longer trusted the grid's "buried" begins: with a gap
                // between the two (1.0 / 1.2 m) he stayed 1.14 m in a raised lawn (seen downtown).
                gap = gz + pedHeight_ - g[2];
            }
            const float limit = kFeedGroundRate * frameDt;
            const float step = clampf(gap * clampf(kFeedGroundEase * frameDt, 0.0f, 1.0f), -limit, limit);
            placement::setVerticalOffset(placement::verticalOffset() + step);
            g[2] += step;
        }
    } else {
        haveGround = GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(g[0], g[1], g[2] + 2.0f, &gz, FALSE) != 0;
        if (haveGround) noGroundSinceMs_ = 0;
        else if (noGroundSinceMs_ == 0) noGroundSinceMs_ = nowMs;
        // Underground recovery: look again from well above, but only right after (re)anchoring
        // (when a bad anchor can put the mapped point under the terrain) or after a long spell
        // with no ground. As a routine fallback it found ROOFS whenever the probe started inside
        // a building's footprint and lifted Mercer onto them.
        const bool recover = nowMs < recoverUntilMs_ ||
                             (noGroundSinceMs_ != 0 && nowMs - noGroundSinceMs_ > kRecoverAfterMs);
        if (!haveGround && recover) {
            haveGround = GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(g[0], g[1], g[2] + kRecoverProbe, &gz,
                                                             FALSE) != 0;
            if (haveGround) noGroundSinceMs_ = 0;
        }
        if (haveGround) {
            const float target = gz + pedHeight_;
            if (settled && onStreet) {
                // Ease the anchor's vertical offset so Mercer stands on GTA's ground.
                const float step = (target - g[2]) * clampf(kGroundEase * frameDt, 0.0f, 1.0f);
                placement::setVerticalOffset(placement::verticalOffset() + step);
                g[2] += step;
            }
            if (g[2] < target) {
                // Never below GTA's ground. Lift the anchor, not just the ped, so the follow
                // camera and the composited Mercer come up with him.
                placement::setVerticalOffset(placement::verticalOffset() + (target - g[2]));
                g[2] = target;
            }
        }
    }

    placed_ = Vec3{g[0], g[1], g[2]};
    havePlaced_ = true;

    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ped, g[0], g[1], g[2], FALSE, FALSE, FALSE);
    ENTITY::SET_ENTITY_HEADING(ped, placement::protoHeadingToGta(state.heading));

    static std::uint64_t lastLog = 0;
    if (nowMs - lastLog >= 1000) {
        lastLog = nowMs;
        BR_LOG_INFO("[follow] proto=(%.1f,%.1f,%.1f) -> gta=(%.1f,%.1f,%.1f) ground=%s%.1f "
                    "vOff=%.2f settled=%d street=%.2f onStreet=%d",
                    state.position.x, state.position.y, state.position.z, g[0], g[1], g[2],
                    haveGround ? "" : "?", gz, placement::verticalOffset(), settled ? 1 : 0,
                    streetY_, onStreet ? 1 : 0);
    }
}

void MovementController::release(int ped) {
    if (!following_) return;
    following_ = false;
    if (ped != 0 && ENTITY::DOES_ENTITY_EXIST(ped)) {
        ENTITY::FREEZE_ENTITY_POSITION(ped, FALSE);
        PED::SET_PED_CAN_RAGDOLL(ped, TRUE);
    }
    // A review, 11-29: the ped followed, when the player's is another one by now.
    if (followedPed_ != 0 && followedPed_ != ped && ENTITY::DOES_ENTITY_EXIST(followedPed_)) {
        ENTITY::FREEZE_ENTITY_POSITION(followedPed_, FALSE);
        PED::SET_PED_CAN_RAGDOLL(followedPed_, TRUE);
    }
    BR_LOG_INFO("[follow] released ped");
}

}  // namespace bridge
