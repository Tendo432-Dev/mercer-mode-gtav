/*
 * combat.hpp
 * -----------------------------------------------------------------------------
 * Resolves semantic combat EVENTS into world actions. Attacks arrive as events
 * (not state), are acted on once, and are de-duplicated with a global debounce
 * plus a per-target cooldown.
 *
 * The melee path is the reference's pattern: enumerate nearby peds/vehicles,
 * filter by distance, vertical range and a facing cone, then apply damage,
 * ragdoll and directional force. Prototype attack types (blade, hammerfist,
 * tendrils, ...) are selected by the event's `attack` string so new abilities
 * are a table entry, not new plumbing.
 *
 * MELEE_VOLUME is the precise path: Prototype sends the sphere on Mercer's striking limb
 * while an attack animation is in its damaging part, with its own damage number for that
 * attack, and whatever that sphere passes through here is hit that hard, once per swing.
 *
 * WORLD_DAMAGE is one of Prototype's world-damage rays (what Mercer stands on, lands on or
 * slams): the car it passes through is dented where it enters.
 *
 * The other way round, guardHealth keeps the controlled ped alive and adds up what Los Santos
 * takes off it; that total goes to the guest, which takes it out of Mercer's own health.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include "protocol.hpp"

namespace bridge {

class EffectsController;
class PeopleMirror;

class CombatController {
public:
    void reset();

    // The people mirror: whoever it says is mirrored is left to Prototype - none of the hits
    // below touch them, and a press of his grab button next to one is his, not ours.
    void setPeople(const PeopleMirror* people) { people_ = people; }

    // Advance cooldowns.
    void update(std::uint64_t nowMs);

    // Apply one event. `self` is the controlled ped.
    void handle(const GameEvent& event, int self, EffectsController* fx, std::uint64_t nowMs);

    // Every tick while Mercer drives the ped: people he sprints into are knocked down, and a
    // landing from a fall throws what is around him. `velocity` is Prototype's (Y up).
    void presence(int self, const Vec3& velocity, EffectsController* fx, std::uint64_t nowMs);

    // Every tick while Mercer drives the ped: the ped's health is held at kGuardHealth and what
    // it lost since the last tick is added to damageTaken(). releaseHealth gives the ped back
    // the health, maximum and armour it had.
    void guardHealth(int self, std::uint64_t nowMs);
    void releaseHealth(int self);
    // Health points Los Santos has taken off the ped since the first takeover; only grows.
    float damageTaken() const { return damageTaken_; }

    // Every tick: the car or object he holds stays in his grip, and with self = 0 (no takeover)
    // it is let go.
    void gripTick(int self, std::uint64_t nowMs);
    // What he holds, or threw a moment ago (0 = nothing): not a wall for the world feed.
    int heldOrThrown() const { return held_ != 0 ? held_ : thrown_; }

private:
    void melee(int self, const GameEvent& event, EffectsController* fx, std::uint64_t nowMs);
    void meleeVolume(int self, const GameEvent& event, EffectsController* fx, std::uint64_t nowMs);
    void worldDamage(int self, const GameEvent& event, std::uint64_t nowMs);
    void grab(int self, const GameEvent& event, std::uint64_t nowMs);
    void seize(int self, std::uint64_t nowMs);
    void throwHeld(int self, float power, std::uint64_t nowMs);
    void dropHeld();
    void aoe(int self, const GameEvent& event, EffectsController* fx);
    void throwEntity(int self, const GameEvent& event, EffectsController* fx);

    static constexpr std::uint64_t kMeleeDebounceMs = 90;
    static constexpr std::uint64_t kPerTargetCooldownMs = 200;
    static constexpr bool kGrabLooseObjects = false;   // the GTA-side grab of loose props (an imitation)
    static constexpr float kShoveSpeed = 8.0f;    // m/s over the ground: a run, not a walk
    static constexpr float kShoveReach = 1.1f;    // m
    static constexpr std::uint64_t kShoveCooldownMs = 1200;
    static constexpr float kFallSpeed = 15.0f;    // m/s down: a fall worth a landing
    static constexpr std::uint64_t kLandMs = 400;
    static constexpr std::uint64_t kWorldHitEveryMs = 180;  // one dent per car per step
    static constexpr int kGuardHealth = 3000;                // GTA's "dead" is below 100
    static constexpr float kGrabReachThing = 1.8f;           // m, from the ped to a car's or object's side
    static constexpr float kPersonFirst = 3.0f;              // m: a mirrored person this near, and B is Prototype's
    static constexpr std::uint64_t kGrabDebounceMs = 250;
    static constexpr int kHeldVehicle = 2, kHeldObject = 3;

    std::uint64_t lastMeleeMs_ = 0;
    bool havePosition_ = false;
    float lastX_ = 0.0f, lastY_ = 0.0f;
    float fallSpeed_ = 0.0f;
    std::uint64_t fallMs_ = 0;
    std::unordered_map<int, std::uint64_t> lastHitMs_;
    // Who a swing has already hit: (swing number, entity) -> when. One hit per swing each.
    std::unordered_map<std::uint64_t, std::uint64_t> swingHits_;
    std::unordered_map<int, std::uint64_t> worldHitMs_;   // vehicle -> its last world-damage dent
    // The ped's own health while it is guarded. Not part of reset(): a reconnect must not
    // forget what to give back.
    bool guarded_ = false;
    int guardedPed_ = 0;   // a review, 11-29: the ped guarded (a character switch gives the player another)
    int savedHealth_ = 0, savedMaxHealth_ = 0, savedArmour_ = 0;
    float damageTaken_ = 0.0f;
    float notCounted_ = 0.0f;
    std::uint64_t heliSaidMs_ = 0;   // the last "[hurt] ... from a helicopter" line          // what hostile officers' hits took off since the last log
    std::uint64_t notCountedLogMs_ = 0;
    float lostSinceLog_ = 0.0f;
    std::uint64_t hurtLogMs_ = 0;
    const PeopleMirror* people_ = nullptr;
    // The car or object in his grip (0 = nothing), what kind, and since when. Not part of
    // reset(): a reconnect must not leave a car hanging in the air.
    int held_ = 0, heldKind_ = 0;
    std::uint64_t heldMs_ = 0;
    // Where it is kept, in the ped's own axes (right, ahead, up), and how it is turned to him.
    float heldOffset_[3] = {0.0f, 0.0f, 0.0f};
    float heldYaw_ = 0.0f;
    // What he threw last: its velocity is given again for a few ticks.
    int thrown_ = 0, thrownTicks_ = 0;
    std::uint64_t thrownAtMs_ = 0;
    float thrownVelocity_[3] = {0.0f, 0.0f, 0.0f};
};

}  // namespace bridge
