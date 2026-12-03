#include "people_mirror.hpp"
#include "crime.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "main.h"
#include "natives.h"

#include "effects.hpp"
#include "log.hpp"
#include "math.hpp"
#include "placement.hpp"

namespace bridge {
namespace {

constexpr int kMaxTrackedEntities = 256;
constexpr int kMaxObjects = 4096;   // GTA's object pool holds well over 256 in the city (Legion Square)

// A direction of Prototype's world as one of GTA's (the placement is a rotation and a shift, so
// two points do it).
// SET_ENTITY_ANGULAR_VELOCITY (world axes, rad/s); not in the SDK's natives.h.
void setAngularVelocity(int entity, const float spin[3]) {
    invoke<Void>(0x8339643499D1222E, entity, spin[0], spin[1], spin[2]);
}

bool protoVectorToGta(const float proto[3], float out[3]) {
    const float zero[3] = {0.0f, 0.0f, 0.0f};
    float a[3], b[3];
    if (!placement::protoToGta(zero, a) || !placement::protoToGta(proto, b)) return false;
    for (int k = 0; k < 3; ++k) out[k] = b[k] - a[k];
    return true;
}

bool gtaVectorToProto(const float gta[3], float out[3]) {
    const float zero[3] = {0.0f, 0.0f, 0.0f};
    float a[3], b[3];
    if (!placement::gtaToProto(zero, a) || !placement::gtaToProto(gta, b)) return false;
    for (int k = 0; k < 3; ++k) out[k] = b[k] - a[k];
    return true;
}

// Flung: a body out of his hand or killed by a blow lies there; one Prototype only shoved (alive,
// not thrown) is down for a moment and gets up again as GTA's.
void ragdoll(int ped, bool long_) {
    if (long_) PED::SET_PED_TO_RAGDOLL(ped, 6000, 6000, 0, FALSE, FALSE, FALSE);
    else PED::SET_PED_TO_RAGDOLL(ped, 1200, 2500, 0, FALSE, FALSE, FALSE);
}

// Police, SWAT and army (GET_PED_TYPE 6, 27, 29): Prototype's soldiers stand in for them.
bool isSoldier(int ped) {
    const int type = PED::GET_PED_TYPE(ped);
    return type == 6 || type == 27 || type == 29;
}

const char* stateName(std::int32_t state) {
    return state == people::kFree ? "free" : state == people::kHeld ? "held" : state == people::kFlung ? "flung" : "consumed";
}

// The people listed for the guest and when (PeopleMirror::listedLately). The script thread only.
std::unordered_map<int, std::uint64_t>& listedPeople() {
    static std::unordered_map<int, std::uint64_t> listed;
    return listed;
}

}  // namespace

bool PeopleMirror::listedLately(int ped, std::uint64_t nowMs) {
    const auto found = listedPeople().find(ped);
    return found != listedPeople().end() && nowMs - found->second <= kListedLatelyMs;
}

void PeopleMirror::reset() {
    for (auto& [ped, entry] : entries_) letGo(ped, entry, "the link is new");
    entries_.clear();
    rows_.clear();
    cars_.clear();
    // A review, 11-29: as the mirror's own "off" (update): the thrown objects kept as ours go back to GTA, and the
    // body of his disguise (a hidden, frozen, invincible mission ped) goes - nothing is worn through a reset.
    props_.clear();
    releaseKept();
    if (body_ != 0 && ENTITY::DOES_ENTITY_EXIST(body_)) {
        Ped old = body_;
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(old, TRUE, TRUE);
        PED::DELETE_PED(&old);
        BR_LOG_INFO("[disguise] the body kept for his disguise (ped %d) deleted (reset)", body_);
    }
    body_ = 0;
    bodyFrom_ = 0;
    bodyRemade_ = false;
    bodyShown_ = false;
    bodyClip_ = nullptr;
    on_ = false;
    nearest_ = 1e9f;
}

void PeopleMirror::releaseKept() {
    for (int object : kept_) {
        Entity e = object;
        if (ENTITY::DOES_ENTITY_EXIST(e)) ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
    }
    kept_.clear();
}

bool PeopleMirror::mirrored(int ped, std::uint64_t nowMs) const {
    if (ped == body_ && body_ != 0) return true;   // the disguise's body is nobody to hit
    const auto found = entries_.find(ped);
    return found != entries_.end() && found->second.guestMs != 0 && nowMs - found->second.guestMs < kGuestSilentMs;
}

bool PeopleMirror::hurtByHostile(int self) const {
    for (const auto& [ped, entry] : entries_) {
        if (entry.hostile && ENTITY::DOES_ENTITY_EXIST(ped) && ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(self, ped, TRUE)) return true;
    }
    return false;
}

int PeopleMirror::heldPed() const {
    for (const auto& [ped, entry] : entries_) {
        if (!entry.car && !entry.prop && entry.state == people::kHeld) return ped;
    }
    return 0;
}

// Out of his grip, or out of Prototype's hands altogether: the person is GTA's again.
void PeopleMirror::letGo(int ped, Entry& entry, const char* why) {
    if (entry.ours && (entry.car || entry.prop) && ENTITY::DOES_ENTITY_EXIST(ped)) {
        Entity e = ped;
        if (entry.state == people::kHeld) {
            if (entry.car) {
                // A review, 11-29: as applyCar's own way out of his hands - gta_heldcar 3 took its gravity, 1
                // attached it to his ped; let go any other way (the guest silent, a new link) it kept both.
                ENTITY::SET_ENTITY_HAS_GRAVITY(e, TRUE);
                if (ENTITY::IS_ENTITY_ATTACHED(e)) ENTITY::DETACH_ENTITY(e, TRUE, TRUE);
            }
            ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
            ENTITY::SET_ENTITY_COLLISION(e, TRUE, TRUE);
        }
        ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
        if (entry.state != people::kFree)
            BR_LOG_INFO("[people] %s %d let go while %s (%s)", entry.car ? "car" : "object", ped, stateName(entry.state), why);
    } else if (entry.ours && ENTITY::DOES_ENTITY_EXIST(ped)) {
        Entity e = ped;
        ENTITY::SET_ENTITY_INVINCIBLE(e, FALSE);
        if (entry.state == people::kHeld) {
            ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
            ENTITY::SET_ENTITY_COLLISION(e, TRUE, TRUE);
            if (!ENTITY::IS_ENTITY_DEAD(e)) PED::SET_PED_TO_RAGDOLL(e, 1500, 2000, 0, FALSE, FALSE, FALSE);
        }
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(e, FALSE);
        ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
        if (entry.state != people::kFree) BR_LOG_INFO("[people] ped %d let go while %s (%s)", ped, stateName(entry.state), why);
    }
    if (entry.hostile && !entry.car && !entry.prop && ENTITY::DOES_ENTITY_EXIST(ped)) {
        // A review, 11-29: an officer set on him for Prototype's soldier (not ours: never a mission entity) kept
        // its events blocked and its fight once the mirror was gone. Called off as apply() calls it off.
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(ped, FALSE);
        if (PLAYER::GET_PLAYER_WANTED_LEVEL(PLAYER::PLAYER_ID()) == 0) AI::CLEAR_PED_TASKS(ped);
        BR_LOG_INFO("[people] ped %d: no longer hostile to him (%s)", ped, why);
    }
    entry.hostile = false;
    entry.ours = false;
    entry.thrown = false;
    entry.state = people::kFree;
    entry.quietUntilMs = GetTickCount64() + kQuietMs;
}

// The person he consumed is not deleted: they are the body of his disguise. Kept alive, out of
// sight, out of the world's way; the one kept before goes.
void PeopleMirror::keepBody(int ped) {
    if (body_ != 0 && body_ != ped && ENTITY::DOES_ENTITY_EXIST(body_)) {
        Ped old = body_;
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(old, TRUE, TRUE);
        PED::DELETE_PED(&old);
    }
    body_ = 0;
    bodyFrom_ = 0;
    bodyRemade_ = false;
    bodyShown_ = false;
    bodyClip_ = nullptr;
    Ped q = ped;
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(q, TRUE, TRUE);
    if (ENTITY::IS_ENTITY_DEAD(q)) {   // no use as a body
        PED::DELETE_PED(&q);
        BR_LOG_INFO("[disguise] ped %d was dead when he consumed them: no body kept, his disguise is Prototype's own picture", ped);
        return;
    }
    ENTITY::SET_ENTITY_INVINCIBLE(q, TRUE);
    AI::CLEAR_PED_TASKS_IMMEDIATELY(q);
    PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(q, TRUE);
    PED::SET_PED_CAN_RAGDOLL(q, FALSE);
    ENTITY::SET_ENTITY_COLLISION(q, FALSE, FALSE);
    ENTITY::FREEZE_ENTITY_POSITION(q, TRUE);
    ENTITY::SET_ENTITY_VISIBLE(q, FALSE, FALSE);
    // Not one of GTA's police any more: an officer's body stood where his own ped is, and GTA's officers will not
    // fire through a fellow officer - disguised as a cop he was shot only while moving (the human, 11-29: "they only
    // refuse to shoot when im not moving if im disguised as a cop"). A civilian in their line of fire is no bar.
    PED::SET_PED_AS_COP(q, FALSE);
    PED::SET_PED_RELATIONSHIP_GROUP_HASH(q, GAMEPLAY::GET_HASH_KEY(const_cast<char*>(PED::IS_PED_MALE(q) ? "CIVMALE" : "CIVFEMALE")));
    body_ = ped;
    bodyFrom_ = ped;
    bodyWoman_ = !PED::IS_PED_MALE(q);
    BR_LOG_INFO("[disguise] ped %d (%s) kept as the body of his disguise", ped, bodyWoman_ ? "a woman" : "a man");
}

// An officer's body drawn for his disguise is still an officer to GTA (its ped type, which nothing can change):
// GTA's police held their fire with it standing where his ped is (the human, 11-29: "they still are being less
// agressive when I transform into a cop in front of them", also after its group was made civilian). The first time
// it is worn it is remade: a civilian ped of the same model, dressed as the officer was (CLONE_PED_TO_TARGET), in
// its place. Not at the consume itself: the consume's cut-in-half pieces are drawn from that person.
void PeopleMirror::remakeCopBody() {
    if (bodyRemade_ || body_ == 0 || !isSoldier(body_)) return;
    bodyRemade_ = true;
    const Ped was = body_;
    const Hash model = ENTITY::GET_ENTITY_MODEL(was);
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(was, FALSE);
    STREAMING::REQUEST_MODEL(model);
    if (!STREAMING::HAS_MODEL_LOADED(model)) {
        bodyRemade_ = false;   // next time
        return;
    }
    const Ped made = PED::CREATE_PED(bodyWoman_ ? 5 : 4, model, at.x, at.y, at.z, ENTITY::GET_ENTITY_HEADING(was), FALSE, TRUE);
    STREAMING::SET_MODEL_AS_NO_LONGER_NEEDED(model);   // a review, 11-29: the ped holds its model; our request does not need to
    if (made == 0 || !ENTITY::DOES_ENTITY_EXIST(made)) {
        BR_LOG_WARN("[disguise] an officer's body could not be remade as a civilian: it stays an officer");
        return;
    }
    invoke<Void>(0xE952D6431689AD9Aull, was, made);   // CLONE_PED_TO_TARGET: the officer's clothes and face
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(made, TRUE, TRUE);
    ENTITY::SET_ENTITY_INVINCIBLE(made, TRUE);
    PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(made, TRUE);
    PED::SET_PED_CAN_RAGDOLL(made, FALSE);
    ENTITY::SET_ENTITY_COLLISION(made, FALSE, FALSE);
    ENTITY::FREEZE_ENTITY_POSITION(made, TRUE);
    ENTITY::SET_ENTITY_VISIBLE(made, FALSE, FALSE);
    PED::SET_PED_RELATIONSHIP_GROUP_HASH(made, GAMEPLAY::GET_HASH_KEY(const_cast<char*>(bodyWoman_ ? "CIVFEMALE" : "CIVMALE")));
    Ped old = was;
    PED::DELETE_PED(&old);
    body_ = made;
    BR_LOG_INFO("[disguise] the officer's body (ped %d) remade as a civilian in the same uniform (ped %d, type %d)", was, made,
                PED::GET_PED_TYPE(made));
}

void PeopleMirror::disguiseTick(int self, std::int32_t disguise, float speed, float climb, std::uint64_t nowMs) {
    if (body_ != 0 && !ENTITY::DOES_ENTITY_EXIST(body_)) {
        body_ = 0;
        bodyFrom_ = 0;
        bodyShown_ = false;
    }
    const bool want = on_ && body_ != 0 && disguise == bodyFrom_ && self != 0 && ENTITY::DOES_ENTITY_EXIST(self);
    if (want && !bodyShown_) remakeCopBody();
    if (want != bodyShown_) {
        bodyShown_ = want;
        bodyClip_ = nullptr;
        if (body_ != 0) {
            ENTITY::SET_ENTITY_VISIBLE(body_, want ? TRUE : FALSE, FALSE);
            if (!want) AI::CLEAR_PED_TASKS_IMMEDIATELY(body_);
        }
        BR_LOG_INFO("[disguise] %s", want ? "he wears it: the consumed person is drawn in his place, his own picture is left out" :
                                           "off: his own picture again");
    }
    if (!want) {
        if (disguise != 0 && disguise != bodyFrom_ && nowMs - bodyClipMs_ > 5000) {
            bodyClipMs_ = nowMs;
            BR_LOG_INFO("[disguise] he wears the disguise of %d, which is not the body kept here (%d): Prototype's own picture stays", disguise,
                        body_);
        }
        return;
    }
    // Where he is, turned as he is: the ped GTA moves for him is there already.
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(self, FALSE);
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(body_, at.x, at.y, at.z, FALSE, FALSE, FALSE);
    ENTITY::SET_ENTITY_HEADING(body_, ENTITY::GET_ENTITY_HEADING(self));
    // GTA's own way of moving for what he does. His powers have no GTA animation: the body runs or falls.
    const char* dict = bodyWoman_ ? "move_f@generic" : "move_m@generic";
    const char* clip = speed < 0.4f ? "idle" : speed < 2.8f ? "walk" : speed < 7.5f ? "run" : "sprint";
    if (std::fabs(climb) > 3.0f) {
        dict = "move_fall";
        clip = "fall_high";
    }
    STREAMING::REQUEST_ANIM_DICT(const_cast<char*>(dict));
    if (clip != bodyClip_ && STREAMING::HAS_ANIM_DICT_LOADED(const_cast<char*>(dict)) && nowMs - bodyClipMs_ > 120) {
        AI::TASK_PLAY_ANIM(body_, const_cast<char*>(dict), const_cast<char*>(clip), 4.0f, -4.0f, -1, 1, 0.0f, FALSE, FALSE, FALSE);
        bodyClip_ = clip;
        bodyClipMs_ = nowMs;
    }
}

void PeopleMirror::gather(int self, std::uint64_t nowMs) {
    struct Near {
        int ped;
        float distance;
        Vector3 at;
    };
    std::vector<Near> around;
    const Vector3 me = ENTITY::GET_ENTITY_COORDS(self, TRUE);
    // How far out one is still listed: its range, and 2 m more if it was listed a moment ago.
    // Seen (2026-11-26): ~0.6 stand-ins made or removed a second, each new one a body put into
    // Prototype's physics among the others.
    const auto reach = [&](const auto& known, float range) {
        const bool listed = quiet_ && known != entries_.end() && known->second.listedMs != 0 &&
                            nowMs - known->second.listedMs <= kListedRecentMs;
        return listed ? range + kListHysteresis : range;
    };
    int found[kMaxTrackedEntities];
    const int count = worldGetAllPeds(found, kMaxTrackedEntities);
    for (int i = 0; i < count; ++i) {
        const Ped q = static_cast<Ped>(found[i]);
        if (q == self || static_cast<int>(q) == body_ || !ENTITY::DOES_ENTITY_EXIST(q) || !PED::IS_PED_HUMAN(q)) continue;
        if (std::find(ignoredPeds_.begin(), ignoredPeds_.end(), static_cast<int>(q)) != ignoredPeds_.end()) continue;
        const auto known = entries_.find(static_cast<int>(q));
        if (known != entries_.end() && known->second.state == people::kFree && nowMs < known->second.quietUntilMs) continue;
        // Whoever Prototype has in its hands stays listed whatever happens to them here.
        const bool theirs = known != entries_.end() && known->second.state != people::kFree;
        if (!theirs && (PED::IS_PED_DEAD_OR_DYING(q, FALSE) || PED::IS_PED_IN_ANY_VEHICLE(q, FALSE))) continue;
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(q, FALSE);
        const float dx = at.x - me.x, dy = at.y - me.y, dz = at.z - me.z;
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!theirs && distance > reach(known, kRange)) continue;
        around.push_back(Near{static_cast<int>(q), theirs ? -1.0f : distance, at});
    }
    std::sort(around.begin(), around.end(), [](const Near& a, const Near& b) { return a.distance < b.distance; });

