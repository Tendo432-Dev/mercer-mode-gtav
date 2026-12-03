// GTA's people cut in two as Prototype cuts their stand-ins: see dissection.hpp.

#include "dissection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "main.h"
#include "natives.h"

#include "log.hpp"
#include "placement.hpp"
#include "protocol.hpp"
#include "draw_cut.hpp"
#include "people_mirror.hpp"
#include "skeleton_lab.hpp"

namespace bridge {
namespace {

// A piece no longer sent for this long is gone from Prototype (or no longer followed): its clone goes.
constexpr std::uint64_t kPieceGoneMs = 3000;
// One half whose piece is no longer sent for this long is hidden (the other may still lie there): the human,
// 11-28, "sometimes the bodies take a little to disapear after absorbtion if theyre seperated" - a cut person
// went only once both pieces had been silent 3 s, the absorbed half drawn frozen meanwhile.
constexpr std::uint64_t kHalfStaleMs = 500;

int readDigitFile(const char* name, int fallback) {
    int value = fallback;
    if (FILE* f = std::fopen(name, "r"); f != nullptr) {
        const int c = std::fgetc(f);
        if (c >= '0' && c <= '9') value = c - '0';
        std::fclose(f);
    }
    return value;
}

}  // namespace

void Dissection::listClones() {
    cloneList_.clear();
    for (const Cut& c : cuts_)
        for (int k = 0; k < 2; ++k)
            if (c.clone[k] != 0) cloneList_.push_back(c.clone[k]);
}

void Dissection::remove(Cut& cut, const char* why) {
    for (int k = 0; k < 2; ++k) {
        Ped clone = static_cast<Ped>(cut.clone[k]);
        if (clone != 0 && ENTITY::DOES_ENTITY_EXIST(clone)) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(clone, TRUE, TRUE);
            PED::DELETE_PED(&clone);
        }
        cut.clone[k] = 0;
    }
    // GTA's whole person, hidden since the cut, goes with Prototype's pieces - unless it is the body of his
    // disguise (a consume with claws: seen 11-28, the consumed person was deleted with the halves, so his
    // disguise had no body left; the people mirror keeps it and shows it while he wears it).
    Ped original = static_cast<Ped>(cut.person);
    if (cut.person != keptBody_ && ENTITY::DOES_ENTITY_EXIST(original) && !PED::IS_PED_A_PLAYER(original)) {
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(original, TRUE, TRUE);
        PED::DELETE_PED(&original);
    }
    BR_LOG_INFO("[cut] person %d: its two halves taken away (%s)", cut.person, why);
}

// GTA's own blood on a cut person's halves (the human: "is there anyway you can add gore"):
//  - once a half is shown: damage packs on its body and large wounds at its cut;
//  - for kSpurtMs after that, a blood spurt from the cut every kSpurtEveryMs (GTA's "core" particles);
//  - once it lies still: a pool and spatter of blood decals on the ground under it;
//  - where the cut happened: a spatter on the ground.
// Prototype's own blood spray and debris still come through Mercer's picture. gta_gore.txt "0" = none.
namespace {
// Kept light (the human: "those blood effects drop performance so dial them back especially pools"):
// three spurts per half, no pools under the halves, one small spatter where the cut happened.
constexpr std::uint64_t kSpurtMs = 1300, kSpurtEveryMs = 500, kPoolAfterMs = 1500;
constexpr bool kPools = false;
constexpr int kDecalBlood = 1010, kDecalBloodDir = 1015;   // splatters_blood, splatters_blood_dir

void bloodDecal(int type, float x, float y, float z, float size) {
    float gz = z;
    if (GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(x, y, z + 1.0f, &gz, FALSE)) z = gz;
    // Projected down onto the ground from a little above it (seen 11-27: with the 18th argument TRUE
    // and the point on the ground itself, no pool appeared).
    const int id = static_cast<int>(GRAPHICS::ADD_DECAL(type, x, y, z + 0.3f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f, size, size, 0.196f, 0.0f, 0.0f,
                                                        1.0f, -1.0f, FALSE, FALSE, FALSE));
    static int said = 0;
    if (said < 3) {
        ++said;
        BR_LOG_INFO("[cut] gore: blood decal %d (%.1f m) at (%.1f, %.1f, %.1f): %s", type, size, x, y, z, id != 0 ? "placed" : "NOT placed");
    }
}
}  // namespace

