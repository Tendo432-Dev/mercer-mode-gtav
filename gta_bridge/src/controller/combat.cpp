#include "combat.hpp"
#include "crime.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "main.h"
#include "natives.h"

#include "effects.hpp"
#include "log.hpp"
#include "math.hpp"
#include "people_mirror.hpp"
#include "placement.hpp"
#include "world_query.hpp"

namespace bridge {
namespace {

constexpr int kMaxTrackedEntities = 256;
constexpr int kForceType = 1;  // apply as force

struct MeleeProfile {
    float reach;
    float minDot;
    float vertical;
    int damage;
    float force;
    float up;
    int ragdollMs;
};

// Prototype attack variants. Only the parameters differ; the resolver is shared.
MeleeProfile profileFor(const std::string& attack) {
    if (attack == "heavy")     return {3.6f, 0.20f, 3.0f, 120, 18.0f, 8.0f, 4000};
    if (attack == "blade")     return {4.6f, 0.15f, 3.0f, 180, 24.0f, 6.0f, 4000};
    if (attack == "hammerfist")return {3.6f, 0.20f, 3.5f, 200, 30.0f, 12.0f, 5000};
    if (attack == "tendrils")  return {6.5f, 0.00f, 4.0f, 90, 14.0f, 4.0f, 3000};
    if (attack == "consume")   return {2.6f, 0.30f, 2.5f, 250, 6.0f, 3.0f, 1000};
    return {3.0f, 0.30f, 2.5f, 50, 10.0f, 4.0f, 1800};  // "light"
}

// What a blow does to a car. SET_VEHICLE_DAMAGE's "radius" is not metres: with the 0.5 to 2.5 this
// used to pass, cars took the blows as shoves and showed nothing (the human: "car dents arent
// working and the damage is more like just really hard pushes"). Deformation-sync scripts pass
// the same number for damage and radius, 50 to 300, at a point on the model's box, and repeat it
// to go deeper; the same is done here.
// Run in the real game: at these numbers windows broke and nothing bent; at ten times them the
// bodies dent (the human: "cars still dent but not all of them can dent on the roofs"). So ten
// is the default, and two things are done for the roofs: the dent goes where the body really is
// (bodyPoint below - a model's box is taller than its bonnet, boot or roof), and a dent that
// GTA does not show (GET_VEHICLE_DEFORMATION_AT_POS before and after) is struck again, harder,
// up to <tries> more times - some models are simply stiffer.
// Run with four extra passes: GTA measured 0.12 to 0.61 at the point after 2 to 5 of them (up to
// damage 8000) and the cars were shoved again ("cars are being pushed now though") - the damage
// call itself carries an impulse. So the extra passes are off by default, every damage call
// gives the car its velocity back, and the depth is read six ticks later, not two.
// gta_carhits.txt: "<dent> <push> <radius> <tries>", live: scales for the dent's damage and the
// push, the radius as a multiple of the damage, and how many more passes a dent that does not
// show may get. Default "10 1 1 0"; "0 1" = no dents.
struct CarTuning {
    float dent = 10.0f, push = 1.0f, radius = 1.0f;
    int repeats = 0;
};
CarTuning carTuning() {
    static CarTuning tuning;
    static std::uint64_t last = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - last < 1000) return tuning;
    last = now;
    CarTuning read;
    if (FILE* f = std::fopen("gta_carhits.txt", "r"); f != nullptr) {
        float repeats = static_cast<float>(read.repeats);
        if (std::fscanf(f, "%f %f %f %f", &read.dent, &read.push, &read.radius, &repeats) < 1) read = CarTuning{};
        else read.repeats = static_cast<int>(clampf(repeats, 0.0f, 12.0f));
        std::fclose(f);
    }
    read.dent = clampf(read.dent, 0.0f, 100.0f);
    read.push = clampf(read.push, 0.0f, 10.0f);
    read.radius = clampf(read.radius, 0.001f, 100.0f);
    if (read.dent != tuning.dent || read.push != tuning.push || read.radius != tuning.radius ||
        read.repeats != tuning.repeats) {
        BR_LOG_INFO("[combat] car hits: dents x %.2f, pushes x %.2f, radius = damage x %.3f, up to %d more pass(es) for a "
                    "dent that does not show",
                    read.dent, read.push, read.radius, read.repeats);
    }
    tuning = read;
    return tuning;
}

// One dent at a point of the car (the car's own axes). `base` is the blow before the tuning: 60
// for a tap to 400 for a slam; the depth GTA should show for it is 2 to 12 cm. Six ticks later
// the deformation there is read again (and logged), and with <tries> set a dent that is not
// that deep is struck again at 1.3 times the damage.
struct PendingDent {
    Vehicle v;
    float x, y, z, amount, radiusScale, before, wanted;
    int left, passes, wait;
};
std::vector<PendingDent> g_pendingDents;

float deformationAt(Vehicle v, float x, float y, float z) {
    const Vector3 d = VEHICLE::GET_VEHICLE_DEFORMATION_AT_POS(v, x, y, z);
    return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
}

// The damage call bends the body and also knocks the car; the knock is ours to give (the pushes
// next to each dent), so the car keeps the velocity it had.
void strikeVehicle(Vehicle v, float x, float y, float z, float amount, float radius) {
    const Vector3 velocity = ENTITY::GET_ENTITY_VELOCITY(v);
    VEHICLE::SET_VEHICLE_DAMAGE(v, x, y, z, amount, radius, TRUE);
    ENTITY::SET_ENTITY_VELOCITY(v, velocity.x, velocity.y, velocity.z);
}

constexpr int kDentLookTicks = 6;

// The people in a car share what is done to it (the human, 11-29: "I dont want people in cars immune they should
// be vulnerable like in prototype"). Prototype's car stand-ins carry nobody, so what reaches the people inside is
// said here: `damage` health points each, or `kill`. Returns how many were hurt.
int hurtOccupants(Vehicle v, int damage, bool kill) {
    int hurt = 0;
    const int seats = VEHICLE::GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS(v);
    for (int seat = -1; seat < seats && seat < 15; ++seat) {
        const Ped q = VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, seat);
        if (q == 0 || !ENTITY::DOES_ENTITY_EXIST(q) || PED::IS_PED_A_PLAYER(q) || PED::IS_PED_DEAD_OR_DYING(q, FALSE)) continue;
        if (kill) ENTITY::SET_ENTITY_HEALTH(q, 0);
        else PED::APPLY_DAMAGE_TO_PED(q, damage, FALSE);
        crime::attacked(q, kill || PED::IS_PED_DEAD_OR_DYING(q, TRUE));
        ++hurt;
    }
    return hurt;
}

void dentVehicle(Vehicle v, float x, float y, float z, float base) {
    const CarTuning tune = carTuning();
    const float amount = base * tune.dent;
    if (amount < 1.0f) return;
    const float before = deformationAt(v, x, y, z);
    strikeVehicle(v, x, y, z, amount, amount * tune.radius);
    if (g_pendingDents.size() < 64) {
        const float wanted = clampf(0.02f + 0.10f * (base - 60.0f) / 340.0f, 0.02f, 0.12f);
        g_pendingDents.push_back(
            PendingDent{v, x, y, z, amount, tune.radius, before, wanted, tune.repeats, 1, kDentLookTicks});
    }
}

