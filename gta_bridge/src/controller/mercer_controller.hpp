/*
 * mercer_controller.hpp
 * -----------------------------------------------------------------------------
 * Master controller for Mercer mode.
 *
 * Owns the enable/disable lifecycle (F7), the per-frame application of remote
 * continuous state, and dispatch of discrete gameplay events. It is the single
 * place that decides whether Mercer owns the ped; the sub-controllers never
 * enable themselves.
 *
 * F7 is handled locally (keyboard callback -> atomic -> toggle()) so it works
 * whether or not the external engine is connected.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "protocol.hpp"

#include "camera_controller.hpp"
#include "combat.hpp"
#include "effects.hpp"
#include "movement.hpp"
#include "guest_launcher.hpp"
#include "people_mirror.hpp"
#include "skeleton_lab.hpp"
#include "dissection.hpp"
#include "guns.hpp"
#include "world_feed.hpp"
#include "orientation.hpp"

namespace bridge {

class BridgeClient;

class MercerController {
public:
    explicit MercerController(BridgeClient& client);

    // Flip Mercer mode. Safe to call from the script thread only.
    void toggle();
    bool enabled() const { return enabled_; }
    // Live Prototype state is arriving (cleared by the link watchdog), i.e. there is a Mercer to show.
    bool guestLive() const { return haveRemote_ && remote_.source == source::kPrototype; }

    // Feed a ServerFrame received from the background engine.
    void onServerFrame(const ServerFrame& frame);

    // Run the per-frame update. Call once per ScriptHook tick.
    void tick();

    // True while GTA's camera follows Prototype's own camera (takeover): the outgoing
    // ClientFrame then carries host_follows_guest_camera and no camera override.
    bool hostFollowsCamera() const { return hostFollowsCamera_; }

    // Takeover walls: pops the latest correction (Prototype world position to move Mercer to,
    // horizontally) for the outgoing ClientFrame.
    bool takeWallCorrection(Vec3& protoPos);
    // Removes the into-the-wall part of the forwarded stick while Mercer touches a LS wall.
    void filterMoveAgainstWall(Vec2& move, float cameraYawDeg);
    // World feed: names the current set of Los Santos boxes in the outgoing ClientFrame and
    // attaches the boxes until the guest has reported that revision back.
    void fillWorldFeed(ClientFrame& frame) const;
    // What Los Santos has taken off the controlled ped so far, for ClientFrame.damage_taken.
    float damageTaken() const { return combat_.damageTaken(); }
    // The people mirror: who is near Mercer, for ClientFrame.people.
    void fillPeople(ClientFrame& frame) const;
    // GTA's water under Mercer (GET_WATER_HEIGHT at his feet), for ClientFrame.water_y.
    void fillWater(ClientFrame& frame) const;
    // His respawn (heal_seq) and Prototype's pause menu (menu_seq), for the outgoing ClientFrame.
    void fillLife(ClientFrame& frame) const {
        frame.heal_seq = healSeq_;
        frame.menu_seq = menuSeq_;
        frame.menu_open = menuOpen_;
        frame.gta_paused = gtaPaused_;
    }
    // F5: Prototype's pause menu, opened or closed on the next tick.
    void requestMenu() { menuRequest_ = true; }

private:
    void enter();
    void exit();
    void onReconnect();
    // Takeover (Mercer drives the GTA player): gta_takeover.txt, "0" = off (forward-only).
    bool takeoverWanted();
    // gta_protocam.txt, "0" = keep GTA's camera and feed it into Prototype (the old override).
    bool protoCameraWanted();
    // gta_walls.txt, "0" = Los Santos buildings don't stop Mercer.
    bool wallsWanted();
    // gta_worldfeed.txt: "0" = no Los Santos boxes for the guest, "2" = also outline them in GTA.
    int worldFeedMode();
    void stopTakeover();
    bool hostFollowsCamera_ = false;

    BridgeClient& client_;

    bool enabled_ = false;
    bool wasConnected_ = false;
    bool haveRemote_ = false;
    std::uint64_t lastServerFrameMs_ = 0;  // watchdog: drop remote state when the link goes quiet
    bool autoEnabled_ = false;
    std::uint64_t gameplaySinceMs_ = 0;

    MercerState remote_;
    std::vector<GameEvent> pendingEvents_;

    // Latest Prototype camera (option B) from the ServerFrame; drives GTA's scripted camera.
    float protoCam_[16] = {};
    float protoFov_ = 0.0f;

    MovementController movement_;
    OrientationController orientation_;
    CombatController combat_;
    EffectsController effects_;
    CameraController camera_;
    WorldFeed worldFeed_;
    PeopleMirror people_;
    GuestLauncher launcher_;
    SkeletonLab skeletonLab_;
    Dissection dissection_;
    Guns guns_;
    std::vector<std::int32_t> guestGun_;   // the gun in his hands (ServerFrame.gun)
    std::vector<std::vector<std::int32_t>> guestGunsLying_;   // ServerFrame.guns_lying
    std::vector<std::vector<std::int32_t>> guestCut_;   // the pieces of cut people, their joints (ServerFrame.cut)
    std::vector<people::GuestRow> guestPeople_;   // the newest ServerFrame.people
    std::vector<std::vector<std::int32_t>> guestPosed_;   // the people in his hand, their joints (ServerFrame.posed)
    std::vector<people::TurnRow> guestTurned_;            // how the loose objects held or flung are turned (ServerFrame.turned)
    std::int32_t guestDisguise_ = 0;              // the newest ServerFrame.disguise
    float guestHealth_ = -1.0f;                   // the newest ServerFrame.health (share of his bar, -1 unknown)
    std::int32_t guestPaused_ = -1;               // the newest ServerFrame.proto_paused
    std::uint64_t guestRunningSinceMs_ = 0;       // since when it has said "running" without a break (0 = it has not)
    bool healPending_ = false;                    // respawned: his health counts again once a full-ish bar comes back
    std::uint64_t healPendingMs_ = 0;             // ...or after kHealWaitMs, if the guest never heals him
    void resetDeath();
    // His death (the human, 11-29: "we also need to let mercer die ... just give a wasted screen and respawn"):
    // at the bottom of his health (the guest stops GTA's damage at 1%) with Los Santos still hurting him, GTA
    // kills its ped - GTA's own wasted screen and respawn - and he comes back there with the full bar.
    bool deathTick(std::uint64_t now);
    static constexpr float kDownShare = 0.0125f;  // at the bottom of his bar (the guest's floor is 1%)
    static constexpr float kDownTaken = 25.0f;    // GTA points taken there (a pistol round) = he dies
    static constexpr std::uint64_t kNoDeathGiveUpMs = 10000;   // GTA's ped not dead this long after being killed
    static constexpr std::uint64_t kHealWaitMs = 5000;
    bool dying_ = false;
    bool sawDead_ = false;
    std::uint64_t controlBackMs_ = 0;             // when GTA gave the respawned player control back
    static constexpr std::uint64_t kRespawnSettleMs = 1500;
    std::uint64_t dyingSinceMs_ = 0;
    float atFloorTaken_ = 0.0f, lastTaken_ = 0.0f;
    std::uint64_t healSeq_ = 0;
    // Prototype's pause menu (the human, 11-29: "in case people want accesss to prototype menus add like f5 for the
    // pause menu"): F5 presses Start on Prototype's pad; GTA is paused and keeps none of the controls meanwhile.
    void menuTick(std::uint64_t now);
    bool menuRequest_ = false;
    bool menuOpen_ = false;
    std::uint64_t menuSeq_ = 0;
    std::uint64_t menuOpenedMs_ = 0;
    bool menuSawPaused_ = false;
    bool gtaPaused_ = false;                      // GTA's own pause menu is up (ClientFrame.gta_paused)                  // Prototype's pause flag was set since this F5 (proto_paused 1)
    std::uint64_t exitAfterMenuMs_ = 0;           // F7 with the menu open: its Start goes out first, then the exit
    // GTA's police while he is disguised (policeSearch).
    void policeSearch(std::uint64_t now);
    // A review, 11-29: everything policeSearch did to GTA's police undone (F7 off, his death, the takeover or the
    // guest gone): the search let go, the officers GTA's again, the max wanted level, POLICE_IGNORE_PLAYER and the
    // fake stars back. Nothing while policeSearch has not run since the last one.
    void policeReset(const char* why);
    void searchRelease(const char* why);          // the officers given the search let go (no wanted level back)
    bool policeActive_ = false;                   // policeSearch has run since the last policeReset
    int maxWantedSaved_ = -1;                     // GTA's max wanted level before the disguise set it to 0 (-1 = not set)
    static constexpr std::size_t kMaxEngaged = 64;            // officers policeEngage keeps track of at most
    static constexpr std::uint64_t kSearchBaseMs = 15000;     // how long they search: this, plus
    static constexpr std::uint64_t kSearchPerStarMs = 8000;   // this per star held back
    static constexpr float kSearchReach = 200.0f;             // officers on foot this near his last place search
    static constexpr float kSearchRadius = 40.0f;             // round it
    static constexpr std::size_t kSearchMaxCops = 32;
    static constexpr float kSearchReachCars = 600.0f;         // police cars this near the place drive on to it
    static constexpr float kArriveM = 30.0f;                  // a car this near the place: its officers get out
    static constexpr int kRushedDriving = 1074528293;         // GTA's "rushed" driving style (overtakes, ignores lights)
    static constexpr std::uint64_t kSearchFlashMs = 500;      // the held-back stars blink at this
    static constexpr std::uint64_t kSearchLegMs = 12000;      // a searching officer's next point after this at most
    static constexpr float kSightReach = 80.0f;               // an officer this near with a clear line sees him
    static constexpr std::uint64_t kLoseSightMs = 5000;       // out of every officer's sight this long: they lost him
    void searchTakeCops(std::uint64_t now);
    bool copSeesHim() const;
    void policeEngage(std::uint64_t now);
    static constexpr float kEngageReach = 120.0f;             // officers this near fight him while GTA wants him
    static constexpr std::uint64_t kEngageAgainMs = 8000;     // an officer told to fight is not told again before this
    std::unordered_map<int, std::uint64_t> engageTold_;
    std::vector<int> engaged_;                    // officers policeEngage made fight him (their events blocked)
    // Officers holding fire with his cop body in their line: since when each has had him in sight without shooting,
    // and until when one is made to shoot (TASK_SHOOT_AT_ENTITY).
    std::unordered_map<int, std::uint64_t> holdSince_, shootUntil_;
    static constexpr std::uint64_t kHoldFireMs = 1500;        // in sight this long without a shot: made to shoot
    static constexpr int kShootBurstMs = 4000;                // how long it is made to shoot before fighting again
    void policeDisengage();
    struct SearchCop {
        enum Stage { kOnFoot, kLeaving, kFlying, kDriving };
        int ped = 0;
        int vehicle = 0;
        Stage stage = kOnFoot;
        float goal[3] = {};
        std::uint64_t legMs = 0;
        bool gunner = false;                      // a helicopter's gunner: its gun is put away while it searches
    };
    std::int32_t lastDisguise_ = 0;               // the disguise at the last tick (policeSearch)
    bool seenTransforming_ = false;               // an officer saw him change: the disguise does not fool them yet
    std::uint64_t sightMs_ = 0;                   // when an officer last had him in sight (while seenTransforming_)
    bool policeBlind_ = false;                    // disguised, recognised by no soldier: GTA's police lose him
    int searchWanted_ = 0;                        // GTA's wanted level held back while they search (0 = no search)
    float searchAt_[3] = {};                      // where he was last seen
    std::uint64_t searchUntilMs_ = 0;
    std::uint64_t searchCopsMs_ = 0;
    std::vector<SearchCop> searchCops_;           // officers given the search (kept until it ends)
    std::vector<std::int32_t> guestSkeleton_;   // his joints while he wears a disguise (ServerFrame.skeleton)
    std::uint64_t guestSkeletonMs_ = 0;          // when the last frame with his joints came
    // From the latest ServerFrame: the guest stands in its void world on a plane at this height,
    // and the newest world_rev it has received.
    bool guestVoid_ = false;
    float guestFloorY_ = 0.0f;
    std::uint32_t worldRevSeen_ = 0;

    std::uint64_t lastTickMs_ = 0;
};

}  // namespace bridge
