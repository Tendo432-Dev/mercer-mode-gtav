/*
 * dissection.hpp
 * -----------------------------------------------------------------------------
 * GTA's own people cut in two when Prototype cuts their stand-ins (docs/FEATURES.md, combat).
 *
 * Prototype owns the cut: a claw kill (or another of its moves) runs SpawnGibAction on the victim,
 * which replaces the body by two pieces - each a whole biped skeleton with half of the mesh - and
 * its physics throws them. The guest follows the pieces of mirrored people and sends their joints
 * (ServerFrame.cut: {id, piece, joints...}). Here GTA's person is hidden and drawn as two clones of
 * itself, each posed by one piece's joints with the other half of its skeleton collapsed to the cut.
 *
 * gta_cutupper.txt: which piece (0 or 1) is the upper half (default 0). gta_cut.txt: "0" = off.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>
#include <vector>

namespace bridge {

class SkeletonLab;

class Dissection {
public:
    // Every tick: `cut` = the newest ServerFrame.cut.
    // `slabTop` = the top of the guest's ground slab (Prototype y, m; the world feed's ground at his height).
    void tick(const std::vector<std::vector<std::int32_t>>& cut, SkeletonLab& lab, std::uint64_t nowMs, float slabTop);
    // A new link, or the mirror off: every clone deleted, every hidden person shown again.
    void reset();
    // The clones drawn for cut people: not people of their own (the mirror leaves them out).
    const std::vector<int>& clones() const { return cloneList_; }
    // ClientFrame.cut_by_host: GTA draws the halves (gta_cut.txt 1) - else Prototype's pieces show.
    bool byHost() const { return mode_ == 1; }
    // The person the people mirror keeps as the body of his disguise: a consume with claws cuts that person
    // too (Prototype tears them apart as it absorbs them), and that person is neither hidden nor deleted here.
    void setKeptBody(int ped) { keptBody_ = ped; }

private:
    struct Cut {
        int person = 0;
        int clone[2] = {0, 0};
        bool posed[2] = {false, false};
        std::uint64_t startMs = 0, lastMs[2] = {0, 0};
        bool ready[2] = {false, false};          // the draw hook cuts this clone (draw_cut)
        bool vertical = false;                   // cut down the middle (ServerFrame.cut piece + 2)
        // Gore (GTA's own blood): applied to the half once it is shown, spurts for a while, a pool under it once it lies still.
        bool bloodied[2] = {false, false};
        std::uint64_t shownMs[2] = {0, 0}, spurtMs[2] = {0, 0};
        bool pooled[2] = {false, false};
        bool splashed = false;                   // the splash where the cut happened
        std::uint64_t posedMs[2] = {0, 0};       // first posed
        bool gone[2] = {false, false};           // its piece is gone from Prototype (absorbed, taken away): its half hidden
        float groundZ[2] = {0.0f, 0.0f};          // GTA's ground under the half (read now and then)
        std::uint64_t groundMs[2] = {0, 0};
    };
    void remove(Cut& cut, const char* why);
    void gore(Cut& cut, int part, std::uint64_t nowMs);
    bool goreOn_ = true;
    void listClones();

    std::vector<Cut> cuts_;
    int keptBody_ = 0;
    std::vector<int> cloneList_;
    int upperPart_ = 0;
    bool on_ = true;
    int mode_ = 2;   // gta_cut.txt: 0 off, 1 GTA's look (clones posed by the pieces), 2 Prototype's pieces
    int showOnly_ = -1;   // gta_cutshow.txt: -1 both, 0 the upper half only, 1 the lower half only
    std::uint64_t readMs_ = 0;
};

}  // namespace bridge