void runPendingDents() {
    static std::uint64_t lastLogMs = 0;
    static int done = 0, struckAgain = 0;
    for (std::size_t i = 0; i < g_pendingDents.size();) {
        PendingDent& d = g_pendingDents[i];
        bool finished = !ENTITY::DOES_ENTITY_EXIST(d.v);
        if (!finished && --d.wait <= 0) {
            const float depth = deformationAt(d.v, d.x, d.y, d.z) - d.before;
            if (depth >= d.wanted || d.left <= 0) {
                finished = true;
                ++done;
                if (d.passes > 1) ++struckAgain;
                const std::uint64_t now = GetTickCount64();
                if (now - lastLogMs >= 1000) {
                    BR_LOG_INFO("[combat] dents: %d done in the last second, %d of them struck more than once; the last, on a "
                                "%s at (%.2f, %.2f, %.2f) of it: %d pass(es), the last at damage %.0f, depth %.3f (wanted "
                                "%.3f, %.3f was there before)",
                                done, struckAgain,
                                VEHICLE::GET_DISPLAY_NAME_FROM_VEHICLE_MODEL(ENTITY::GET_ENTITY_MODEL(d.v)), d.x, d.y, d.z,
                                d.passes, d.amount, depth, d.wanted, d.before);
                    lastLogMs = now;
                    done = struckAgain = 0;
                }
            } else {
                d.amount = (std::min)(d.amount * 1.3f, 8000.0f);
                strikeVehicle(d.v, d.x, d.y, d.z, d.amount, d.amount * d.radiusScale);
                --d.left;
                ++d.passes;
                d.wait = kDentLookTicks;
            }
        }
        if (finished) {
            g_pendingDents[i] = g_pendingDents.back();
            g_pendingDents.pop_back();
        } else {
            ++i;
        }
    }
}

// Where a ray really meets this car's body, in the car's own axes: GTA's own ray against
// vehicles. False when it meets nothing or another car first - then the model's box has to do.
bool bodyPoint(Vehicle v, int self, const float from[3], const float to[3], float out[3]) {
    const RayHit hit = castRay(Vec3{from[0], from[1], from[2]}, Vec3{to[0], to[1], to[2]}, self, 2, kRayHitSeeThrough);
    if (!hit.hit || hit.entity != static_cast<int>(v)) return false;
    const Vector3 at = ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS(v, hit.position.x, hit.position.y, hit.position.z);
    out[0] = at.x;
    out[1] = at.y;
    out[2] = at.z;
    return true;
}

bool inCone(float dx, float dy, float distance, float fx, float fy, float minDot) {
    if (distance <= 0.3f) return true;
    return (dx * fx + dy * fy) / distance >= minDot;
}

}  // namespace

void CombatController::reset() {
    lastMeleeMs_ = 0;
    lastHitMs_.clear();
    swingHits_.clear();
    worldHitMs_.clear();
    havePosition_ = false;
    fallSpeed_ = 0.0f;
}

// Mercer's body acts on the street without a button, as in Prototype: at a sprint he goes
// through a crowd and people go flying, and coming down from a height he lands hard enough
// to throw the people and rock the cars around him. `velocity` is Prototype's (Y up, m/s).
void CombatController::presence(int self, const Vec3& velocity, EffectsController* fx, std::uint64_t nowMs) {
    if (self == 0 || !ENTITY::DOES_ENTITY_EXIST(self)) return;
    const Vector3 me = ENTITY::GET_ENTITY_COORDS(self, TRUE);
    // Which way he is going in GTA: from where the ped was put last time.
    float dirX = 0.0f, dirY = 0.0f;
    if (havePosition_) {
        const float dx = me.x - lastX_, dy = me.y - lastY_;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d > 0.02f && d < 5.0f) {
            dirX = dx / d;
            dirY = dy / d;
        }
    }
    lastX_ = me.x;
    lastY_ = me.y;
    havePosition_ = true;

    // A landing: he was falling fast and within kLandMs he is not falling any more.
    if (velocity.y < -kFallSpeed) {
        fallSpeed_ = (std::max)(fallSpeed_, -velocity.y);
        fallMs_ = nowMs;
    }
    const bool landed = fallSpeed_ > 0.0f && velocity.y > -2.0f && nowMs - fallMs_ <= kLandMs;
    if (fallSpeed_ > 0.0f && !landed && nowMs - fallMs_ > kLandMs) fallSpeed_ = 0.0f;  // slowed in the air
    const float speed = std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z);
    const bool shoving = speed >= kShoveSpeed && (dirX != 0.0f || dirY != 0.0f);
    if (!landed && !shoving) return;

    const float radius = landed ? clampf(fallSpeed_ * 0.22f, 3.0f, 9.0f) : kShoveReach;
    const float blast = landed ? clampf(fallSpeed_ * 0.5f, 6.0f, 22.0f) : clampf(speed * 0.5f, 4.0f, 14.0f);
    int peds[kMaxTrackedEntities];
    const int pedCount = worldGetAllPeds(peds, kMaxTrackedEntities);
    int hits = 0;
    for (int i = 0; i < pedCount; ++i) {
        const Ped q = static_cast<Ped>(peds[i]);
        if (q == self || !ENTITY::DOES_ENTITY_EXIST(q)) continue;
        if (people_ != nullptr && people_->mirrored(q, nowMs)) continue;   // Prototype's own shove and landing reach them
        if (PED::IS_PED_DEAD_OR_DYING(q, FALSE) || PED::IS_PED_IN_ANY_VEHICLE(q, FALSE)) continue;
        const Vector3 o = ENTITY::GET_ENTITY_COORDS(q, TRUE);
        const float dx = o.x - me.x, dy = o.y - me.y;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d > radius || std::fabs(o.z - me.z) > (landed ? 3.0f : 1.6f)) continue;
        auto& last = lastHitMs_[q];
        if (nowMs - last < kShoveCooldownMs) continue;
        last = nowMs;
        float fx_ = dirX, fy_ = dirY, up = 2.5f, force = blast;
        if (landed) {  // away from where he came down, weaker farther out
            fx_ = d > 0.05f ? dx / d : 1.0f;
            fy_ = d > 0.05f ? dy / d : 0.0f;
            force = blast * (1.0f - 0.6f * d / radius);
            up = 4.0f;
        }
        PED::SET_PED_TO_RAGDOLL(q, landed ? 3000 : 1800, landed ? 3000 : 1800, 0, FALSE, FALSE, FALSE);
        ENTITY::APPLY_FORCE_TO_ENTITY(q, kForceType, fx_ * force, fy_ * force, up, 0.0f, 0.0f, 0.0f, 0, FALSE,
                                      FALSE, TRUE, TRUE, TRUE);
        ++hits;
    }
    if (landed) {
        int vehicles[kMaxTrackedEntities];
        const int vehicleCount = worldGetAllVehicles(vehicles, kMaxTrackedEntities);
        for (int i = 0; i < vehicleCount; ++i) {
            const Vehicle v = static_cast<Vehicle>(vehicles[i]);
            if (v == held_ || !ENTITY::DOES_ENTITY_EXIST(v)) continue;
            const Vector3 o = ENTITY::GET_ENTITY_COORDS(v, TRUE);
            const float dx = o.x - me.x, dy = o.y - me.y;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d > radius + 1.5f || std::fabs(o.z - me.z) > 3.0f) continue;
            const CarTuning tune = carTuning();
            const float force = blast * (1.0f - 0.6f * d / (radius + 1.5f)) * 0.4f * tune.push;
            ROPE::ACTIVATE_PHYSICS(v);  // parked cars are asleep
            if (fallSpeed_ >= 22.0f && d < radius) {  // close to a big one: glass and alarms
                const Vector3 at = ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS(v, me.x, me.y, me.z);
                Vector3 lo{}, hi{};
                GAMEPLAY::GET_MODEL_DIMENSIONS(ENTITY::GET_ENTITY_MODEL(v), &lo, &hi);
                float point[3] = {clampf(at.x, lo.x, hi.x), clampf(at.y, lo.y, hi.y), clampf(at.z, lo.z, hi.z)};
                const float above[3] = {me.x, me.y, me.z + 0.5f}, below[3] = {me.x, me.y, me.z - 3.0f};
                bodyPoint(v, self, above, below, point);  // the car under him: where his feet came down
                dentVehicle(v, point[0], point[1], point[2], clampf(60.0f + fallSpeed_ * 5.0f, 100.0f, 350.0f));
                for (int w = 0; w < 8; ++w) VEHICLE::SMASH_VEHICLE_WINDOW(v, w);
                if (VEHICLE::IS_VEHICLE_SEAT_FREE(v, -1)) {
                    VEHICLE::SET_VEHICLE_ALARM(v, TRUE);
                    VEHICLE::START_VEHICLE_ALARM(v);
                }
            }
            ENTITY::APPLY_FORCE_TO_ENTITY(v, kForceType, d > 0.05f ? dx / d * force : 0.0f,
                                          d > 0.05f ? dy / d * force : 0.0f, force * 0.4f, 0.0f, 0.0f, 0.0f, 0,
                                          FALSE, FALSE, TRUE, TRUE, TRUE);
        }
        if (fx != nullptr) fx->landing({me.x, me.y, me.z - 0.95f}, clampf(fallSpeed_ / 40.0f, 0.3f, 1.0f));
        BR_LOG_INFO("[combat] landing at %.1f m/s: radius %.1f m, %d peds thrown", fallSpeed_, radius, hits);
        fallSpeed_ = 0.0f;
    } else if (hits > 0) {
        BR_LOG_INFO("[combat] ran through %d ped(s) at %.1f m/s", hits, speed);
    }
}

