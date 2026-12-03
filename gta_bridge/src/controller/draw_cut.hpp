/*
 * draw_cut.hpp
 * -----------------------------------------------------------------------------
 * Half of a ped left out of GTA's own drawing (dissection in GTA's look, docs/FEATURES.md).
 *
 * A script cannot shrink a ped's bones: GTA rebuilds the skeleton after the script tick (seen
 * 2026-11-27: the collapsed bones read back at full scale every tick, the halves drawn whole).
 * GTA copies a ped's bone matrices off for drawing from the entity's fragCache (rage::fragCache:
 * +0x00 crSkeletonData*, +0x10 / +0x18 bone matrix arrays of 0x40 bytes a bone, +0x20 bone count)
 * in one function the community calls fragCache::DrawSkeleton / CopyOffMatrixSet. Its call sites
 * are hooked; for a listed ped, just before the copy, the bones of the hidden half get no axes
 * and the seam bone's place, so nothing of that half is drawn.
 *
 * Method and patterns: CamxxCore's DismembermentASI (public domain), kept working by 0x-FADED and
 * TeamHimes (Dismemberment Ultimate v1.5, 2026). Nothing of theirs is shipped; the patterns are
 * found in the running game (its code on disk does not match them).
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>

namespace bridge {
namespace drawcut {

// Finds the functions and hooks the call sites. Once, from the script thread, in game. False if
// any pattern is missing (then nothing is patched).
bool install();
bool installed();

// Script thread, every tick: the peds drawn as one half. `keepUpper` = the subtree of SKEL_Spine1
// (torso, arms, head) stays, false = it goes. Up to kMax; an empty call clears all.
constexpr int kMax = 48;
struct Half {
    int ped;
    bool keepUpper;
    // A cut down the middle (Prototype's vertical gib): `keepLeft` = the ped's left arm and leg stay,
    // the other side's fold into the body and the torso and head are drawn half as wide, on the kept side.
    bool vertical = false;
    bool keepLeft = false;
};
// `ready` (optional, one per half): the hook knows that ped's fragCache - its next draw is cut.
void setHalves(const Half* halves, int count, bool* ready = nullptr);

// For the log: how many draws were cut since the last call.
unsigned takeCutDraws();

}  // namespace drawcut
}  // namespace bridge
