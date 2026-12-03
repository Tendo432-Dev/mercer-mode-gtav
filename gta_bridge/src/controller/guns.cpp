// GTA's guns, Prototype's fire: see guns.hpp.

#include "guns.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "main.h"
#include "natives.h"

#include "gta_util.hpp"
#include "log.hpp"
#include "placement.hpp"

namespace bridge {
namespace {

constexpr int kMaxTrackedEntities = 256;
constexpr float kArmedReach = 60.0f;            // m: armed people noted this far from him
constexpr std::uint64_t kDropLastsMs = 120000;  // a dropped gun is listed this long (unless taken)

// GTA's weapon groups that become Prototype's rifle (GET_WEAPONTYPE_GROUP).
bool rifleClass(std::uint32_t group) {
    switch (group) {
        case 0xC6E9A5C5u:   // SMG
        case 0x39D5C192u:   // rifle
        case 0x451B04BCu:   // machine gun
        case 0x33431399u:   // shotgun
        case 0xB7BBD827u:   // sniper
            return true;
        default:
            return false;
    }
}

int readDigit(const char* name, int fallback) {
    int value = fallback;
    if (FILE* f = std::fopen(name, "r"); f != nullptr) {
        const int c = std::fgetc(f);
        if (c >= '0' && c <= '9') value = c - '0';
        std::fclose(f);
    }
    return value;
}

using V3 = Guns::V3;
V3 toGtaDir(const std::int32_t* row) {
    const float zero[3] = {0.0f, 0.0f, 0.0f};
    const float d[3] = {row[0] * 0.001f, row[1] * 0.001f, row[2] * 0.001f};
    float a[3], b[3];
    if (!placement::protoToGta(zero, a) || !placement::protoToGta(d, b)) return {0.0f, 0.0f, 0.0f};
    return {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
}
V3 unit(V3 v) {
    const float n = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return n > 1e-5f ? V3{v.x / n, v.y / n, v.z / n} : V3{0.0f, 1.0f, 0.0f};
}

}  // namespace

void Guns::reset() {
    if (heldObject_ != 0) {
        Object o = heldObject_;
        if (ENTITY::DOES_ENTITY_EXIST(o)) OBJECT::DELETE_OBJECT(&o);
    }
    heldObject_ = 0;
    // A review, 11-29: the weapon his GTA ped was given is taken back too - with only heldId_ zeroed, drawHeld
    // never took it (it needs heldId_ != 0) and Michael kept a 9999-round rifle with an infinite clip.
    if (heldWeapon_ != 0 && givenTo_ != 0 && ENTITY::DOES_ENTITY_EXIST(givenTo_)) {
        WEAPON::SET_PED_INFINITE_AMMO_CLIP(givenTo_, FALSE);
        WEAPON::REMOVE_WEAPON_FROM_PED(givenTo_, heldWeapon_);
        WEAPON::SET_CURRENT_PED_WEAPON(givenTo_, 0xA2719263u, TRUE);   // WEAPON_UNARMED
    }
    givenTo_ = 0;
    heldWeapon_ = 0;
    heldId_ = 0;
    for (auto& [id, object] : lyingObjects_) {
        Object o = object;
        if (o != 0 && ENTITY::DOES_ENTITY_EXIST(o)) OBJECT::DELETE_OBJECT(&o);
    }
    lyingObjects_.clear();
    armed_.clear();
    dropped_.clear();
    rows_.clear();
    shotsSeen_ = -1;
}

std::vector<int> Guns::objects() const {
    std::vector<int> out;
    if (heldObject_ != 0) out.push_back(heldObject_);
    for (const auto& [id, object] : lyingObjects_)
        if (object != 0) out.push_back(object);
    return out;
}

std::uint32_t Guns::weaponOf(int id) const {
    for (const Dropped& d : dropped_)
        if (d.id == id) return d.weapon;
    return 0xBFEFFF6Du;   // WEAPON_ASSAULTRIFLE
}

namespace {
// GTA's rotation (pitch, roll, yaw; order 2) for a gun model whose barrel is `barrel` and +z is `up`.
// GTA's gun models lie along their +x (seen 11-28: GET_MODEL_DIMENSIONS of the carbine x -0.34..0.41,
// y -0.03..0.03 - with the barrel put on +y the gun was "basically 90 degrees turned"); their +y is then
// up x barrel (their left).
void rotationOf(V3 barrel, V3 up, float& pitch, float& roll, float& yaw) {
    const V3 fwd{up.y * barrel.z - up.z * barrel.y, up.z * barrel.x - up.x * barrel.z, up.x * barrel.y - up.y * barrel.x};
    yaw = std::atan2(-fwd.x, fwd.y) * 57.29578f;
    pitch = std::asin(std::max(-1.0f, std::min(1.0f, fwd.z))) * 57.29578f;
    const V3 right{fwd.y * up.z - fwd.z * up.y, fwd.z * up.x - fwd.x * up.z, fwd.x * up.y - fwd.y * up.x};
    roll = std::atan2(-right.z, up.z) * 57.29578f;
}
}  // namespace

// GTA's model of every gun lying about, where Prototype's lies and turned as it is (the human, 11-27:
// "the officer isnt dropping a rifle on the ground in gta"). Rows: id, kind, place, three axis rows.
void Guns::drawLying(const std::vector<std::vector<std::int32_t>>& lying) {
    std::vector<int> seen;
    for (const auto& row : lying) {
        if (row.size() < 14) continue;
        const int id = row[0];
        seen.push_back(id);
        const float proto[3] = {row[2] * 0.01f, row[3] * 0.01f, row[4] * 0.01f};
        float at[3];
        if (!placement::protoToGta(proto, at)) continue;
        // On GTA's ground there, not the guest's ground slab at his height (it went up and down with him).
        {
            float gz = 0.0f;
            if (GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(at[0], at[1], at[2] + 10.0f, &gz, FALSE) && std::fabs(gz - at[2]) < 8.0f) at[2] = gz + 0.05f;
        }
        int& object = lyingObjects_[id];
        const std::uint32_t weapon = weaponOf(id);
        if (object == 0 || !ENTITY::DOES_ENTITY_EXIST(object)) {
            WEAPON::REQUEST_WEAPON_ASSET(weapon, 31, 0);
            if (!WEAPON::HAS_WEAPON_ASSET_LOADED(weapon)) continue;
            object = static_cast<int>(WEAPON::CREATE_WEAPON_OBJECT(weapon, 0, at[0], at[1], at[2], TRUE, 1.0f, 0));   // 7th = scale
            if (object == 0) continue;
            ENTITY::FREEZE_ENTITY_POSITION(object, TRUE);
            BR_LOG_INFO("[gun] GTA's model of 0x%08X drawn where Prototype's gun for ped %d lies", weapon, id);
        }
        ENTITY::SET_ENTITY_COLLISION(object, FALSE, FALSE);
        // Lying: Prototype's rows mapped as for the gun in his hands (learned from his aim, or
        // gta_gunaxes.txt, or row 2 / row 1).
        V3 fwd = unit(toGtaDir(&row[5 + barrelRow_ * 3]));
        V3 up = unit(toGtaDir(&row[5 + upRow_ * 3]));
        if (barrelSign_ < 0) fwd = {-fwd.x, -fwd.y, -fwd.z};
        if (up.z < 0.0f) up = {-up.x, -up.y, -up.z};   // lying: its up is the side nearest the sky
        float pitch, roll, yaw;
        rotationOf(fwd, up, pitch, roll, yaw);
        centreModel(object, fwd, up, at);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(object, at[0], at[1], at[2], FALSE, FALSE, FALSE);
        ENTITY::SET_ENTITY_ROTATION(object, pitch, roll, yaw, 2, TRUE);
    }
    for (auto it = lyingObjects_.begin(); it != lyingObjects_.end();) {
        if (std::find(seen.begin(), seen.end(), it->first) == seen.end()) {
            Object o = it->second;
            if (o != 0 && ENTITY::DOES_ENTITY_EXIST(o)) OBJECT::DELETE_OBJECT(&o);
            it = lyingObjects_.erase(it);
        } else {
            ++it;
        }
    }
}

void Guns::tick(int self, const std::vector<std::int32_t>& held, const std::vector<std::vector<std::int32_t>>& lying, std::uint64_t nowMs) {
    if (nowMs - readMs_ >= 2000 || readMs_ == 0) {
        readMs_ = nowMs;
        on_ = readDigit("gta_guns.txt", 1) != 0;
    }
    if (!on_) {
        if (heldObject_ != 0 || !rows_.empty()) reset();
        return;
    }
    // The armed people near him, twice a second: their gun noted, GTA's own drop stopped.
    if (nowMs - scanMs_ >= 500) {
        scanMs_ = nowMs;
        // A review, 11-29: one who walked out of reach or was cleaned up by GTA was never forgotten (only a
        // drop or a gun change took them out): gone, or not seen armed for 30 s, they are.
        for (auto it = armed_.begin(); it != armed_.end();) {
            if (!ENTITY::DOES_ENTITY_EXIST(it->first) || nowMs - it->second.seenMs > 30000) it = armed_.erase(it);
            else ++it;
        }
        const Vector3 me = ENTITY::GET_ENTITY_COORDS(self, TRUE);
        int found[kMaxTrackedEntities];
        const int count = worldGetAllPeds(found, kMaxTrackedEntities);
        for (int i = 0; i < count; ++i) {
            const Ped q = static_cast<Ped>(found[i]);
            if (q == self || !ENTITY::DOES_ENTITY_EXIST(q) || !PED::IS_PED_HUMAN(q)) continue;
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(q, FALSE);
            const float dx = at.x - me.x, dy = at.y - me.y, dz = at.z - me.z;
            if (dx * dx + dy * dy + dz * dz > kArmedReach * kArmedReach) continue;
            const bool dead = PED::IS_PED_DEAD_OR_DYING(q, TRUE) != 0;
            auto it = armed_.find(static_cast<int>(q));
            if (!dead) {
                Hash weapon = 0;
                WEAPON::GET_CURRENT_PED_WEAPON(q, &weapon, TRUE);
                const std::uint32_t group = static_cast<std::uint32_t>(WEAPON::GET_WEAPONTYPE_GROUP(weapon));
                if (!rifleClass(group)) {
                    if (it != armed_.end() && nowMs - it->second.seenMs > 5000) armed_.erase(it);
                    continue;
                }
                Armed& a = armed_[static_cast<int>(q)];
                a.weapon = weapon;
                a.seenMs = nowMs;
                if (!a.dropStopped) {
                    WEAPON::SET_PED_DROPS_WEAPONS_WHEN_DEAD(q, FALSE);
                    a.dropStopped = true;
                }
                continue;
            }
            if (it == armed_.end()) continue;
            // Dead with a rifle-class gun: it lies where it fell, for Prototype.
            Dropped d;
            d.id = static_cast<int>(q);
            d.weapon = it->second.weapon;
            d.at[0] = at.x;
            d.at[1] = at.y;
            d.at[2] = at.z;
            float gz = at.z;
            if (GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(at.x, at.y, at.z + 1.0f, &gz, FALSE)) d.at[2] = gz;
            d.ms = nowMs;
            dropped_.push_back(d);
            armed_.erase(it);
            BR_LOG_INFO("[gun] GTA's ped %d died with gun 0x%08X: it lies at (%.1f, %.1f, %.1f) for Prototype", d.id, d.weapon, d.at[0], d.at[1],
                        d.at[2]);
        }
    }
    // The dropped guns for the guest (the one in his hands is no longer listed).
    rows_.clear();
    const int heldId = held.size() >= 16 ? held[0] : 0;
    for (auto it = dropped_.begin(); it != dropped_.end();) {
        if (nowMs - it->ms > kDropLastsMs && it->id != heldId) {
            it = dropped_.erase(it);
            continue;
        }
        if (it->id != heldId) {
            float p[3];
            if (placement::gtaToProto(it->at, p)) {
                rows_.push_back({it->id, 0, static_cast<std::int32_t>(std::lround(p[0] * 100.0f)), static_cast<std::int32_t>(std::lround(p[1] * 100.0f)),
                                 static_cast<std::int32_t>(std::lround(p[2] * 100.0f))});
            }
        }
        ++it;
    }
    drawHeld(self, held, nowMs);
    drawLying(lying);
}

// gta_gunaxes.txt: "<fwd> <up> [<metres along the barrel>]" - rows 0-2 of Prototype's rifle matrix,
// "-" flips one; overrides what was learned. Read every 2 s.
void Guns::readAxesFile(std::uint64_t nowMs) {
    if (nowMs - axesReadMs_ < 2000) return;
    axesReadMs_ = nowMs;
    along_ = 0.0f;
    const bool was = axesFromFile_;
    axesFromFile_ = false;
    char fs[8] = {}, us[8] = {};
    float a = 0.0f;
    if (FILE* file = std::fopen("gta_gunaxes.txt", "r"); file != nullptr) {
        const int got = std::fscanf(file, "%7s %7s %f", fs, us, &a);
        std::fclose(file);
        if (got >= 2) {
            axesFromFile_ = true;
            barrelRow_ = std::abs(std::atoi(fs)) % 3;
            upRow_ = std::abs(std::atoi(us)) % 3;
            barrelSign_ = fs[0] == '-' ? -1 : 1;
            upSign_ = us[0] == '-' ? -1 : 1;
            if (got >= 3) along_ = a;
        }
    }
    if (was && !axesFromFile_) {   // the file went: back to what was learned (or the default)
        barrelRow_ = 2;
        upRow_ = 1;
        barrelSign_ = upSign_ = 0;
        barrelLearned_ = false;
    }
}

// The barrel and up of the gun in his hands. A sign not yet known is taken from his facing (barrel)
// and the sky (up), then kept until it is clearly the other way (no flipping while he runs).
bool Guns::heldAxes(const V3* rows, int self, V3& fwd, V3& up) {
    fwd = rows[barrelRow_];
    up = rows[upRow_];
    if (barrelRow_ == upRow_) return false;
    if (!axesFromFile_) {
        const Vector3 face = ENTITY::GET_ENTITY_FORWARD_VECTOR(self);
        const float d = fwd.x * face.x + fwd.y * face.y + fwd.z * face.z;
        if (barrelSign_ == 0) barrelSign_ = d < 0.0f ? -1 : 1;
        else if (!barrelLearned_ && d * barrelSign_ < -0.5f) barrelSign_ = -barrelSign_;
        if (upSign_ == 0) upSign_ = up.z < 0.0f ? -1 : 1;
        else if (up.z * upSign_ < -0.5f) upSign_ = -upSign_;
    }
    if (barrelSign_ < 0) fwd = {-fwd.x, -fwd.y, -fwd.z};
    if (upSign_ < 0) up = {-up.x, -up.y, -up.z};
    return true;
}

// GTA's model centred on Prototype's rifle (whose matrix origin is mid-gun): its bounding box's centre
// moved to `at`.
void Guns::centreModel(int object, V3 fwd, V3 up, float at[3]) {
    const std::uint32_t model = static_cast<std::uint32_t>(ENTITY::GET_ENTITY_MODEL(object));
    auto known = centres_.find(model);
    if (known == centres_.end()) {
        Vector3 lo{}, hi{};
        GAMEPLAY::GET_MODEL_DIMENSIONS(model, &lo, &hi);
        known = centres_.emplace(model, std::array<float, 3>{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f}).first;
        BR_LOG_INFO("[gun] GTA's model %08X: box (%.2f %.2f %.2f) - (%.2f %.2f %.2f), its centre put on Prototype's rifle", model, lo.x, lo.y, lo.z, hi.x,
                    hi.y, hi.z);
    }
    const std::array<float, 3>& c = known->second;
    // Model axes: +x the barrel, +y its left (up x barrel), +z up.
    const V3 left{up.y * fwd.z - up.z * fwd.y, up.z * fwd.x - up.x * fwd.z, up.x * fwd.y - up.y * fwd.x};
    at[0] -= fwd.x * c[0] + left.x * c[1] + up.x * c[2];
    at[1] -= fwd.y * c[0] + left.y * c[1] + up.y * c[2];
    at[2] -= fwd.z * c[0] + left.z * c[1] + up.z * c[2];
}

void Guns::drawHeld(int self, const std::vector<std::int32_t>& held, std::uint64_t nowMs) {
    const bool holding = held.size() >= 15;
    const int id = holding ? held[0] : 0;
    if (!holding || id != heldId_) {
        if (heldObject_ != 0) {
            Object o = heldObject_;
            if (ENTITY::DOES_ENTITY_EXIST(o)) OBJECT::DELETE_OBJECT(&o);
            heldObject_ = 0;
            BR_LOG_INFO("[gun] GTA's gun model taken away (he holds %s)", holding ? "another" : "none");
        }
        if (heldWeapon_ != 0 && heldId_ != 0) {
            WEAPON::SET_PED_INFINITE_AMMO_CLIP(self, FALSE);
            WEAPON::REMOVE_WEAPON_FROM_PED(self, heldWeapon_);
            WEAPON::SET_CURRENT_PED_WEAPON(self, 0xA2719263u, TRUE);   // WEAPON_UNARMED
        }
        givenTo_ = 0;
        barrelSign_ = barrelLearned_ || axesFromFile_ ? barrelSign_ : 0;
        upSign_ = 0;
        heldId_ = id;
        heldWeapon_ = 0;
        if (holding) {
            for (const Dropped& d : dropped_)
                if (d.id == id) heldWeapon_ = d.weapon;
            if (heldWeapon_ == 0) heldWeapon_ = 0xBFEFFF6Du;   // WEAPON_ASSAULTRIFLE
        }
    }
    if (!holding) return;
    // Where Prototype's gun is, in Los Santos, and its axes.
    const float proto[3] = {held[2] * 0.01f, held[3] * 0.01f, held[4] * 0.01f};
    float at[3];
    if (!placement::protoToGta(proto, at)) return;
    // GTA's model sits on Prototype's own rifle, turned as it is (the human, 11-28: "he still isnt holding
    // the gun correctly can you use the prototype rifle positon to line it up"; seen 11-28, HOLD2_on.png:
    // lined up between his fists, the carbine lay across his chest with its barrel sideways).
    V3 rows[3];
    for (int r = 0; r < 3; ++r) rows[r] = unit(toGtaDir(&held[5 + r * 3]));
    readAxesFile(nowMs);
    // The barrel is learned while he aims: the row of Prototype's rifle that points at the person he is
    // locked on to (LT), held for 20 ticks. Kept across pickups.
    const int aim = held.size() >= 16 ? held[15] : 0;
    if (!axesFromFile_ && aim != 0 && ENTITY::DOES_ENTITY_EXIST(aim) && ENTITY::IS_ENTITY_A_PED(aim)) {
        const Vector3 chest = PED::GET_PED_BONE_COORDS(aim, 0x60F2, 0.0f, 0.0f, 0.0f);   // SKEL_Spine3
        V3 to{chest.x - at[0], chest.y - at[1], chest.z - at[2]};
        if (to.x * to.x + to.y * to.y + to.z * to.z > 4.0f) {
            to = unit(to);
            int row = 0;
            float best = 0.0f;
            for (int r = 0; r < 3; ++r) {
                const float d = rows[r].x * to.x + rows[r].y * to.y + rows[r].z * to.z;
                if (std::fabs(d) > std::fabs(best)) {
                    best = d;
                    row = r;
                }
            }
            const int sign = best < 0.0f ? -1 : 1;
            if (std::fabs(best) > 0.9f && row == candRow_ && sign == candSign_) {
                ++candCount_;
            } else {
                candRow_ = std::fabs(best) > 0.9f ? row : -1;
                candSign_ = sign;
                candCount_ = 0;
            }
            if (candRow_ >= 0 && candCount_ >= 20 && (!barrelLearned_ || candRow_ != barrelRow_ || candSign_ != barrelSign_)) {
                barrelRow_ = candRow_;
                barrelSign_ = candSign_;
                barrelLearned_ = true;
                float upBest = -1.0f;
                for (int r = 0; r < 3; ++r)
                    if (r != barrelRow_ && std::fabs(rows[r].z) > upBest) {
                        upBest = std::fabs(rows[r].z);
                        upRow_ = r;
                    }
                upSign_ = 0;
                BR_LOG_INFO("[gun] learned from his aim (%.2f): the barrel is %sPrototype's row %d, up row %d", best, barrelSign_ < 0 ? "-" : "", barrelRow_,
                            upRow_);
            }
        }
    }
    V3 fwd, up;
    if (!heldAxes(rows, self, fwd, up)) return;
    float pitch, roll, yaw;
    rotationOf(fwd, up, pitch, roll, yaw);
    if (heldObject_ != 0 && ENTITY::DOES_ENTITY_EXIST(heldObject_)) centreModel(heldObject_, fwd, up, at);
    // Lifted so his rear hand is on the grip (the human, 11-28, the shotgun: "if you can scoot it up a little
    // so the hand looks like its on the grip"; the log had his rear hand 2 cm under the model's origin and
    // the grip hangs below it). gta_gunlift.txt "<metres up> [<metres along the barrel>]", read every 2 s.
    if (nowMs - liftReadMs_ >= 2000) {
        liftReadMs_ = nowMs;
        float u = 0.05f, a = 0.0f;
        if (FILE* file = std::fopen("gta_gunlift.txt", "r"); file != nullptr) {
            if (std::fscanf(file, "%f %f", &u, &a) < 1) u = 0.05f;
            std::fclose(file);
        }
        if (u != lift_ || a != liftAlong_) BR_LOG_INFO("[gun] GTA's model lifted %.3f m, moved %.3f m along the barrel", u, a);
        lift_ = u;
        liftAlong_ = a;
    }
    at[0] += fwd.x * (along_ + liftAlong_) + up.x * lift_;
    at[1] += fwd.y * (along_ + liftAlong_) + up.y * lift_;
    at[2] += fwd.z * (along_ + liftAlong_) + up.z * lift_;
    // Where his hands are on GTA's model (metres along the barrel / up / right of its origin): to tune by.
    if (static std::uint64_t saidMs = 0; nowMs - saidMs >= 3000 && held.size() >= 22) {
        saidMs = nowMs;
        const V3 right{fwd.y * up.z - fwd.z * up.y, fwd.z * up.x - fwd.x * up.z, fwd.x * up.y - fwd.y * up.x};
        float h[2][3] = {};
        for (int k = 0; k < 2; ++k) {
            const float p[3] = {held[16 + k * 3] * 0.01f, held[17 + k * 3] * 0.01f, held[18 + k * 3] * 0.01f};
            float g[3];
            if (!placement::protoToGta(p, g)) continue;
            const V3 d{g[0] - at[0], g[1] - at[1], g[2] - at[2]};
            h[k][0] = d.x * fwd.x + d.y * fwd.y + d.z * fwd.z;
            h[k][1] = d.x * up.x + d.y * up.y + d.z * up.z;
            h[k][2] = d.x * right.x + d.y * right.y + d.z * right.z;
        }
        BR_LOG_INFO("[gun] on Prototype's rifle: barrel %s%d up %s%d%s; his hands on GTA's model (along/up/right m): A %.2f %.2f %.2f, B %.2f %.2f %.2f",
                    barrelSign_ < 0 ? "-" : "", barrelRow_, upSign_ < 0 ? "-" : "", upRow_,
                    axesFromFile_ ? " (gta_gunaxes.txt)" : barrelLearned_ ? " (learned from his aim)" : " (default)", h[0][0], h[0][1], h[0][2], h[1][0],
                    h[1][1], h[1][2]);
    }
    if (heldObject_ == 0 || !ENTITY::DOES_ENTITY_EXIST(heldObject_)) {
        WEAPON::REQUEST_WEAPON_ASSET(heldWeapon_, 31, 0);
        if (!WEAPON::HAS_WEAPON_ASSET_LOADED(heldWeapon_)) return;
        heldObject_ = static_cast<int>(WEAPON::CREATE_WEAPON_OBJECT(heldWeapon_, 0, at[0], at[1], at[2], TRUE, 1.0f, 0));   // 7th = scale (the SDK calls it heading)
        if (heldObject_ != 0) {
            ENTITY::SET_ENTITY_COLLISION(heldObject_, FALSE, FALSE);
            ENTITY::FREEZE_ENTITY_POSITION(heldObject_, TRUE);
        }
        // His GTA ped carries the real weapon and GTA fires it (the human: "I want all the gta weapons
        // to actually shoot like gta but aim with prototype") - its rate, damage, spread, sound, tracers.
        WEAPON::GIVE_WEAPON_TO_PED(self, heldWeapon_, 9999, FALSE, TRUE);
        givenTo_ = self;   // reset() takes it back from this ped
        WEAPON::SET_CURRENT_PED_WEAPON(self, heldWeapon_, TRUE);
        WEAPON::SET_PED_INFINITE_AMMO_CLIP(self, TRUE);
        // Its own rate (seen 11-28, the human: "the carbine sounds like a MG" - SET_PED_SHOOTS_AT_COORD fires
        // a shot each call, and it was called every tick): GTA's weapons.meta TimeBetweenShots, read with
        // GET_WEAPON_TIME_BETWEEN_SHOTS; a value per weapon group if that gives nothing sensible.
        shotGapMs_ = static_cast<std::uint64_t>(std::lround(invoke<float>(0x065D2AACAD8CF7A4, heldWeapon_) * 1000.0f));
        const bool fromGame = shotGapMs_ >= 30 && shotGapMs_ <= 5000;
        if (!fromGame) {
            const std::uint32_t group = static_cast<std::uint32_t>(WEAPON::GET_WEAPONTYPE_GROUP(heldWeapon_));
            shotGapMs_ = group == 0xC6E9A5C5u ? 90 : group == 0x451B04BCu ? 110 : group == 0x33431399u ? 900 : group == 0xB7BBD827u ? 1500 : 135;
        }
        nextShotMs_ = 0;
        BR_LOG_INFO("[gun] he holds the gun of GTA's ped %d: GTA's model of 0x%08X %s; his GTA ped carries it and fires it every %llu ms (%s)", id,
                    heldWeapon_, heldObject_ != 0 ? "drawn in his hands" : "NOT made", static_cast<unsigned long long>(shotGapMs_),
                    fromGame ? "GTA's time between shots" : "by its group");
        shotsSeen_ = held[14];
        firingUntilMs_ = 0;
    }
    if (heldObject_ == 0) return;
    // Nothing of it touches anything (seen 11-27: "holding it makes him slide even with no input").
    ENTITY::SET_ENTITY_COLLISION(heldObject_, FALSE, FALSE);
    ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(heldObject_, self, FALSE);
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(heldObject_, at[0], at[1], at[2], FALSE, FALSE, FALSE);
    ENTITY::SET_ENTITY_ROTATION(heldObject_, pitch, roll, yaw, 2, TRUE);
    // Firing: while the guest's count rises (his X held), GTA's ped shoots its gun at Prototype's aim - the
    // person he has locked on (LT), else 120 m along the barrel - once per the gun's own time between shots.
    const std::int32_t shots = held[14];
    if (shotsSeen_ >= 0 && shots > shotsSeen_) firingUntilMs_ = nowMs + 150;
    shotsSeen_ = shots;
    if (nowMs < firingUntilMs_ && nowMs >= nextShotMs_) {
        nextShotMs_ = nowMs + shotGapMs_;
        float tx = at[0] + fwd.x * 120.0f, ty = at[1] + fwd.y * 120.0f, tz = at[2] + fwd.z * 120.0f;
        const int aim = held.size() >= 16 ? held[15] : 0;
        if (aim != 0 && ENTITY::DOES_ENTITY_EXIST(aim) && ENTITY::IS_ENTITY_A_VEHICLE(aim) && !ENTITY::IS_ENTITY_DEAD(aim)) {
            const Vector3 body = ENTITY::GET_ENTITY_COORDS(aim, TRUE);   // a car or helicopter locked on: its middle
            tx = body.x;
            ty = body.y;
            tz = body.z;
        } else if (aim != 0 && ENTITY::DOES_ENTITY_EXIST(aim) && ENTITY::IS_ENTITY_A_PED(aim) && !PED::IS_PED_DEAD_OR_DYING(aim, TRUE)) {
            const Vector3 chest = PED::GET_PED_BONE_COORDS(aim, 0x60F2, 0.0f, 0.0f, 0.0f);   // SKEL_Spine3
            tx = chest.x;
            ty = chest.y;
            tz = chest.z;
        }
        PED::SET_PED_SHOOTS_AT_COORD(self, tx, ty, tz, TRUE);
        if (static std::uint64_t saidMs = 0; nowMs - saidMs >= 2000) {
            saidMs = nowMs;
            BR_LOG_INFO("[gun] GTA fires 0x%08X at %s", heldWeapon_, aim != 0 ? "his lock-on target" : "the barrel's line");
        }
    }
}

}  // namespace bridge