void CombatController::update(std::uint64_t nowMs) {
    runPendingDents();
    // Prune stale per-target cooldowns so the map cannot grow without bound.
    for (auto it = lastHitMs_.begin(); it != lastHitMs_.end();) {
        if (nowMs - it->second > 5000) {
            it = lastHitMs_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = swingHits_.begin(); it != swingHits_.end();) {
        if (nowMs - it->second > 5000) {
            it = swingHits_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = worldHitMs_.begin(); it != worldHitMs_.end();) {
        if (nowMs - it->second > 5000) {
            it = worldHitMs_.erase(it);
        } else {
            ++it;
        }
    }
}

// Helicopters and the ped he drives (the human, 11-28: "the propellers do damage to him unlike in
// prototype"; then, with the damage entity and WEAPON_HELI_CRASH checked: "still got hurt by the rotors" -
// one blade hit took 11880 points, credited to neither). Every tick: no collision between the ped and a
// helicopter within 40 m (his own collision is Prototype's - the helicopter has a stand-in there), so
// GTA's rotor does not strike it. Returns whether what the ped lost now came from a helicopter: its
// blade damage, the helicopter or its pilot as the damaging entity, or the ped within a rotor's reach
// in the last 400 ms. Its crew's guns from the back still count.
bool helicopterGuard(int self, std::uint64_t nowMs, bool hurtNow) {
    static std::uint64_t nearRotorMs = 0;
    const Vector3 me = ENTITY::GET_ENTITY_COORDS(self, FALSE);
    bool byHeli = hurtNow && WEAPON::HAS_PED_BEEN_DAMAGED_BY_WEAPON(self, 0x145F1012u, 0);   // WEAPON_HELI_CRASH
    int vehicles[kMaxTrackedEntities];
    const int count = worldGetAllVehicles(vehicles, kMaxTrackedEntities);
    for (int i = 0; i < count; ++i) {
        const Vehicle v = static_cast<Vehicle>(vehicles[i]);
        if (!ENTITY::DOES_ENTITY_EXIST(v) || !VEHICLE::IS_THIS_MODEL_A_HELI(ENTITY::GET_ENTITY_MODEL(v))) continue;
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(v, FALSE);
        const float dx = at.x - me.x, dy = at.y - me.y, dz = at.z - me.z;
        if (dx * dx + dy * dy + dz * dz > 40.0f * 40.0f) continue;
        ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(self, v, TRUE);
        ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(v, self, TRUE);
        // A main rotor reaches ~8 m round the helicopter's middle; its tail rotor ~9 m behind.
        if (!ENTITY::IS_ENTITY_DEAD(v) && dx * dx + dy * dy < 11.0f * 11.0f && dz > -4.0f && dz < 5.0f) nearRotorMs = nowMs;   // a wreck's rotor is still
        if (!hurtNow) continue;
        if (ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(self, v, TRUE)) byHeli = true;
        const Ped pilot = VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, -1);
        // The pilot flies (a gunner's seat is another): its "damage" is the helicopter's.
        if (pilot != 0 && ENTITY::DOES_ENTITY_EXIST(pilot) && ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(self, pilot, TRUE)) byHeli = true;
    }
    if (hurtNow && nearRotorMs != 0 && nowMs - nearRotorMs < 400) byHeli = true;
    return byHeli;
}

// Los Santos can hurt the ped Mercer drives, but it must not kill it (GTA would fade out and put
// Michael in a hospital), and the damage belongs to Mercer. So the ped carries far more health
// than anything here takes in one tick, what is missing is counted and topped up again every
// tick, and armour is set aside so that every point shows in the health.
void CombatController::guardHealth(int self, std::uint64_t nowMs) {
    if (self == 0 || !ENTITY::DOES_ENTITY_EXIST(self) || ENTITY::IS_ENTITY_DEAD(self)) return;
    if (guarded_ && self != guardedPed_) {
        // A review, 11-29: the player has another ped (a character switch). The old one gets its own health back by
        // its handle, and the new one is guarded fresh: its own 200 is not 2800 points taken off him.
        BR_LOG_INFO("[hurt] the player's ped changed (%d -> %d)", guardedPed_, self);
        releaseHealth(guardedPed_);
    }
    if (!guarded_) {
        guarded_ = true;
        guardedPed_ = self;
        savedHealth_ = ENTITY::GET_ENTITY_HEALTH(self);
        savedMaxHealth_ = ENTITY::GET_ENTITY_MAX_HEALTH(self);
        savedArmour_ = PED::GET_PED_ARMOUR(self);
        PED::SET_PED_MAX_HEALTH(self, kGuardHealth);
        ENTITY::SET_ENTITY_MAX_HEALTH(self, kGuardHealth);
        ENTITY::SET_ENTITY_HEALTH(self, kGuardHealth);
        PED::SET_PED_ARMOUR(self, 0);
        BR_LOG_INFO("[hurt] the ped is guarded: health %d of %d and armour %d set aside, held at %d", savedHealth_,
                    savedMaxHealth_, savedArmour_, kGuardHealth);
        return;
    }
    const int health = ENTITY::GET_ENTITY_HEALTH(self);
    const bool fromHeli = helicopterGuard(self, nowMs, health < kGuardHealth);
    const int armour = PED::GET_PED_ARMOUR(self);
    if (armour > 0) PED::SET_PED_ARMOUR(self, 0);  // picked up meanwhile
    if (health < kGuardHealth) {
        const float lost = static_cast<float>(kGuardHealth - health);
        // An officer fighting him for Prototype's soldier hurts him with GTA's own gun now (the soldier
        // stand-in holds its fire, the human 11-27: "all cops not using assault rifles"), so it counts.
        // gta_officerdamage.txt "0" = the old way: Prototype's soldier's fire is the damage, GTA's not counted.
        static int officerDamage = -1;
        static std::uint64_t officerReadMs = 0;
        if (officerDamage < 0 || nowMs - officerReadMs >= 2000) {
            officerReadMs = nowMs;
            officerDamage = 1;
            if (FILE* f = std::fopen("gta_officerdamage.txt", "r"); f != nullptr) {
                if (std::fgetc(f) == '0') officerDamage = 0;
                std::fclose(f);
            }
        }
        if (fromHeli) {
            // Prototype's helicopters' rotors do not hurt him: not counted.
            ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(self);
            WEAPON::CLEAR_PED_LAST_WEAPON_DAMAGE(self);
            if (nowMs - heliSaidMs_ >= 2000) {
                heliSaidMs_ = nowMs;
                BR_LOG_INFO("[hurt] %.0f points from a helicopter's rotor or body: not counted (in Prototype they do not hurt him)", lost);
            }
        } else if (officerDamage == 0 && people_ != nullptr && people_->hurtByHostile(self)) {
            ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(self);
            notCounted_ += lost;
        } else {
            damageTaken_ += lost;
            lostSinceLog_ += lost;
        }
        if (ENTITY::GET_ENTITY_MAX_HEALTH(self) != kGuardHealth) {  // a mission or a switch put its own back
            PED::SET_PED_MAX_HEALTH(self, kGuardHealth);
            ENTITY::SET_ENTITY_MAX_HEALTH(self, kGuardHealth);
        }
        ENTITY::SET_ENTITY_HEALTH(self, kGuardHealth);
    }
    if (notCounted_ > 0.0f && nowMs - notCountedLogMs_ >= 1000) {
        BR_LOG_INFO("[hurt] %.0f points from officers fighting him for Prototype's soldiers: not counted (Prototype's fire is the damage)",
                    notCounted_);
        notCountedLogMs_ = nowMs;
        notCounted_ = 0.0f;
    }
    if (lostSinceLog_ > 0.0f && nowMs - hurtLogMs_ >= 1000) {
        BR_LOG_INFO("[hurt] Los Santos took %.0f points off the ped (%.0f since the takeover began)", lostSinceLog_,
                    damageTaken_);
        hurtLogMs_ = nowMs;
        lostSinceLog_ = 0.0f;
    }
}

void CombatController::releaseHealth(int current) {
    if (!guarded_) return;
    guarded_ = false;
    // A review, 11-29: what was saved is given back to the ped it was saved from, not to whichever is the player's now.
    const int self = guardedPed_ != 0 ? guardedPed_ : current;
    guardedPed_ = 0;
    if (self == 0 || !ENTITY::DOES_ENTITY_EXIST(self)) return;
    const int maxHealth = savedMaxHealth_ > 100 ? savedMaxHealth_ : 200;
    PED::SET_PED_MAX_HEALTH(self, maxHealth);
    ENTITY::SET_ENTITY_MAX_HEALTH(self, maxHealth);
    if (!ENTITY::IS_ENTITY_DEAD(self)) {
        ENTITY::SET_ENTITY_HEALTH(self, savedHealth_ > 100 && savedHealth_ <= maxHealth ? savedHealth_ : maxHealth);
        PED::SET_PED_ARMOUR(self, savedArmour_);
    }
    BR_LOG_INFO("[hurt] the ped has its own health back (%d of %d, armour %d)", savedHealth_, maxHealth, savedArmour_);
}

void CombatController::handle(const GameEvent& event, int self, EffectsController* fx,
                              std::uint64_t nowMs) {
    // A review, 11-29: no TELEPORT or SWAP_MODEL any more - nothing sent them, any local message could, and
    // SWAP_MODEL waited inside the tick. They are "unknown" now.
    if (event.type == "MELEE_VOLUME") {
        meleeVolume(self, event, fx, nowMs);
    } else if (event.type == "WORLD_DAMAGE") {
        worldDamage(self, event, nowMs);
    } else if (event.type == "GRAB") {
        grab(self, event, nowMs);
    } else if (event.type == "MELEE") {
        melee(self, event, fx, nowMs);
    } else if (event.type == "AOE_DAMAGE") {
        aoe(self, event, fx);
    } else if (event.type == "THROW_ENTITY") {
        throwEntity(self, event, fx);
    } else if (!event.type.empty()) {
        BR_LOG_WARN("combat: unknown event type '%s'", event.type.c_str());
    }
}

// Cars and loose objects in his grip - AN IMITATION, kept until they have stand-ins of their own.
// People are Prototype's to grab, carry, throw and consume (people_mirror.hpp). A car or an object
// has nothing in Prototype yet, so a press of his grab button (GRAB, `attack` = "grab") with empty
// hands takes the nearest car or loose object whose side is within kGrabReachThing, and the next
// press throws it the way he faces - unless a mirrored person is within kPersonFirst of him:
// then the press is Prototype's and nothing happens here. A car is held over his head, an object
// in front of his chest. It is NOT attached to the ped: the ped is hidden, and GTA hides what is
// attached to a hidden entity (seen). It is frozen, without collision, and put in its place
// every tick. Prototype has nothing in his hands meanwhile, so his arms do not take part.
void CombatController::grab(int self, const GameEvent& event, std::uint64_t nowMs) {
    if (self == 0 || !ENTITY::DOES_ENTITY_EXIST(self)) return;
    if (!(event.attack.empty() || event.attack == "grab")) return;
    if (held_ == 0) {
        if (people_ != nullptr && people_->nearest() < kPersonFirst) return;
        seize(self, nowMs);
        return;
    }
    if (nowMs - heldMs_ < kGrabDebounceMs) return;  // only just taken
    throwHeld(self, 1.0f, nowMs);
}

void CombatController::seize(int self, std::uint64_t nowMs) {
    const Vector3 me = ENTITY::GET_ENTITY_COORDS(self, TRUE);
    int found[kMaxTrackedEntities];
    int target = 0, kind = 0;
    float bestScore = 1e9f;
    Vector3 lo{}, hi{};
    {
        // A car or a loose object, whichever has its side nearest.
        const int vehicleCount = worldGetAllVehicles(found, kMaxTrackedEntities);
        for (int i = 0; i < vehicleCount; ++i) {
            const Vehicle v = static_cast<Vehicle>(found[i]);
            if (!ENTITY::DOES_ENTITY_EXIST(v)) continue;
            if (people_ != nullptr && people_->mirrored(static_cast<int>(v), nowMs)) continue;   // Prototype's own grab has that one
            // A review, 11-29: a mission's car (a mission entity already) is not taken: letting it go after (no longer
            // needed) would break the mission.
            if (ENTITY::IS_ENTITY_A_MISSION_ENTITY(v)) continue;
            Vector3 l{}, h{};
            GAMEPLAY::GET_MODEL_DIMENSIONS(ENTITY::GET_ENTITY_MODEL(v), &l, &h);
            if (h.y - l.y > 9.0f || h.x - l.x > 3.6f) continue;  // not a bus, not a plane
            const Vector3 at = ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS(v, me.x, me.y, me.z);
            const float ox = at.x - clampf(at.x, l.x, h.x), oy = at.y - clampf(at.y, l.y, h.y),
                        oz = at.z - clampf(at.z, l.z, h.z);
            const float d = std::sqrt(ox * ox + oy * oy + oz * oz);
            if (d > kGrabReachThing || d >= bestScore) continue;
            bestScore = d;
            target = static_cast<int>(v);
            kind = kHeldVehicle;
            lo = l;
            hi = h;
        }
        // Loose objects: off. Taken by size alone, his grab picked up vases and the like (the human:
        // "the grab also grabs random world objects like vases") - not Prototype's rule, and Prototype
        // has nothing of its own for them yet. kGrabLooseObjects brings the imitation back.
        const int objectCount = kGrabLooseObjects ? worldGetAllObjects(found, kMaxTrackedEntities) : 0;
        for (int i = 0; i < objectCount; ++i) {
            const Object o = static_cast<Object>(found[i]);
            if (!ENTITY::DOES_ENTITY_EXIST(o) || ENTITY::IS_ENTITY_ATTACHED(o) || !ENTITY::DOES_ENTITY_HAVE_PHYSICS(o)) continue;
            if (ENTITY::IS_ENTITY_A_MISSION_ENTITY(o)) continue;   // as for cars (a review, 11-29)
            Vector3 l{}, h{};
            GAMEPLAY::GET_MODEL_DIMENSIONS(ENTITY::GET_ENTITY_MODEL(o), &l, &h);
            const float size = (std::max)((std::max)(h.x - l.x, h.y - l.y), h.z - l.z);
            if (size < 0.3f || size > 4.0f) continue;
            const Vector3 at = ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS(o, me.x, me.y, me.z);
            const float ox = at.x - clampf(at.x, l.x, h.x), oy = at.y - clampf(at.y, l.y, h.y),
                        oz = at.z - clampf(at.z, l.z, h.z);
            const float d = std::sqrt(ox * ox + oy * oy + oz * oz);
            if (d > kGrabReachThing || d >= bestScore) continue;
            bestScore = d;
            target = static_cast<int>(o);
            kind = kHeldObject;
            lo = l;
            hi = h;
        }
    }
    if (target == 0) {
        BR_LOG_INFO("[grab] no car%s within %.1f m", kGrabLooseObjects ? " or object" : "", kGrabReachThing);
        return;
    }
    held_ = target;
    heldKind_ = kind;
    heldMs_ = nowMs;
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(target, TRUE, TRUE);
    if (kind == kHeldVehicle) {
        // Over his head: its underside a metre above his hips.
        heldOffset_[0] = 0.0f;
        heldOffset_[1] = 0.0f;
        heldOffset_[2] = 1.05f - lo.z;
        heldYaw_ = 0.0f;
    } else {
        heldOffset_[0] = 0.0f;
        heldOffset_[1] = 0.6f - lo.y;
        heldOffset_[2] = 0.2f - 0.5f * (lo.z + hi.z);
        heldYaw_ = 0.0f;
    }
    ENTITY::SET_ENTITY_COLLISION(target, FALSE, FALSE);
    ENTITY::FREEZE_ENTITY_POSITION(target, TRUE);
    BR_LOG_INFO("[grab] took %s %d (%s)", kind == kHeldVehicle ? "vehicle" : "object", target,
                kind == kHeldVehicle ? VEHICLE::GET_DISPLAY_NAME_FROM_VEHICLE_MODEL(ENTITY::GET_ENTITY_MODEL(target)) : "object");
}

void CombatController::throwHeld(int self, float power, std::uint64_t nowMs) {
    Entity e = held_;
    const int kind = heldKind_;
    held_ = heldKind_ = 0;
    if (e == 0 || !ENTITY::DOES_ENTITY_EXIST(e)) return;
    Vector3 ahead{};
    if (self != 0 && ENTITY::DOES_ENTITY_EXIST(self)) ahead = ENTITY::GET_ENTITY_FORWARD_VECTOR(self);
    ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
    ENTITY::SET_ENTITY_COLLISION(e, TRUE, TRUE);
    const float speed = (kind == kHeldVehicle ? 30.0f : 34.0f) * power;
    const float up = (kind == kHeldVehicle ? 9.0f : 6.0f) * power;
    if (kind == kHeldObject) ENTITY::SET_ENTITY_DYNAMIC(e, TRUE);
    ROPE::ACTIVATE_PHYSICS(e);
    thrown_ = static_cast<int>(e);
    thrownTicks_ = 3;
    thrownVelocity_[0] = ahead.x * speed;
    thrownVelocity_[1] = ahead.y * speed;
    thrownVelocity_[2] = up;
    thrownAtMs_ = nowMs;
    ENTITY::SET_ENTITY_VELOCITY(e, thrownVelocity_[0], thrownVelocity_[1], thrownVelocity_[2]);
    BR_LOG_INFO("[grab] threw %s %d at %.0f m/s", kind == kHeldVehicle ? "vehicle" : "object", static_cast<int>(e), speed);
    ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
}

void CombatController::dropHeld() {
    Entity e = held_;
    held_ = heldKind_ = 0;
    if (e == 0 || !ENTITY::DOES_ENTITY_EXIST(e)) return;
    ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
    ENTITY::SET_ENTITY_COLLISION(e, TRUE, TRUE);
    BR_LOG_INFO("[grab] let go of %d (no takeover)", static_cast<int>(e));
    ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
}

void CombatController::gripTick(int self, std::uint64_t nowMs) {
    if (thrown_ != 0) {
        if (!ENTITY::DOES_ENTITY_EXIST(thrown_) || nowMs - thrownAtMs_ > 1500) {
            thrown_ = 0;  // well away from him by now: the world feed may see it again
        } else if (thrownTicks_ > 0) {
            --thrownTicks_;
            ENTITY::SET_ENTITY_VELOCITY(thrown_, thrownVelocity_[0], thrownVelocity_[1], thrownVelocity_[2]);
        }
    }
    if (held_ == 0) return;
    if (!ENTITY::DOES_ENTITY_EXIST(held_)) {
        held_ = heldKind_ = 0;
        return;
    }
    if (self == 0 || !ENTITY::DOES_ENTITY_EXIST(self)) {
        dropHeld();
        return;
    }
    // In his grip: where the ped is now, turned with him.
    const Vector3 place = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(self, heldOffset_[0], heldOffset_[1], heldOffset_[2]);
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(held_, place.x, place.y, place.z, FALSE, FALSE, FALSE);
    ENTITY::SET_ENTITY_HEADING(held_, ENTITY::GET_ENTITY_HEADING(self) + heldYaw_);
}

void CombatController::melee(int self, const GameEvent& event, EffectsController* fx,
                             std::uint64_t nowMs) {
    if (self == 0 || !ENTITY::DOES_ENTITY_EXIST(self)) return;
    if (nowMs - lastMeleeMs_ < kMeleeDebounceMs) return;  // de-bounce duplicated events
    lastMeleeMs_ = nowMs;

    const MeleeProfile p = profileFor(event.attack);
    const Vector3 me = ENTITY::GET_ENTITY_COORDS(self, TRUE);
    const Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(self);
    const float fx_ = fwd.x, fy_ = fwd.y;

    int peds[kMaxTrackedEntities];
    const int pedCount = worldGetAllPeds(peds, kMaxTrackedEntities);
    int hits = 0;
    for (int i = 0; i < pedCount; ++i) {
        const Ped q = static_cast<Ped>(peds[i]);
        if (q == self || !ENTITY::DOES_ENTITY_EXIST(q)) continue;
        if (people_ != nullptr && people_->mirrored(q, nowMs)) continue;
        if (PED::IS_PED_DEAD_OR_DYING(q, FALSE)) continue;

        const Vector3 o = ENTITY::GET_ENTITY_COORDS(q, TRUE);
        const float dx = o.x - me.x;
        const float dy = o.y - me.y;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d > p.reach || std::fabs(o.z - me.z) > p.vertical) continue;
        if (!inCone(dx, dy, d, fx_, fy_, p.minDot)) continue;

        auto& last = lastHitMs_[q];
        if (nowMs - last < kPerTargetCooldownMs) continue;
        last = nowMs;

        PED::APPLY_DAMAGE_TO_PED(q, p.damage, FALSE);
        crime::attacked(q, PED::IS_PED_DEAD_OR_DYING(q, TRUE));
        PED::SET_PED_TO_RAGDOLL(q, p.ragdollMs, p.ragdollMs, 0, FALSE, FALSE, FALSE);
        ENTITY::APPLY_FORCE_TO_ENTITY(q, kForceType,
                                      fx_ * p.force, fy_ * p.force, p.up,
                                      0.0f, 0.0f, 0.0f, 0,
                                      FALSE, FALSE, TRUE, TRUE, TRUE);
        ++hits;
    }

    int vehicles[kMaxTrackedEntities];
    const int vehicleCount = worldGetAllVehicles(vehicles, kMaxTrackedEntities);
    for (int i = 0; i < vehicleCount; ++i) {
        const Vehicle v = static_cast<Vehicle>(vehicles[i]);
        if (v == held_ || !ENTITY::DOES_ENTITY_EXIST(v)) continue;
        const Vector3 o = ENTITY::GET_ENTITY_COORDS(v, TRUE);
        const float dx = o.x - me.x;
        const float dy = o.y - me.y;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d > p.reach + 1.5f || std::fabs(o.z - me.z) > p.vertical + 0.5f) continue;
        if (!inCone(dx, dy, d, fx_, fy_, 0.0f)) continue;
        // Parked cars are asleep in GTA's physics: wake them first, or the push only starts a
        // few frames later.
        ROPE::ACTIVATE_PHYSICS(v);
        ENTITY::APPLY_FORCE_TO_ENTITY(v, kForceType,
                                      fx_ * (p.force * 1.5f), fy_ * (p.force * 1.5f), p.up * 0.5f,
                                      0.0f, 0.0f, 0.0f, 0,
                                      FALSE, FALSE, TRUE, TRUE, TRUE);
    }

    if (fx != nullptr && hits > 0) {
        fx->impact({me.x, me.y, me.z}, clampf(static_cast<float>(hits) * 0.3f, 0.2f, 1.0f));
    }
}

