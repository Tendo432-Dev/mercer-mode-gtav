// The skeleton bridge, host side: a GTA ped posed by Mercer's joints from the guest.
//
// What is known and where from (MODLOG, session 30):
//  - A ped's skeleton: three pointer steps behind the entity (found by SkeletonLab::probe, which
//    checks itself against GTA's own bone positions); +0x00 data, +0x10 local matrices, +0x18 object
//    matrices, +0x20 bone count. In the data: +0x38 the parent index of every bone (16 bit).
//    A matrix is three axis rows and the position, in the ped's own space; object = local x the
//    parent's object (checked on the head and neck of a dumped ped).
//  - An object matrix written in the script tick reaches the picture; a local one does not.
//  - Prototype's biped at rest, in its model space (y up, forward -z): the axes of every bridged
//    joint, read from the running game (the table below).
//
// The map: a GTA bone runs along its own x, with its y to the front when the limb hangs (seen in
// the dump); a Prototype joint has its own, different axes. For every bone the frame GTA would have
// in Prototype's rest pose is built, expressed in the rest axes of its Prototype joint, and rebuilt
// from that joint's axes of this frame. Only rotations cross: the bones keep GTA's own lengths, the
// hips go where his hips are. Bones nobody poses (fingers, face) are carried along by their parents.

#include "skeleton_lab.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "main.h"
#include "natives.h"

#include "log.hpp"
#include "placement.hpp"
#include "protocol.hpp"