void Dissection::gore(Cut& c, int part, std::uint64_t nowMs) {
    const Ped clone = static_cast<Ped>(c.clone[part]);
    if (!goreOn_ || clone == 0 || !ENTITY::DOES_ENTITY_EXIST(clone) || !ENTITY::IS_ENTITY_VISIBLE(clone)) return;
    const bool upper = part == upperPart_;
    // The bone at the cut: the waist's Spine1 / Spine0, the middle of the back (Spine2) for a cut down the middle.
    const int seamTag = c.vertical ? 0x60F1 : upper ? 0x60F0 : 0x5C01;
    const int seam = PED::GET_PED_BONE_INDEX(clone, seamTag);
    if (c.shownMs[part] == 0) c.shownMs[part] = nowMs;
    if (!c.bloodied[part]) {
        c.bloodied[part] = true;
        PED::APPLY_PED_DAMAGE_PACK(clone, const_cast<char*>("SCR_Torture"), 0.0f, 1.0f);
        PED::APPLY_PED_DAMAGE_PACK(clone, const_cast<char*>("BigHitByVehicle"), 0.0f, 1.0f);
        if (seam >= 0) {
            for (int i = 0; i < 4; ++i)
                PED::APPLY_PED_BLOOD(clone, seam, 0.0f, 0.0f, static_cast<float>(i * 90), const_cast<char*>("ShotgunLarge"));
        }
    }
    if (nowMs - c.shownMs[part] < kSpurtMs && nowMs - c.spurtMs[part] >= kSpurtEveryMs && seam >= 0) {
        c.spurtMs[part] = nowMs;
        static bool loaded = false;
        if (!loaded) {
            STREAMING::REQUEST_NAMED_PTFX_ASSET(const_cast<char*>("core"));
            loaded = STREAMING::HAS_NAMED_PTFX_ASSET_LOADED(const_cast<char*>("core")) != 0;
        }
        if (loaded) {
            GRAPHICS::_SET_PTFX_ASSET_NEXT_CALL(const_cast<char*>("core"));
            const bool ok = GRAPHICS::START_PARTICLE_FX_NON_LOOPED_ON_PED_BONE(const_cast<char*>("blood_stab"), clone, 0.0f, 0.0f, 0.0f, 0.0f,
                                                                               0.0f, static_cast<float>((nowMs / 97) % 360), seam, 1.0f, FALSE,
                                                                               FALSE, FALSE) != 0;
            static bool said = false;
            if (!said) {
                said = true;
                BR_LOG_INFO("[cut] gore: blood spurt particle (core / blood_stab) %s", ok ? "started" : "NOT started");
            }
        }
    }
    if (kPools && !c.pooled[part] && nowMs - c.shownMs[part] >= kPoolAfterMs) {
        c.pooled[part] = true;
        const Vector3 at = seam >= 0 ? PED::GET_PED_BONE_COORDS(clone, seamTag, 0.0f, 0.0f, 0.0f) : ENTITY::GET_ENTITY_COORDS(clone, FALSE);
        bloodDecal(kDecalBlood, at.x, at.y, at.z, 1.6f);
        bloodDecal(kDecalBloodDir, at.x + 0.3f, at.y - 0.2f, at.z, 1.0f);
    }
}

void Dissection::reset() {
    // A review, 11-29: the draw hook's places emptied first - they pointed at the fragCaches of the clones deleted
    // here, and a later ped given the same memory would have been drawn cut in half. (The !on_ path in tick() comes
    // through here as well.)
    drawcut::setHalves(nullptr, 0);
    for (Cut& c : cuts_) remove(c, "reset");
    cuts_.clear();
    cloneList_.clear();
}