// The sphere on Mercer's striking limb, as Prototype has it right now (position in Prototype's
// world, radius in metres, target = the swing's number). Whoever it touches is hit once per
// swing: people are hurt and thrown away from him, cars are dented where it lands and shoved.
// How hard comes from `damage`, Prototype's own number for the attack: a jab is 5 to 25, a
// punch or kick 40 to 75, a charged or power attack 100 to 250, the big ones more.
// `attack` = "body" is a volume no attack button led to (the one a sprint carries ahead of
// him, his feet): people in its way still go flying, vehicles are left alone - he runs up and
// over those here.
void CombatController::meleeVolume(int self, const GameEvent& event, EffectsController* fx, std::uint64_t nowMs) {
    if (self == 0 || !ENTITY::DOES_ENTITY_EXIST(self) || !event.has_position) return;
    const float protoCentre[3] = {event.position.x, event.position.y, event.position.z};
    float c[3];
    if (!placement::protoToGta(protoCentre, c)) return;
    constexpr float kMargin = 0.30f;       // the limb moves between two samples
    constexpr float kPedRadius = 0.40f;
    const float reach = clampf(event.radius, 0.2f, 30.0f) + kMargin;
    const float dmg = event.damage > 0.0f ? event.damage : 40.0f;
    MeleeProfile p{};
    p.damage = static_cast<int>(clampf(dmg * 2.0f, 15.0f, 2000.0f));  // a person here has about 100
    p.force = clampf(6.0f + dmg * 0.12f, 6.0f, 40.0f);
    p.up = clampf(3.0f + dmg * 0.04f, 3.0f, 12.0f);
    p.ragdollMs = static_cast<int>(clampf(1500.0f + dmg * 20.0f, 1500.0f, 6000.0f));
    const Vector3 me = ENTITY::GET_ENTITY_COORDS(self, TRUE);
    const std::uint64_t swing = static_cast<std::uint64_t>(event.target) << 32;

    int pedHits = 0, vehicleHits = 0;
    int peds[kMaxTrackedEntities];
    const int pedCount = worldGetAllPeds(peds, kMaxTrackedEntities);
    for (int i = 0; i < pedCount; ++i) {
        const Ped q = static_cast<Ped>(peds[i]);
        if (q == self || !ENTITY::DOES_ENTITY_EXIST(q)) continue;
        // A mirrored person is hit in Prototype, by this same sphere on their stand-in, with
        // Prototype's own reaction; what comes of it arrives through the mirror.
        if (people_ != nullptr && people_->mirrored(q, nowMs)) continue;
        if (PED::IS_PED_DEAD_OR_DYING(q, FALSE) || PED::IS_PED_IN_ANY_VEHICLE(q, FALSE)) continue;
        const Vector3 o = ENTITY::GET_ENTITY_COORDS(q, TRUE);
        const float dx = o.x - c[0], dy = o.y - c[1];
        if (std::fabs(dx) > reach + 1.0f || std::fabs(dy) > reach + 1.0f) continue;
        // The body as an upright segment around the ped's origin (its hips).
        const float dz = clampf(c[2] - o.z, -0.95f, 0.85f) - (c[2] - o.z);
        if (std::sqrt(dx * dx + dy * dy + dz * dz) > reach + kPedRadius) continue;
        if (!swingHits_.emplace(swing | static_cast<std::uint32_t>(q), nowMs).second) continue;
        float ax = o.x - me.x, ay = o.y - me.y;  // away from Mercer
        const float al = std::sqrt(ax * ax + ay * ay);
        if (al > 0.05f) {
            ax /= al;
            ay /= al;
        } else {
            const Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(self);
            ax = fwd.x;
            ay = fwd.y;
        }
        PED::APPLY_DAMAGE_TO_PED(q, p.damage, FALSE);
        crime::attacked(q, PED::IS_PED_DEAD_OR_DYING(q, TRUE));
        PED::SET_PED_TO_RAGDOLL(q, p.ragdollMs, p.ragdollMs, 0, FALSE, FALSE, FALSE);
        ENTITY::APPLY_FORCE_TO_ENTITY(q, kForceType, ax * p.force, ay * p.force, p.up, 0.0f, 0.0f, 0.0f, 0, FALSE,
                                      FALSE, TRUE, TRUE, TRUE);
        ++pedHits;
    }

    const bool body = event.attack == "body";
    int vehicles[kMaxTrackedEntities];
    const int vehicleCount = body ? 0 : worldGetAllVehicles(vehicles, kMaxTrackedEntities);
    for (int i = 0; i < vehicleCount; ++i) {
        const Vehicle v = static_cast<Vehicle>(vehicles[i]);
        if (v == held_ || !ENTITY::DOES_ENTITY_EXIST(v)) continue;
        const Vector3 o = ENTITY::GET_ENTITY_COORDS(v, TRUE);
        if (std::fabs(o.x - c[0]) > 12.0f + reach || std::fabs(o.y - c[1]) > 12.0f + reach) continue;
        Vector3 lo{}, hi{};
        GAMEPLAY::GET_MODEL_DIMENSIONS(ENTITY::GET_ENTITY_MODEL(v), &lo, &hi);
        const Vector3 at = ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS(v, c[0], c[1], c[2]);
        // Distance from the sphere's centre to the car's box, in the car's own axes.
        const float ox = at.x - clampf(at.x, lo.x, hi.x);
        const float oy = at.y - clampf(at.y, lo.y, hi.y);
        const float oz = at.z - clampf(at.z, lo.z, hi.z);
        if (std::sqrt(ox * ox + oy * oy + oz * oz) > reach) continue;
        if (!swingHits_.emplace(swing | static_cast<std::uint32_t>(v), nowMs).second) continue;
        float ax = o.x - me.x, ay = o.y - me.y;
        const float al = std::sqrt(ax * ax + ay * ay);
        if (al > 0.05f) {
            ax /= al;
            ay /= al;
        }
        ROPE::ACTIVATE_PHYSICS(v);  // parked cars are asleep
        // The dent goes where the limb landed (the nearest point of the body to it): a jab 70 to
        // 100, a punch or kick 125 to 180, a power attack up to 400. The car is knocked back a
        // little; it is the body that takes the blow.
        const CarTuning tune = carTuning();
        dentVehicle(v, clampf(at.x, lo.x, hi.x), clampf(at.y, lo.y, hi.y), clampf(at.z, lo.z, hi.z),
                    clampf(60.0f + dmg * 1.6f, 60.0f, 400.0f));
        const float push = p.force * 0.5f * tune.push;
        ENTITY::APPLY_FORCE_TO_ENTITY(v, kForceType, ax * push, ay * push, p.up * 0.25f * tune.push, 0.0f, 0.0f, 0.0f, 0,
                                      FALSE, FALSE, TRUE, TRUE, TRUE);
        // A car takes the blows as Prototype's do: a few hard ones and it burns.
        VEHICLE::SET_VEHICLE_BODY_HEALTH(v, VEHICLE::GET_VEHICLE_BODY_HEALTH(v) - dmg * 4.0f);
        VEHICLE::SET_VEHICLE_ENGINE_HEALTH(v, (std::max)(VEHICLE::GET_VEHICLE_ENGINE_HEALTH(v) - dmg * 4.0f, -3900.0f));
        if (dmg >= 75.0f) {
            for (int w = 0; w < 8; ++w) VEHICLE::SMASH_VEHICLE_WINDOW(v, w);
            if (VEHICLE::IS_VEHICLE_SEAT_FREE(v, -1)) {
                VEHICLE::SET_VEHICLE_ALARM(v, TRUE);
                VEHICLE::START_VEHICLE_ALARM(v);
            }
        }
        // Through the body to whoever sits in it: half the blow, a power attack (150 and up) kills.
        if (const int inside = hurtOccupants(v, p.damage / 2, dmg >= 150.0f); inside > 0) {
            BR_LOG_INFO("[combat] swing #%u on a car: %d person(s) inside %s", event.target, inside, dmg >= 150.0f ? "killed" : "hurt");
        }
        ++vehicleHits;
    }

    if (pedHits + vehicleHits > 0) {
        if (fx != nullptr) fx->impact({c[0], c[1], c[2]}, clampf(dmg / 150.0f, 0.2f, 1.0f));
        BR_LOG_INFO("[combat] swing #%u (%s, r=%.2f, damage %.0f) at gta (%.1f, %.1f, %.1f), %.2f m from the ped: %d "
                    "ped(s), %d vehicle(s)",
                    event.target, event.attack.c_str(), event.radius, dmg, c[0], c[1], c[2],
                    std::sqrt((c[0] - me.x) * (c[0] - me.x) + (c[1] - me.y) * (c[1] - me.y) + (c[2] - me.z) * (c[2] - me.z)),
                    pedHits, vehicleHits);
    } else if (swingHits_.emplace(swing, nowMs).second) {
        // Once per swing (entity 0 stands for "said so"): where the sphere is, so a miss can
        // be told from a wrong place.
        BR_LOG_INFO("[combat] swing #%u (%s, r=%.2f, damage %.0f): sphere at gta (%.1f, %.1f, %.1f), ped at (%.1f, "
                    "%.1f, %.1f)",
                    event.target, event.attack.c_str(), event.radius, dmg, c[0], c[1], c[2], me.x, me.y, me.z);
    }
}