namespace bridge {
namespace {

struct V3 {
    float x, y, z;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 unit(V3 a) {
    const float n = std::sqrt(dot(a, a));
    return n > 1e-6f ? a * (1.0f / n) : V3{1.0f, 0.0f, 0.0f};
}

// Prototype's biped at rest: every bridged joint's own x and y axis in model space, in the order
// of skeleton::Joint. Read from pure3d::Skeleton +0x38 of the running game.
constexpr float kRest[skeleton::kJointCount][6] = {
    {1.00f, 0.00f, 0.00f, 0.00f, 1.00f, 0.00f},      // hips
    {1.00f, 0.00f, 0.00f, 0.00f, 1.00f, 0.00f},      // pelvis
    {0.00f, 1.00f, 0.05f, 0.00f, 0.05f, -1.00f},     // spine 0
    {0.00f, 1.00f, 0.01f, 0.00f, 0.01f, -1.00f},     // spine 1
    {0.00f, 1.00f, 0.01f, 0.00f, 0.01f, -1.00f},     // spine 2
    {0.00f, 0.93f, -0.36f, 0.00f, -0.36f, -0.93f},   // neck
    {0.00f, 0.02f, -1.00f, 0.00f, -1.00f, -0.02f},   // head
    {1.00f, 0.00f, 0.00f, 0.00f, 1.00f, -0.02f},     // clavicle A
    {0.51f, -0.86f, -0.02f, -0.06f, -0.01f, -1.00f}, // upper arm A
    {0.48f, -0.84f, -0.25f, -0.17f, 0.19f, -0.97f},  // forearm A
    {0.52f, -0.79f, -0.33f, 0.01f, 0.39f, -0.92f},   // hand A
    {1.00f, 0.00f, 0.00f, 0.00f, -1.00f, 0.02f},     // clavicle B
    {0.51f, 0.86f, 0.02f, -0.06f, 0.01f, 1.00f},     // upper arm B
    {0.48f, 0.84f, 0.25f, -0.17f, -0.19f, 0.97f},    // forearm B
    {0.52f, 0.79f, 0.33f, 0.01f, -0.39f, 0.92f},     // hand B
    {0.05f, -1.00f, -0.01f, -0.12f, -0.01f, 0.99f},  // thigh A
    {0.04f, -1.00f, 0.06f, -0.12f, 0.06f, 0.99f},    // calf A
    {0.20f, -0.49f, -0.85f, -0.03f, -0.87f, 0.49f},  // foot A
    {0.19f, -0.04f, -0.98f, 0.06f, -1.00f, 0.05f},   // toe A
    {0.05f, 1.00f, 0.01f, -0.12f, 0.01f, -0.99f},    // thigh B
    {0.04f, 1.00f, -0.06f, -0.12f, -0.06f, -0.99f},  // calf B
    {0.20f, 0.49f, 0.85f, -0.03f, 0.87f, -0.49f},    // foot B
    {0.19f, 0.04f, 0.98f, 0.06f, 1.00f, -0.05f},     // toe B
};

enum Along { kPlusX, kMinusX, kUp, kDown, kRight };   // where the GTA bone's own x points, at rest
enum Front { kFront, kTop, kBottom };         // what its own y leans to, at rest

struct Bone {
    int tagIfALeft, tagIfARight;   // GTA's bone tag, by which side Prototype's side A turns out to be
    int joint;
    Along along;
    Front front;
};
// GTA's tags: left arm FCD9 B1C5 EEEB 49D9, right arm 29D2 9D4D 6E5C DEAD, left leg E39F F9BB 3779 083C,
// right leg CA72 9000 CC4D 512D.
constexpr Bone kBones[] = {
    // The root (index 0, x to the right, y to the front): the spine and everything not under the
    // pelvis hangs from it, so it goes with his hips - left alone it kept GTA's own hip height and
    // turn, and his legs (from the pelvis, at his hips) came apart from the rest of him.
    {0x0000, 0x0000, skeleton::kHips, kRight, kFront},
    {0x2E28, 0x2E28, skeleton::kPelvis, kDown, kFront},
    {0x5C01, 0x5C01, skeleton::kSpine0, kPlusX, kFront},
    {0x60F0, 0x60F0, skeleton::kSpine1, kPlusX, kFront},
    {0x60F1, 0x60F1, skeleton::kSpine1, kPlusX, kFront},
    {0x60F2, 0x60F2, skeleton::kSpine2, kPlusX, kFront},
    {0x9995, 0x9995, skeleton::kNeck, kPlusX, kFront},
    {0x796E, 0x796E, skeleton::kHead, kUp, kFront},
    {0xFCD9, 0x29D2, skeleton::kClavicleA, kPlusX, kFront},
    {0xB1C5, 0x9D4D, skeleton::kUpperArmA, kPlusX, kFront},
    {0xEEEB, 0x6E5C, skeleton::kForearmA, kPlusX, kFront},
    {0x49D9, 0xDEAD, skeleton::kHandA, kPlusX, kFront},
    {0x29D2, 0xFCD9, skeleton::kClavicleB, kMinusX, kFront},
    {0x9D4D, 0xB1C5, skeleton::kUpperArmB, kMinusX, kFront},
    {0x6E5C, 0xEEEB, skeleton::kForearmB, kMinusX, kFront},
    {0xDEAD, 0x49D9, skeleton::kHandB, kMinusX, kFront},
    {0xE39F, 0xCA72, skeleton::kThighA, kPlusX, kFront},
    {0xF9BB, 0x9000, skeleton::kCalfA, kPlusX, kFront},
    {0x3779, 0xCC4D, skeleton::kFootA, kPlusX, kTop},
    {0x083C, 0x512D, skeleton::kToeA, kPlusX, kBottom},
    {0xCA72, 0xE39F, skeleton::kThighB, kMinusX, kFront},
    {0x9000, 0xF9BB, skeleton::kCalfB, kMinusX, kFront},
    {0xCC4D, 0x3779, skeleton::kFootB, kMinusX, kTop},
    {0x512D, 0x083C, skeleton::kToeB, kMinusX, kBottom},
};
constexpr int kPelvisTag = 0x2E28;

// A direction of Prototype's world as one of GTA's: the placement is a rotation and a shift, two points do it.
bool protoVectorToGta(const float proto[3], float out[3]) {
    const float zero[3] = {0.0f, 0.0f, 0.0f};
    float a[3], b[3];
    if (!placement::protoToGta(zero, a) || !placement::protoToGta(proto, b)) return false;
    for (int k = 0; k < 3; ++k) out[k] = b[k] - a[k];
    return true;
}
constexpr std::uint32_t kBonesMax = 512;

// gta_skelforce.txt = 1: a forced animation update before the pose. Off: with it on, the body
// showed GTA's own walk and not his moves (the human: "mercers animations dont work anymore").
bool forceAnimOn() {
    static bool on = false;
    static std::uint64_t readMs = 0;
    if (const std::uint64_t now = GetTickCount64(); now - readMs >= 2000) {
        readMs = now;
        bool wanted = false;
        if (FILE* f = std::fopen("gta_skelforce.txt", "r"); f != nullptr) {
            wanted = std::fgetc(f) == '1';
            std::fclose(f);
        }
        on = wanted;
    }
    return on;
}

// gta_heldanchor.txt (lab): how a held ped is put against the guest's joints - 0 the hips matched,
// 1 GTA's neck bone on his neck joint, 2 GTA's head bone on his neck joint (default), c = the three
// in turn, 1.5 s each. Read every second.
int heldAnchor(std::uint64_t nowMs) {
    static int mode = 2;
    static std::uint64_t readMs = 0;
    static bool cycle = false;
    if (nowMs - readMs >= 1000) {
        readMs = nowMs;
        int wanted = 2;
        cycle = false;
        if (FILE* f = std::fopen("gta_heldanchor.txt", "r"); f != nullptr) {
            const int c = std::fgetc(f);
            if (c == 'c') cycle = true;
            else if (c >= '0' && c <= '2') wanted = c - '0';
            std::fclose(f);
        }
        mode = wanted;
    }
    return cycle ? static_cast<int>((nowMs / 1500) % 3) : mode;
}

// [perf] inside the pose (the human: "running while holding someone causes fps drop"; the people
// part of the tick took 9 - 14 ms with someone held, 0.3 ms without): ms per part, summed.
double g_poseCost[8] = {};
std::uint32_t g_poseCalls = 0;
double poseNowMs() {
    static LARGE_INTEGER freq{};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}
void poseMark(int part, double& from) {
    const double t = poseNowMs();
    g_poseCost[part] += t - from;
    from = t;
}

}  // namespace

bool SkeletonLab::boneScale(int ped, int tag, float& objectScale, float& localScale) {
    const std::uintptr_t s = skeletonOf(ped);
    std::uintptr_t locals = 0, objects = 0;
    std::uint32_t count = 0;
    const int index = PED::GET_PED_BONE_INDEX(ped, tag);
    if (s == 0 || index < 0 || !read(s + 0x10, locals) || !read(s + 0x18, objects) || !read(s + 0x20, count) ||
        static_cast<std::uint32_t>(index) >= count || !regionAt(objects, count * 0x40u, false) || !regionAt(locals, count * 0x40u, false))
        return false;
    const float* o = reinterpret_cast<const float*>(objects) + static_cast<std::uint32_t>(index) * 16u;
    const float* l = reinterpret_cast<const float*>(locals) + static_cast<std::uint32_t>(index) * 16u;
    objectScale = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
    localScale = std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
    return true;
}

bool SkeletonLab::collapseHalf(int ped, bool keepUpper) {
    // Where the cut is: GTA's SKEL_Spine1 (tag 0x60F0). Prototype cuts its bodies at the waist (its
    // SpawnGibAction tracks name one bone, the same for both pieces).
    constexpr int kCutTag = 0x60F0;
    const std::uintptr_t s = skeletonOf(ped);
    std::uintptr_t data = 0, locals = 0, objects = 0, parents = 0;
    std::uint32_t count = 0;
    if (s == 0 || !read(s, data) || !read(s + 0x10, locals) || !read(s + 0x18, objects) || !read(s + 0x20, count) || count > kBonesMax ||
        !read(data + 0x38, parents) || !regionAt(parents, count * 2u, false) || !regionAt(locals, count * 0x40u, true) ||
        !regionAt(objects, count * 0x40u, true)) {
        return false;
    }
    float* local = reinterpret_cast<float*>(locals);
    const int cut = PED::GET_PED_BONE_INDEX(ped, kCutTag);
    if (cut <= 0 || static_cast<std::uint32_t>(cut) >= count) return false;
    const std::int16_t* parent = reinterpret_cast<const std::int16_t*>(parents);
    float* object = reinterpret_cast<float*>(objects);
    // Which bones hang from the cut (parents come before their children).
    static bool above[kBonesMax];
    for (std::uint32_t b = 0; b < count; ++b) {
        above[b] = static_cast<int>(b) == cut || (b > 0 && parent[b] >= 0 && above[parent[b]]);
    }
    // The stump's point: the last bone the kept half owns - SKEL_Spine1 for an upper half, its parent
    // (Spine0) for a lower one. Prototype's lower piece still has its upper bones, with no mesh on
    // them; they dangle where its physics leaves them, and a collapse to its Spine1 stretched the
    // shirt a metre across the ground (seen 11-27).
    const std::uint32_t stump = keepUpper ? static_cast<std::uint32_t>(cut) : static_cast<std::uint32_t>(parent[cut] > 0 ? parent[cut] : cut);
    const float* at = object + stump * 16u;
    const float cx = at[12], cy = at[13], cz = at[14];
    // GTA builds the object matrices from the local ones again later in the frame (poseFromGuest
    // keeps the locals in step for that reason; seen 11-27: with only the object matrices collapsed
    // a half came out whole). So both: no axes, and the place the cut point - in the parent's space
    // when the parent is whole, nothing when it is collapsed too (it is at the cut point already).
    int gone = 0;
    for (std::uint32_t b = 1; b < count; ++b) {
        if (above[b] == keepUpper) continue;
        float* o = object + b * 16u;
        float* l = local + b * 16u;
        const std::uint32_t pb = static_cast<std::uint32_t>(parent[b]);
        const bool parentGone = pb > 0 && above[pb] != keepUpper;
        float t[3] = {0.0f, 0.0f, 0.0f};
        if (!parentGone) {
            const float* p = object + pb * 16u;
            const float d[3] = {cx - p[12], cy - p[13], cz - p[14]};
            for (int r = 0; r < 3; ++r) t[r] = d[0] * p[r * 4] + d[1] * p[r * 4 + 1] + d[2] * p[r * 4 + 2];
        }
        // Not exactly nothing: seen 11-27, with zero axes the half was drawn whole (GTA's drawing
        // seems to refuse a degenerate matrix), so a hundredth of the size, turned as posed. The local
        // axes: a hundredth where the parent is whole; as they were where it is shrunk already.
        constexpr float kTiny = 0.01f;
        for (int k = 0; k < 12; ++k) {
            if ((k & 3) == 3) continue;
            o[k] *= kTiny;
            if (!parentGone) l[k] *= kTiny;
        }
        o[12] = cx;
        o[13] = cy;
        o[14] = cz;
        l[12] = t[0];
        l[13] = t[1];
        l[14] = t[2];
        ++gone;
    }
    // A kept bone hanging from a shrunk one (SKEL_Spine1 under Spine0 for an upper half): GTA builds
    // its object matrix as its local one times its parent's, which would shrink the whole kept half
    // too (seen 11-27: an upper half drawn as one hand). Its local matrix is made to undo the
    // parent's shrinking: local = object x parent^-1, the parent being kTiny x a rotation.
    constexpr float kTinyInv2 = 1.0f / (0.01f * 0.01f);
    for (std::uint32_t b = 1; b < count; ++b) {
        if (above[b] != keepUpper) continue;
        const std::uint32_t pb = static_cast<std::uint32_t>(parent[b]);
        if (pb == 0 || above[pb] == keepUpper) continue;
        const float* o = object + b * 16u;
        const float* p = object + pb * 16u;
        float* l = local + b * 16u;
        const auto in = [&](const float* v, float* out) {
            for (int c = 0; c < 3; ++c) out[c] = (v[0] * p[c * 4] + v[1] * p[c * 4 + 1] + v[2] * p[c * 4 + 2]) * kTinyInv2;
        };
        in(o, l);
        in(o + 4, l + 4);
        in(o + 8, l + 8);
        const float d[3] = {o[12] - p[12], o[13] - p[13], o[14] - p[14]};
        in(d, l + 12);
    }
    return gone > 0;
}

bool SkeletonLab::poseFromGuest(int ped, const std::vector<std::int32_t>& joints, std::uint64_t nowMs, bool byNeck) {
    double costFrom = poseNowMs();
    ++g_poseCalls;
    if (static std::uint64_t costSaidMs = 0; nowMs - costSaidMs >= 3000) {
        costSaidMs = nowMs;
        BR_LOG_INFO("[perf] pose, ms per call over %u calls: skeleton %.2f, IK natives %.2f, joints %.2f, place + turn %.2f, bones %.2f, "
                    "matrices %.2f, by neck %.2f, the rest %.2f",
                    g_poseCalls, g_poseCost[0] / g_poseCalls, g_poseCost[1] / g_poseCalls, g_poseCost[2] / g_poseCalls, g_poseCost[3] / g_poseCalls,
                    g_poseCost[4] / g_poseCalls, g_poseCost[5] / g_poseCalls, g_poseCost[6] / g_poseCalls, g_poseCost[7] / g_poseCalls);
        for (double& c : g_poseCost) c = 0.0;
        g_poseCalls = 0;
    }
    if (joints.size() != static_cast<std::size_t>(skeleton::kJointCount * skeleton::kNumbersPerJoint)) return false;
    if (ped == 0 || !ENTITY::DOES_ENTITY_EXIST(ped)) return false;
    // What memory may be touched is not asked of Windows anew every tick (regionAt keeps it 1 - 2 s;
    // seen: asked every tick, this first part took 5.7 - 6.6 ms a tick with someone in his hand -
    // 30 - 40 fps instead of 60). A ped's skeleton does not move while it lives, and one that is gone
    // stops at DOES_ENTITY_EXIST above.
    if (skeletonOf(ped) == 0) {
        // The chain behind a ped is found once, on the first ped that needs it. A review, 11-29: a ped the chain
        // found does not hold for is not posed, and probes nothing (a probe of it threw the chain away for all,
        // and with one throttle for one ped two such peds probed in turn every tick); with no chain yet, each
        // ped is probed at most once every 5 s.
        // 12-02: a ped none of the known chains holds for is probed too (at most once every 5 s); a chain it finds is
        // added to the others (chains_), so the first one found no longer decides for every ped of the session.
        for (auto it = posedProbeRetry_.begin(); it != posedProbeRetry_.end();) {
            if (nowMs >= it->second) it = posedProbeRetry_.erase(it);
            else ++it;
        }
        if (posedProbeRetry_.count(ped) != 0) return false;
        posedProbeRetry_[ped] = nowMs + 5000;
        if (!probe(ped)) return false;
    }
    const std::uintptr_t s = skeletonOf(ped);
    std::uintptr_t data = 0, locals = 0, objects = 0, parents = 0;
    std::uint32_t count = 0;
    if (s == 0 || !read(s, data) || !read(s + 0x10, locals) || !read(s + 0x18, objects) || !read(s + 0x20, count) || count > kBonesMax ||
        !read(data + 0x38, parents) || !regionAt(parents, count * 2u, false) || !regionAt(locals, count * 0x40u, true) ||
        !regionAt(objects, count * 0x40u, true)) {
        return false;
    }
    const std::int16_t* parent = reinterpret_cast<const std::int16_t*>(parents);
    float* local = reinterpret_cast<float*>(locals);
    float* object = reinterpret_cast<float*>(objects);
    if (parent[0] != -1) return false;
    for (std::uint32_t b = 1; b < count; ++b) {
        if (parent[b] < 0 || static_cast<std::uint32_t>(parent[b]) >= b) return false;   // not the table this was read from
    }

    poseMark(0, costFrom);
    // GTA's own IK works on the skeleton after the scripts (feet set on the ground, the head
    // turned to look, hands reaching): on a posed body it bends his limbs away from his pose (seen
    // in the real game: "only the legs are bugged out"). His pose has its own feet on the ground.
    PED::SET_PED_CAN_LEG_IK(ped, FALSE);
    PED::SET_PED_LEG_IK_MODE(ped, 0);
    PED::SET_PED_CAN_ARM_IK(ped, FALSE);
    PED::SET_PED_CAN_HEAD_IK(ped, FALSE);
    PED::SET_PED_CAN_TORSO_IK(ped, FALSE);
    // GTA animates the body every frame too (seen: it had written over the pose by the next tick
    // every time). Tried: FORCE_PED_AI_AND_ANIMATION_UPDATE here, before the pose - the body then
    // showed GTA's walk, not his moves (seen by the human); off unless gta_skelforce.txt = 1.
    if (forceAnimOn()) PED::_0x2208438012482A1A(ped, FALSE, FALSE);

    poseMark(1, costFrom);
    // His joints of this frame, in Los Santos: where, and their three axes.
    V3 at[skeleton::kJointCount], ax[skeleton::kJointCount], ay[skeleton::kJointCount], az[skeleton::kJointCount];
    for (int j = 0; j < skeleton::kJointCount; ++j) {
        const std::int32_t* n = &joints[static_cast<std::size_t>(j) * skeleton::kNumbersPerJoint];
        const float p[3] = {n[0] * 0.01f, n[1] * 0.01f, n[2] * 0.01f};
        const V3 x{n[3] * 0.001f, n[4] * 0.001f, n[5] * 0.001f}, y{n[6] * 0.001f, n[7] * 0.001f, n[8] * 0.001f};
        const V3 z = cross(x, y);
        const float xs[3] = {x.x, x.y, x.z}, ys[3] = {y.x, y.y, y.z}, zs[3] = {z.x, z.y, z.z};
        float o[3];
        if (!placement::protoToGta(p, o)) return false;
        at[j] = {o[0], o[1], o[2]};
        if (!protoVectorToGta(xs, o)) return false;
        ax[j] = unit({o[0], o[1], o[2]});
        if (!protoVectorToGta(ys, o)) return false;
        ay[j] = unit({o[0], o[1], o[2]});
        if (!protoVectorToGta(zs, o)) return false;
        az[j] = unit({o[0], o[1], o[2]});
    }

    poseMark(2, costFrom);
    // The ped's own space: it stands upright, turned to its heading.
    // The ped's own space: it stands upright, turned the way his toes point (-z of his hips). The
    // ped GTA moves for him is turned by Prototype's heading, which is a quarter turn from his toes
    // (seen: his moves are 90 deg from that heading, his toes are not), and a body turned that way
    // came out looking to his left whatever its bones said; so the body is turned to his toes here.
    // And its origin at his hips, where the joints of this same frame put them: GTA still draws its
    // own animation of the body now and then, around the ped's origin - which was the ped moved for
    // him, behind his hips by up to a frame of his run, so such a frame drew the body pulled back
    // (the human: "running forward and having to be pulled back to the same position").
    const Vector3 ahead = ENTITY::GET_ENTITY_FORWARD_VECTOR(ped);
    const V3 origin = at[skeleton::kHips];
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ped, origin.x, origin.y, origin.z, FALSE, FALSE, FALSE);
    const V3 pedFront = unit({ahead.x, ahead.y, 0.0f}), up{0.0f, 0.0f, 1.0f};
    const V3 toesNow = az[skeleton::kHips] * -1.0f;
    V3 front = pedFront;
    if (toesNow.x * toesNow.x + toesNow.y * toesNow.y > 0.01f) {
        front = unit({toesNow.x, toesNow.y, 0.0f});
        ENTITY::SET_ENTITY_HEADING(ped, std::atan2(-front.x, front.y) * 57.29578f);
    }
    const V3 right = cross(front, up);
    const auto own = [&](V3 v) { return V3{dot(v, right), dot(v, front), dot(v, up)}; };