void Dissection::tick(const std::vector<std::vector<std::int32_t>>& cut, SkeletonLab& lab, std::uint64_t nowMs, float slabTop) {
    // GTA's drawing of the halves (draw_cut): hooked once, in game.
    if (static bool tried = false; !tried) {
        tried = true;
        drawcut::install();
    }
    if (nowMs - readMs_ >= 2000 || readMs_ == 0) {
        readMs_ = nowMs;
        upperPart_ = readDigitFile("gta_cutupper.txt", 0) == 1 ? 1 : 0;
        // gta_cut.txt: 0 = off; 1 = GTA's own person in two (clones posed by the pieces - their bones'
        // collapse does not reliably reach GTA's picture yet, seen 11-27); 2 (default) = Prototype's
        // own pieces in the picture and GTA's whole person hidden (the human: "use prototypes halves
        // for now").
        // Default: GTA's look when the draw hook is in (draw_cut), else Prototype's pieces.
        mode_ = readDigitFile("gta_cut.txt", drawcut::installed() ? 1 : 2);
        goreOn_ = readDigitFile("gta_gore.txt", 1) != 0;
        on_ = mode_ != 0;
        // Lab: gta_cutshow.txt "upper" / "lower" = only that half drawn (to judge each one alone).
        showOnly_ = -1;
        if (FILE* f = std::fopen("gta_cutshow.txt", "r"); f != nullptr) {
            char word[16] = {};
            if (std::fscanf(f, "%15s", word) == 1) showOnly_ = std::strcmp(word, "upper") == 0 ? 0 : std::strcmp(word, "lower") == 0 ? 1 : -1;
            std::fclose(f);
        }
    }
    if (!on_) {
        if (!cuts_.empty()) reset();
        else drawcut::setHalves(nullptr, 0);   // a review, 11-29: nothing of the draw hook's left behind either
        return;
    }
    const std::size_t want = static_cast<std::size_t>(2 + skeleton::kJointCount * skeleton::kNumbersPerJoint);
    // Pieces the guest says are gone ({person, 100 + piece}): their halves go now.
    for (const auto& row : cut) {
        if (row.size() != 2 || row[1] < 100) continue;
        for (Cut& c : cuts_) {
            const int k = (row[1] - 100) & 1;
            if (c.person != row[0] || c.gone[k]) continue;
            c.gone[k] = true;
            BR_LOG_INFO("[cut] person %d piece %d: gone from Prototype (absorbed or taken away) - its half goes now", c.person, k);
        }
    }
    for (const auto& row : cut) {
        if (row.size() != want) continue;
        if (row[1] < 0 || row[1] > 3) continue;
        const int person = row[0], part = row[1] & 1;
        const bool vertical = row[1] >= 2;
        auto it = std::find_if(cuts_.begin(), cuts_.end(), [&](const Cut& c) { return c.person == person; });
        if (it == cuts_.end()) {
            // A new cut: GTA's person, hidden, and two clones of it (its look: clothes, face, hair).
            const Ped original = static_cast<Ped>(person);
            if (!ENTITY::DOES_ENTITY_EXIST(original) || !ENTITY::IS_ENTITY_A_PED(original)) continue;
            // A review, 11-29: the guest's id is not taken on trust - a cut person is hidden, owned and in the end
            // deleted. Never a player, and only someone the people mirror listed lately (or the body of his
            // disguise): an id from before a GTA restart, or one GTA has given to somebody else since, names
            // nobody of ours (a mission's ped among them).
            if (PED::IS_PED_A_PLAYER(original)) continue;
            if (person != keptBody_ && !PeopleMirror::listedLately(person, nowMs)) {
                static std::uint64_t saidMs = 0;
                if (nowMs - saidMs >= 5000) {
                    saidMs = nowMs;
                    BR_LOG_WARN("[cut] person %d: not one the people mirror listed lately - left alone", person);
                }
                continue;
            }
            Cut c;
            c.person = person;
            c.startMs = nowMs;
            const float heading = ENTITY::GET_ENTITY_HEADING(original);
            for (int k = 0; k < (mode_ == 1 ? 1 : 0); ++k) {   // the other one a tick later (below)
                const Ped clone = PED::CLONE_PED(original, heading, FALSE, TRUE);
                if (clone == 0) continue;
                ENTITY::SET_ENTITY_AS_MISSION_ENTITY(clone, TRUE, TRUE);
                ENTITY::SET_ENTITY_COLLISION(clone, FALSE, FALSE);
                ENTITY::FREEZE_ENTITY_POSITION(clone, TRUE);
                ENTITY::SET_ENTITY_INVINCIBLE(clone, TRUE);
                PED::SET_PED_CAN_RAGDOLL(clone, FALSE);
                PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(clone, TRUE);
                AI::TASK_STAND_STILL(clone, -1);
                ENTITY::SET_ENTITY_VISIBLE(clone, FALSE, FALSE);   // shown once posed
                // Its full-detail model at any distance: a lower level of detail is skinned to fewer
                // bones, which the collapse does not cover (the human, 11-27: "just spitting out clones
                // ... missing arms sometimes" - close up the halves came out right).
                PED::SET_PED_LOD_MULTIPLIER(clone, 10.0f);
                ENTITY::SET_ENTITY_LOD_DIST(clone, 500);
                c.clone[k] = clone;
            }
            if (person != keptBody_) {
                ENTITY::SET_ENTITY_VISIBLE(original, FALSE, FALSE);
                ENTITY::SET_ENTITY_COLLISION(original, FALSE, FALSE);
            }
            BR_LOG_INFO("[cut] person %d cut in two by Prototype: GTA's person hidden, drawn as two clones (%d, %d); piece %d is the upper half",
                        person, c.clone[0], c.clone[1], upperPart_);
            // At most kCutsMax cut people at a time (seen 11-27: 8 lying about at once, 16 halves, and the
            // draw hook's 16 places full - the next ones were drawn whole): the oldest go first.
            constexpr std::size_t kCutsMax = 12;
            while (cuts_.size() >= kCutsMax) {
                remove(cuts_.front(), "too many cut people at once - the oldest goes");
                cuts_.erase(cuts_.begin());
            }
            cuts_.push_back(c);
            listClones();
            it = cuts_.end() - 1;
        }
        Cut& c = *it;
        if (vertical && !c.vertical) {
            c.vertical = true;
            BR_LOG_INFO("[cut] person %d: cut down the middle (left / right halves)", person);
        }
        // GTA's whole person stays out of sight (seen 11-27: once hidden, a dead person the script did
        // not own was drawn whole again where it lay): owned, hidden and see-through every tick.
        // Not the body of his disguise: the people mirror keeps that one out of sight and shows it while he wears it.
        if (const Ped original = static_cast<Ped>(person); person != keptBody_ && ENTITY::DOES_ENTITY_EXIST(original)) {
            if (!ENTITY::IS_ENTITY_A_MISSION_ENTITY(original)) ENTITY::SET_ENTITY_AS_MISSION_ENTITY(original, TRUE, TRUE);
            ENTITY::SET_ENTITY_VISIBLE(original, FALSE, FALSE);
            ENTITY::SET_ENTITY_ALPHA(original, 0, FALSE);
        }
        if (mode_ != 1) {   // Prototype's pieces are the halves: GTA's person hidden, nothing posed
            c.lastMs[part] = nowMs;
            continue;
        }
        if (c.clone[part] == 0) {
            // Seen (11-27): the second CLONE_PED of the same tick gave 0. Made on a later tick, from
            // GTA's person, or else from the other half's clone.
            const Ped from = ENTITY::DOES_ENTITY_EXIST(static_cast<Ped>(person)) ? static_cast<Ped>(person) : static_cast<Ped>(c.clone[1 - part]);
            if (from != 0 && ENTITY::DOES_ENTITY_EXIST(from)) {
                const Ped made = PED::CLONE_PED(from, ENTITY::GET_ENTITY_HEADING(from), FALSE, TRUE);
                if (made != 0) {
                    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(made, TRUE, TRUE);
                    ENTITY::SET_ENTITY_COLLISION(made, FALSE, FALSE);
                    ENTITY::FREEZE_ENTITY_POSITION(made, TRUE);
                    ENTITY::SET_ENTITY_INVINCIBLE(made, TRUE);
                    PED::SET_PED_CAN_RAGDOLL(made, FALSE);
                    PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(made, TRUE);
                    AI::TASK_STAND_STILL(made, -1);
                    ENTITY::SET_ENTITY_VISIBLE(made, FALSE, FALSE);
                    PED::SET_PED_LOD_MULTIPLIER(made, 10.0f);
                    ENTITY::SET_ENTITY_LOD_DIST(made, 500);
                    c.clone[part] = made;
                    listClones();
                    BR_LOG_INFO("[cut] person %d: the clone for piece %d made a tick later (%d)", person, part, static_cast<int>(made));
                }
            }
        }
        const Ped clone = static_cast<Ped>(c.clone[part]);
        if (clone == 0 || !ENTITY::DOES_ENTITY_EXIST(clone)) continue;
        c.lastMs[part] = nowMs;
        // Did last tick's collapse hold until now? One bone of the collapsed half, read before this
        // tick's pose writes it again (the pelvis for the upper half, the head for the lower).
        if (static std::uint64_t heldSaidMs[2] = {0, 0}; c.posed[part] && nowMs - heldSaidMs[part] >= 1000) {
            heldSaidMs[part] = nowMs;
            float objectScale = -1.0f, localScale = -1.0f;
            const int probeTag = part == upperPart_ ? 0x2E28 : 0x796E;
            const bool read = lab.boneScale(clone, probeTag, objectScale, localScale);
            const Vector3 probe = PED::GET_PED_BONE_COORDS(clone, probeTag, 0.0f, 0.0f, 0.0f);
            const Vector3 spine = PED::GET_PED_BONE_COORDS(clone, 0x60F0, 0.0f, 0.0f, 0.0f);
            BR_LOG_INFO("[cut] person %d piece %d: since last tick its %s bone has object scale %.3f, local scale %.3f (%s); GTA puts it "
                        "%.2f m from the cut",
                        person, part, part == upperPart_ ? "pelvis" : "head", objectScale, localScale, read ? "read" : "NOT read",
                        std::sqrt((probe.x - spine.x) * (probe.x - spine.x) + (probe.y - spine.y) * (probe.y - spine.y) +
                                  (probe.z - spine.z) * (probe.z - spine.z)));
        }
        std::vector<std::int32_t> joints(row.begin() + 2, row.end());
        // A piece lying on the guest's ground slab lies at Mercer's ground height, not GTA's ground there (the
        // slab is one flat box at his height): its half is put on GTA's ground at that spot, so it does not go
        // up and down as he does (the human, 11-28: "the corpses seem to rise and lower depending on mercers y
        // position"). A piece in the air or on one of the feed's boxes (a roof) is left as Prototype has it.
        {
            float low = 1e9f;
            for (int j = 0; j < skeleton::kJointCount; ++j) low = (std::min)(low, joints[j * skeleton::kNumbersPerJoint + 1] * 0.01f);
            if (low - slabTop < 0.6f && low - slabTop > -1.0f) {
                const float hips[3] = {joints[0] * 0.01f, joints[1] * 0.01f, joints[2] * 0.01f};
                const float onSlab[3] = {hips[0], slabTop, hips[2]};
                const float aboveSlab[3] = {hips[0], slabTop + 1.0f, hips[2]};
                float g[3], s0[3], s1[3];
                if (placement::protoToGta(hips, g) && placement::protoToGta(onSlab, s0) && placement::protoToGta(aboveSlab, s1) && s1[2] - s0[2] > 0.1f) {
                    if (nowMs - c.groundMs[part] >= 300) {
                        float gz = 0.0f;
                        if (GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(g[0], g[1], (std::max)(g[2], s0[2]) + 10.0f, &gz, FALSE)) {
                            c.groundZ[part] = gz;
                            c.groundMs[part] = nowMs;
                        }
                    }
                    if (c.groundMs[part] != 0) {
                        const int dy = static_cast<int>(std::lround((c.groundZ[part] - s0[2]) / (s1[2] - s0[2]) * 100.0f));
                        for (int j = 0; j < skeleton::kJointCount; ++j) joints[j * skeleton::kNumbersPerJoint + 1] += dy;
                    }
                }
            }
        }
        // Posed by its piece; its other half is left out where GTA copies its bones for drawing
        // (draw_cut; the script's own collapse did not reach GTA's picture, seen 11-27).
        const bool posed = lab.poseFromGuest(clone, joints, nowMs, false) && (drawcut::installed() || lab.collapseHalf(clone, part == upperPart_));
        if (static std::uint64_t whereSaidMs[2] = {0, 0}; posed && nowMs - whereSaidMs[part] >= 1000) {
            whereSaidMs[part] = nowMs;
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(clone, FALSE);
            const Vector3 was = ENTITY::GET_ENTITY_COORDS(static_cast<Ped>(person), FALSE);
            float hips[3] = {0.0f, 0.0f, 0.0f};
            const float proto[3] = {joints[0] * 0.01f, joints[1] * 0.01f, joints[2] * 0.01f};
            placement::protoToGta(proto, hips);
            // Where GTA itself draws its head and pelvis (the pose it last drew), and whether on screen.
            const Vector3 head = PED::GET_PED_BONE_COORDS(clone, 0x796E, 0.0f, 0.0f, 0.0f);
            const Vector3 pelvis = PED::GET_PED_BONE_COORDS(clone, 0x2E28, 0.0f, 0.0f, 0.0f);
            BR_LOG_INFO("[cut] person %d piece %d: clone %d at (%.1f, %.1f, %.1f), visible %d, on screen %d, alpha %d; GTA draws its head at "
                        "(%.1f, %.1f, %.1f), pelvis at (%.1f, %.1f, %.1f); Prototype's hips at (%.1f, %.1f, %.1f); GTA's person at (%.1f, %.1f, "
                        "%.1f), visible %d",
                        person, part, static_cast<int>(clone), at.x, at.y, at.z, ENTITY::IS_ENTITY_VISIBLE(clone) ? 1 : 0,
                        ENTITY::IS_ENTITY_ON_SCREEN(clone) ? 1 : 0, ENTITY::GET_ENTITY_ALPHA(clone), head.x, head.y, head.z, pelvis.x, pelvis.y,
                        pelvis.z, hips[0], hips[1], hips[2], was.x, was.y, was.z,
                        ENTITY::IS_ENTITY_VISIBLE(static_cast<Ped>(person)) ? 1 : 0);
        }
        const bool upper = part == upperPart_;
        if (posed && c.posedMs[part] == 0) c.posedMs[part] = nowMs;
        // In GTA's look a clone is shown only once the draw hook cuts it (the human: "sometimes looks
        // like clones at first" - its first frames were drawn whole); after kReadyWaitMs it is shown anyway.
        constexpr std::uint64_t kReadyWaitMs = 600;
        const bool cutReady = mode_ != 1 || c.ready[part] || (c.posedMs[part] != 0 && nowMs - c.posedMs[part] > kReadyWaitMs);
        if (mode_ == 1 && posed && !c.ready[part] && cutReady && c.posedMs[part] != 0) {
            static std::uint64_t saidMs = 0;
            if (nowMs - saidMs > 2000) {
                saidMs = nowMs;
                BR_LOG_WARN("[cut] person %d piece %d: the draw hook has no fragCache for clone %d after %llu ms - shown anyway", person, part,
                            static_cast<int>(clone), static_cast<unsigned long long>(nowMs - c.posedMs[part]));
            }
        }
        const bool shown = posed && cutReady && (showOnly_ < 0 || (showOnly_ == 0) == upper);
        if (ENTITY::IS_ENTITY_VISIBLE(clone) != (shown ? TRUE : FALSE)) ENTITY::SET_ENTITY_VISIBLE(clone, shown ? TRUE : FALSE, FALSE);
        // The splash where the cut happened, and the gore on this half.
        if (goreOn_ && !c.splashed) {
            c.splashed = true;
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(static_cast<Ped>(person), FALSE);
            bloodDecal(kDecalBlood, at.x, at.y, at.z, 1.2f);
        }
        if (shown) gore(c, part, nowMs);
        if (posed != c.posed[part]) {
            c.posed[part] = posed;
            BR_LOG_INFO("[cut] person %d, piece %d (%s half, clone %d): %s", person, part, part == upperPart_ ? "upper" : "lower", c.clone[part],
                        posed ? "posed by its joints from Prototype, the other half collapsed" : "NOT posed - hidden");
        }
    }
    // Pieces Prototype no longer has: their clones go - a half at once, the cut when both are gone.
    bool changed = false;
    for (auto it = cuts_.begin(); it != cuts_.end();) {
        bool bothGone = true;
        for (int k = 0; k < 2; ++k) {
            const bool stale = it->lastMs[k] != 0 && nowMs - it->lastMs[k] > kHalfStaleMs;
            if ((it->gone[k] || stale) && it->clone[k] != 0 && ENTITY::DOES_ENTITY_EXIST(it->clone[k])) {
                if (ENTITY::IS_ENTITY_VISIBLE(it->clone[k])) ENTITY::SET_ENTITY_VISIBLE(it->clone[k], FALSE, FALSE);
                it->posed[k] = false;   // out of the draw hook's halves too
            }
            if (it->clone[k] != 0 && !it->gone[k] && !stale) bothGone = false;   // a half with no clone counts as gone
        }
        if (bothGone && (it->gone[0] || it->gone[1])) {
            remove(*it, "both of Prototype's pieces are gone");
            it = cuts_.erase(it);
            changed = true;
            continue;
        }
        bool live = false;
        for (int k = 0; k < 2; ++k) {
            const std::uint64_t last = it->lastMs[k] != 0 ? it->lastMs[k] : it->startMs;
            if (nowMs - last < kPieceGoneMs) live = true;
        }
        if (!live) {
            remove(*it, "Prototype's pieces are gone");
            it = cuts_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (changed) listClones();
    // The halves for GTA's drawing.
    drawcut::Half halves[drawcut::kMax];
    bool ready[drawcut::kMax];
    Cut* owner[drawcut::kMax];
    int part[drawcut::kMax];
    int n = 0;
    for (Cut& c : cuts_)
        for (int k = 0; k < 2 && n < drawcut::kMax; ++k)
            if (c.clone[k] != 0 && c.posed[k]) {
                owner[n] = &c;
                part[n] = k;
                // A vertical cut: piece 0 keeps the left side (gta_cutupper.txt 1 swaps both kinds).
                halves[n++] = {c.clone[k], k == upperPart_, c.vertical, k == upperPart_};
            }
    drawcut::setHalves(halves, mode_ == 1 ? n : 0, ready);
    for (int i = 0; i < n; ++i) {
        if (mode_ == 1 && ready[i] && !owner[i]->ready[part[i]] && owner[i]->posedMs[part[i]] != 0)
            BR_LOG_INFO("[cut] person %d piece %d: cut by the draw hook %llu ms after it was first posed", owner[i]->person, part[i],
                        static_cast<unsigned long long>(nowMs - owner[i]->posedMs[part[i]]));
        owner[i]->ready[part[i]] = ready[i];
    }
    if (static std::uint64_t saidMs = 0; n > 0 && nowMs - saidMs >= 5000) {
        saidMs = nowMs;
        BR_LOG_INFO("[cut] %d half/halves drawn by GTA; %u draws cut by the draw hook in the last 5 s", n, drawcut::takeCutDraws());
    }
}

}  // namespace bridge