// One of Prototype's world-damage rays (`position` to `to` in Prototype's world; straight down
// from Mercer in every attack seen): what he stands on, lands on or slams. In Prototype it
// crushes the car under him; here the car the ray passes through is dented where the ray
// enters it, as hard as the attack's strength says (`damage`: about 0.4 for a sprint step, 1
// for a blow, 4 for a slam), at most once per kWorldHitEveryMs per car. The car is pressed
// down, not shoved: he is standing on it.
void CombatController::worldDamage(int self, const GameEvent& event, std::uint64_t nowMs) {
    if (self == 0 || !ENTITY::DOES_ENTITY_EXIST(self) || !event.has_position || !event.has_to) return;
    const float protoFrom[3] = {event.position.x, event.position.y, event.position.z};
    const float protoTo[3] = {event.to.x, event.to.y, event.to.z};
    float a[3], b[3];
    if (!placement::protoToGta(protoFrom, a) || !placement::protoToGta(protoTo, b)) return;
    const float strength = clampf(event.damage, 0.0f, 8.0f);
    const float press = clampf(event.force, 0.0f, 8.0f);
    const float wide = clampf(event.radius, 0.3f, 4.0f);
    const float mid[3] = {0.5f * (a[0] + b[0]), 0.5f * (a[1] + b[1]), 0.5f * (a[2] + b[2])};
    const float half = 0.5f * std::sqrt((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) +
                                        (b[2] - a[2]) * (b[2] - a[2]));
    constexpr float kMargin = 0.15f;

    int hits = 0;
    int vehicles[kMaxTrackedEntities];
    const int vehicleCount = worldGetAllVehicles(vehicles, kMaxTrackedEntities);
    for (int i = 0; i < vehicleCount; ++i) {
        const Vehicle v = static_cast<Vehicle>(vehicles[i]);
        if (v == held_ || !ENTITY::DOES_ENTITY_EXIST(v)) continue;
        const Vector3 o = ENTITY::GET_ENTITY_COORDS(v, TRUE);
        if (std::fabs(o.x - mid[0]) > 14.0f + half || std::fabs(o.y - mid[1]) > 14.0f + half ||
            std::fabs(o.z - mid[2]) > 14.0f + half) {
            continue;
        }
        Vector3 lo{}, hi{};
        GAMEPLAY::GET_MODEL_DIMENSIONS(ENTITY::GET_ENTITY_MODEL(v), &lo, &hi);
        const Vector3 la = ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS(v, a[0], a[1], a[2]);
        const Vector3 lb = ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS(v, b[0], b[1], b[2]);
        // The ray against the car's box, in the car's own axes.
        const float from[3] = {la.x, la.y, la.z}, to[3] = {lb.x, lb.y, lb.z};
        const float boxLo[3] = {lo.x - kMargin, lo.y - kMargin, lo.z - kMargin};
        const float boxHi[3] = {hi.x + kMargin, hi.y + kMargin, hi.z + kMargin};
        float enter = 0.0f, leave = 1.0f;
        bool through = true;
        for (int k = 0; k < 3 && through; ++k) {
            const float d = to[k] - from[k];
            if (std::fabs(d) < 1e-5f) {
                through = from[k] >= boxLo[k] && from[k] <= boxHi[k];
                continue;
            }
            float t0 = (boxLo[k] - from[k]) / d, t1 = (boxHi[k] - from[k]) / d;
            if (t0 > t1) std::swap(t0, t1);
            enter = (std::max)(enter, t0);
            leave = (std::min)(leave, t1);
            through = enter <= leave;
        }
        if (!through) continue;
        auto& last = worldHitMs_[v];
        if (nowMs - last < kWorldHitEveryMs) continue;
        last = nowMs;
        float at[3] = {clampf(from[0] + (to[0] - from[0]) * enter, lo.x, hi.x),
                       clampf(from[1] + (to[1] - from[1]) * enter, lo.y, hi.y),
                       clampf(from[2] + (to[2] - from[2]) * enter, lo.z, hi.z)};
        bodyPoint(v, self, a, b, at);  // the bonnet, boot or roof itself, not the top of the box
        ROPE::ACTIVATE_PHYSICS(v);  // parked cars are asleep
        // A sprint step 85, a blow 120, a slam up to 400; steps on the same roof add up.
        const CarTuning tune = carTuning();
        dentVehicle(v, at[0], at[1], at[2], clampf(60.0f + 60.0f * strength * (0.5f + 0.5f * wide), 60.0f, 400.0f));
        VEHICLE::SET_VEHICLE_BODY_HEALTH(v, (std::max)(VEHICLE::GET_VEHICLE_BODY_HEALTH(v) - 30.0f * strength, 0.0f));
        VEHICLE::SET_VEHICLE_ENGINE_HEALTH(v, (std::max)(VEHICLE::GET_VEHICLE_ENGINE_HEALTH(v) - 15.0f * strength, -3900.0f));
        if (strength >= 0.8f) {
            for (int w = 0; w < 8; ++w) VEHICLE::SMASH_VEHICLE_WINDOW(v, w);
            if (VEHICLE::IS_VEHICLE_SEAT_FREE(v, -1)) {
                VEHICLE::SET_VEHICLE_ALARM(v, TRUE);
                VEHICLE::START_VEHICLE_ALARM(v);
            }
        }
        if (press > 0.0f && tune.push > 0.0f) {
            ENTITY::APPLY_FORCE_TO_ENTITY(v, kForceType, 0.0f, 0.0f, -clampf(press * 3.0f, 0.5f, 20.0f) * tune.push, at[0],
                                          at[1], at[2], 0, TRUE, TRUE, TRUE, TRUE, TRUE);
        }
        // A blow or a slam crushing the car hurts whoever is in it (a sprint step on the roof, under 1, does not);
        // a slam of 3.5 and up kills.
        // A Devastator's rays (strength 5 - 8; a slam is up to 4, a blow 1 - 2) destroy the car, as Prototype's own
        // car is destroyed by them, and everyone in it (the human, 11-29: "I want the devestator moves to also
        // damage the people in the cars").
        if (strength >= 1.0f) {
            const bool devastating = strength >= 5.0f;
            const int inside = hurtOccupants(v, static_cast<int>(25.0f * strength), strength >= 3.5f);
            if (devastating && !ENTITY::IS_ENTITY_DEAD(v)) VEHICLE::EXPLODE_VEHICLE(v, TRUE, FALSE);
            if (inside > 0 || devastating) {
                BR_LOG_INFO("[combat] world damage %.1f on a %s: %d person(s) inside %s%s", strength,
                            VEHICLE::GET_DISPLAY_NAME_FROM_VEHICLE_MODEL(ENTITY::GET_ENTITY_MODEL(v)), inside,
                            strength >= 3.5f ? "killed" : "hurt", devastating ? ", the car destroyed" : "");
            }
        }
        ++hits;
    }
    static std::uint64_t lastLogMs = 0;
    static int sinceLog = 0;
    sinceLog += hits;
    if (sinceLog > 0 && nowMs - lastLogMs >= 1000) {
        BR_LOG_INFO("[combat] world damage (strength %.2f / %.2f, %.1f m wide) from gta (%.1f, %.1f, %.1f) down to z %.1f: "
                    "%d dent(s) in the last second",
                    strength, press, wide, a[0], a[1], a[2], b[2], sinceLog);
        lastLogMs = nowMs;
        sinceLog = 0;
    }
}