    poseMark(3, costFrom);
    // Which side is Prototype's side A? His hips' own axes say it: x to side A, y up, the toes to -z,
    // so his right here is front x up = y x z. It is fixed by the handedness of the map between the
    // worlds (the placement mirrors: det -1, Prototype being left-handed), so it never changes. Taken
    // first from the shoulders against the ped's heading, it flipped whenever the ped did not face
    // as he does (seen: "his left" now and then), and the limbs swapped and mirrored.
    const V3 hx = ax[skeleton::kHips], hy = ay[skeleton::kHips], hz = az[skeleton::kHips];
    const bool aRight = dot(hx, cross(hy, hz)) > 0.0f;
    if (aRight != posedARight_ || nowMs - posedSideSaidMs_ > 30000) {
        // And how far the ped's heading is from his own front (the toes, -z of the hips), for the log.
        const V3 his = unit({-hz.x, -hz.y, 0.0f});
        const float off = std::atan2(dot(cross(pedFront, his), up), dot(pedFront, his)) * 57.29578f;
        BR_LOG_INFO("[skel] side A is his %s (from his hips' axes); the ped faces %.0f deg from his front", aRight ? "right" : "left", off);
        posedARight_ = aRight;
        posedSideSaidMs_ = nowMs;
    }
    const float side = aRight ? 1.0f : -1.0f;
    // Model space (x to side A's side, y up, forward -z) to a body's own space (x right, y front, z up).
    const auto body = [&](const float* m) { return V3{side * m[0], -m[2], m[1]}; };

