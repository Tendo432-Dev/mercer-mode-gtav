/*
 * people_mirror.hpp
 * -----------------------------------------------------------------------------
 * The host's half of the people mirror (docs/CONTRACT.md, "People").
 *
 * Mercer's grab, carry, throw, consume, targeting and blows are Prototype's own, and they act
 * on Prototype objects. So the people of Los Santos near him are listed for the guest every
 * tick (who, where, facing which way), the guest keeps a stand-in for each, and what Prototype
 * does to a stand-in comes back as one row per stand-in and is done to the person here:
 *
 *   held      the person is put where the stand-in is, every tick (in his grip);
 *   flung     the person is a ragdoll made to follow the stand-in's flight;
 *   consumed  the person is gone;
 *   dead      the person is killed.
 *
 * A person the guest has a stand-in for is "mirrored": nothing on this side decides what
 * Mercer's blows do to them any more.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

#include "protocol.hpp"

namespace bridge {

class EffectsController;

class PeopleMirror {
public:
    // A new link: whoever is held is let go, nobody is mirrored.
    void reset();

    // Every tick. `following` = Mercer drives the ped `self`; without it the mirror is off and
    // whoever is held is let go. `guest` = the newest ServerFrame.people.
    void update(int self, bool following, const std::vector<people::GuestRow>& guest, EffectsController* fx,
                std::uint64_t nowMs);
    // ServerFrame.posed: the joints of the people in his hand ({id, joints...} each), and what poses
    // a ped by such joints (SkeletonLab::poseFromGuest). Set before update; a held person with
    // joints is posed by them, one without plays GTA's stand-in clips.
    using Poser = std::function<bool(int ped, const std::vector<std::int32_t>& joints, std::uint64_t nowMs)>;
    void setPosed(const std::vector<std::vector<std::int32_t>>* posed, Poser poser) {
        posed_ = posed;
        poser_ = std::move(poser);
    }
    // ServerFrame.turned: how the loose objects held or flung are turned. Set before update.
    void setTurned(const std::vector<people::TurnRow>* turned) { turned_ = turned; }
    // Peds that are not people of their own (the halves drawn for a cut person): never listed.
    void ignorePeds(const std::vector<int>& peds) { ignoredPeds_ = peds; }
    // Objects that are not Los Santos' own (GTA's gun models drawn for him): never listed.
    void ignoreObjectsOwn(const std::vector<int>& objects) { ignoredObjects_ = objects; }

    // For the outgoing ClientFrame.
    bool on() const { return on_; }
    const std::vector<people::HostRow>& rows() const { return rows_; }

    // The guest has a stand-in for this ped right now.
    bool mirrored(int ped, std::uint64_t nowMs) const;
    // The person in his hand right now, 0 for none.
    int heldPed() const;
    // A person listed for the guest (ClientFrame.people) within the last kListedLatelyMs, by any mirror of this
    // process (a review, 11-29: the guest's cut rows name people by these ids; one it was never given, or one
    // from before a GTA restart, is nobody dissection may hide or delete).
    static bool listedLately(int ped, std::uint64_t nowMs);
    static constexpr std::uint64_t kListedLatelyMs = 10000;
    // One of the officers fighting him for Prototype's soldier has hit his ped: Prototype's
    // soldier does the damage, so GTA's is not his.
    bool hurtByHostile(int self) const;
    // How far the nearest mirrored person is from the controlled ped (metres; large if none).
    float nearest() const { return nearest_; }
    // The cars the guest has stand-ins for: their collision in Prototype is the stand-in's own,
    // and his grab on them is Prototype's.
    const std::vector<int>& cars() const { return cars_; }
    // The loose objects listed for the guest (a prop stand-in each): no fence post for them.
    const std::vector<int>& props() const { return props_; }

    // His disguise. `disguise` = ServerFrame.disguise (0 = himself, else the id of the person whose
    // consume filled it). The person he consumed last is kept, out of sight; while he wears their
    // disguise they are drawn where he is, moved by GTA's own walk, run and fall, and the guest
    // leaves his body out of its picture (bodyShown -> ClientFrame.hide_body). `speed` and `climb`
    // = how fast he goes along the ground and upwards (m/s).
    void disguiseTick(int self, std::int32_t disguise, float speed, float climb, std::uint64_t nowMs);
    bool bodyShown() const { return bodyShown_; }
    // The ped drawn for him while he wears his disguise, 0 for none.
    int bodyPed() const { return bodyShown_ ? body_ : 0; }
    // The person kept as the body of his disguise, shown or not (0 = none).
    int keptBody() const { return body_; }
    bool isHeldOrFlung(int ped) const {
        const auto it = entries_.find(ped);
        return it != entries_.end() && (it->second.state == people::kHeld || it->second.state == people::kFlung);
    }
    bool isHostile(int ped) const {
        const auto it = entries_.find(ped);
        return it != entries_.end() && it->second.hostile;
    }
    // Some Prototype soldier has him as its target in earnest (its hostile flag): he is recognised.
    bool anyHostile() const {
        for (const auto& one : entries_)
            if (one.second.hostile) return true;
        return false;
    }

private:
    static constexpr int kTurnHistory = 8;
    struct Entry {
        std::int32_t state = people::kFree;
        bool dead = false;       // we have killed them on Prototype's word
        bool ours = false;       // taken as a mission entity (held or flung)
        bool car = false;
        bool prop = false;       // a loose object (a bin, a bench): Prototype's prop stands in for it
        float base[3] = {0.0f, 0.0f, 0.0f};   // a loose object: the middle of its base, in its own model's space
        bool wreck = false;      // a car Prototype has wrecked; it blows up here when it comes down
        float peak = 0.0f;       // a thrown car: the fastest the stand-in has been since it left his hands (m/s)
        float gtaPeak = 0.0f;    // a thrown object: the fastest GTA's own has gone while it is launched (m/s)
        bool follows = false;    // ...GTA holds it fixed: it goes where the stand-in goes until it rests
        float turn[9] = {};      // a loose object: the stand-in's turn as GTA axes (x, y, z columns), last new one
        std::uint64_t turnMs = 0;   // ...when it came (0 = none yet)
        float spin[3] = {0.0f, 0.0f, 0.0f};   // ...and how fast it turns (GTA world, rad/s)
        // ...the last turns and when they came: the spin is taken over ~80 ms of them (two turns
        // in a row gave 1.2 - 7.7 rad/s for one steady throw)
        float pastTurn[kTurnHistory][9] = {};
        std::uint64_t pastTurnMs[kTurnHistory] = {};
        int pastTurnNext = 0;
        bool turnSaid = false;
        std::uint64_t flightSaidMs = 0;   // ...its turn in flight, last logged
        std::uint64_t spinSetMs = 0;      // ...when it was last given the stand-in's spin (the launch)
        float home[3] = {0.0f, 0.0f, 0.0f};   // ...where it stood when he took it (GTA)
        std::uint64_t wreckMs = 0;
        bool thrown = false;     // flung out of his hand (not knocked away by a blow)
        std::uint64_t poseMs = 0;   // a held person: when the struggling clip was last asked for
        const char* poseClip = nullptr;   // a held person: the clip they play (hanging, kneeling, lying)
        bool posedByGuest = false;        // a held person: posed by Prototype's joints last tick
        float way[2] = {0.0f, 0.0f};          // a thrown person: the way they were thrown (GTA x, y)
        float fly[3] = {0.0f, 0.0f, 0.0f};    // ...and the stand-in's velocity since it left his hand (GTA, m/s)
        float flyFrom[3] = {0.0f, 0.0f, 0.0f};
        std::uint64_t flyFromMs = 0;
        float flySet[3] = {0.0f, 0.0f, 0.0f}; // ...what GTA's body was given last tick
        bool flyMeasured = false;             // ...sent at that, not the bridge's number
        bool flyDone = false;                 // ...it hit something here or came down there: GTA's
        std::uint64_t quietUntilMs = 0;       // not listed for the guest before this (just thrown)
        std::uint64_t listedMs = 0;   // when we last listed them for the guest
        std::uint64_t guestMs = 0;    // when the guest last had a row for them
        std::uint64_t stateMs = 0;
        std::uint64_t steerMs = 0;          // the held car steered last (gta_heldcar 3)
        bool hostile = false;     // Prototype's soldier is hostile to him: our officer fights his ped
    };

    void gather(int self, std::uint64_t nowMs);
    void apply(int self, const people::GuestRow& row, Entry& entry, EffectsController* fx, std::uint64_t nowMs);
    void applyCar(const people::GuestRow& row, Entry& entry, std::uint64_t nowMs);
    void applyProp(int self, const people::GuestRow& row, Entry& entry, std::uint64_t nowMs);
    void letGo(int ped, Entry& entry, const char* why);
    void keepBody(int ped);

    static constexpr float kRange = 25.0f;                 // m around him
    static constexpr std::uint64_t kGuestSilentMs = 500;   // no row this long = the guest no longer has them
    static constexpr float kFollowMaxSpeed = 60.0f;        // m/s
    static constexpr float kCarRange = 10.0f;              // m: cars this near him get a stand-in
    static constexpr float kHeliRange = 150.0f;            // m: helicopters this near him get one (lock-on)
    static constexpr float kPropRange = 8.0f;              // m: loose objects this near him get a stand-in
    // One already listed stays listed until this much beyond its range (gta_standin_quiet.txt), so
    // a stand-in at the edge is not removed and made again tick after tick.
    static constexpr float kListHysteresis = 2.0f;         // m
    static constexpr std::uint64_t kListedRecentMs = 1000; // "already listed": listed this recently
    static constexpr float kPropMin = 0.6f;                // m: ...this big across at least (smaller: vases, bottles)
    static constexpr float kPropMax = 4.5f;                // m: ...and at most (bigger: lamp posts, signal masts)
    static constexpr std::uint64_t kCarLaunchMs = 350;     // a thrown car is given the stand-in's velocity this long
    static constexpr std::uint64_t kWreckLateMs = 4000;    // a wreck still not down after this blows up anyway
    static constexpr float kWreckClearM = 8.0f;            // a thrown car blows up no nearer than this to where it left his hands...
    static constexpr std::uint64_t kWreckClearMs = 1500;   // ...unless it has had this long (thrown at a wall next to him)
    static constexpr float kNeckAboveHips = 0.58f;         // m: a held person's origin is this far below his hand
    static constexpr float kHipsAboveGround = 1.0f;        // m: a ped's origin over the ground it stands, kneels or lies on
    static constexpr float kHangsFrom = 1.0f;              // m: his hand this high over the ground or more = the body hangs (seen: 1.2 to 1.7 as he carries one)
    static constexpr float kKneelsFrom = 0.6f;             // m: lower than that and above this = it kneels; below = it lies
    static constexpr std::uint64_t kQuietMs = 5000;        // what he threw is not listed again for this long
    // A thrown person: GTA's ragdoll is given the velocity of the stand-in's own flight (Prototype's
    // throw; a whole body flies: ~30 m/s along the ground, ~35 charged, seen with Prototype alone),
    // measured over kThrowWindowMs (kThrowMeasureMs for the first), until it hits something here or
    // the stand-in comes down, at most kThrowFollowMs. A bare stand-in has no body to fly with (seen:
    // it lay 0.3 m from his hand); then the person goes the way it left his hand at the speed
    // Prototype gave the car it threw (27 to 32 m/s, seen) for kThrowLaunchMs: a bridge number.
    static constexpr float kThrowMeasured = 6.0f;          // m/s along the ground: less = no flight (or it came down)
    static constexpr std::uint64_t kThrowMeasureMs = 60;
    static constexpr std::uint64_t kThrowWindowMs = 150;
    static constexpr std::uint64_t kThrowFollowMs = 4000;
    static constexpr float kThrowSpeed = 28.0f;            // m/s along the ground (the fallback)
    static constexpr float kThrowLift = 4.0f;              // m/s upwards (the fallback)
    static constexpr std::uint64_t kThrowLaunchMs = 250;
    // Knocked away (a blow, a shove): the stand-in's push is given for this long, at most this fast.
    static constexpr std::uint64_t kKnockLaunchMs = 200;
    static constexpr float kKnockMaxSpeed = 20.0f;         // m/s

    bool on_ = false;
    float nearest_ = 1e9f;
    std::vector<people::HostRow> rows_;
    std::vector<int> cars_;
    std::vector<int> props_;
    // Loose objects thrown and come to rest: where they are a while later (does GTA keep them where
    // Prototype left them, or put its map object back?). Log only.
    struct Rested {
        int object = 0;
        float at[3] = {0.0f, 0.0f, 0.0f};     // where it came to rest
        float home[3] = {0.0f, 0.0f, 0.0f};   // where it stood before he took it
        std::uint64_t sinceMs = 0;
        std::uint64_t saidMs = 0;
    };
    std::vector<Rested> rested_;
    // Thrown objects stay where Prototype left them: kept as ours (released, GTA deleted a thrown
    // bin within 5 s, and a Los Santos mailbox was not there afterwards), the oldest let go when
    // more than kKeptMax are kept.
    std::vector<int> kept_;
    static constexpr std::size_t kKeptMax = 8;
    void keepThrown(int object);
    void unkeep(int object);
    void releaseKept();   // every kept object GTA's again
    void checkRested(std::uint64_t nowMs);
    // The held person hangs by the neck from this (an unseen object put where his hand is).
    bool holdPose_ = true;           // gta_holdpose.txt
    const std::vector<std::vector<std::int32_t>>* posed_ = nullptr;
    std::vector<int> ignoredPeds_;
    std::vector<int> ignoredObjects_;
    const std::vector<people::TurnRow>* turned_ = nullptr;
    Poser poser_;
    // The disguise.
    int body_ = 0;                   // the person consumed last, kept (the ped drawn for his disguise)
    int bodyFrom_ = 0;               // the id the guest knows that person by (ServerFrame.disguise); body_ unless remade
    bool bodyRemade_ = false;        // an officer's body was remade as a civilian (remakeCopBody)
    void remakeCopBody();
    bool bodyWoman_ = false;
    bool bodyShown_ = false;
    const char* bodyClip_ = nullptr;
    std::uint64_t bodyClipMs_ = 0;
    bool carsOn_ = true;             // gta_carmirror.txt
    bool quiet_ = true;              // gta_standin_quiet.txt: the listing's hysteresis
    std::uint64_t carsReadMs_ = 0;
    std::unordered_map<int, Entry> entries_;
    std::uint64_t logMs_ = 0;
    // Lab watch (the human, 11-29: "while holding a vehicle i can run into other vehicles and they just get
    // deleted"): the vehicles near the car in his hands, and what becomes of them.
    struct Watched {
        int vehicle;
        unsigned model;
        float at[3];
        float gap;
        bool driver, mission, listed, saidHidden;
    };
    std::vector<Watched> watched_;
    // Lab (gta_heldcar.txt): how GTA's car in his hands is carried. 0 = put at the stand-in each tick, frozen, no
    // collision; 1 = attached to his ped at the stand-in's place; 2 = put at the stand-in each tick, solid (it shoves
    // what it meets, as Prototype's carried car knocks its stand-ins), never against his own ped.
    int heldCarMode_ = 3;   // 3 = steered by its velocity (people_mirror.cpp), the default
    int self_ = 0;
    void watchAroundHeldCar(std::uint64_t nowMs);
};

}  // namespace bridge
