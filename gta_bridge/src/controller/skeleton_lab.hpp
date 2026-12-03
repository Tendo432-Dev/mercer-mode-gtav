/*
 * skeleton_lab.hpp
 * -----------------------------------------------------------------------------
 * The lab for the skeleton bridge (docs/FEATURES.md, 5): can the plugin find a ped's bone matrices
 * in GTA's memory, and does a matrix written from the script tick reach the picture?
 *
 * Nothing here runs unless gta_skel.txt (GTA folder) says so, and it acts on one ped only: the
 * person Mercer holds (placed, frozen, close to the camera - easy to watch).
 *
 *   probe                 find the ped's skeleton: a search through the pointers behind the entity
 *                         for {.., .., local matrices, object matrices, bone count} whose head,
 *                         hand and foot matrices agree with GTA's own GET_PED_BONE_COORDS. Logged.
 *   turn o|l|b <tag> <deg>  every tick, turn that bone (GTA's bone tag, hex) by <deg> about the
 *                         ped's up axis, in its object matrix (o), its local matrix (l) or both.
 *
 * Read every 2 s; a file left as it is does nothing twice for "probe".
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace bridge {

class SkeletonLab {
public:
    // Every tick. `ped` = the person in Mercer's hand, 0 for none.
    void tick(int ped, std::uint64_t nowMs);
    // The bridge proper (skeleton_pose.cpp): pose `ped` by Mercer's joints of this frame
    // (ServerFrame.skeleton). Every tick the ped is to stand for him. False = not posed.
    // `byNeck`: the body is put where its neck is (a person in his hand: his hand has them by the
    // neck), not where its feet are.
    bool poseFromGuest(int ped, const std::vector<std::int32_t>& joints, std::uint64_t nowMs, bool byNeck = false);
    // After poseFromGuest in the same tick: one half of the body collapsed to the cut (its bones'
    // object matrices scaled to nothing at the waist), so the ped is drawn as the other half only.
    // `keepUpper`: true = the spine from SKEL_Spine1 up stays, false = the rest stays.
    bool collapseHalf(int ped, bool keepUpper);
    // How long the x axis of one bone's object matrix is right now (0 = collapsed), and its local one.
    bool boneScale(int ped, int tag, float& objectScale, float& localScale);

private:
    struct Region {
        std::uintptr_t begin, end;
        bool readable, writable;
        std::uint64_t expiresMs;   // asked again after this (each its own time, so not all in one tick)
    };
    bool regionAt(std::uintptr_t address, std::size_t size, bool write);
    template <typename T>
    bool read(std::uintptr_t address, T& out);
    bool looksLikeSkeleton(std::uintptr_t s, const int index[3], const float local[3][3], std::uint32_t& count);
    bool probe(int ped);
    std::uintptr_t skeletonOf(int ped);
    void turn(int ped, std::uint64_t nowMs);

    std::vector<Region> regions_;
    std::string command_;
    std::uint64_t readMs_ = 0, saidMs_ = 0;
    int probedPed_ = 0;
    bool found_ = false;
    std::uint32_t chain_[3] = {0, 0, 0};          // the chain the last probe found
    int depth_ = 0;
    // Every chain a probe has found (12-02: one session's first probe found entity +0x8, +0x200, +0x220 on the person
    // in his hand, which held for no disguise body, and nothing was probed again - the body went unposed in every tick,
    // "they arent rigged correctly anymore"; the session before found +0x50, +0x30, +0x20). skeletonOf tries each.
    struct Chain {
        std::uint32_t offsets[3];
        int depth;
    };
    std::vector<Chain> chains_;
    static constexpr std::size_t kMaxChains = 4;
    char what_ = 0;
    int tag_ = 0;
    float degrees_ = 0.0f;
    std::unordered_map<int, std::uint64_t> posedProbeRetry_;   // ped -> not probed again for posing before this
    std::uint64_t posedSaidMs_ = 0, posedSideSaidMs_ = 0;
    bool posedARight_ = false;
    // What this side wrote last tick on one bone, and how often GTA had written over it by the next.
    int posedPed_ = 0;
    float posedLast_[12] = {};
    std::uint32_t posedTicks_ = 0, posedOverwritten_ = 0;
    // Where his hips were, for which way he goes (the facing check in the log).
    float facingFrom_[3] = {};
    std::uint64_t facingMs_ = 0, facingSaidMs_ = 0;
    std::uint64_t neckSaidMs_ = 0;
    int anchorSaid_ = -1;
};

}  // namespace bridge