    static bool mapped[kBonesMax];
    static V3 newX[kBonesMax], newY[kBonesMax], newZ[kBonesMax];
    std::memset(mapped, 0, sizeof(mapped));
    int pelvis = -1, posed = 0;
    int boneOf[skeleton::kJointCount];
    for (int& b : boneOf) b = -1;
    for (const Bone& bone : kBones) {
        const int index = bone.tagIfALeft == 0 ? 0 : PED::GET_PED_BONE_INDEX(ped, aRight ? bone.tagIfARight : bone.tagIfALeft);
        if (index < 0 || (index == 0 && bone.tagIfALeft != 0) || static_cast<std::uint32_t>(index) >= count) continue;
        const float* rest = kRest[bone.joint];
        const float restZ[3] = {rest[1] * rest[5] - rest[2] * rest[4], rest[2] * rest[3] - rest[0] * rest[5], rest[0] * rest[4] - rest[1] * rest[3]};
        const V3 xr = unit(body(rest));
        V3 yr = body(rest + 3);
        yr = unit(yr - xr * dot(yr, xr));
        V3 zr = body(restZ);
        zr = unit(zr - xr * dot(zr, xr) - yr * dot(zr, yr));
        // The frame GTA's bone has when the body stands in Prototype's rest pose.
        V3 gx = bone.along == kPlusX ? xr : bone.along == kMinusX ? xr * -1.0f : bone.along == kUp ? V3{0.0f, 0.0f, 1.0f} : bone.along == kRight ? V3{1.0f, 0.0f, 0.0f} : V3{0.0f, 0.0f, -1.0f};
        const V3 lean = bone.front == kFront ? V3{0.0f, 1.0f, 0.0f} : bone.front == kTop ? V3{0.0f, 0.0f, 1.0f} : V3{0.0f, 0.0f, -1.0f};
        const V3 gy = unit(lean - gx * dot(lean, gx));
        const V3 gz = cross(gx, gy);
        // The same frame, carried from the joint's rest axes to its axes of this frame.
        const auto now = [&](V3 a) { return own(ax[bone.joint] * dot(a, xr) + ay[bone.joint] * dot(a, yr) + az[bone.joint] * dot(a, zr)); };
        newX[index] = unit(now(gx));
        newY[index] = now(gy);
        newY[index] = unit(newY[index] - newX[index] * dot(newY[index], newX[index]));
        newZ[index] = cross(newX[index], newY[index]);
        mapped[index] = true;
        if (boneOf[bone.joint] < 0) boneOf[bone.joint] = index;
        ++posed;
        if (bone.tagIfALeft == kPelvisTag) pelvis = index;
    }
    poseMark(4, costFrom);
    if (pelvis < 0 || posed < 12) return false;

