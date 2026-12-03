/*
 * guns.hpp
 * -----------------------------------------------------------------------------
 * GTA's guns in Mercer's hands (the human, 2026-11-27: "pickup gta guns and use them"; then "I want all
 * the gta weapons to actually shoot like gta but aim with prototype"; pistols left out - Mercer has no
 * pistol animation).
 *
 *  - Every armed GTA person near him is noted with its gun; GTA's own drop at its death is stopped
 *    (SET_PED_DROPS_WEAPONS_WHEN_DEAD false). When such a person dies holding a rifle-class gun
 *    (rifle, SMG, machine gun, shotgun, sniper), the gun is listed for the guest (ClientFrame.guns),
 *    which puts Prototype's own rifle there: his grab takes it, LT aims, X fires by Prototype's rules.
 *  - While he holds it (ServerFrame.gun) GTA's own model of that gun is drawn in his hands (barrel from
 *    his rear hand through the front one, grip in the rear hand), his GTA ped carries the real weapon,
 *    and while Prototype's shots keep coming (X) GTA fires it (SET_PED_SHOOTS_AT_COORD) at his lock-on
 *    target or along the barrel: GTA's rate, damage, sound and tracers. Prototype's own bullet finds no
 *    hit (the guest blocks its hit position for Mercer).
 * gta_guns.txt "0" = off; gta_gunaxes.txt (lab) = which of Prototype's rifle rows are barrel and up.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <vector>

namespace bridge {

class Guns {
public:
    struct V3 {
        float x, y, z;
    };
    // Every tick. `self` = the ped he drives; `held` = ServerFrame.gun.
    void tick(int self, const std::vector<std::int32_t>& held, const std::vector<std::vector<std::int32_t>>& lying, std::uint64_t nowMs);
    // For ClientFrame.guns.
    const std::vector<std::vector<std::int32_t>>& rows() const { return rows_; }
    // GTA's gun models drawn by this (in his hands, lying about): not loose objects of Los Santos -
    // the mirror and the world feed leave them out (seen 11-27: a prop stand-in was made for the gun
    // in his hands and pushed him - "picking the gun up still makes him slide").
    std::vector<int> objects() const;
    void reset();

private:
    struct Armed {
        std::uint32_t weapon = 0;
        std::uint64_t seenMs = 0;
        bool dropStopped = false;
    };
    struct Dropped {
        int id = 0;
        std::uint32_t weapon = 0;
        float at[3] = {0.0f, 0.0f, 0.0f};
        std::uint64_t ms = 0;
    };
    void drawHeld(int self, const std::vector<std::int32_t>& held, std::uint64_t nowMs);
    void readAxesFile(std::uint64_t nowMs);
    bool heldAxes(const V3* rows, int self, V3& fwd, V3& up);
    void centreModel(int object, V3 fwd, V3 up, float at[3]);
    void drawLying(const std::vector<std::vector<std::int32_t>>& lying);
    std::uint32_t weaponOf(int id) const;
    std::map<int, int> lyingObjects_;   // gun id -> GTA's model drawn where Prototype's lies

    std::map<int, Armed> armed_;
    std::vector<Dropped> dropped_;
    std::vector<std::vector<std::int32_t>> rows_;
    int heldObject_ = 0;
    int heldId_ = 0;
    std::uint32_t heldWeapon_ = 0;
    int givenTo_ = 0;   // the ped heldWeapon_ was given to (GIVE_WEAPON_TO_PED), 0 = none
    std::int32_t shotsSeen_ = -1;
    std::uint64_t firingUntilMs_ = 0;
    std::uint64_t shotGapMs_ = 135, nextShotMs_ = 0;   // the held gun's own time between shots
    // Which rows of Prototype's rifle matrix are GTA's model's barrel (+y) and up (+z). Default row 2 / row 1
    // (Prototype's world is y-up); the barrel is learned while he aims at a locked-on person.
    int barrelRow_ = 2, upRow_ = 1;
    int barrelSign_ = 0, upSign_ = 0;   // 0 = not decided yet
    bool barrelLearned_ = false, axesFromFile_ = false;
    int candRow_ = -1, candSign_ = 0, candCount_ = 0;
    float along_ = 0.0f;
    float lift_ = 0.05f, liftAlong_ = 0.0f;   // gta_gunlift.txt
    std::uint64_t liftReadMs_ = 0;
    std::uint64_t axesReadMs_ = 0;
    std::map<std::uint32_t, std::array<float, 3>> centres_;   // GTA model -> its box centre
    std::uint64_t scanMs_ = 0, readMs_ = 0;
    bool on_ = true;
};

}  // namespace bridge