    // The cars next to him (gta_carmirror.txt: "0" = none, his grab on cars is then the old GTA-side one).
    if (nowMs - carsReadMs_ >= 2000 || carsReadMs_ == 0) {
        carsReadMs_ = nowMs;
        bool wanted = true;
        if (FILE* f = std::fopen("gta_carmirror.txt", "r"); f != nullptr) {
            int value = 1;
            if (std::fscanf(f, "%d", &value) == 1) wanted = value != 0;
            std::fclose(f);
        }
        if (wanted != carsOn_) BR_LOG_INFO("[people] cars are %s", wanted ? "mirrored" : "not mirrored (gta_carmirror.txt)");
        carsOn_ = wanted;
        // Default 3 (seen 11-29: every mode that warps the held car each tick lost the cars and people it
        // landed in to GTA's own clean-up; steered by its velocity it hits them instead - the human: "the car is
        // actually hitting stuff now").
        int heldMode = 3;
        if (FILE* f = std::fopen("gta_heldcar.txt", "r"); f != nullptr) {
            if (std::fscanf(f, "%d", &heldMode) != 1) heldMode = 3;
            std::fclose(f);
        }
        if (heldMode < 0 || heldMode > 3) heldMode = 3;
        if (heldMode != heldCarMode_) {
            static const char* const kHeldModes[4] = {"put at its stand-in each tick, frozen, no collision",
                                                      "attached to his ped", "put at its stand-in each tick, solid",
                                                      "steered to its stand-in by its velocity, solid, no gravity"};
            BR_LOG_INFO("[people] the car in his hands: %s (gta_heldcar.txt %d)", kHeldModes[heldMode], heldMode);
            heldCarMode_ = heldMode;
        }
        bool pose = true;
        if (FILE* f = std::fopen("gta_holdpose.txt", "r"); f != nullptr) {
            int value = 1;
            if (std::fscanf(f, "%d", &value) == 1) pose = value != 0;
            std::fclose(f);
        }
        if (pose != holdPose_) BR_LOG_INFO("[people] a held person %s", pose ? "struggles in his hand" : "is put in his hand stiff (gta_holdpose.txt)");
        holdPose_ = pose;
        bool quiet = true;
        if (FILE* f = std::fopen("gta_standin_quiet.txt", "r"); f != nullptr) {
            int value = 1;
            if (std::fscanf(f, "%d", &value) == 1) quiet = value != 0;
            std::fclose(f);
        }
        if (quiet != quiet_)
            BR_LOG_INFO("[people] listing: %s", quiet ? "one already listed stays until 2 m beyond its range"
                                                      : "everyone by their range alone (gta_standin_quiet.txt)");
        quiet_ = quiet;
    }
    struct NearCar {
        int vehicle;
        float distance;
        Vector3 at;
        std::int32_t size;
    };
    std::vector<NearCar> carsAround, helisAround;
    const int own = PED::IS_PED_IN_ANY_VEHICLE(self, FALSE) ? PED::GET_VEHICLE_PED_IS_IN(self, FALSE) : 0;
    const int vehicleCount = carsOn_ ? worldGetAllVehicles(found, kMaxTrackedEntities) : 0;
    for (int i = 0; i < vehicleCount; ++i) {
        const Vehicle v = static_cast<Vehicle>(found[i]);
        if (static_cast<int>(v) == own || !ENTITY::DOES_ENTITY_EXIST(v)) continue;
        const auto known = entries_.find(static_cast<int>(v));
        const bool theirs = known != entries_.end() && known->second.state != people::kFree;
        // A car Prototype wrecked is left alone until it has blown up here; a wreck after that is his to take.
        if (known != entries_.end() && !theirs && (nowMs < known->second.quietUntilMs || (known->second.wreck && !known->second.dead))) continue;
        const Hash model = ENTITY::GET_ENTITY_MODEL(v);
        const bool heli = VEHICLE::IS_THIS_MODEL_A_HELI(model) != 0;
        const bool wrecked = ENTITY::IS_ENTITY_DEAD(v) != 0;
        if (heli && !wrecked) {
            // Helicopters: far further out, in the air - for his lock-on (LT).
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(v, FALSE);
            const float dx = at.x - me.x, dy = at.y - me.y, dz = at.z - me.z;
            const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (!theirs && distance > reach(known, kHeliRange)) continue;
            helisAround.push_back(NearCar{static_cast<int>(v), theirs ? -1.0f : distance, at, 1});
            continue;
        }
        if (!heli && !VEHICLE::IS_THIS_MODEL_A_CAR(model)) continue;   // no bikes, boats, planes or trains
        // Wrecks too - a burnt-out car, a downed helicopter - grabbed and thrown as in Prototype (the human,
        // 11-28: "I need to be able to grab the blown up helicopters and throw them aswell like prototype
        // lets you"; with no stand-in the wreck was only the world feed's box: "the hitbox seems weird").
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(v, FALSE);
        const float dx = at.x - me.x, dy = at.y - me.y, dz = at.z - me.z;
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!theirs && distance > reach(known, kCarRange)) continue;
        Vector3 lo{}, hi{};
        GAMEPLAY::GET_MODEL_DIMENSIONS(model, &lo, &hi);
        const float length = hi.y - lo.y, height = hi.z - lo.z;
        const std::int32_t size = length >= 9.0f ? 3 : length >= 6.2f ? 2 : (length >= 5.3f || height >= 1.9f) ? 1 : 0;
        carsAround.push_back(NearCar{static_cast<int>(v), theirs ? -1.0f : distance, at, size});
    }
    std::sort(carsAround.begin(), carsAround.end(), [](const NearCar& a, const NearCar& b) { return a.distance < b.distance; });
    if (carsAround.size() > static_cast<std::size_t>(people::kCarsMax)) carsAround.resize(people::kCarsMax);
    std::sort(helisAround.begin(), helisAround.end(), [](const NearCar& a, const NearCar& b) { return a.distance < b.distance; });
    if (helisAround.size() > static_cast<std::size_t>(people::kHelisMax)) helisAround.resize(people::kHelisMax);
    for (NearCar& heli : helisAround) {
        heli.size |= 0x100;   // marked: a helicopter (kHeli below)
        carsAround.push_back(heli);
    }

    // The loose objects next to him: Prototype's own props stand in for them, so his grab and throw
    // are Prototype's. Not every object: outdoors only (inside a house it took vases - the human:
    // "the grab also grabs random world objects like vases"), with a body of its own (physics, not
    // attached), kPropMin to kPropMax across. Which prop by its size and shape (protocol.hpp, kProp).
    struct NearProp {
        int object;
        float distance;
        Vector3 base;    // the middle of its base, world
        float local[3];  // ...in its model's space
        std::int32_t kind;
        float radius;    // how far its footprint reaches from the middle (GTA's or its stand-in's, the larger)
    };
    std::vector<NearProp> propsAround;
    static int objects[kMaxObjects];
    const int objectCount = carsOn_ ? worldGetAllObjects(objects, kMaxObjects) : 0;
    // Diagnostic: the objects within reach that are left out, and why (said every 10 s at most).
    int nearby = 0, leftOut[4] = {};   // attached, no physics, indoors, too small or too big
    unsigned leftModel = 0;
    float leftMost = 0.0f, leftDistance = 1e9f;
    for (int i = 0; i < objectCount; ++i) {
        const Object o = static_cast<Object>(objects[i]);
        if (!ENTITY::DOES_ENTITY_EXIST(o)) continue;
        if (std::find(ignoredObjects_.begin(), ignoredObjects_.end(), static_cast<int>(o)) != ignoredObjects_.end()) continue;
        const auto known = entries_.find(static_cast<int>(o));
        const bool theirs = known != entries_.end() && known->second.state != people::kFree;
        if (known != entries_.end() && !theirs && nowMs < known->second.quietUntilMs) continue;
        const Vector3 where = ENTITY::GET_ENTITY_COORDS(o, TRUE);
        const float ox = where.x - me.x, oy = where.y - me.y, oz = where.z - me.z;
        const float roughly = std::sqrt(ox * ox + oy * oy + oz * oz);
        // Far ones out before anything else is asked of GTA: every object of the world went through
        // four more natives each tick (the human, 11-28: "getting a lot of frame dip" while fighting).
        if (!theirs && roughly > kPropRange + kListHysteresis + 4.0f) continue;
        const bool inReach = !theirs && roughly <= kPropRange;
        nearby += inReach ? 1 : 0;
        const int why = theirs ? -1 : ENTITY::IS_ENTITY_ATTACHED(o) ? 0 : !ENTITY::DOES_ENTITY_HAVE_PHYSICS(o) ? 1
                                    : INTERIOR::GET_INTERIOR_FROM_ENTITY(o) != 0 ? 2 : -1;
        Vector3 lo{}, hi{};
        GAMEPLAY::GET_MODEL_DIMENSIONS(ENTITY::GET_ENTITY_MODEL(o), &lo, &hi);
        const float w = hi.x - lo.x, l = hi.y - lo.y, h = hi.z - lo.z;
        const float across = (std::max)(w, l), most = (std::max)(across, h);
        const int left = why >= 0 ? why : (!theirs && (most < kPropMin || most > kPropMax)) ? 3 : -1;
        if (left >= 0) {
            if (inReach) {
                ++leftOut[left];
                if (roughly < leftDistance) {
                    leftDistance = roughly;
                    leftModel = static_cast<unsigned>(ENTITY::GET_ENTITY_MODEL(o));
                    leftMost = most;
                }
            }
            continue;
        }
        const float local[3] = {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, lo.z};
        const Vector3 base = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(o, local[0], local[1], local[2]);
        const float dx = base.x - me.x, dy = base.y - me.y, dz = base.z - me.z;
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!theirs && distance > reach(known, kPropRange)) continue;
        // Large = a dumpster's footprint and height; long and low = a bench; tall = a mailbox.
        const std::int32_t kind = (across >= 1.6f && h >= 1.2f) ? 4 : (across >= 1.3f && h < across) ? 3 : h >= 1.0f ? 2 : most >= 0.8f ? 1 : 0;
        // The stand-in's own footprint: a barrel, a bin and a mailbox ~0.4 m, a bench and a dumpster ~1.1 m.
        static const float kKindRadius[5] = {0.35f, 0.4f, 0.4f, 1.1f, 1.1f};
        const float radius = (std::max)(across * 0.5f, kKindRadius[kind]);
        propsAround.push_back(NearProp{static_cast<int>(o), theirs ? -1.0f : distance, base, {local[0], local[1], local[2]}, kind, radius});
    }
    static std::uint64_t leftSaidMs = 0;
    if (carsOn_ && nowMs - leftSaidMs >= (leftOut[0] + leftOut[1] + leftOut[2] + leftOut[3] > 0 ? 10000u : 30000u)) {
        leftSaidMs = nowMs;
        char nearest[96] = "";
        if (leftModel != 0) std::snprintf(nearest, sizeof(nearest), "; the nearest of those model 0x%08X, %.2f m at most, %.1f m off", leftModel, leftMost, leftDistance);
        BR_LOG_INFO("[people] %d of GTA's %d objects within %.0f m of him, left out: %d attached, %d without physics, %d indoors, %d too small or "
                    "too big%s", nearby, objectCount, kPropRange, leftOut[0], leftOut[1], leftOut[2], leftOut[3], nearest);
    }
    std::sort(propsAround.begin(), propsAround.end(), [](const NearProp& a, const NearProp& b) { return a.distance < b.distance; });
    // No stand-in for an object whose footprint overlaps one that has one (nearest first; held and
    // thrown ones first of all): three of Prototype's props made for the furniture of Michael's yard
    // stood inside each other, its physics pushed them apart all the time, and the human heard a
    // collision sound every 0.7 s with nothing moving (gone with gta_carmirror.txt 0).
    {
        std::vector<NearProp> apart;
        for (const NearProp& one : propsAround) {
            bool overlaps = false;
            for (const NearProp& kept : apart) {
                const float ddx = one.base.x - kept.base.x, ddy = one.base.y - kept.base.y, ddz = one.base.z - kept.base.z;
                if (ddx * ddx + ddy * ddy < (one.radius + kept.radius) * (one.radius + kept.radius) && std::fabs(ddz) < 1.5f) overlaps = true;
            }
            if (overlaps && one.distance >= 0.0f) {
                static std::uint64_t overlapSaidMs = 0;
                if (nowMs - overlapSaidMs >= 10000) {
                    overlapSaidMs = nowMs;
                    BR_LOG_INFO("[people] object %d: no stand-in, it stands where another object's stand-in does", one.object);
                }
                continue;
            }
            apart.push_back(one);
        }
        propsAround.swap(apart);
    }
    if (propsAround.size() > static_cast<std::size_t>(people::kPropsMax)) propsAround.resize(people::kPropsMax);
    if (around.size() + carsAround.size() + propsAround.size() > static_cast<std::size_t>(people::kMax))
        around.resize(people::kMax - carsAround.size() - propsAround.size());

    rows_.clear();
    nearest_ = 1e9f;
    for (const NearCar& one : carsAround) {
        const float gta[3] = {one.at.x, one.at.y, one.at.z};
        float proto[3];
        if (!placement::gtaToProto(gta, proto)) continue;
        const Vector3 forward = ENTITY::GET_ENTITY_FORWARD_VECTOR(one.vehicle);
        const float ahead[3] = {forward.x, forward.y, 0.0f};
        float facing[3] = {0.0f, 0.0f, 1.0f};
        gtaVectorToProto(ahead, facing);
        float length = std::sqrt(facing[0] * facing[0] + facing[2] * facing[2]);
        if (length < 1e-3f) {
            facing[0] = 0.0f;
            facing[2] = length = 1.0f;
        }
        rows_.push_back({one.vehicle, static_cast<std::int32_t>(std::lround(proto[0] * 100.0f)),
                         static_cast<std::int32_t>(std::lround(proto[1] * 100.0f)),
                         static_cast<std::int32_t>(std::lround(proto[2] * 100.0f)),
                         static_cast<std::int32_t>(std::lround(facing[0] / length * 1000.0f)),
                         static_cast<std::int32_t>(std::lround(facing[2] / length * 1000.0f)),
                         people::kCar | ((one.size & 0xFF) << people::kCarSizeShift) | ((one.size & 0x100) != 0 ? people::kHeli : 0)});
        Entry& entry = entries_[one.vehicle];
        if ((one.size & 0x100) != 0 && !entry.car)
            BR_LOG_INFO("[people] helicopter %d listed %.0f m from him: a stand-in for Prototype's lock-on", one.vehicle, one.distance);
        entry.car = true;
        entry.listedMs = nowMs;
    }
    for (const NearProp& one : propsAround) {
        const float gta[3] = {one.base.x, one.base.y, one.base.z};
        float proto[3];
        if (!placement::gtaToProto(gta, proto)) continue;
        const Vector3 forward = ENTITY::GET_ENTITY_FORWARD_VECTOR(one.object);
        const float ahead[3] = {forward.x, forward.y, 0.0f};
        float facing[3] = {0.0f, 0.0f, 1.0f};
        gtaVectorToProto(ahead, facing);
        float length = std::sqrt(facing[0] * facing[0] + facing[2] * facing[2]);
        if (length < 1e-3f) {
            facing[0] = 0.0f;
            facing[2] = length = 1.0f;
        }
        rows_.push_back({one.object, static_cast<std::int32_t>(std::lround(proto[0] * 100.0f)),
                         static_cast<std::int32_t>(std::lround(proto[1] * 100.0f)),
                         static_cast<std::int32_t>(std::lround(proto[2] * 100.0f)),
                         static_cast<std::int32_t>(std::lround(facing[0] / length * 1000.0f)),
                         static_cast<std::int32_t>(std::lround(facing[2] / length * 1000.0f)),
                         people::kProp | (one.kind << people::kPropKindShift)});
        Entry& entry = entries_[one.object];
        if (!entry.prop) {
            entry.prop = true;
            BR_LOG_INFO("[people] object %d (model 0x%08X) listed: Prototype's prop of kind %d stands in for it", one.object,
                        static_cast<unsigned>(ENTITY::GET_ENTITY_MODEL(one.object)), one.kind);
        }
        std::memcpy(entry.base, one.local, sizeof(entry.base));
        entry.listedMs = nowMs;
    }
    for (const Near& one : around) {
        const float gta[3] = {one.at.x, one.at.y, one.at.z};
        float proto[3];
        if (!placement::gtaToProto(gta, proto)) continue;
        const Vector3 forward = ENTITY::GET_ENTITY_FORWARD_VECTOR(one.ped);
        const float ahead[3] = {forward.x, forward.y, 0.0f};
        float facing[3] = {0.0f, 0.0f, 1.0f};
        gtaVectorToProto(ahead, facing);
        const float length = std::sqrt(facing[0] * facing[0] + facing[2] * facing[2]);
        if (length > 1e-3f) {
            facing[0] /= length;
            facing[2] /= length;
        } else {
            facing[0] = 0.0f;
            facing[2] = 1.0f;
        }
        rows_.push_back({one.ped, static_cast<std::int32_t>(std::lround(proto[0] * 100.0f)),
                         static_cast<std::int32_t>(std::lround(proto[1] * 100.0f)),
                         static_cast<std::int32_t>(std::lround(proto[2] * 100.0f)),
                         static_cast<std::int32_t>(std::lround(facing[0] * 1000.0f)),
                         static_cast<std::int32_t>(std::lround(facing[2] * 1000.0f)),
                         (PED::IS_PED_MALE(one.ped) ? 0 : people::kWoman) | (isSoldier(one.ped) ? people::kSoldier : 0)});
        entries_[one.ped].listedMs = nowMs;
        listedPeople()[one.ped] = nowMs;
        if (one.distance >= 0.0f) nearest_ = (std::min)(nearest_, one.distance);
    }
    for (auto it = listedPeople().begin(); it != listedPeople().end();) {
        if (nowMs - it->second > kListedLatelyMs) it = listedPeople().erase(it);
        else ++it;
    }
}