    // Did GTA's own animation write over the last tick's pose of the pelvis since? (For the log: if
    // it does, which of the two the picture gets depends on the order of GTA's frame.)
    if (posedPed_ == ped) {
        const float* o = object + static_cast<std::uint32_t>(pelvis) * 16u;
        float d = 0.0f;
        for (int k = 0; k < 12; ++k) d = std::fmax(d, std::fabs(o[k < 3 ? k : k < 6 ? k + 1 : k < 9 ? k + 2 : k + 3] - posedLast_[k]));
        ++posedTicks_;
        if (d > 1e-4f) ++posedOverwritten_;
    } else {
        posedTicks_ = posedOverwritten_ = 0;
    }

    // Every bone, parents first: the posed ones get their new axes, the others are carried by their
    // parent; all keep GTA's own length (the local position), but for the root and the pelvis,
    // which go to his hips.
    const V3 hips = own(at[skeleton::kHips] - origin);
    if (mapped[0]) {
        object[0] = newX[0].x; object[1] = newX[0].y; object[2] = newX[0].z;
        object[4] = newY[0].x; object[5] = newY[0].y; object[6] = newY[0].z;
        object[8] = newZ[0].x; object[9] = newZ[0].y; object[10] = newZ[0].z;
        object[12] = hips.x; object[13] = hips.y; object[14] = hips.z;
    }
    for (std::uint32_t b = 1; b < count; ++b) {
        const float* l = local + b * 16u;
        const float* p = object + static_cast<std::uint32_t>(parent[b]) * 16u;
        float* o = object + b * 16u;
        const V3 px{p[0], p[1], p[2]}, py{p[4], p[5], p[6]}, pz{p[8], p[9], p[10]}, pp{p[12], p[13], p[14]};
        const auto through = [&](const float* row) { return px * row[0] + py * row[1] + pz * row[2]; };
        V3 x, y, z;
        if (mapped[b]) {
            x = newX[b];
            y = newY[b];
            z = newZ[b];
        } else {
            x = through(l);
            y = through(l + 4);
            z = through(l + 8);
        }
        const V3 pos = static_cast<int>(b) == pelvis ? hips : through(l + 12) + pp;
        o[0] = x.x; o[1] = x.y; o[2] = x.z;
        o[4] = y.x; o[5] = y.y; o[6] = y.z;
        o[8] = z.x; o[9] = z.y; o[10] = z.z;
        o[12] = pos.x; o[13] = pos.y; o[14] = pos.z;
    }
    poseMark(5, costFrom);
    // A person in his hand: the whole body goes where its neck is in Prototype, all three ways -
    // that is where his hand has them (seen in the real games with the hips matched instead: "his
    // hand was on the chest instead of neck"; GTA's body is not proportioned as Prototype's).
    // Prototype's neck joint is the top of the neck (at rest 7 cm over the clavicles, the head 6 cm
    // higher); GTA's neck bone is its base, and its head bone is the top. Seen: GTA's neck on his
    // neck joint left his hand "still not quite on their neck" - his joints, drawn through
    // Prototype's own camera onto GTA's picture, put his neck joint at GTA's collar and his head
    // joint at GTA's chin. So GTA's head bone goes on his neck joint.
    // Checked against Prototype's own drawing of the victim (prototype_showheld.txt, both in one GTA
    // picture, the anchors in turn by gta_heldanchor.txt = c): with the head bone on his neck joint
    // the two bodies lie on each other; with the hips matched or the neck bones matched GTA's is
    // drawn higher. (Tried and dropped: the throat on the middle of his finger joints - his drawn
    // hand does not follow those joints; GTA's body came out higher than Prototype's.)
    const int neckBone = boneOf[skeleton::kHead];
    if (byNeck && neckBone >= 0) {
        const auto inWorld = [&](int bone) {
            const float* w = object + static_cast<std::uint32_t>(bone) * 16u;
            return origin + right * w[12] + front * w[13] + up * w[14];
        };
        const V3 headAt = inWorld(neckBone);
        V3 off = at[skeleton::kNeck] - headAt;
        const V3 byHead = off;
        const char* how = "its head bone on his neck joint";
        const int anchor = heldAnchor(nowMs);
        if (anchor != anchorSaid_) {
            anchorSaid_ = anchor;
            BR_LOG_INFO("[skel] held anchor now: %d (0 hips, 1 neck bone, 2 head bone)", anchor);
        }
        if (anchor == 0) {
            off = V3{0.0f, 0.0f, 0.0f};
            how = "the hips matched";
        } else if (anchor == 1 && boneOf[skeleton::kNeck] >= 0) {
            off = at[skeleton::kNeck] - inWorld(boneOf[skeleton::kNeck]);
            how = "its neck bone on his neck joint";
        }
        const V3 by = own(off);
        for (std::uint32_t b = mapped[0] ? 0u : 1u; b < count; ++b) {
            object[b * 16u + 12u] += by.x;
            object[b * 16u + 13u] += by.y;
            object[b * 16u + 14u] += by.z;
        }
        if (nowMs - neckSaidMs_ > 2000) {
            neckSaidMs_ = nowMs;
            BR_LOG_INFO("[skel] ped %d by its neck (%s): moved %.2f m (right %+.2f, front %+.2f, up %+.2f) from the hips matched",
                        ped, how, std::sqrt(dot(off, off)), by.x, by.y, by.z);
            // The rest of the upper body as written, against his joints (GTA keeps its own lengths);
            // and GTA's own word for the head (GET_PED_BONE_COORDS: the pose it last drew).
            char upper[256] = {0};
            int used = 0;
            const struct { int joint; const char* name; } parts[] = {{skeleton::kHead, "head"}, {skeleton::kClavicleA, "shoulder A"},
                                                                     {skeleton::kHandA, "hand A"}, {skeleton::kHandB, "hand B"}};
            for (const auto& part : parts) {
                if (boneOf[part.joint] < 0) continue;
                const float* w = object + static_cast<std::uint32_t>(boneOf[part.joint]) * 16u;
                const V3 d = origin + right * w[12] + front * w[13] + up * w[14] - at[part.joint];
                used += std::snprintf(upper + used, sizeof(upper) - used, " %s %.2f m (up %+.2f)", part.name, std::sqrt(dot(d, d)), d.z);
            }
            const Vector3 drawn = PED::GET_PED_BONE_COORDS(ped, 0x796E, 0.0f, 0.0f, 0.0f);
            const V3 dh = V3{drawn.x, drawn.y, drawn.z} - at[skeleton::kHead];
            BR_LOG_INFO("[skel] ped %d against his joints:%s; GTA's drawn head %.2f m (up %+.2f)", ped, upper, std::sqrt(dot(dh, dh)), dh.z);
        }
    }
    poseMark(6, costFrom);
    // His feet where his feet are: GTA's legs are a little shorter than his (seen: every leg joint
    // 4 - 7 cm high with the hips at his), so the whole body goes down by how high its ankles came
    // out against his - the hips a few cm under his instead of the feet over the ground.
    if (!byNeck) {
        float high = 0.0f;
        int ankles = 0;
        for (int j : {skeleton::kFootA, skeleton::kFootB}) {
            if (boneOf[j] < 0) continue;
            const float* o = object + static_cast<std::uint32_t>(boneOf[j]) * 16u;
            high += dot(origin + right * o[12] + front * o[13] + up * o[14] - at[j], up);
            ++ankles;
        }
        if (ankles > 0) {
            high /= static_cast<float>(ankles);
            for (std::uint32_t b = mapped[0] ? 0u : 1u; b < count; ++b) object[b * 16u + 14u] -= high;
        }
    }
    // The local matrices to agree (each bone in its parent's space): where GTA builds the object
    // matrices from the locals again after this, it builds his pose, not its own.
    for (std::uint32_t b = 0; b < count; ++b) {
        const float* o = object + b * 16u;
        float* l = local + b * 16u;
        if (b == 0) {
            if (mapped[0]) std::memcpy(l, o, 16 * sizeof(float));
            continue;
        }
        const float* p = object + static_cast<std::uint32_t>(parent[b]) * 16u;
        const V3 px{p[0], p[1], p[2]}, py{p[4], p[5], p[6]}, pz{p[8], p[9], p[10]}, pp{p[12], p[13], p[14]};
        const auto in = [&](V3 v) { return V3{dot(v, px), dot(v, py), dot(v, pz)}; };
        const V3 x = in({o[0], o[1], o[2]}), y = in({o[4], o[5], o[6]}), z = in({o[8], o[9], o[10]});
        const V3 t = in(V3{o[12], o[13], o[14]} - pp);
        l[0] = x.x; l[1] = x.y; l[2] = x.z;
        l[4] = y.x; l[5] = y.y; l[6] = y.z;
        l[8] = z.x; l[9] = z.y; l[10] = z.z;
        l[12] = t.x; l[13] = t.y; l[14] = t.z;
    }
    {
        const float* o = object + static_cast<std::uint32_t>(pelvis) * 16u;
        for (int k = 0; k < 12; ++k) posedLast_[k] = o[k < 3 ? k : k < 6 ? k + 1 : k < 9 ? k + 2 : k + 3];
        posedPed_ = ped;
    }
    // Which way the body faces, four ways, against where he goes (the human: "stuck looking left
    // even when moving forward"): his toes (from his skeleton), the root as written here, and the
    // body as GTA itself puts it (its two thighs through GET_PED_BONE_COORDS: front = up x right).
    if (nowMs - facingMs_ >= 200) {
        const V3 hipsNow = at[skeleton::kHips];
        V3 went = hipsNow - V3{facingFrom_[0], facingFrom_[1], facingFrom_[2]};
        went.z = 0.0f;
        const float dt = static_cast<float>(nowMs - facingMs_) * 0.001f;
        const bool moving = facingMs_ != 0 && dt < 1.0f && std::sqrt(dot(went, went)) / dt > 2.0f;
        facingFrom_[0] = hipsNow.x;
        facingFrom_[1] = hipsNow.y;
        facingFrom_[2] = hipsNow.z;
        facingMs_ = nowMs;
        if (moving && nowMs - facingSaidMs_ > 2000) {
            facingSaidMs_ = nowMs;
            const auto yawFrom = [&](V3 v) {
                v.z = 0.0f;
                v = unit(v);
                const V3 g = unit(went);
                return std::atan2(dot(cross(g, v), up), dot(g, v)) * 57.29578f;
            };
            const V3 toes = hz * -1.0f;
            const V3 rootFront = right * newY[0].x + front * newY[0].y + up * newY[0].z;
            const Vector3 l = PED::GET_PED_BONE_COORDS(ped, 0xE39F, 0.0f, 0.0f, 0.0f);
            const Vector3 r = PED::GET_PED_BONE_COORDS(ped, 0xCA72, 0.0f, 0.0f, 0.0f);
            const V3 gtaFront = cross(up, V3{r.x - l.x, r.y - l.y, r.z - l.z});
            BR_LOG_INFO("[skel] facing against where he goes (deg, + = to his left): his toes %.0f, the ped %.0f, the root as written %.0f, "
                        "the body as GTA puts it (thighs) %.0f",
                        yawFrom(toes), yawFrom(pedFront), mapped[0] ? yawFrom(rootFront) : 999.0f, yawFrom(gtaFront));
        }
    }
    if (nowMs - posedSaidMs_ > 5000) {
        posedSaidMs_ = nowMs;
        BR_LOG_INFO("[skel] ped %d posed by his joints: %d of %u bones set, the rest carried; side A is his %s; hips %.2f m over the ped's origin; "
                    "GTA wrote over the pose between ticks %u of %u times",
                    ped, posed, count, aRight ? "right" : "left", hips.z, posedOverwritten_, posedTicks_);
        posedTicks_ = posedOverwritten_ = 0;
        // Where the legs came out against his own joints (GTA's lengths are kept, so a few cm is right).
        char legs[256] = {0};
        int used = 0;
        const int which[] = {skeleton::kCalfA, skeleton::kFootA, skeleton::kToeA, skeleton::kCalfB, skeleton::kFootB, skeleton::kToeB};
        for (int j : which) {
            if (boneOf[j] < 0 || used >= static_cast<int>(sizeof(legs)) - 48) continue;
            const float* o = object + static_cast<std::uint32_t>(boneOf[j]) * 16u;
            const V3 w = origin + right * o[12] + front * o[13] + up * o[14];
            const V3 d = w - at[j];
            const char* name = (j == skeleton::kCalfA || j == skeleton::kCalfB) ? "knee" : (j == skeleton::kFootA || j == skeleton::kFootB) ? "ankle" : "toe";
            used += std::snprintf(legs + used, sizeof(legs) - used, " %s %c %.2f m (z %+.2f)", name, j < skeleton::kThighB ? 'A' : 'B',
                                  std::sqrt(dot(d, d)), d.z);
        }
        BR_LOG_INFO("[skel] legs against his joints:%s", legs);
    }
    poseMark(7, costFrom);
    return true;
}

}  // namespace bridge