void CombatController::aoe(int self, const GameEvent& event, EffectsController* fx) {
    if (self == 0 || !ENTITY::DOES_ENTITY_EXIST(self)) return;

    const Vector3 me = ENTITY::GET_ENTITY_COORDS(self, TRUE);
    const Vec3 center = event.has_position ? event.position : Vec3{me.x, me.y, me.z};
    const float radius = event.radius > 0.0f ? event.radius : 6.0f;
    const float force = event.force > 0.0f ? event.force : 8.0f;

    int peds[kMaxTrackedEntities];
    const int count = worldGetAllPeds(peds, kMaxTrackedEntities);
    int hits = 0;
    for (int i = 0; i < count; ++i) {
        const Ped q = static_cast<Ped>(peds[i]);
        if (q == self || !ENTITY::DOES_ENTITY_EXIST(q)) continue;
        if (PED::IS_PED_DEAD_OR_DYING(q, FALSE)) continue;

        const Vector3 o = ENTITY::GET_ENTITY_COORDS(q, TRUE);
        const float dx = o.x - center.x;
        const float dy = o.y - center.y;
        const float dz = o.z - center.z;
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > radius || d < 0.01f) continue;

        const float falloff = 1.0f - d / radius;
        const float impulse = force * falloff;
        PED::APPLY_DAMAGE_TO_PED(q, static_cast<int>(40.0f + 120.0f * falloff), FALSE);
        crime::attacked(q, PED::IS_PED_DEAD_OR_DYING(q, TRUE));
        PED::SET_PED_TO_RAGDOLL(q, 3000, 3000, 0, FALSE, FALSE, FALSE);
        ENTITY::APPLY_FORCE_TO_ENTITY(q, kForceType,
                                      (dx / d) * impulse, (dy / d) * impulse, (dz / d) * impulse + 1.0f,
                                      0.0f, 0.0f, 0.0f, 0,
                                      FALSE, FALSE, TRUE, TRUE, TRUE);
        ++hits;
    }

    if (fx != nullptr) fx->impact(center, clampf(force / 20.0f, 0.2f, 1.0f));
    BR_LOG_INFO("combat: AOE_DAMAGE at (%.1f,%.1f,%.1f) r=%.1f hit %d",
                center.x, center.y, center.z, radius, hits);
}

void CombatController::throwEntity(int self, const GameEvent& event, EffectsController* fx) {
    Entity target = static_cast<Entity>(event.target);
    if (target == 0 || !ENTITY::DOES_ENTITY_EXIST(target)) target = self;
    if (target == 0) return;

    ENTITY::DETACH_ENTITY(target, TRUE, TRUE);
    const float force = event.force > 0.0f ? event.force : 20.0f;
    const Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(self);
    ENTITY::APPLY_FORCE_TO_ENTITY(target, kForceType,
                                  fwd.x * force, fwd.y * force, (fwd.z * 0.5f + 0.5f) * force,
                                  0.0f, 0.0f, 0.0f, 0,
                                  TRUE, FALSE, TRUE, TRUE, TRUE);
    if (fx != nullptr) {
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(target, TRUE);
        fx->impact({p.x, p.y, p.z}, 0.4f);
    }
}

}  // namespace bridge