void PeopleMirror::apply(int self, const people::GuestRow& row, Entry& entry, EffectsController* fx, std::uint64_t nowMs) {
    Ped q = static_cast<Ped>(row[0]);
    const std::int32_t state = row[1] & people::kStateMask;
    const bool dead = (row[1] & people::kDead) != 0;
    const float proto[3] = {row[2] * 0.01f, row[3] * 0.01f, row[4] * 0.01f};
    float at[3];
    if (!placement::protoToGta(proto, at)) return;

    if (state != entry.state) {
        BR_LOG_INFO("[people] ped %d: %s -> %s%s at gta (%.1f, %.1f, %.1f)", static_cast<int>(q), stateName(entry.state),
                    stateName(state), dead ? " (dead)" : "", at[0], at[1], at[2]);
        const bool wasHeld = entry.state == people::kHeld;
        if (wasHeld) {
            // Out of his hand, whichever way.
            entry.poseClip = nullptr;
            entry.posedByGuest = false;
            AI::CLEAR_PED_TASKS_IMMEDIATELY(q);
            ENTITY::FREEZE_ENTITY_POSITION(q, FALSE);
            ENTITY::SET_ENTITY_COLLISION(q, TRUE, TRUE);
        }
        if (state == people::kConsumed) {
            crime::attacked(static_cast<int>(q), true);   // a consume is a killing to GTA's police
            if (fx != nullptr) fx->impact({at[0], at[1], at[2]}, 1.0f);
            keepBody(static_cast<int>(q));
            entry.ours = false;
            entry.state = state;
            return;
        }
        if (state == people::kHeld || state == people::kFlung) {
            if (!entry.ours) {
                ENTITY::SET_ENTITY_AS_MISSION_ENTITY(q, TRUE, TRUE);
                PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(q, TRUE);
                entry.ours = true;
            }
        }
        if (state == people::kHeld) {
            crime::attacked(static_cast<int>(q), false);   // seized by him: an assault
            AI::CLEAR_PED_TASKS_IMMEDIATELY(q);
            ENTITY::SET_ENTITY_INVINCIBLE(q, TRUE);   // what kills them is Prototype's to say
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(q, at[0], at[1], at[2], FALSE, FALSE, FALSE);
            ENTITY::SET_ENTITY_COLLISION(q, FALSE, FALSE);
            ENTITY::FREEZE_ENTITY_POSITION(q, TRUE);
        } else {
            ENTITY::SET_ENTITY_INVINCIBLE(q, FALSE);
        }
        entry.thrown = state == people::kFlung && wasHeld;
        if (entry.thrown) {
            // The way out of his hand: the way he faces, until the stand-in's first move says better.
            const Vector3 ahead = ENTITY::GET_ENTITY_FORWARD_VECTOR(self);
            entry.way[0] = ahead.x;
            entry.way[1] = ahead.y;
            entry.peak = 0.0f;
            entry.flyMeasured = false;
            entry.flyDone = false;
            entry.flyFromMs = 0;
        }
        if (state == people::kFlung) ragdoll(q, dead || entry.thrown);
        if (state == people::kFree) {
            // Prototype is done with them. The living get up and are GTA's again.
            Entity e = q;
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(q, FALSE);
            if (entry.ours) ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
            entry.ours = false;
            if (entry.state == people::kFlung) entry.quietUntilMs = nowMs + kQuietMs;
        }
        entry.state = state;
        entry.stateMs = nowMs;
    }
    // He is where they are: his own (unseen) ped must not shove them about. A review, 11-29: this frame only, every
    // tick they are held or flung (TRUE = this frame, as for the cars next to him in update) - once with FALSE it
    // stayed after they were let go.
    if (state == people::kHeld || state == people::kFlung) {
        ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(q, self, TRUE);
        ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(self, q, TRUE);
    }

    // Prototype's soldier stand-in has him as its target in earnest (its own hostile flag): his
    // disguise is blown for it, and it fires on him in Prototype. GTA's officer fights his ped for
    // the picture; what it hits is not counted (hurtByHostile) - the soldier's fire is the damage.
    const bool hostile = state == people::kFree && !dead && (row[1] & people::kHostile) != 0;
    if (hostile != entry.hostile) {
        entry.hostile = hostile;
        BR_LOG_INFO("[people] ped %d: %s", static_cast<int>(q),
                    hostile ? "Prototype's soldier is hostile to him - this officer fights his ped" : "no longer hostile to him");
        if (hostile) {
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(q, TRUE);
            // Not again while it fights him: the soldier's hostile flag flickers (seen 11-29, off and on within a
            // second, over and over) and each new order restarted the officer's aim.
            if (!PED::IS_PED_IN_COMBAT(q, self)) AI::TASK_COMBAT_PED(q, self, 0, 16);
        } else if (!dead && state == people::kFree) {
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(q, FALSE);
            // Called off only when GTA's police are not after him: calling it off while they were left GTA's own
            // police AI, which at low stars only tries to arrest (the human, 11-29: "they stop being as aggressive").
            if (PLAYER::GET_PLAYER_WANTED_LEVEL(PLAYER::PLAYER_ID()) == 0) AI::CLEAR_PED_TASKS(q);
        }
    }

    if (state == people::kHeld) {
        const float facing[3] = {row[5] * 0.001f, 0.0f, row[6] * 0.001f};
        float ahead[3] = {0.0f, 1.0f, 0.0f};
        protoVectorToGta(facing, ahead);
        // A whole body in Prototype: posed by its own joints - Prototype's victim animation itself.
        const std::vector<std::int32_t>* joints = nullptr;
        if (posed_ != nullptr && poser_) {
            for (const auto& one : *posed_)
                if (!one.empty() && one[0] == row[0]) joints = &one;
        }
        if (joints != nullptr) {
            const std::vector<std::int32_t> own(joints->begin() + 1, joints->end());
            const bool done = poser_(static_cast<int>(q), own, nowMs);
            if (done != entry.posedByGuest) {
                BR_LOG_INFO("[people] ped %d in his hand: %s", static_cast<int>(q),
                            done ? "posed by its own joints from Prototype (its victim animation)" : "its joints did not pose it - GTA's clips");
                if (done && entry.poseClip != nullptr) AI::CLEAR_PED_TASKS_IMMEDIATELY(q);
                entry.poseClip = nullptr;
            }
            entry.posedByGuest = done;
            if (done) return;
        } else if (entry.posedByGuest) {
            entry.posedByGuest = false;
            BR_LOG_INFO("[people] ped %d in his hand: no joints from Prototype now - GTA's clips", static_cast<int>(q));
        }
        // Where the stand-in is, turned as it is: Prototype moves its victim with his hand, it does
        // not swing (a ragdoll hung from his hand was tried: seen in the real games, the body was
        // whipped over his head when he lifted it).
        // The stand-in's place is his hand, and his hand has them by the neck (seen in the real
        // games with the person's hips put there: his hand at their belt, the body a head too high).
        // So how the body lies depends on how high his hand is over the ground: high = it hangs;
        // low (his executions: he forces them down before he consumes them) = it kneels, or lies,
        // under his hand - seen with a hanging body there: waist-deep in the pavement.
        // GTA's clips for all three: stand-ins for the poses of Prototype's victim.
        float ground = at[2] - 10.0f;
        if (float gz = 0.0f; GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(at[0], at[1], at[2] + 0.5f, &gz, FALSE)) ground = gz;
        const float handUp = at[2] - ground;
        float z = at[2] - kNeckAboveHips;
        const char* dict = "move_fall";
        const char* clip = "fall_high";
        // With some give, or a hand that bobs about one height has them up and down (seen: `hangs`
        // and `kneels` in turn, several times a second, while he ran with one).
        const bool wasDown = entry.poseClip != nullptr && std::strcmp(entry.poseClip, "fall_high") != 0;
        if (handUp < (wasDown ? kHangsFrom + 0.25f : kHangsFrom)) {
            z = ground + kHipsAboveGround;
            if (handUp > kKneelsFrom) {
                dict = "random@arrests@busted";
                clip = "idle_a";
            } else {
                dict = "dead";
                clip = "dead_a";
            }
        }
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(q, at[0], at[1], z, FALSE, FALSE, FALSE);
        if (std::fabs(ahead[0]) + std::fabs(ahead[1]) > 1e-3f) {
            ENTITY::SET_ENTITY_HEADING(q, std::atan2(-ahead[0], ahead[1]) * 57.29578f);
        }
        if (holdPose_) {
            STREAMING::REQUEST_ANIM_DICT(const_cast<char*>(dict));
            if (STREAMING::HAS_ANIM_DICT_LOADED(const_cast<char*>(dict)) && nowMs - entry.poseMs > 250 &&
                (clip != entry.poseClip || !ENTITY::IS_ENTITY_PLAYING_ANIM(q, const_cast<char*>(dict), const_cast<char*>(clip), 3))) {
                if (clip != entry.poseClip) {
                    BR_LOG_INFO("[people] ped %d in his hand: %s (his hand %.2f m over the ground)", static_cast<int>(q),
                                handUp >= kHangsFrom ? "hangs" : handUp > kKneelsFrom ? "kneels" : "lies", handUp);
                }
                entry.poseMs = nowMs;
                entry.poseClip = clip;
                AI::TASK_PLAY_ANIM(q, const_cast<char*>(dict), const_cast<char*>(clip), 6.0f, -6.0f, -1, 1, 0.0f, FALSE, FALSE, FALSE);
            }
        }
    } else if (state == people::kFlung && entry.thrown) {
        // Thrown: the stand-in's own flight (Prototype's throw), until the body hits something of
        // Los Santos or the stand-in comes down; GTA's own ragdoll from there. Prototype throws
        // far and flat (seen with Prototype alone: ~30 m/s, a charged throw ~35, rising ~3 m/s
        // and slowing ~3.6 m/s^2 - 92 and 154 m), which a launch left to GTA's gravity cuts to a
        // third. The velocity is how far the stand-in went over at least kThrowWindowMs: the
        // guest's 40 ms samples of one throw ran 23 to 38 m/s around an even 30.
        if (!entry.flyDone && nowMs - entry.stateMs <= kThrowFollowMs) {
            const float going[3] = {row[7] * 0.01f, row[8] * 0.01f, row[9] * 0.01f};
            float v[3] = {0.0f, 0.0f, 0.0f};
            protoVectorToGta(going, v);
            const float along = std::sqrt(v[0] * v[0] + v[1] * v[1]);
            if (along > 3.0f && along > entry.peak && along <= kFollowMaxSpeed) {
                entry.peak = along;
                entry.way[0] = v[0] / along;
                entry.way[1] = v[1] / along;
            }
            if (entry.flyFromMs == 0) {
                entry.flyFromMs = nowMs;
                std::memcpy(entry.flyFrom, at, sizeof(entry.flyFrom));
            }
            const std::uint64_t took = nowMs - entry.flyFromMs;
            if (took >= (entry.flyMeasured ? kThrowWindowMs : kThrowMeasureMs)) {
                const float dt = static_cast<float>(took) * 0.001f;
                float fly[3];
                for (int k = 0; k < 3; ++k) fly[k] = (at[k] - entry.flyFrom[k]) / dt;
                const float flat = std::sqrt(fly[0] * fly[0] + fly[1] * fly[1]);
                if (flat <= kFollowMaxSpeed) {
                    if (flat >= kThrowMeasured) {
                        std::memcpy(entry.fly, fly, sizeof(entry.fly));
                        if (!entry.flyMeasured) {
                            BR_LOG_INFO("[people] ped %d thrown, %llu ms on: at the stand-in's own speed, (%.1f, %.1f, %.1f) m/s",
                                        static_cast<int>(q), static_cast<unsigned long long>(nowMs - entry.stateMs), fly[0], fly[1], fly[2]);
                        }
                        entry.flyMeasured = true;
                    } else if (entry.flyMeasured) {
                        entry.flyDone = true;
                        BR_LOG_INFO("[people] ped %d thrown: the stand-in came down %llu ms on (%.1f m/s); GTA's from here",
                                    static_cast<int>(q), static_cast<unsigned long long>(nowMs - entry.stateMs), flat);
                    }
                }
                if (took >= kThrowWindowMs) {
                    entry.flyFromMs = nowMs;
                    std::memcpy(entry.flyFrom, at, sizeof(entry.flyFrom));
                }
            }
            if (!PED::IS_PED_RAGDOLL(q) && !ENTITY::IS_ENTITY_DEAD(q)) PED::SET_PED_TO_RAGDOLL(q, 6000, 6000, 0, FALSE, FALSE, FALSE);
            // Hit something here: it lost half the speed it was given last tick.
            if (entry.flyMeasured && !entry.flyDone && nowMs - entry.stateMs > kThrowWindowMs) {
                const Vector3 has = ENTITY::GET_ENTITY_VELOCITY(q);
                const float hasFlat = std::sqrt(has.x * has.x + has.y * has.y);
                const float gave = std::sqrt(entry.flySet[0] * entry.flySet[0] + entry.flySet[1] * entry.flySet[1]);
                if (gave > kThrowMeasured && hasFlat < gave * 0.5f) {
                    entry.flyDone = true;
                    BR_LOG_INFO("[people] ped %d thrown: hit something of Los Santos %llu ms on (%.1f of %.1f m/s); GTA's from here",
                                static_cast<int>(q), static_cast<unsigned long long>(nowMs - entry.stateMs), hasFlat, gave);
                }
            }
            if (!entry.flyDone) {
                if (entry.flyMeasured) std::memcpy(entry.flySet, entry.fly, sizeof(entry.flySet));
                else if (nowMs - entry.stateMs <= kThrowLaunchMs) {
                    entry.flySet[0] = entry.way[0] * kThrowSpeed;
                    entry.flySet[1] = entry.way[1] * kThrowSpeed;
                    entry.flySet[2] = kThrowLift;
                } else {
                    entry.flyDone = true;   // never flew in Prototype: the bridge's launch, then GTA's
                }
                if (!entry.flyDone) ENTITY::SET_ENTITY_VELOCITY(q, entry.flySet[0], entry.flySet[1], entry.flySet[2]);
            }
        }
    } else if (state == people::kFlung) {
        // Knocked away by a blow or a shove: the way and speed the stand-in was sent, for the first
        // moments; GTA's own ragdoll falls from there. Driven along the stand-in's flight every tick
        // (its velocity plus a pull towards it) the body never fell under its own weight - seen in
        // the real games: "they are just floaty how they fall".
        if (nowMs - entry.stateMs <= kKnockLaunchMs) {
            const float going[3] = {row[7] * 0.01f, row[8] * 0.01f, row[9] * 0.01f};
            float v[3] = {0.0f, 0.0f, 0.0f};
            protoVectorToGta(going, v);
            const float speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (speed > kKnockMaxSpeed) {
                for (float& c : v) c *= kKnockMaxSpeed / speed;
            }
            if (!PED::IS_PED_RAGDOLL(q) && !ENTITY::IS_ENTITY_DEAD(q)) ragdoll(q, dead);
            // Only ever faster than it already goes: the push, not a brake on its fall.
            const Vector3 has = ENTITY::GET_ENTITY_VELOCITY(q);
            if (v[0] * v[0] + v[1] * v[1] > has.x * has.x + has.y * has.y) {
                ENTITY::SET_ENTITY_VELOCITY(q, v[0], v[1], (std::max)(v[2], has.z));
            }
        } else if (!PED::IS_PED_RAGDOLL(q) && !ENTITY::IS_ENTITY_DEAD(q) && nowMs - entry.stateMs <= kKnockLaunchMs + 100) {
            ragdoll(q, dead);
        }
    }
    // Dead in Prototype is dead here - but not while he still holds them (that is his consume),
    // and a thrown one not before they are on their way.
    const bool leaving = entry.thrown && state == people::kFlung && nowMs - entry.stateMs <= kThrowLaunchMs;
    if (dead && !entry.dead && state != people::kHeld && !leaving) {
        entry.dead = true;
        if (!ENTITY::IS_ENTITY_DEAD(q)) ENTITY::SET_ENTITY_HEALTH(q, 0);
        crime::attacked(static_cast<int>(q), true);
        BR_LOG_INFO("[people] ped %d: killed by Mercer (%s)", static_cast<int>(q), stateName(state));
    }
}

