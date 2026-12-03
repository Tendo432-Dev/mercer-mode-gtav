/*
 * movement.hpp
 * -----------------------------------------------------------------------------
 * Turns the remote continuous state into ped motion WITHOUT teleporting.
 *
 * The remote simulation publishes an absolute position, but its origin/seed is
 * irrelevant to the host. On first use (and after any large divergence) the
 * controller captures the offset between the host ped and the remote position;
 * from then on only *relative* remote motion drives the ped. That way a wrong or
 * stale remote seed can never yank the ped across the map.
 *
 * Motion is expressed as a velocity command plus a bounded positional
 * correction, and vertical motion is left to GTA's physics/ground.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

#include "protocol.hpp"

namespace bridge {

class MovementController {
public:
    void reset();

    // Applies the remote state to the ped for this frame.
    void apply(int ped, const MercerState& state, std::uint64_t nowMs, float frameDt);

    // Re-captures the host<->remote offset (call after an explicit teleport).
    void reanchor(int ped, const MercerState& state);

    // Takeover: drive the (hidden) GTA ped to Mercer's real position, mapped through the
    // anchored T_align (placement::setAnchored). Kinematic: the ped is frozen and placed
    // every frame, because Mercer moves on Prototype's geometry and GTA's world isn't solid
    // for him yet. While Mercer is settled on the ground the anchor's vertical offset eases
    // toward GTA's ground under him, so he walks on Los Santos terrain; it is held while he
    // is airborne. A floor clamp keeps him above GTA's ground.
    // `walls`: hold Mercer at Los Santos walls (rays against GTA's map from where the ped
    // stands toward the new position). A correction is queued for Prototype (in Prototype
    // world space), collected with takeWallCorrection().
    // `feed`: the guest stands on flat ground at feedFloorY (Prototype y) and Los Santos
    // reaches it as boxes (world_feed). Then only that ground counts as the street: on a box
    // Mercer's height is the box's, and the anchor must not move (the boxes move with it, so
    // that would feed back). On the ground the anchor follows GTA's ground: feedGroundZ is
    // the feed's own measured height under Mercer (feedGroundKnown false = unknown or under a
    // roof: the anchor holds).
    void follow(int ped, const MercerState& state, std::uint64_t nowMs, float frameDt,
                bool walls, bool feed, float feedFloorY, bool feedGroundKnown,
                float feedGroundZ);
    // Pops the latest wall correction (Prototype world position to move Mercer to).
    bool takeWallCorrection(Vec3& protoPos);
    // While Mercer touches a Los Santos wall, removes the into-the-wall part of the forwarded
    // stick (camera-relative, +x right / +y forward) so Prototype doesn't keep walking him into
    // a wall it doesn't have (the corrections then made him bounce). The along-the-wall part
    // is kept, so he slides.
    void filterMoveAgainstWall(Vec2& move, float cameraYawDeg, std::uint64_t nowMs) const;
    // Ends takeover: unfreezes the ped where it stands and restores its physics.
    void release(int ped);
    bool following() const { return following_; }
    // GTA ped root above its ground (m), measured when follow starts.
    float pedHeight() const { return pedHeight_; }

    int resyncCount() const { return resyncCount_; }
    bool lastFrameResynced() const { return lastFrameResynced_; }

private:
    // follow(): Mercer counts as settled on the ground once his vertical speed has stayed
    // below this (m/s) for kSettleMs; the ground eases in at kGroundEase (1/s).
    static constexpr float kSettleSpeed = 0.6f;
    static constexpr std::uint64_t kSettleMs = 250;
    static constexpr float kGroundEase = 6.0f;

    // Walls: body radius kept off a wall (m), ray heights relative to the ped root (m), and
    // the smallest correction worth sending to Prototype (m).
    static constexpr float kWallRadius = 0.35f;
    static constexpr float kChestHeight = 0.4f;
    static constexpr float kKneeHeight = -0.4f;
    static constexpr float kMinCorrection = 0.05f;

    // A Prototype position jump bigger than this (m) between samples re-anchors.
    static constexpr float kJumpReanchor = 30.0f;
    // Fallback ground probe height above the mapped position (m), for recovering when the
    // mapped position is already under the terrain.
    static constexpr float kRecoverProbe = 100.0f;
    // ...used only this long after (re)anchoring, or after this long with no ground found.
    static constexpr std::uint64_t kRecoverWindowMs = 4000;
    static constexpr std::uint64_t kRecoverAfterMs = 2000;
    // Height above Prototype's street level (m) still treated as "on the street".
    static constexpr float kStreetBand = 1.5f;
    // With the world feed: Mercer's origin above the guest's ground plane while he stands on
    // it (he reports 1.0 - 1.1), plus slack.
    static constexpr float kFeedStreetBand = 1.45f;
    // With the world feed, on the guest's ground: the anchor closes the gap to the measured
    // ground at kFeedGroundEase (1/s), never faster than kFeedGroundRate (m/s), and leaves
    // differences above kFeedFollowMax (m) to the feed (a ledge, not a slope).
    static constexpr float kFeedGroundEase = 20.0f;
    // His origin this far above the plane or less = his feet are on it (he reports 1.0 - 1.1).
    static constexpr float kFeedPlaneBand = 1.25f;
    static constexpr float kFeedGroundRate = 5.0f;
    static constexpr float kFeedFollowMax = 1.2f;
    // GTA's ground probe is believed when it finds ground within this of his feet (m).
    static constexpr float kFeedNativeBand = 1.0f;
    bool haveStreetY_ = false;
    float streetY_ = 0.0f;
    std::uint64_t recoverUntilMs_ = 0;
    std::uint64_t noGroundSinceMs_ = 0;

    bool following_ = false;
    int followedPed_ = 0;
    bool haveLastProto_ = false;
    Vec3 lastProto_;
    bool havePlaced_ = false;
    Vec3 placed_;                  // where the ped was put last frame (GTA world)
    bool wallPending_ = false;
    Vec3 wallProto_;               // pending correction, Prototype world
    // Last wall touched: a point on it and its outward normal (GTA world, horizontal). The stick
    // filter applies while the ped is within kWallRadius + kWallContactSlack of that wall plane
    // (by distance, not time: once filtered he stops hitting the wall, so blocks stop firing).
    static constexpr float kWallContactSlack = 0.3f;
    static constexpr std::uint64_t kWallForgetMs = 5000;
    Vec3 lastWallPoint_;
    Vec3 lastWallNormal_;
    std::uint64_t lastWallMs_ = 0;
    float pedHeight_ = 1.0f;       // ped root above its ground, measured when follow starts
    std::uint64_t unsettledMs_ = 0;  // last time Mercer's vertical speed was high

    // If the offset-relative error grows past this, re-anchor instead of
    // dragging the ped (a genuine desync, not normal motion).
    static constexpr float kReanchorDistance = 6.0f;
    // Position error is removed at this rate (1/s) via velocity.
    static constexpr float kCorrectionRate = 6.0f;
    // Ceiling on the commanded speed (m/s). Also set on the entity.
    static constexpr float kMaxSpeed = 30.0f;
    // Largest state age we will integrate (s), so a stalled network can't fling.
    static constexpr float kMaxCarry = 0.10f;

    bool initialised_ = false;
    bool lastFrameResynced_ = false;
    int resyncCount_ = 0;
    Vec3 offset_;  // host position - remote position (horizontal)
};

}  // namespace bridge