// A car in Prototype's hands: over his head it is put where the stand-in is, every tick; thrown, it
// is given the stand-in's velocity while it leaves his hands and is GTA's own body from then on
// (GTA has the world it flies through, Prototype only the part near him); what Prototype wrecks
// blows up here.
void PeopleMirror::applyCar(const people::GuestRow& row, Entry& entry, std::uint64_t nowMs) {
    Vehicle v = static_cast<Vehicle>(row[0]);
    const std::int32_t state = row[1] & people::kStateMask;
    const bool dead = (row[1] & people::kDead) != 0;
    const float proto[3] = {row[2] * 0.01f, row[3] * 0.01f, row[4] * 0.01f};
    float at[3];
    if (!placement::protoToGta(proto, at)) return;

    if (state != entry.state) {
        BR_LOG_INFO("[people] car %d: %s -> %s%s at gta (%.1f, %.1f, %.1f)", static_cast<int>(v), stateName(entry.state),
                    stateName(state), dead ? " (dead)" : "", at[0], at[1], at[2]);
        if ((state == people::kHeld || state == people::kFlung) && !entry.ours) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(v, TRUE, TRUE);
            entry.ours = true;
        }
        if (state == people::kHeld) {
            // Solid (modes 2 and 3), never against his own ped: below, every tick.
            if (heldCarMode_ == 2) {
                ENTITY::SET_ENTITY_COLLISION(v, TRUE, TRUE);
            } else {
                ENTITY::SET_ENTITY_COLLISION(v, FALSE, FALSE);
            }
            if (heldCarMode_ == 3) {
                ENTITY::SET_ENTITY_COLLISION(v, TRUE, TRUE);
                ENTITY::SET_ENTITY_HAS_GRAVITY(v, FALSE);
            } else if (heldCarMode_ != 1) {
                ENTITY::FREEZE_ENTITY_POSITION(v, TRUE);
            }
        } else if (entry.state == people::kHeld) {
            ENTITY::SET_ENTITY_HAS_GRAVITY(v, TRUE);
            if (ENTITY::IS_ENTITY_ATTACHED(v)) ENTITY::DETACH_ENTITY(v, TRUE, TRUE);
            ENTITY::FREEZE_ENTITY_POSITION(v, FALSE);
            ENTITY::SET_ENTITY_COLLISION(v, TRUE, TRUE);
        }
        if (state == people::kFlung && entry.state == people::kHeld) {
            entry.way[0] = at[0];   // where it left his hands
            entry.way[1] = at[1];
            entry.thrown = true;
        }
        if (state == people::kFree) {
            Entity e = v;
            if (entry.ours) ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
            entry.ours = false;
            if (entry.state == people::kFlung) entry.quietUntilMs = nowMs + kQuietMs;
        }
        entry.state = state;
        entry.stateMs = nowMs;
        entry.peak = 0.0f;
    }
    // A solid car in his hands (gta_heldcar 2, 3) is not stopped by his own ped. A review, 11-29: this frame only,
    // every tick it is held or thrown out of his hands (once with FALSE it stayed after the car was let go).
    if ((state == people::kHeld || (state == people::kFlung && entry.thrown)) && (heldCarMode_ == 2 || heldCarMode_ == 3)) {
        if (self_ != 0) {
            ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(v, self_, TRUE);
            ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(self_, v, TRUE);
        }
    }

    if (state == people::kHeld) {
        const float facing[3] = {row[5] * 0.001f, 0.0f, row[6] * 0.001f};
        float ahead[3] = {0.0f, 1.0f, 0.0f};
        protoVectorToGta(facing, ahead);
        const float heading =std::fabs(ahead[0]) + std::fabs(ahead[1]) > 1e-3f ? std::atan2(-ahead[0], ahead[1]) * 57.29578f
                                                                                  : ENTITY::GET_ENTITY_HEADING(v);
        if (heldCarMode_ == 1 && self_ != 0 && ENTITY::DOES_ENTITY_EXIST(self_)) {
            // Attached at the stand-in's place, in his ped's own frame (re-attached each tick: the offset follows Prototype).
            const Vector3 off = ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS(self_, at[0], at[1], at[2]);
            const float rel = heading - ENTITY::GET_ENTITY_HEADING(self_);
            ENTITY::ATTACH_ENTITY_TO_ENTITY(v, self_, -1, off.x, off.y, off.z, 0.0f, 0.0f, rel, FALSE, FALSE, FALSE, FALSE, 2, TRUE);
            ENTITY::SET_ENTITY_VISIBLE(v, TRUE, FALSE);   // his own ped is hidden, and what hangs on it with it
        } else if (heldCarMode_ == 3) {
            // No warp: GTA clears the ambient cars and people a warped vehicle lands in (seen 11-29). The car is
            // given the velocity that takes it to the stand-in's place within a tick, and turned to its heading.
            if (ENTITY::IS_ENTITY_ATTACHED(v)) ENTITY::DETACH_ENTITY(v, FALSE, FALSE);
            if (ENTITY::IS_ENTITY_STATIC(v)) ENTITY::FREEZE_ENTITY_POSITION(v, FALSE);
            const Vector3 p = ENTITY::GET_ENTITY_COORDS(v, TRUE);
            const float gap = (std::max)(0.008f, (std::min)(0.05f, static_cast<float>(nowMs - entry.steerMs) * 0.001f));
            entry.steerMs = nowMs;
            float vel[3] = {(at[0] - p.x) * 0.9f / gap, (at[1] - p.y) * 0.9f / gap, (at[2] - p.z) * 0.9f / gap};
            const float speed = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
            if (speed > 80.0f) for (float& c : vel) c *= 80.0f / speed;
            const float apart = std::sqrt((at[0] - p.x) * (at[0] - p.x) + (at[1] - p.y) * (at[1] - p.y) + (at[2] - p.z) * (at[2] - p.z));
            if (apart > 8.0f) {
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(v, at[0], at[1], at[2], FALSE, FALSE, FALSE);   // lost: put back once
            } else {
                ENTITY::SET_ENTITY_VELOCITY(v, vel[0], vel[1], vel[2]);
            }
            ENTITY::SET_ENTITY_ROTATION(v, 0.0f, 0.0f, heading, 2, TRUE);
        } else {
            if (ENTITY::IS_ENTITY_ATTACHED(v)) ENTITY::DETACH_ENTITY(v, FALSE, FALSE);
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(v, at[0], at[1], at[2], FALSE, FALSE, FALSE);
            ENTITY::SET_ENTITY_HEADING(v, heading);
        }
    } else if (state == people::kFlung && nowMs - entry.stateMs <= kCarLaunchMs) {
        const float going[3] = {row[7] * 0.01f, row[8] * 0.01f, row[9] * 0.01f};
        float velocity[3] = {0.0f, 0.0f, 0.0f};
        protoVectorToGta(going, velocity);
        // The stand-in's speed is measured between ticks and jumps about (seen: 20 to 32 m/s within
        // the first half second of one throw), so the car gets its direction now at the fastest it
        // has been.
        const float speed = std::sqrt(velocity[0] * velocity[0] + velocity[1] * velocity[1] + velocity[2] * velocity[2]);
        entry.peak = (std::min)(kFollowMaxSpeed, (std::max)(entry.peak, speed));
        if (speed > 1.0f) {
            for (float& c : velocity) c *= entry.peak / speed;
            ENTITY::SET_ENTITY_VELOCITY(v, velocity[0], velocity[1], velocity[2]);
        }
    }
    // Wrecked in Prototype (a thrown car that came down): it blows up here when it comes down here.
    if (dead && !entry.wreck && state != people::kHeld) {
        entry.wreck = true;
        entry.wreckMs = nowMs;
        BR_LOG_INFO("[people] car %d: wrecked by Mercer's throw in Prototype", static_cast<int>(v));
    }
}

// A loose object in Prototype's hands: held, it is put where the stand-in is (the stand-in's place
// is the middle of its base), every tick; thrown, it is given the stand-in's velocity while it
// leaves his hands and is GTA's own body from then on - or, one GTA holds fixed (a bench), it goes
// where the stand-in goes until the stand-in rests.
void PeopleMirror::applyProp(int self, const people::GuestRow& row, Entry& entry, std::uint64_t nowMs) {
    Object o = static_cast<Object>(row[0]);
    const std::int32_t state = row[1] & people::kStateMask;
    const float proto[3] = {row[2] * 0.01f, row[3] * 0.01f, row[4] * 0.01f};
    float at[3];
    if (!placement::protoToGta(proto, at)) return;
    if (state != entry.state) {
        BR_LOG_INFO("[people] object %d: %s -> %s at gta (%.1f, %.1f, %.1f)", static_cast<int>(o), stateName(entry.state), stateName(state),
                    at[0], at[1], at[2]);
        if ((state == people::kHeld || state == people::kFlung) && !entry.ours) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
            entry.ours = true;
        }
        if (state == people::kHeld) unkeep(static_cast<int>(o));
        if (state == people::kHeld && entry.state == people::kFree) {
            const Vector3 h = ENTITY::GET_ENTITY_COORDS(o, FALSE);
            entry.home[0] = h.x, entry.home[1] = h.y, entry.home[2] = h.z;
        }
        if (state == people::kHeld) {
            // GTA's street furniture stands fixed (a bench stayed in the air where it left his hands,
            // 0 m/s): its physics only wakes when unfrozen if it was told so before.
            OBJECT::SET_ACTIVATE_OBJECT_PHYSICS_AS_SOON_AS_IT_IS_UNFROZEN(o, TRUE);
            ENTITY::SET_ENTITY_COLLISION(o, FALSE, FALSE);
            ENTITY::FREEZE_ENTITY_POSITION(o, TRUE);
        } else if (entry.state == people::kHeld) {
            // It leaves his hands where his own (unseen) ped stands: that must not stop it (below, every
            // tick), and a frozen object let go has its physics asleep until it is woken.
            ENTITY::FREEZE_ENTITY_POSITION(o, FALSE);
            ENTITY::SET_ENTITY_COLLISION(o, TRUE, TRUE);
            ENTITY::SET_ENTITY_DYNAMIC(o, TRUE);
            ROPE::ACTIVATE_PHYSICS(o);
        }
        if (state == people::kFree) {
            if (entry.follows) {
                // Where the stand-in came to rest (followed to the last flung row), lying as it lies:
                // upright, it is put on GTA's ground; on its side or upside down it stays as Prototype
                // left it.
                const bool upright = entry.turnMs == 0 || entry.turn[8] > 0.9f;
                ENTITY::FREEZE_ENTITY_POSITION(o, FALSE);
                ENTITY::SET_ENTITY_COLLISION(o, TRUE, TRUE);
                if (upright) OBJECT::PLACE_OBJECT_ON_GROUND_PROPERLY(o);
                const Vector3 rest = ENTITY::GET_ENTITY_COORDS(o, FALSE);
                const Vector3 lies = ENTITY::GET_ENTITY_ROTATION(o, 2);
                BR_LOG_INFO("[people] object %d: set down where the stand-in came to rest, gta (%.1f, %.1f, %.1f), %s (pitch %.0f, roll "
                            "%.0f)",
                            static_cast<int>(o), rest.x, rest.y, rest.z, upright ? "upright" : "lying as the stand-in lies", lies.x, lies.y);
            }
            if (entry.state == people::kFlung) {
                const Vector3 r = ENTITY::GET_ENTITY_COORDS(o, FALSE);
                Rested rest;
                rest.object = static_cast<int>(o);
                rest.at[0] = r.x, rest.at[1] = r.y, rest.at[2] = r.z;
                std::memcpy(rest.home, entry.home, sizeof(rest.home));
                rest.sinceMs = rest.saidMs = nowMs;
                rested_.push_back(rest);
            }
            Entity e = o;
            if (entry.ours && entry.state == people::kFlung) {
                keepThrown(static_cast<int>(o));   // stays ours, where Prototype left it
            } else if (entry.ours) {
                ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
            }
            entry.ours = false;
            if (entry.state == people::kFlung) entry.quietUntilMs = nowMs + kQuietMs;
        }
        entry.state = state;
        entry.stateMs = nowMs;
        entry.peak = 0.0f;
        entry.gtaPeak = 0.0f;
        entry.thrown = false;
        entry.follows = false;
        entry.turnSaid = false;
        entry.spinSetMs = 0;
        if (state == people::kHeld) {
            entry.turnMs = 0;
            std::fill(std::begin(entry.pastTurnMs), std::end(entry.pastTurnMs), 0);
        }
    }
    // A review, 11-29: not against his own ped this frame, every tick it is held or flung (TRUE = this frame; once
    // with FALSE it stayed after it came to rest).
    if (state == people::kHeld || state == people::kFlung) {
        ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(o, self, TRUE);
        ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(self, o, TRUE);
    }
    // How the stand-in is turned (ServerFrame.turned), as GTA axes: its forward is GTA's +y of the
    // object, its up GTA's +z, and x = y cross z. A new turn also gives how fast it spins.
    bool turned = false;
    if (turned_ != nullptr && (state == people::kHeld || state == people::kFlung)) {
        for (const people::TurnRow& t : *turned_) {
            if (t[0] != row[0]) continue;
            const float fwd[3] = {t[1] * 0.001f, t[2] * 0.001f, t[3] * 0.001f}, up[3] = {t[4] * 0.001f, t[5] * 0.001f, t[6] * 0.001f};
            float y[3], z[3];
            if (!protoVectorToGta(fwd, y) || !protoVectorToGta(up, z)) break;
            const auto norm = [](float v[3]) {
                const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                if (l < 1e-4f) return false;
                for (int k = 0; k < 3; ++k) v[k] /= l;
                return true;
            };
            if (!norm(y)) break;
            const float d = z[0] * y[0] + z[1] * y[1] + z[2] * y[2];
            for (int k = 0; k < 3; ++k) z[k] -= d * y[k];
            if (!norm(z)) break;
            const float x[3] = {y[1] * z[2] - y[2] * z[1], y[2] * z[0] - y[0] * z[2], y[0] * z[1] - y[1] * z[0]};
            const float now[9] = {x[0], y[0], z[0], x[1], y[1], z[1], x[2], y[2], z[2]};   // rows of the matrix with columns x, y, z
            bool same = entry.turnMs != 0;
            for (int k = 0; k < 9 && same; ++k) same = std::fabs(now[k] - entry.turn[k]) < 1e-4f;
            if (!same) {
                // The spin: the turn from the oldest kept turn 60 - 160 ms back to this one (now *
                // then^T, as an axis and an angle) over the time between. Two turns in a row are a
                // tick or two apart and gave 1.2 - 7.7 rad/s for one steady throw.
                const float* then = nullptr;
                std::uint64_t thenMs = 0;
                for (int h = 0; h < kTurnHistory; ++h) {
                    const std::uint64_t ms = entry.pastTurnMs[h];
                    if (ms == 0 || nowMs <= ms || nowMs - ms < 60 || nowMs - ms > 160) continue;
                    if (then == nullptr || ms < thenMs) then = entry.pastTurn[h], thenMs = ms;
                }
                if (then == nullptr && entry.turnMs != 0 && nowMs > entry.turnMs && nowMs - entry.turnMs < 250)
                    then = entry.turn, thenMs = entry.turnMs;   // not enough kept yet: the last one
                if (then != nullptr) {
                    float r[9];
                    for (int i = 0; i < 3; ++i)
                        for (int j = 0; j < 3; ++j)
                            r[i * 3 + j] = now[i * 3] * then[j * 3] + now[i * 3 + 1] * then[j * 3 + 1] + now[i * 3 + 2] * then[j * 3 + 2];
                    const float c = (std::max)(-1.0f, (std::min)(1.0f, (r[0] + r[4] + r[8] - 1.0f) * 0.5f));
                    const float angle = std::acos(c), s = std::sin(angle);
                    const float dt = static_cast<float>(nowMs - thenMs) * 0.001f;
                    if (angle < 1e-3f) {
                        entry.spin[0] = entry.spin[1] = entry.spin[2] = 0.0f;
                    } else if (s > 1e-3f) {
                        const float k = angle / (2.0f * s * dt);
                        entry.spin[0] = (r[7] - r[5]) * k;
                        entry.spin[1] = (r[2] - r[6]) * k;
                        entry.spin[2] = (r[3] - r[1]) * k;
                    }
                }
                std::memcpy(entry.pastTurn[entry.pastTurnNext], now, sizeof(now));
                entry.pastTurnMs[entry.pastTurnNext] = nowMs;
                entry.pastTurnNext = (entry.pastTurnNext + 1) % kTurnHistory;
                std::memcpy(entry.turn, now, sizeof(now));
                entry.turnMs = nowMs;
            }
            turned = true;
            break;
        }
    }
    // The stand-in's turn on GTA's object (a quaternion from the matrix with columns x, y, z).
    const auto turnAsStandIn = [&]() {
        const float* m = entry.turn;
        float q[4];   // x, y, z, w
        const float trace = m[0] + m[4] + m[8];
        if (trace > 0.0f) {
            const float s = std::sqrt(trace + 1.0f) * 2.0f;
            q[3] = 0.25f * s, q[0] = (m[7] - m[5]) / s, q[1] = (m[2] - m[6]) / s, q[2] = (m[3] - m[1]) / s;
        } else if (m[0] > m[4] && m[0] > m[8]) {
            const float s = std::sqrt(1.0f + m[0] - m[4] - m[8]) * 2.0f;
            q[3] = (m[7] - m[5]) / s, q[0] = 0.25f * s, q[1] = (m[1] + m[3]) / s, q[2] = (m[2] + m[6]) / s;
        } else if (m[4] > m[8]) {
            const float s = std::sqrt(1.0f + m[4] - m[0] - m[8]) * 2.0f;
            q[3] = (m[2] - m[6]) / s, q[0] = (m[1] + m[3]) / s, q[1] = 0.25f * s, q[2] = (m[5] + m[7]) / s;
        } else {
            const float s = std::sqrt(1.0f + m[8] - m[0] - m[4]) * 2.0f;
            q[3] = (m[3] - m[1]) / s, q[0] = (m[2] + m[6]) / s, q[1] = (m[5] + m[7]) / s, q[2] = 0.25f * s;
        }
        ENTITY::SET_ENTITY_QUATERNION(o, q[0], q[1], q[2], q[3]);
        if (!entry.turnSaid) {
            // Once a hold: does GTA's object face the way the stand-in does?
            entry.turnSaid = true;
            const Vector3 f = ENTITY::GET_ENTITY_FORWARD_VECTOR(o);
            const float dot = f.x * m[1] + f.y * m[4] + f.z * m[7];
            BR_LOG_INFO("[people] object %d turned as its stand-in: its forward %.0f deg off the stand-in's", static_cast<int>(o),
                        std::acos((std::max)(-1.0f, (std::min)(1.0f, dot))) * 57.29578f);
        }
    };

    // Its base's middle where the stand-in is, turned its way: turned first, then moved by what is left.
    const auto putAtStandIn = [&]() {
        if (turned) {
            turnAsStandIn();
        } else {
            const float facing[3] = {row[5] * 0.001f, 0.0f, row[6] * 0.001f};
            float ahead[3] = {0.0f, 1.0f, 0.0f};
            protoVectorToGta(facing, ahead);
            if (std::fabs(ahead[0]) + std::fabs(ahead[1]) > 1e-3f) ENTITY::SET_ENTITY_HEADING(o, std::atan2(-ahead[0], ahead[1]) * 57.29578f);
        }
        const Vector3 origin = ENTITY::GET_ENTITY_COORDS(o, FALSE);
        const Vector3 base = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(o, entry.base[0], entry.base[1], entry.base[2]);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(o, origin.x + at[0] - base.x, origin.y + at[1] - base.y, origin.z + at[2] - base.z, FALSE,
                                            FALSE, FALSE);
    };
    if (state == people::kHeld || (state == people::kFlung && entry.follows)) {
        putAtStandIn();
    } else if (state == people::kFlung && nowMs - entry.stateMs <= kCarLaunchMs) {
        const float going[3] = {row[7] * 0.01f, row[8] * 0.01f, row[9] * 0.01f};
        float velocity[3] = {0.0f, 0.0f, 0.0f};
        protoVectorToGta(going, velocity);
        const float speed = std::sqrt(velocity[0] * velocity[0] + velocity[1] * velocity[1] + velocity[2] * velocity[2]);
        entry.peak = (std::min)(kFollowMaxSpeed, (std::max)(entry.peak, speed));
        if (speed > 1.0f) {
            for (float& c : velocity) c *= entry.peak / speed;
            ENTITY::SET_ENTITY_VELOCITY(o, velocity[0], velocity[1], velocity[2]);
        }
        if (turned) {
            if (entry.spinSetMs != 0) {
                // A tick after the spin was given: does GTA's body keep it (or cap it)?
                const Vector3 w = ENTITY::GET_ENTITY_ROTATION_VELOCITY(o);
                const float asked = std::sqrt(entry.spin[0] * entry.spin[0] + entry.spin[1] * entry.spin[1] + entry.spin[2] * entry.spin[2]);
                BR_LOG_INFO("[people] object %d spin: asked %.1f rad/s, GTA's body has %.1f rad/s %llu ms later (%.1f, %.1f, %.1f)",
                            static_cast<int>(o), asked, std::sqrt(w.x * w.x + w.y * w.y + w.z * w.z),
                            static_cast<unsigned long long>(nowMs - entry.spinSetMs), w.x, w.y, w.z);
            }
            // It leaves his hands turned as the stand-in is and spinning as it spins; GTA's body
            // tumbles on from there.
            turnAsStandIn();
            setAngularVelocity(o, entry.spin);
            entry.spinSetMs = nowMs;
        }
        const Vector3 gtaGoing = ENTITY::GET_ENTITY_VELOCITY(o);
        entry.gtaPeak = (std::max)(entry.gtaPeak, std::sqrt(gtaGoing.x * gtaGoing.x + gtaGoing.y * gtaGoing.y + gtaGoing.z * gtaGoing.z));
        if (entry.gtaPeak < 0.5f && speed > 1.0f && nowMs - entry.stateMs >= 60) {
            // GTA holds it fixed (street furniture: a bench took 0 m/s and hung in the air where it
            // left his hands, woken or pushed): the flight is Prototype's alone, so it goes where the
            // stand-in goes until the stand-in comes to rest.
            entry.follows = true;
            ENTITY::SET_ENTITY_COLLISION(o, FALSE, FALSE);
            ENTITY::FREEZE_ENTITY_POSITION(o, TRUE);
            putAtStandIn();
            BR_LOG_INFO("[people] object %d: GTA holds it fixed - it follows the stand-in's flight", static_cast<int>(o));
        }
    } else if (state == people::kFlung && !entry.thrown) {
        entry.thrown = true;
        const Vector3 going = ENTITY::GET_ENTITY_VELOCITY(o);
        const Vector3 spin = ENTITY::GET_ENTITY_ROTATION_VELOCITY(o);
        BR_LOG_INFO("[people] object %d thrown at the stand-in's own speed (%.1f m/s at most; GTA's object took %.1f m/s); GTA's from "
                    "here (going %.1f m/s now); the stand-in spun (%.1f, %.1f, %.1f) rad/s, GTA's object spins (%.1f, %.1f, %.1f)",
                    static_cast<int>(o), entry.peak, entry.gtaPeak, std::sqrt(going.x * going.x + going.y * going.y + going.z * going.z),
                    entry.spin[0], entry.spin[1], entry.spin[2], spin.x, spin.y, spin.z);
    }
    // In flight, for the log: how GTA's object is turned, every 200 ms for 1.6 s (its tumble).
    if (state == people::kFlung && nowMs - entry.stateMs <= 1600 && nowMs - entry.flightSaidMs >= 200) {
        entry.flightSaidMs = nowMs;
        const Vector3 r = ENTITY::GET_ENTITY_ROTATION(o, 2);
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(o, FALSE);
        BR_LOG_INFO("[people] object %d in flight, %llu ms: gta (%.1f, %.1f, %.1f), pitch %.0f roll %.0f yaw %.0f (%s)", static_cast<int>(o),
                    static_cast<unsigned long long>(nowMs - entry.stateMs), p.x, p.y, p.z, r.x, r.y, r.z,
                    entry.follows ? "following the stand-in" : turned ? "launched" : "GTA's");
    }
}

void PeopleMirror::update(int self, bool following, const std::vector<people::GuestRow>& guest, EffectsController* fx,
                          std::uint64_t nowMs) {
    self_ = self;
    if (!following || self == 0 || !ENTITY::DOES_ENTITY_EXIST(self) || !placement::anchoredReady()) {
        if (on_ || !entries_.empty()) {
            for (auto& [ped, entry] : entries_) letGo(ped, entry, "no takeover");
            entries_.clear();
            rows_.clear();
            cars_.clear();
            props_.clear();
            releaseKept();
            BR_LOG_INFO("[people] the mirror is off");
        }
        on_ = false;
        nearest_ = 1e9f;
        return;
    }
    if (!on_) {
        BR_LOG_INFO("[people] the mirror is on: people on foot within %.0f m of him and cars within %.0f m, %d at most (%d cars)", kRange,
                    kCarRange, people::kMax, people::kCarsMax);
    }
    on_ = true;

    // What Prototype says of its stand-ins, done to the people they stand for. Only people we
    // listed ourselves: an id from another session names somebody else.
    int held = 0, flung = 0;
    for (const people::GuestRow& row : guest) {
        const auto found = entries_.find(row[0]);
        if (found == entries_.end()) continue;
        Entry& entry = found->second;
        entry.guestMs = nowMs;
        if (entry.state == people::kConsumed) continue;   // already gone here
        if (!ENTITY::DOES_ENTITY_EXIST(row[0])) continue;
        if (entry.car) {
            if (!ENTITY::IS_ENTITY_A_VEHICLE(row[0])) continue;
            applyCar(row, entry, nowMs);
        } else if (entry.prop) {
            if (!ENTITY::IS_ENTITY_AN_OBJECT(row[0])) continue;
            applyProp(self, row, entry, nowMs);
        } else {
            if (!ENTITY::IS_ENTITY_A_PED(row[0])) continue;
            apply(self, row, entry, fx, nowMs);
        }
        held += entry.state == people::kHeld;
        flung += entry.state == people::kFlung;
    }
    watchAroundHeldCar(nowMs);
    // His ped is put where Prototype has him every tick, and Prototype's car stand-ins are boxes a little smaller
    // than GTA's cars: walking into one left his ped a few cm inside GTA's car, and GTA's physics shoved the car
    // (the human, 11-29: "mercer kind of pushes them slightly by just walking into them it looks buggy"). Against
    // the cars near him that stand still or crawl, his ped has no collision this frame; a moving car still hits him.
    if (self != 0 && ENTITY::DOES_ENTITY_EXIST(self)) {
        const Vector3 me = ENTITY::GET_ENTITY_COORDS(self, TRUE);
        int cars[256];
        const int n = worldGetAllVehicles(cars, 256);
        for (int i = 0; i < n; ++i) {
            const int v = cars[i];
            if (!ENTITY::DOES_ENTITY_EXIST(v)) continue;
            const Vector3 o = ENTITY::GET_ENTITY_COORDS(v, TRUE);
            if (std::fabs(o.x - me.x) > 7.0f || std::fabs(o.y - me.y) > 7.0f || std::fabs(o.z - me.z) > 4.0f) continue;
            if (ENTITY::GET_ENTITY_SPEED(v) > 3.0f) continue;
            ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(self, v, TRUE);
        }
    }
    // Whoever the guest has stopped talking about is GTA's again; whoever is gone is forgotten.
    for (auto it = entries_.begin(); it != entries_.end();) {
        Entry& entry = it->second;
        const bool exists = ENTITY::DOES_ENTITY_EXIST(it->first) != 0;
        if (exists && entry.car && entry.wreck && !entry.dead && entry.state != people::kHeld) {
            const Vector3 going = ENTITY::GET_ENTITY_VELOCITY(it->first);
            const float speed = std::sqrt(going.x * going.x + going.y * going.y + going.z * going.z);
            // Not in his face (seen in the real games: the wreck's word comes with the throw, the car
            // still touches what it was lifted from, and it blew up a car's length from him): it
            // has to be clear of where it left his hands first.
            const Vector3 where = ENTITY::GET_ENTITY_COORDS(it->first, FALSE);
            const float gone = std::sqrt((where.x - entry.way[0]) * (where.x - entry.way[0]) + (where.y - entry.way[1]) * (where.y - entry.way[1]));
            const bool clear = !entry.thrown || gone > kWreckClearM || nowMs - entry.wreckMs > kWreckClearMs;
            if (clear && (ENTITY::HAS_ENTITY_COLLIDED_WITH_ANYTHING(it->first) || speed < 3.0f || nowMs - entry.wreckMs > kWreckLateMs)) {
                entry.dead = true;
                // Whoever was in the car he threw dies with it (Prototype's thrown car is a wreck).
                const int seats = VEHICLE::GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS(it->first);
                for (int seat = -1; seat < seats && seat < 15; ++seat) {
                    const Ped q = VEHICLE::GET_PED_IN_VEHICLE_SEAT(it->first, seat);
                    if (q != 0 && ENTITY::DOES_ENTITY_EXIST(q) && !PED::IS_PED_A_PLAYER(q)) {
                        ENTITY::SET_ENTITY_HEALTH(q, 0);
                        crime::attacked(static_cast<int>(q), true);
                    }
                }
                if (!ENTITY::IS_ENTITY_DEAD(it->first)) VEHICLE::EXPLODE_VEHICLE(it->first, TRUE, FALSE);
                BR_LOG_INFO("[people] car %d: blew up where it came down (%.0f m/s)", it->first, speed);
            }
        }
        if (entry.state != people::kFree && entry.state != people::kConsumed && nowMs - entry.guestMs > kGuestSilentMs) {
            letGo(it->first, entry, "the guest no longer has a stand-in");
        }
        const bool pending = entry.car && entry.wreck && !entry.dead;   // still to blow up
        if (!exists || (entry.state == people::kFree && !pending && nowMs - entry.listedMs > 5000) ||
            (entry.state == people::kConsumed && nowMs - entry.guestMs > kGuestSilentMs)) {
            if (exists && entry.hostile) letGo(it->first, entry, "no longer listed");   // its fight called off (letGo)
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }

    checkRested(nowMs);
    gather(self, nowMs);
    cars_.clear();
    props_.clear();
    for (const auto& [id, entry] : entries_) {
        if (entry.car && entry.guestMs != 0 && nowMs - entry.guestMs < kGuestSilentMs) cars_.push_back(id);
        if (entry.prop) props_.push_back(id);
    }

    if (nowMs - logMs_ >= 5000) {
        logMs_ = nowMs;
        int mirroredNow = 0;
        for (const auto& [ped, entry] : entries_) mirroredNow += entry.guestMs != 0 && nowMs - entry.guestMs < kGuestSilentMs;
        BR_LOG_INFO("[people] %u listed, the guest has stand-ins for %d (%u rows; %u cars), %d held, %d flung; nearest person %.1f m",
                    static_cast<unsigned>(rows_.size()), mirroredNow, static_cast<unsigned>(guest.size()),
                    static_cast<unsigned>(cars_.size()), held, flung, nearest_ < 1e8f ? nearest_ : -1.0f);
    }
}

void PeopleMirror::keepThrown(int object) {
    unkeep(object);
    kept_.push_back(object);
    if (kept_.size() <= kKeptMax) return;
    Entity e = kept_.front();
    kept_.erase(kept_.begin());
    if (ENTITY::DOES_ENTITY_EXIST(e)) ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
    BR_LOG_INFO("[people] object %d: GTA's again (%u thrown objects kept)", static_cast<int>(e), static_cast<unsigned>(kKeptMax));
}

void PeopleMirror::unkeep(int object) {
    kept_.erase(std::remove(kept_.begin(), kept_.end(), object), kept_.end());
}

// Thrown objects come to rest, every 5 s for a minute: still there, moved, back where they stood,
// or gone (log only).
void PeopleMirror::checkRested(std::uint64_t nowMs) {
    for (auto it = rested_.begin(); it != rested_.end();) {
        Rested& r = *it;
        if (nowMs - r.saidMs < 5000) {
            ++it;
            continue;
        }
        r.saidMs = nowMs;
        const unsigned long long s = (nowMs - r.sinceMs) / 1000;
        if (!ENTITY::DOES_ENTITY_EXIST(r.object)) {
            BR_LOG_INFO("[people] object %d, %llu s after it came to rest: gone (GTA no longer has it)", r.object, s);
            it = rested_.erase(it);
            continue;
        }
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(r.object, FALSE);
        const Vector3 rot = ENTITY::GET_ENTITY_ROTATION(r.object, 2);
        const auto dist = [&](const float q[3]) {
            return std::sqrt((p.x - q[0]) * (p.x - q[0]) + (p.y - q[1]) * (p.y - q[1]) + (p.z - q[2]) * (p.z - q[2]));
        };
        BR_LOG_INFO("[people] object %d, %llu s after it came to rest: gta (%.1f, %.1f, %.1f), pitch %.0f roll %.0f; %.1f m from where it "
                    "rested, %.1f m from where it stood",
                    r.object, s, p.x, p.y, p.z, rot.x, rot.y, dist(r.at), dist(r.home));
        if (nowMs - r.sinceMs >= 60000) {
            it = rested_.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace bridge

namespace bridge {

// Lab watch: every tick while a car is in his hands, the vehicles within kWatchReach of it; one that is gone
// (or hidden) since the last tick is logged with what it was, so the human's "they just get deleted" can be
// told from GTA's own cleanup, a car we list, or the picture.
void PeopleMirror::watchAroundHeldCar(std::uint64_t nowMs) {
    constexpr float kWatchReach = 12.0f;
    int heldCar = 0;
    for (const auto& kv : entries_) {
        if (kv.second.car && kv.second.state == people::kHeld) {
            heldCar = kv.first;
            break;
        }
    }
    if (heldCar == 0 || !ENTITY::DOES_ENTITY_EXIST(heldCar)) {
        watched_.clear();
        return;
    }
    const Vector3 c = ENTITY::GET_ENTITY_COORDS(heldCar, TRUE);
    for (Watched& w : watched_) {
        if (!ENTITY::DOES_ENTITY_EXIST(w.vehicle)) {
            BR_LOG_WARN("[watch] vehicle %d (%s, driver %d, ours %d, listed %d) GONE - it was %.1f m from the car in his hands, at (%.1f, %.1f, %.1f); "
                        "the held car now at (%.1f, %.1f, %.1f)",
                        w.vehicle, VEHICLE::GET_DISPLAY_NAME_FROM_VEHICLE_MODEL(w.model), w.driver ? 1 : 0, w.mission ? 1 : 0, w.listed ? 1 : 0,
                        w.gap, w.at[0], w.at[1], w.at[2], c.x, c.y, c.z);
            continue;
        }
        if (!w.saidHidden && !ENTITY::IS_ENTITY_VISIBLE(w.vehicle)) {
            w.saidHidden = true;
            BR_LOG_WARN("[watch] vehicle %d (%s) is now INVISIBLE, %.1f m from the car in his hands", w.vehicle,
                        VEHICLE::GET_DISPLAY_NAME_FROM_VEHICLE_MODEL(w.model), w.gap);
        }
    }
    std::vector<Watched> next;
    int all[256];
    const int n = worldGetAllVehicles(all, 256);
    for (int i = 0; i < n; ++i) {
        const int v = all[i];
        if (v == heldCar || !ENTITY::DOES_ENTITY_EXIST(v)) continue;
        const Vector3 o = ENTITY::GET_ENTITY_COORDS(v, TRUE);
        const float gap = std::sqrt((o.x - c.x) * (o.x - c.x) + (o.y - c.y) * (o.y - c.y) + (o.z - c.z) * (o.z - c.z));
        if (gap > kWatchReach) continue;
        bool saidHidden = false;
        for (const Watched& w : watched_)
            if (w.vehicle == v) saidHidden = w.saidHidden;
        const Ped driver = VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, -1);
        next.push_back(Watched{v, static_cast<unsigned>(ENTITY::GET_ENTITY_MODEL(v)), {o.x, o.y, o.z}, gap,
                               driver != 0 && ENTITY::DOES_ENTITY_EXIST(driver), ENTITY::IS_ENTITY_A_MISSION_ENTITY(v) != FALSE,
                               entries_.count(v) != 0, saidHidden});
    }
    watched_.swap(next);
    (void)nowMs;
}

}  // namespace bridge
