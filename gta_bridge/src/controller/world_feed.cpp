#include "world_feed.hpp"

#include "main.h"
#include "natives.h"

#include "log.hpp"
#include "math.hpp"
#include "placement.hpp"
#include "world_query.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <cstdio>
#include <map>
#include <tuple>

namespace bridge {

namespace {

constexpr float kCell = 2.0f;        // grid cell (m), Prototype x/z
constexpr int kTile = 8;             // cells per tile side (16 m); boxes never span two tiles
constexpr int kTileRadius = 2;       // tiles measured around Mercer's tile (5 x 5 tiles, 80 m)
constexpr int kProbesPerTick = 48;   // ground probes per script tick
constexpr int kRaysPerTick = 24;     // wall rays per script tick
constexpr int kFenceRaysPerTick = 60;  // fence rays per script tick
constexpr float kFenceStepMax = 2.5f;  // cells this far apart in height still get fence rays (m)
constexpr int kFenceReach = 12;        // cells around Mercer that are checked for fences
// Fence rays hit the map AND placed objects (shape-test flags 1 | 16): GTA's fences, railings,
// gates and lamp posts are mostly objects, and with the map alone he ran through the golf
// course's fences.
constexpr int kFenceRayFlags = 1 | 16;
// Fence rays above the ground (m). The first three look for it (a rail fence has gaps one low
// ray slips through); the rest only measure how tall it is, all the way up: the golf course's
// net is some 15 m, and a panel that stopped at 2.5 m was a kerb Mercer ran up and over.
constexpr float kFenceHeights[] = {0.35f, 0.7f, 1.1f, 1.6f, 2.2f, 3.0f, 4.0f, 5.5f,
                                   7.5f,  10.0f, 13.0f, 17.0f, 22.0f, 28.0f};
constexpr int kFenceRayCount = static_cast<int>(sizeof(kFenceHeights) / sizeof(kFenceHeights[0]));
constexpr int kFenceSearchRays = 3;
// An edge where nothing was found is looked at again this often: gates move, and placed
// objects are not always there the first time.
constexpr std::uint64_t kFenceRetestMs = 8000;
// What the fence rays do not stop on, for the log only: map, objects, glass and foliage with no
// material left out. An edge that only this sees is counted (`wideOnly`).
constexpr int kFenceWideFlags = 1 | 16 | 64 | 256;
constexpr std::size_t kMaxPanels = 40;   // nearest fence panels sent
constexpr int kPanelHalfThickCm = 25;    // a sprint is ~0.3 m a frame: thinner and he tunnels
constexpr float kFenceCut = 32.0f;       // a fence line is cut into boxes at these marks (m)
constexpr float kFenceMinTop = 1.0f;     // lower than this is a kerb or a step, not a fence (m)
constexpr float kFenceFixLength = 4.0f;  // a line found over this length is kept (m)
constexpr float kProbeFromZ = 1000.0f;  // above everything in Los Santos
constexpr std::uint64_t kRetryMs = 2000;   // a cell with no ground (water, not streamed) is retried
constexpr std::uint64_t kSweepMs = 500;    // how often the grid is re-walked for such cells
constexpr float kMinRise = 0.6f;     // lower than this above the guest's ground plane = walkable
// A top this far over where one would stand can be the roof of a GTA interior; less is a step, a
// kerb or the next stretch of a sloped road (seen: downtown over the metro every road cell on a
// slope came back as an interior - GET_INTERIOR_FROM_COLLISION finds the tunnel - so its ground was
// left open, his run had no ground to follow and he ran level off the road: "movement down slopes
// is bugged again").
constexpr float kInteriorMinHeight = 2.2f;
constexpr float kInteriorCeiling = 4.0f;   // an interior's top reaches down to this over the street beside it
constexpr std::uint64_t kInteriorWaitMs = 8000;   // how long a cell waits for an interior's collision
constexpr float kStep = 0.25f;       // box tops are rounded to this (m) so neighbours merge
// ...in Mercer's tile and the ones touching it. Farther tiles are cut coarsely: their boxes only
// have to stop and carry him when he arrives fast, and they are re-cut finely once he is near.
// A coarse top is rounded UP, so he never sinks into a far roof.
constexpr float kFarStep = 3.0f;
constexpr float kSlab = 1.0f;        // thickness of a top that is open underneath (m)
constexpr float kFloorThickMax = 1.2f;    // an interior's floor: its top is looked for this far over its underside
constexpr float kFloorThickGuess = 0.4f;  // ...and taken this far over it when nothing answers
// Facades (walls at an angle to the grid): a wall whose normal is this far off the ray (sine of 20
// degrees) is one; the column's side behind it is pulled back this far (dm); along one plane the
// hits are joined into turned boxes this thick (half, m), lying behind the wall.
constexpr float kFacadeMinSine = 0.34f;
constexpr long kFacadeInsetDm = 8;
constexpr float kFacadeHalfThick = 0.5f;
constexpr std::size_t kMaxFacades = 30;   // nearest facade boxes sent
constexpr float kRayLow = 0.6f;      // wall rays run this far above the ground one stands on
constexpr float kRayHigh = 1.6f;
// Where a wall was found, two more rays this far to either side along the cell's edge, at this
// height, find what stands out of it (pilasters, ledges, a shop's frame): the face goes to the
// outermost. With the centre rays alone the face went to the window between two pilasters and
// he ran half inside them (seen downtown, Pillbox Hill: GTA's wall 0.51 m away, the box 1.89 m).
constexpr float kRaySide = 0.6f;
constexpr float kRayMid = 1.1f;
// Gentle ground: neighbouring cells whose tops differ by less than kWalkStep (m) count as one
// walkable surface; within kWalkReach cells of where Mercer stands on the plane it is not boxed.
constexpr float kWalkStep = 0.7f;
constexpr int kWalkReach = 8;
constexpr std::uint64_t kSeedKeepMs = 2000;  // ...and for this long after he leaves the plane
// The guest's physics context hangs past 512 objects in all, and Manhattan around its far
// stream point takes up to ~170 of them. The guest refuses and sheds boxes near that limit, the
// far end of the list first (it is sent nearest first), so the set can ask for more than fits
// when the engine is busy: downtown, 239 left up to 17 of the 25 tiles out and he ran through the
// big buildings ("he glitches through some of the big ones downtown", the human).
constexpr std::size_t kMaxBoxes = 320;  // + the ground box
constexpr std::uint64_t kRebuildMs = 250;
// Vehicles: gathered this often, within this range (m) of Mercer, the nearest kMaxVehicles.
// Their positions are rounded to kVehicleSnapCm so a parked car is not re-sent for jitter.
constexpr std::uint64_t kVehicleMs = 100;
constexpr float kVehicleRange = 35.0f;
constexpr std::size_t kMaxVehicles = 16;   // two boxes each
// A car is not a block: Prototype's are low at the bonnet and boot and taller at the cabin, and
// Mercer's parkour reads that height (a full-height box is a wall to climb, not a bonnet to run
// up). So a vehicle up to kCarMaxHeight is two boxes: its body to kCarBodyPart of its height,
// and a cabin on top over the middle kCarCabinPart of its length, set back by kCarCabinBack.
constexpr float kCarMaxHeight = 2.2f;
constexpr float kCarBodyPart = 0.55f;
constexpr float kCarCabinPart = 0.48f;
constexpr float kCarCabinBack = 0.06f;
constexpr int kVehicleSnapCm = 5;
// A moving vehicle's box is put this far ahead along its velocity (s): half the gather interval
// plus the trip to the guest and its next physics step. A bridge number, not measured yet.
constexpr float kVehicleLeadS = 0.2f;
// Moving the ground box. Settled = vertical speed below kSettleSpeed (m/s) for kSettleMs.
constexpr float kSettleSpeed = 0.6f;
constexpr std::uint64_t kSettleMs = 250;
constexpr float kStandBand = 0.4f;    // feet this close to his cell's top = standing on it
// Running on ground that was cut into boxes (a slope after a jump): his feet stay on his cell's
// top although he is never "settled" (sprinting uphill has vertical speed). After this long
// the ground comes up to him anyway, or he keeps vaulting from one terrace to the next.
constexpr std::uint64_t kRunLevelMs = 300;
constexpr float kRunBand = 0.6f;
constexpr float kOnGroundBand = 0.45f; // feet this close above the ground box = on it
constexpr float kDropStep = 1.2f;     // ground this far below the box under him = an edge
constexpr std::uint64_t kUnknownDropMs = 250;  // on an unmeasured cell this long: ask GTA's ground
constexpr float kEdgeSpeed = 4.0f;    // on the ground box and slower than this vertically: not a landing
// Running off an edge, the ground is dropped where he will be when the guest has it: this far ahead (s) along his
// horizontal speed, once he is faster than kEdgeLeadSpeed (m/s). The trip to the guest plus its next physics step.
constexpr float kEdgeLeadS = 0.1f;
constexpr float kEdgeLeadSpeed = 3.0f;
constexpr std::uint64_t kAirMs = 300; // in the air this long, this high: drop the ground
constexpr float kAirHeight = 2.0f;
constexpr int kGroundHalf = 100000;   // ground box half-size in x/z (cm)
// The ground box follows Mercer, so there is no edge to run off: once he is kGroundRecentre (m)
// from its centre it is re-centred on him, snapped to kGroundSnap (m).
constexpr float kGroundRecentre = 300.0f;
constexpr float kGroundSnap = 100.0f;
constexpr int kGroundDepth = 5000;    // ...and half its thickness
// Prototype's sea is at y ~ 0 and Mercer cannot swim (he leaps out again and again): the
// ground never goes near it. The guest starts high (prototype_floor.txt = 150) to leave room.
constexpr float kLowestGround = 20.0f;
constexpr float kRebuildShift = 0.15f;  // re-cut when the anchor's vertical offset moved this far
constexpr int kHoldCm = 5;  // a building box that moves less than this in every number is not re-sent
// Mercer's origin above his feet (Prototype): he reports y = 16.1 standing on a plane at 15.1.
constexpr float kOriginAboveFeet = 1.0f;
// Feet no lower than this under a slab's top = on it (walking down a sloped deck the top at the
// cell's centre can be a little above them); under it they are a slab and a body lower.
constexpr float kSlabStandBand = 1.0f;

constexpr std::uint8_t kFaceUnknown = 0;  // nothing says it is open underneath: column
constexpr std::uint8_t kFaceWall = 1;     // a wall between it and a neighbour one can stand in: column
constexpr std::uint8_t kFaceOpen = 2;     // open underneath: slab

int floorDiv(int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); }

// Tile offsets around the centre tile, nearest first.
const std::vector<std::pair<int, int>>& tileOffsets() {
    static const std::vector<std::pair<int, int>> offsets = [] {
        std::vector<std::pair<int, int>> v;
        for (int dz = -kTileRadius; dz <= kTileRadius; ++dz)
            for (int dx = -kTileRadius; dx <= kTileRadius; ++dx) v.emplace_back(dx, dz);
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
            return a.first * a.first + a.second * a.second < b.first * b.first + b.second * b.second;
        });
        return v;
    }();
    return offsets;
}

constexpr std::size_t kCellsPerTile = static_cast<std::size_t>(kTile) * kTile;

// The n-th cell of the walk around centre tile (tx, tz): tiles nearest first, row by row inside.
void walkCell(std::size_t n, int tx, int tz, int& ix, int& iz) {
    const auto& tile = tileOffsets()[n / kCellsPerTile];
    const int c = static_cast<int>(n % kCellsPerTile);
    ix = (tx + tile.first) * kTile + c % kTile;
    iz = (tz + tile.second) * kTile + c / kTile;
}
std::size_t walkLength() { return tileOffsets().size() * kCellsPerTile; }

// GTA x,y of a cell centre (the anchor's vertical offset does not move it).
bool cellToGta(int ix, int iz, float out[3]) {
    const float p[3] = {(ix + 0.5f) * kCell, 0.0f, (iz + 0.5f) * kCell};
    return placement::protoToGta(p, out);
}

int toCm(float metres) { return static_cast<int>(std::lround(metres * 100.0f)); }

}  // namespace

WorldFeed::WorldFeed() {
    // Not 1 after every restart: the guest ignores a revision number it already holds.
    rev_ = (static_cast<std::uint32_t>(GetTickCount64()) & 0x3FFFFFFFu) | 1u;
}

float WorldFeed::level(const Cell& c) { return c.face == kFaceOpen ? c.underZ : c.gtaTop; }

// A top that is open underneath, nearer the guest's ground plane than the ground under it: one walks
// on it (a bridge's deck), not under it.
bool WorldFeed::isDeck(const Cell& c, float guestFloorY, float shift) {
    return c.face == kFaceOpen && std::fabs(c.gtaTop + shift - guestFloorY) < std::fabs(c.underZ + shift - guestFloorY);
}

float WorldFeed::walkLevel(const Cell& c, float guestFloorY, float shift) {
    return isDeck(c, guestFloorY, shift) ? c.gtaTop : level(c);
}

WorldFeed::Ground WorldFeed::groundAt(const Vec3& p, float& gtaZ) const {
    if (!active_) return Ground::Unknown;
    const Cell* own = find(static_cast<int>(std::floor(p.x / kCell)),
                           static_cast<int>(std::floor(p.z / kCell)));
    if (own == nullptr || !own->known) return Ground::Unknown;
    // Under a roof the grid only knows the roof and the ground outside. On top of one (a bridge's
    // deck is open underneath too) its top is his ground: seen on a curved bridge, every cell of
    // the deck a slab, the ground unknown and he ran level off its slope ("mid air running").
    const float feet = p.y - kOriginAboveFeet;
    const auto onTopOf = [&](const Cell& c) { return c.face == kFaceOpen && feet >= c.gtaTop + shift_ - kSlabStandBand; };
    if (own->face == kFaceOpen && !onTopOf(*own)) return Ground::Covered;
    const auto surface = [&](const Cell& c) { return onTopOf(c) ? c.gtaTop : level(c); };
    const float base = surface(*own);
    // Blend between the four nearest cell centres, but only across one gentle surface: a
    // neighbour that is a step away (a wall, a roof) counts as this cell's own height.
    const float fx = p.x / kCell - 0.5f, fz = p.z / kCell - 0.5f;
    const int ix = static_cast<int>(std::floor(fx)), iz = static_cast<int>(std::floor(fz));
    const float ax = fx - ix, az = fz - iz;
    float sum = 0.0f;
    for (int dz = 0; dz < 2; ++dz) {
        for (int dx = 0; dx < 2; ++dx) {
            const Cell* c = find(ix + dx, iz + dz);
            const bool same = c != nullptr && c->known && std::fabs(surface(*c) - base) <= kWalkStep;
            sum += (dx ? ax : 1.0f - ax) * (dz ? az : 1.0f - az) * (same ? surface(*c) : base);
        }
    }
    gtaZ = sum;
    return Ground::Measured;
}

void WorldFeed::checkFooting(const MercerState& state, const Cell* here, int mx, int mz, bool onGround, bool onTop,
                             bool settled, std::uint64_t nowMs) {
    // Going up the way a wall run does: fast upwards, slow sideways, and not slowing as a jump does.
    const float vy = state.velocity.y;
    const float side = std::sqrt(state.velocity.x * state.velocity.x + state.velocity.z * state.velocity.z);
    if (vy > 3.0f && side < 3.5f) {
        if (climbSinceMs_ == 0) {
            climbSinceMs_ = nowMs;
            climbVy0_ = vy;
        }
    } else {
        climbSinceMs_ = 0;
    }
    if (nowMs - footCheckMs_ < 100) return;
    footCheckMs_ = nowMs;
    const float p[3] = {state.position.x, state.position.y, state.position.z};
    float g[3];
    if (!placement::protoToGta(p, g)) return;
    const int ped = PLAYER::PLAYER_PED_ID();
    const int kSolid = 1 | 2 | 16;   // map, vehicles, objects
    const float feetZ = g[2] - pedHeight_;
    const bool cellKnown = here != nullptr && here->known;
    const char* cellIs = !cellKnown ? "not measured" : here->face == kFaceOpen ? "a slab, open underneath" :
                         here->face == kFaceWall ? "a column with a wall" : "a column";
    float centre[3] = {0.0f, 0.0f, 0.0f};
    cellToGta(mx, mz, centre);

    // On a box (not the ground plane) and not moving up or down: GTA must have something there.
    const bool standing = !onGround && std::fabs(vy) < 2.0f &&
                          (settled || (onTop && onTopSinceMs_ != 0 && nowMs - onTopSinceMs_ >= 200));
    if (standing) {
        static const float kAround[5][2] = {{0.0f, 0.0f}, {0.35f, 0.0f}, {-0.35f, 0.0f}, {0.0f, 0.35f}, {0.0f, -0.35f}};
        float nearest = -1.0f;   // how far below his feet the highest thing found is
        bool under = false;
        for (const auto& o : kAround) {
            const RayHit h = castRay(Vec3{g[0] + o[0], g[1] + o[1], feetZ + 0.5f}, Vec3{g[0] + o[0], g[1] + o[1], feetZ - 3.0f},
                                     ped, kSolid, kRayHitSeeThrough);
            if (!h.hit) continue;
            const float below = feetZ - h.position.z;
            if (nearest < 0.0f || below < nearest) nearest = below;
            if (below < 0.6f) {
                under = true;
                break;
            }
        }
        if (!under) {
            ++airSeen_;
            if (nowMs - airLogMs_ >= 700) {
                airLogMs_ = nowMs;
                float gridZ = 0.0f;
                const Ground grid = groundAt(state.position, gridZ);
                BR_LOG_INFO("[air] standing on nothing of GTA's at gta (%.1f, %.1f, feet %.2f): the highest thing under him %.2f m "
                            "below%s; his cell (%d, %d) is %s, top %.2f at its centre (%.1f, %.1f), under %.2f; ground box %.2f; "
                            "the grid's ground for the follow %s %.2f; %u checks like this since the last line",
                            g[0], g[1], feetZ, nearest, nearest < 0.0f ? " (none within 3 m)" : "", mx, mz, cellIs,
                            cellKnown ? here->gtaTop : 0.0f, centre[0], centre[1], cellKnown ? here->underZ : 0.0f,
                            floorY_ - shift_, grid == Ground::Measured ? "" : grid == Ground::Covered ? "covered" : "unknown",
                            gridZ, airSeen_);
                airSeen_ = 0;
            }
        }
    }

    // The other way: standing, and GTA has a surface over his feet at his own body - he is in its
    // ground ("jumping under the bridge and landing on the street below it makes him go through
    // the ground", the human).
    if (std::fabs(vy) < 2.0f && (settled || onGround)) {
        const RayHit h = castRay(Vec3{g[0], g[1], feetZ + 1.2f}, Vec3{g[0], g[1], feetZ - 0.1f}, ped, 1 | 16, kRayHitSeeThrough);
        if (h.hit && h.position.z > feetZ + 0.3f && nowMs - buriedLogMs_ >= 700) {
            buriedLogMs_ = nowMs;
            float gridZ = 0.0f;
            const Ground grid = groundAt(state.position, gridZ);
            BR_LOG_INFO("[air] in GTA's ground: a surface %.2f m over his feet at gta (%.1f, %.1f, feet %.2f); %s; his cell (%d, %d) "
                        "is %s, top %.2f, under %.2f; ground box %.2f; the grid's ground for the follow %s %.2f",
                        h.position.z - feetZ, g[0], g[1], feetZ, onGround ? "on the ground box" : "on a box", mx, mz, cellIs,
                        cellKnown ? here->gtaTop : 0.0f, cellKnown ? here->underZ : 0.0f, floorY_ - shift_,
                        grid == Ground::Measured ? "" : grid == Ground::Covered ? "covered" : "unknown", gridZ);
        }
    }

    // Running up a wall: GTA's wall should be right beside him.
    if (climbSinceMs_ != 0 && nowMs - climbSinceMs_ >= 350 && vy > climbVy0_ - 3.0f) {
        float best = -1.0f;
        int bestK = -1;
        for (int k = 0; k < 8; ++k) {
            const float a = static_cast<float>(k) * 0.7853982f;
            const float dx = std::cos(a), dy = std::sin(a);
            const Vec3 from{g[0], g[1], g[2] + 0.3f};
            const RayHit h = castRay(from, Vec3{from.x + dx * 2.5f, from.y + dy * 2.5f, from.z}, ped, kSolid, kRayHitSeeThrough);
            if (!h.hit) continue;
            const float d = std::sqrt((h.position.x - from.x) * (h.position.x - from.x) + (h.position.y - from.y) * (h.position.y - from.y));
            if (best < 0.0f || d < best) {
                best = d;
                bestK = k;
            }
        }
        if (best < 0.0f || best > 1.2f) ++wallOffSeen_;
        else ++wallOnSeen_;
        if (nowMs - wallLogMs_ >= 700) {
            wallLogMs_ = nowMs;
            // The box he climbs against GTA's wall: for each neighbouring column that stands over
            // him, where its face is (the grid's wall rays run 0.6 and 1.6 m over the street) and
            // where GTA's wall is that way at his height.
            char faces[256];
            int len = 0;
            faces[0] = 0;
            static const int kSides[4][3] = {{1, 0, 1}, {-1, 0, 0}, {0, 1, 3}, {0, -1, 2}};   // dx, dz, the face of n towards him
            for (const auto& sd : kSides) {
                const Cell* n = find(mx + sd[0], mz + sd[1]);
                if (n == nullptr || !n->known || n->face == kFaceOpen || n->gtaTop + shift_ < state.position.y) continue;
                const float edge = n->edge[sd[2]] * 0.1f;
                const float face = sd[0] > 0 ? (mx + 1) * kCell - edge - state.position.x
                                 : sd[0] < 0 ? state.position.x - mx * kCell - edge
                                 : sd[1] > 0 ? (mz + 1) * kCell - edge - state.position.z
                                             : state.position.z - mz * kCell - edge;
                const float tp[3] = {state.position.x + sd[0] * 4.0f, state.position.y, state.position.z + sd[1] * 4.0f};
                float tg[3];
                float gtaWall = -1.0f;
                if (placement::protoToGta(tp, tg)) {
                    const RayHit h = castRay(Vec3{g[0], g[1], g[2] + 0.3f}, Vec3{tg[0], tg[1], g[2] + 0.3f}, ped, kSolid, kRayHitSeeThrough);
                    if (h.hit) gtaWall = std::sqrt((h.position.x - g[0]) * (h.position.x - g[0]) + (h.position.y - g[1]) * (h.position.y - g[1]));
                }
                if (len < 200)
                    len += std::snprintf(faces + len, sizeof(faces) - len, " %s%s: box %.2f m, GTA %.2f m (top %.1f, %s);",
                                         sd[0] > 0 ? "+x" : sd[0] < 0 ? "-x" : "", sd[1] > 0 ? "+z" : sd[1] < 0 ? "-z" : "", face, gtaWall,
                                         n->gtaTop, n->face == kFaceWall ? "wall" : "column");
            }
            BR_LOG_INFO("[wall] going up at %.1f m/s for %llu ms at gta (%.1f, %.1f, %.1f): GTA's nearest wall %.2f m away%s "
                        "(towards %d deg); his cell (%d, %d) is %s, top %.2f; beside him:%s checks off a wall / on one since the last "
                        "line: %u / %u",
                        vy, static_cast<unsigned long long>(nowMs - climbSinceMs_), g[0], g[1], g[2], best,
                        best < 0.0f ? " (none within 2.5 m)" : best > 1.2f ? " (not on it)" : "", bestK * 45, mx, mz, cellIs,
                        cellKnown ? here->gtaTop : 0.0f, len > 0 ? faces : " no column over him;", wallOffSeen_, wallOnSeen_);
            wallOffSeen_ = wallOnSeen_ = 0;
        }
    }
}

void WorldFeed::moveGround(const MercerState& state, int mx, int mz, std::uint64_t nowMs) {
    const float feet = state.position.y - kOriginAboveFeet;
    if (std::fabs(state.velocity.y) > kSettleSpeed) unsettledMs_ = nowMs;
    const bool settled = nowMs - unsettledMs_ >= kSettleMs;
    if (settled) settledMs_ = nowMs;
    const bool onGround = feet <= floorY_ + kOnGroundBand;
    float target = floorY_;
    const char* why = nullptr;
    float edgeZ = 0.0f;
    const Cell* here = find(mx, mz);
    const bool onTop = here != nullptr && here->known && !onGround &&
                       std::fabs(feet - (here->gtaTop + shift_)) <= kRunBand;
    if (!onTop) onTopSinceMs_ = 0;
    else if (onTopSinceMs_ == 0) onTopSinceMs_ = nowMs;
    checkFooting(state, here, mx, mz, onGround, onTop, settled, nowMs);
    // Is he on the ground box over something lower (or over a cell nobody has measured)? Since
    // when: the ground has to drop then, or he runs on air (the human: "cartoony run off the
    // side of something and take a couple of seconds to realise hes not standing on something").
    const bool cellUnknown = here == nullptr || !here->known;
    const bool cellLower = !cellUnknown && here->face != kFaceOpen && here->gtaTop + shift_ < floorY_ - kDropStep;
    if (onGround && (cellLower || cellUnknown)) {
        if (overDropSinceMs_ == 0) overDropSinceMs_ = nowMs;
    } else {
        overDropSinceMs_ = 0;
    }
    // GTA's own ground under him, when it is well below his feet (a drop); false = none there.
    const auto dropBelow = [&](float& gtaZ, float& feetZ, float leadS = 0.0f) {
        const float p[3] = {state.position.x + state.velocity.x * leadS, state.position.y, state.position.z + state.velocity.z * leadS};
        float g[3];
        gtaZ = feetZ = 0.0f;
        if (!placement::protoToGta(p, g)) return false;
        feetZ = g[2] - pedHeight_;
        return GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(g[0], g[1], g[2] + 0.6f, &gtaZ, FALSE) != 0 && gtaZ < feetZ - kDropStep;
    };
    // Where he will be in kEdgeLeadS, running: its cell measured and lower than where he stands, and GTA's ground there
    // well below his feet (gtaZ = that ground). The grid decides, not GTA's ground probe alone: that one does not see
    // a bus or a prop he stands on.
    const auto leadLower = [&](float& gtaZ) {
        const float vx = state.velocity.x, vz = state.velocity.z;
        if (vx * vx + vz * vz <= kEdgeLeadSpeed * kEdgeLeadSpeed) return false;
        const Cell* ahead = find(static_cast<int>(std::floor((state.position.x + vx * kEdgeLeadS) / kCell)),
                                 static_cast<int>(std::floor((state.position.z + vz * kEdgeLeadS) / kCell)));
        if (ahead == nullptr || ahead == here || !ahead->known || ahead->face == kFaceOpen) return false;
        if (ahead->gtaTop + shift_ >= floorY_ - kDropStep) return false;
        // An edge is that close ahead: GTA's ground already low at his feet (he is past it, his own cell's centre still
        // on the roof) or where he will be.
        float feetZ = 0.0f;
        return dropBelow(gtaZ, feetZ) || dropBelow(gtaZ, feetZ, kEdgeLeadS);
    };
    if (!settled && onTop && nowMs - onTopSinceMs_ >= kRunLevelMs && std::fabs(state.velocity.y) < 6.0f) {
        target = feet;
        why = "up to his feet, running";
    } else if (onGround && std::fabs(state.velocity.y) < kEdgeSpeed && (cellLower || leadLower(edgeZ))) {
        // Also the cell he runs into by the time the guest has the new ground: by his own 2 m cell alone (its centre
        // lower) he ran on air for up to a cell past the edge, and then the trip to the guest (seen 11-29 off the
        // hospital's roof: "the floaty cartoon run ... it takes a second for him to start falling").
        // His own cell's centre is lower than where he stands. That is an edge he walked off -
        // unless GTA still has a floor at his feet (a terrace or steps inside the cell: the
        // grid is too coarse there, and he must not drop through it). And only when GTA itself
        // has ground well below his feet there: then that is where the ground goes. No ground
        // found at all (unloaded, water) = stay. Not tied to "settled": running off a roof he
        // sinks at 0.4 to 0.9 m/s, which kept the ground up for another 0.3 to 0.7 s (seen).
        float nz = 0.0f, feetZ = 0.0f;
        if (cellLower && dropBelow(nz, feetZ)) {
            target = nz + shift_;  // let him fall
            why = "down past an edge";
        } else if (!cellLower) {
            target = edgeZ + shift_;  // the cell ahead: GTA's ground there
            why = "down past an edge just ahead of him";
        }
    } else if (settled && here != nullptr && here->known) {
        if (!onGround && std::fabs(feet - (here->gtaTop + shift_)) <= kStandBand) {
            target = feet;  // at rest on top of something: that is the ground now
            why = "up to his feet";
        }
    } else if (onGround && cellUnknown && overDropSinceMs_ != 0 && nowMs - overDropSinceMs_ >= kUnknownDropMs) {
        // Nobody has measured the cell he is in (he outran the probes): GTA's own ground decides.
        float nz = 0.0f, feetZ = 0.0f;
        if (dropBelow(nz, feetZ)) {
            target = nz + shift_;
            why = "down past an edge, cell not measured";
        }
    } else if (!settled && !onTop && nowMs - settledMs_ >= kAirMs && feet - floorY_ > kAirHeight) {
        // In the air: whatever he comes down on has to exist, so the ground goes to the
        // lowest ground around and everything above it becomes boxes. Checked all the way
        // down: a long glide brings lower ground into view.
        float lowest = floorY_;
        for (const auto& kv : cells_) {
            if (kv.second.known) lowest = (std::min)(lowest, level(kv.second) + shift_);
        }
        if (lowest < floorY_ - kMinRise) {
            target = lowest;
            why = "down for a jump";
        }
    }
    if (why == nullptr) {
        // Still on the ground box over something lower after a while: say what is in the way.
        if (overDropSinceMs_ != 0 && nowMs - overDropSinceMs_ >= 400 && nowMs - edgeLogMs_ >= 500) {
            edgeLogMs_ = nowMs;
            float nz = 0.0f, feetZ = 0.0f;
            const bool drop = dropBelow(nz, feetZ);
            BR_LOG_INFO("[feed] on the ground box over lower ground for %llu ms, not dropped: settled %d (vy %.2f), cell %s "
                        "(top %.2f, ground box %.2f), GTA ground %.2f under feet at %.2f -> %s",
                        static_cast<unsigned long long>(nowMs - overDropSinceMs_), settled ? 1 : 0, state.velocity.y,
                        cellUnknown ? "not measured" : here->face == kFaceOpen ? "open underneath" : "lower",
                        cellUnknown ? 0.0f : here->gtaTop + shift_, floorY_, nz, feetZ, drop ? "a drop" : "no drop");
        }
        // At rest on a box that is not GTA's ground: how far off, and what the grid has there.
        if (settled && !onGround && nowMs - settledMs_ < 50 && nowMs - unsettledMs_ >= 1000 && nowMs - floatLogMs_ >= 1000) {
            const float p[3] = {state.position.x, state.position.y, state.position.z};
            float g[3], nz = 0.0f;
            if (placement::protoToGta(p, g) && GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(g[0], g[1], g[2] + 0.6f, &nz, FALSE) != 0) {
                const float off = g[2] - pedHeight_ - nz;
                if (std::fabs(off) > 0.15f && std::fabs(off) < 3.0f) {
                    floatLogMs_ = nowMs;
                    BR_LOG_INFO("[feed] at rest %.2f m %s GTA's ground, on a box: feet %.2f, his cell %s top %.2f, ground box "
                                "%.2f",
                                std::fabs(off), off > 0.0f ? "above" : "below", feet,
                                cellUnknown ? "not measured," : here->face == kFaceOpen ? "open underneath," : "known,",
                                cellUnknown ? 0.0f : here->gtaTop + shift_, floorY_);
                    // Which of our boxes holds him: a top at his feet, its footprint (plus 0.45 m,
                    // his body's radius) around him. How far it reaches past him on its four sides.
                    for (const Box& b : boxes_) {
                        const float top = (b[1] + b[4]) * 0.01f;
                        if (top < feet - 0.35f || top > feet + 0.1f) continue;
                        const float ax = b[7] * 0.0001f, az = b[8] * 0.0001f;
                        const float rx = state.position.x - b[0] * 0.01f, rz = state.position.z - b[2] * 0.01f;
                        const float along = rx * ax + rz * az, across = -rx * az + rz * ax;
                        const float h0 = b[3] * 0.01f, h2 = b[5] * 0.01f;
                        if (std::fabs(along) > h0 + 0.45f || std::fabs(across) > h2 + 0.45f) continue;
                        const char* what = b[6] == 2   ? "vehicle"
                                           : b[3] == kPanelHalfThickCm || b[5] == kPanelHalfThickCm ? "panel"
                                           : b[7] != 10000 || b[8] != 0 ? "turned (fence line / facade)"
                                                                        : "cells";
                        BR_LOG_INFO("[feed] ... held by a %s box: top %+.2f m, %.1f x %.1f m, it reaches %.2f / %.2f m past "
                                    "him along its axis, %.2f / %.2f across (negative = he is beside it)",
                                    what, top - feet, h0 * 2.0f, h2 * 2.0f, h0 - along, h0 + along, h2 - across, h2 + across);
                    }
                    {
                        // GTA's ground 0.6 m around his feet: where the real edge is.
                        char ring[160];
                        int n = 0;
                        static const float kRing[4][2] = {{0.6f, 0.0f}, {-0.6f, 0.0f}, {0.0f, 0.6f}, {0.0f, -0.6f}};
                        for (const auto& o : kRing) {
                            float gz = 0.0f;
                            const bool got = GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(g[0] + o[0], g[1] + o[1], g[2] + 0.6f, &gz, FALSE) != 0;
                            n += std::snprintf(ring + n, sizeof(ring) - n, " %s%.2f", got ? "" : "?",
                                               got ? gz - (g[2] - pedHeight_) : 0.0f);
                        }
                        BR_LOG_INFO("[feed] ... GTA's ground 0.6 m to +x -x +y -y of his feet (gta, m over his feet):%s", ring);
                    }
                    // The cells around him, row by row (z), heights in m over his feet: W<top> a wall
                    // column, O<underside>..<top> an open top (with /<floor top> per upper floor), C a
                    // column of ground, ? not measured. Every 10 s at most.
                    static std::uint64_t dumpMs = 0;
                    for (int dz = -2; dz <= 2 && nowMs - dumpMs >= 10000; ++dz) {
                        std::string row;
                        for (int dx = -2; dx <= 2; ++dx) {
                            const Cell* c = find(mx + dx, mz + dz);
                            char one[96];
                            if (c == nullptr || !c->known) {
                                std::snprintf(one, sizeof(one), "%s?", dx == 0 && dz == 0 ? "*" : "");
                            } else if (c->face == kFaceOpen) {
                                int n = std::snprintf(one, sizeof(one), "%sO%.1f..%.1f", dx == 0 && dz == 0 ? "*" : "",
                                                      c->undersideZ + shift_ - feet, c->gtaTop + shift_ - feet);
                                for (int f = 0; f < c->floors && n < 80; ++f)
                                    n += std::snprintf(one + n, sizeof(one) - n, "/%.1f", c->floorTopZ[f] + shift_ - feet);
                            } else {
                                std::snprintf(one, sizeof(one), "%s%c%.1f", dx == 0 && dz == 0 ? "*" : "",
                                              c->face == kFaceWall ? 'W' : 'C', c->gtaTop + shift_ - feet);
                            }
                            row += one;
                            row += dx < 2 ? "  " : "";
                        }
                        BR_LOG_INFO("[feed] cells z%+d: %s", dz, row.c_str());
                        if (dz == 2) dumpMs = nowMs;
                    }
                }
            }
        }
        return;
    }
    const bool lowering = target < floorY_;
    target = std::round(target * 100.0f) * 0.01f;
    if (lowering) target = (std::max)(target, kLowestGround);
    if (target == floorY_ || (lowering && target > floorY_)) return;
    BR_LOG_INFO("[feed] ground %.2f -> %.2f (%s; feet %.2f; over lower ground for %llu ms)", floorY_, target, why, feet,
                static_cast<unsigned long long>(overDropSinceMs_ != 0 ? nowMs - overDropSinceMs_ : 0));
    // Lower ground: the terrain that was left to it (the gentle ground near where he last
    // stood) has to be boxes NOW. Kept unboxed for its two seconds, he came off a wall and
    // fell through the street.
    if (lowering) haveSeed_ = false;
    floorY_ = target;
    dirty_ = true;
    lastBuildMs_ = 0;  // re-cut now, not at the next 250 ms slot
}

void WorldFeed::findFences(int cx, int cz, std::uint64_t nowMs) {
    if (nowMs - fenceRetestMs_ >= kFenceRetestMs) {
        fenceRetestMs_ = nowMs;
        for (int dz = -kFenceReach; dz <= kFenceReach; ++dz) {
            for (int dx = -kFenceReach; dx <= kFenceReach; ++dx) {
                const std::int64_t k = key(cx + dx, cz + dz);
                const auto it = cells_.find(k);
                if (it == cells_.end()) continue;
                for (int side = 0; side < 2; ++side) {
                    if (panels_.find(k * 8 + side * 4) == panels_.end()) {
                        it->second.fenceTested &= static_cast<std::uint8_t>(~(1u << side));
                    }
                }
            }
        }
    }
    // The cells around Mercer, nearest first, every tick: what he is about to reach is checked
    // before what he has left behind. Each cell looks towards +x and +z.
    static const std::vector<std::pair<int, int>> offsets = [] {
        std::vector<std::pair<int, int>> v;
        for (int dz = -kFenceReach; dz <= kFenceReach; ++dz)
            for (int dx = -kFenceReach; dx <= kFenceReach; ++dx) v.emplace_back(dx, dz);
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
            return a.first * a.first + a.second * a.second < b.first * b.first + b.second * b.second;
        });
        return v;
    }();
    static const int kSides[2][2] = {{1, 0}, {0, 1}};
    const int ped = PLAYER::PLAYER_PED_ID();
    int rays = 0;
    // Two passes: edges never looked at first (what he is running towards), then the ones
    // being looked at again. fenceTested: bit 0 / 1 = side done, bit 2 / 3 = done at least once.
    for (int pass = 0; pass < 2; ++pass)
    for (std::size_t visited = 0; visited < offsets.size() && rays < kFenceRaysPerTick; ++visited) {
        const int ix = cx + offsets[visited].first, iz = cz + offsets[visited].second;
        const auto it = cells_.find(key(ix, iz));
        if (it == cells_.end() || !it->second.known || (it->second.fenceTested & 3u) == 3u) continue;
        Cell& c = it->second;
        for (int side = 0; side < 2; ++side) {
            if ((c.fenceTested & (1u << side)) != 0) continue;
            if (pass == 0 && (c.fenceTested & (4u << side)) != 0) continue;
            const Cell* n = find(ix + kSides[side][0], iz + kSides[side][1]);
            if (n == nullptr || !n->known) continue;  // not measured yet: later
            c.fenceTested |= static_cast<std::uint8_t>((1u << side) | (4u << side));
            // A big step is a building and the wall logic's business. A small one (a hedge, a
            // planter, a low wall) is looked over: the rays run above the higher cell, where the
            // fence behind the bushes and the railing on the wall are.
            if (std::fabs(level(c) - level(*n)) > kFenceStepMax) continue;
            float from[3], to[3];
            if (!cellToGta(ix, iz, from) || !cellToGta(ix + kSides[side][0], iz + kSides[side][1], to)) return;
            const float ground = (std::max)(level(c), level(*n));
            // What the rays stop on, from each end of the edge. A ray only reports the first
            // thing in its way, so a bush in front of a fence hid the fence; from the other end
            // the fence comes first. Up to four things, each as tall as the rays that stop on it.
            struct Thing {
                RayHit hit;
                float seenAt, top;
            };
            Thing things[4];
            int count = 0;
            for (int dir = 0; dir < 2; ++dir) {
                const float* a = dir == 0 ? from : to;
                const float* b = dir == 0 ? to : from;
                bool any = false;
                for (int r = 0; r < kFenceRayCount; ++r) {
                    if (r >= kFenceSearchRays && !any) break;  // nothing there
                    const float h = kFenceHeights[r];
                    ++rays;
                    ++raysDone_;
                    // See-through collision counts: chain-link, railings and gates are exactly
                    // that, and with GTA's default options every ray went straight through them.
                    const RayHit hit = castRay(Vec3{a[0], a[1], ground + h}, Vec3{b[0], b[1], ground + h}, ped,
                                               kFenceRayFlags, kRayHitSeeThrough);
                    if (!hit.hit) {
                        if (any && r >= kFenceSearchRays) break;  // above everything here
                        continue;
                    }
                    any = true;
                    // Up to a quarter of the way to the next ray (which missed, or there is none).
                    const float top = r + 1 < kFenceRayCount ? h + 0.35f + 0.25f * (kFenceHeights[r + 1] - h) : h + 2.0f;
                    Thing* same = nullptr;
                    for (int k = 0; k < count && same == nullptr; ++k) {
                        const float ddx = things[k].hit.position.x - hit.position.x;
                        const float ddy = things[k].hit.position.y - hit.position.y;
                        if (ddx * ddx + ddy * ddy < 0.16f) same = &things[k];
                    }
                    if (same != nullptr) same->top = (std::max)(same->top, top);
                    else if (count < 4) things[count++] = Thing{hit, h, top};
                }
                if (!any) break;  // nothing from this end: nothing from the other
            }
            if (count == 0) {
                ++rays;
                ++raysDone_;
                if (castRay(Vec3{from[0], from[1], ground + 1.1f}, Vec3{to[0], to[1], ground + 1.1f}, ped,
                            kFenceWideFlags, 0).hit) {
                    ++fenceWide_;
                }
                continue;
            }
            // Along the edge and across it (GTA x/y), for the two rays beside it.
            float ex = to[0] - from[0], ey = to[1] - from[1];
            const float el = std::sqrt(ex * ex + ey * ey);
            if (el < 0.1f) continue;
            ex /= el;
            ey /= el;
            int stored = 0;
            for (int k = 0; k < count; ++k) {
                const Thing& t = things[k];
                if (ignoredObject(t.hit.entity)) continue;  // a loose object with a stand-in of its own
                Panel panel{t.hit.position.x, t.hit.position.y, ground, t.top, t.hit.normal.x, t.hit.normal.y, false, t.hit.entity};
                const float nl = std::sqrt(panel.nx * panel.nx + panel.ny * panel.ny);
                if (nl < 0.7f) continue;  // not upright: a slope, a kerb, something lying flat
                if (t.top < kFenceMinTop) continue;  // only the lowest ray stopped on it: a step
                panel.nx /= nl;
                panel.ny /= nl;
                // A fence goes on to either side; a post, a trunk or a bollard does not. Two rays
                // beside this one (0.6 m to each side, 1.5 m longer at each end so a fence that
                // crosses at a slant is still met): both clear = a post.
                bool beside = false;
                for (int sgn = -1; sgn <= 1 && !beside; sgn += 2) {
                    const float ox = -ey * 0.6f * sgn, oy = ex * 0.6f * sgn, z = ground + t.seenAt;
                    ++rays;
                    ++raysDone_;
                    beside = castRay(Vec3{from[0] - ex * 1.5f + ox, from[1] - ey * 1.5f + oy, z},
                                     Vec3{to[0] + ex * 1.5f + ox, to[1] + ey * 1.5f + oy, z}, ped, kFenceRayFlags,
                                     kRayHitSeeThrough).hit;
                }
                panel.narrow = !beside;
                if (panelLogs_ < 40) {
                    ++panelLogs_;
                    BR_LOG_INFO("[feed] fence %s at gta (%.1f, %.1f, %.1f) height %.1f entity %d",
                                panel.narrow ? "post" : "panel", panel.x, panel.y, panel.z, panel.height, t.hit.entity);
                }
                panels_[key(ix, iz) * 8 + side * 4 + stored++] = panel;
                dirty_ = true;
            }
        }
    }
}

bool WorldFeed::ignoredObject(int entity) const {
    return entity != 0 && std::find(ignoredObjects_.begin(), ignoredObjects_.end(), entity) != ignoredObjects_.end();
}

void WorldFeed::gatherVehicles(const MercerState& state, std::uint64_t nowMs) {
    if (nowMs - lastVehicleMs_ < kVehicleMs) return;
    lastVehicleMs_ = nowMs;
    const float mp[3] = {state.position.x, state.position.y, state.position.z};
    float mg[3];
    if (!placement::protoToGta(mp, mg)) return;
    const float feet = state.position.y - kOriginAboveFeet;
    const int ped = PLAYER::PLAYER_PED_ID();
    const int own = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE) ? PED::GET_VEHICLE_PED_IS_IN(ped, FALSE) : 0;
    int handles[256];
    const int count = worldGetAllVehicles(handles, 256);
    std::vector<std::pair<float, Box>> nearby;
    int standing = 0;
    if (state.velocity.y < -1.0f) {
        downSpeed_ = -state.velocity.y;
        downMs_ = nowMs;
    }
    const auto snap = [](float metres) {
        return static_cast<std::int32_t>(std::lround(metres * 100.0f / kVehicleSnapCm)) * kVehicleSnapCm;
    };
    for (int i = 0; i < count; ++i) {
        const int v = handles[i];
        if (v == own || !ENTITY::DOES_ENTITY_EXIST(v)) continue;
        if (v == ignoredVehicle_) continue;  // the car he holds over his head, or just threw, is not a wall
        if (std::find(ignoredVehicles_.begin(), ignoredVehicles_.end(), v) != ignoredVehicles_.end()) continue;
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(v, FALSE);
        const float d2 = (at.x - mg[0]) * (at.x - mg[0]) + (at.y - mg[1]) * (at.y - mg[1]);
        if (d2 > kVehicleRange * kVehicleRange || std::fabs(at.z - mg[2]) > 40.0f) continue;
        Vector3 lo{}, hi{};
        GAMEPLAY::GET_MODEL_DIMENSIONS(ENTITY::GET_ENTITY_MODEL(v), &lo, &hi);
        const float halfLength = (hi.y - lo.y) * 0.5f, halfWidth = (hi.x - lo.x) * 0.5f,
                    halfHeight = (hi.z - lo.z) * 0.5f;
        if (halfLength < 0.2f || halfWidth < 0.2f || halfHeight < 0.2f) continue;
        Vector3 c = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(
            v, (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f);
        // Where it will be when the box is in the guest's physics, not where it was: a box at the
        // car's spot of the last gather trailed a moving car by metres (the human: "lingering ghost
        // cars in prototype").
        const Vector3 going = ENTITY::GET_ENTITY_VELOCITY(v);
        c.x += going.x * kVehicleLeadS;
        c.y += going.y * kVehicleLeadS;
        const Vector3 f = ENTITY::GET_ENTITY_FORWARD_VECTOR(v);
        // Its centre and its forward direction in Prototype space (it is treated as upright).
        const float gc[3] = {c.x, c.y, c.z}, gf[3] = {c.x + f.x, c.y + f.y, c.z};
        float pc[3], pf[3];
        if (!placement::gtaToProto(gc, pc) || !placement::gtaToProto(gf, pf)) continue;
        float ax = pf[0] - pc[0], az = pf[2] - pc[2];
        const float len = std::sqrt(ax * ax + az * az);
        if (len < 0.5f) continue;  // standing on its nose
        ax /= len;
        az /= len;
        const float cy = c.z + shift_;
        const float rx = state.position.x - pc[0], rz = state.position.z - pc[2];
        const float along = rx * ax + rz * az, across = -rx * az + rz * ax;
        const float roof = cy + halfHeight;
        const bool car = halfHeight * 2.0f <= kCarMaxHeight && halfWidth > 0.6f;
        const float bodyTop = car ? cy - halfHeight + 2.0f * halfHeight * kCarBodyPart : roof;
        // On it: over its outline with his feet between the bonnet and just above the roof.
        if (std::fabs(along) < halfLength + 0.2f && std::fabs(across) < halfWidth + 0.2f &&
            feet > bodyTop - 0.4f && feet < roof + 0.5f) {
            standing = v;
        }
        const std::int32_t axis[2] = {static_cast<std::int32_t>(std::lround(ax * 100.0f)) * 100,
                                      static_cast<std::int32_t>(std::lround(az * 100.0f)) * 100};
        // One part of it: `back` metres behind the centre, from `bottom` to `top` (Prototype y).
        // Never around Mercer: inside the part's outline and below its top, it is left out (a car
        // that drives into him passes through instead of trapping him).
        const auto part = [&](int id, float back, float halfLen, float halfWid, float bottom, float top) {
            const float a = along + back;  // along the car, measured from the part's centre
            if (std::fabs(a) < halfLen + 0.3f && std::fabs(across) < halfWid + 0.3f && feet < top - 0.3f) return;
            nearby.emplace_back(d2, Box{snap(pc[0] - back * ax), snap((bottom + top) * 0.5f), snap(pc[2] - back * az),
                                        toCm(halfLen), toCm((top - bottom) * 0.5f), toCm(halfWid), 2, axis[0],
                                        axis[1], id});
        };
        if (car) {
            part(v * 2, 0.0f, halfLength, halfWidth, cy - halfHeight, bodyTop);
            part(v * 2 + 1, 2.0f * halfLength * kCarCabinBack, halfLength * kCarCabinPart, halfWidth * 0.9f,
                 bodyTop, roof);
        } else {
            part(v * 2, 0.0f, halfLength, halfWidth, cy - halfHeight, roof);  // van, truck, bus, bike
        }
    }
    // As in Prototype, a car he comes down on or runs across takes it: the roof caves in where
    // he is, the car rocks on its springs, and a hard landing breaks the glass and sets it off.
    if (standing != 0) {
        const Vector3 at = ENTITY::GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS(standing, mg[0], mg[1], mg[2]);
        if (standing != standingOn_) {
            const float impact = nowMs - downMs_ < 600 ? downSpeed_ : 0.0f;
            const float hit = clampf(impact, 2.0f, 30.0f);
            VEHICLE::SET_VEHICLE_DAMAGE(standing, at.x, at.y, at.z, 120.0f + hit * 45.0f, 0.8f + hit * 0.04f, TRUE);
            ENTITY::APPLY_FORCE_TO_ENTITY(standing, 1, 0.0f, 0.0f, -(1.0f + hit * 0.35f), at.x, at.y, 0.0f, 0,
                                          FALSE, TRUE, TRUE, FALSE, TRUE);
            if (impact > 12.0f) {
                for (int w = 0; w < 8; ++w) VEHICLE::SMASH_VEHICLE_WINDOW(standing, w);
                if (VEHICLE::IS_VEHICLE_SEAT_FREE(standing, -1)) {
                    VEHICLE::SET_VEHICLE_ALARM(standing, TRUE);
                    VEHICLE::START_VEHICLE_ALARM(standing);
                }
            }
            BR_LOG_INFO("[feed] Mercer on vehicle %d (came down at %.1f m/s)", standing, impact);
            lastStepMs_ = nowMs;
        } else if (nowMs - lastStepMs_ >= 300 &&
                   state.velocity.x * state.velocity.x + state.velocity.z * state.velocity.z > 4.0f) {
            lastStepMs_ = nowMs;  // footsteps
            VEHICLE::SET_VEHICLE_DAMAGE(standing, at.x, at.y, at.z, 70.0f, 0.5f, TRUE);
            ENTITY::APPLY_FORCE_TO_ENTITY(standing, 1, 0.0f, 0.0f, -0.6f, at.x, at.y, 0.0f, 0, FALSE, TRUE, TRUE,
                                          FALSE, TRUE);
        }
    }
    standingOn_ = standing;
    std::sort(nearby.begin(), nearby.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    if (nearby.size() > kMaxVehicles * 2) nearby.resize(kMaxVehicles * 2);
    std::vector<Box> found;
    for (const auto& n : nearby) found.push_back(n.second);
    std::sort(found.begin(), found.end());
    if (found != vehicles_) {
        vehicles_.swap(found);
        dirty_ = true;
        vehiclesMoved_ = true;
    }
}

const WorldFeed::Cell* WorldFeed::find(int ix, int iz) const {
    const auto it = cells_.find(key(ix, iz));
    return it != cells_.end() ? &it->second : nullptr;
}

void WorldFeed::probe(int tx, int tz, std::uint64_t nowMs) {
    if (probeCursor_ >= walkLength()) {
        if (nowMs - lastSweepMs_ < kSweepMs) return;
        lastSweepMs_ = nowMs;
        probeCursor_ = 0;
    }
    int probes = 0;
    for (; probeCursor_ < walkLength() && probes < kProbesPerTick; ++probeCursor_) {
        int ix, iz;
        walkCell(probeCursor_, tx, tz, ix, iz);
        Cell& c = cells_[key(ix, iz)];
        if (c.known || nowMs < c.retryMs) continue;
        float g[3];
        if (!cellToGta(ix, iz, g)) return;
        ++probes;
        ++probesDone_;
        float top = 0.0f;
        if (groundZBelow(g[0], g[1], kProbeFromZ, top)) {
            c.known = true;
            c.gtaTop = top;
            dirty_ = true;
        } else {
            c.retryMs = nowMs + kRetryMs;
        }
    }
}

void WorldFeed::classify(int tx, int tz, std::uint64_t nowMs) {
    if (faceCursor_ >= walkLength()) faceCursor_ = 0;
    static const int kNeighbours[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    const int ped = PLAYER::PLAYER_PED_ID();
    int rays = 0;
    // A bounded stretch of the walk per tick: cells waiting for a neighbour are looked at again.
    for (int visited = 0; faceCursor_ < walkLength() && rays < kRaysPerTick && visited < 400;
         ++faceCursor_, ++visited) {
        int ix, iz;
        walkCell(faceCursor_, tx, tz, ix, iz);
        const auto it = cells_.find(key(ix, iz));
        if (it == cells_.end() || !it->second.known || it->second.face != kFaceUnknown ||
            it->second.tested == 0x0F) {
            continue;
        }
        Cell& c = it->second;
        float to[3];
        if (!cellToGta(ix, iz, to)) return;
        bool wall = false, open = false, interior = false, waiting = false;
        const std::uint8_t testedBefore = c.tested;
        float under = 0.0f;
        std::int8_t edge[4] = {0, 0, 0, 0};
        for (int k = 0; k < 4; ++k) {
            if ((c.tested & (1u << k)) != 0) continue;
            const Cell* n = find(ix + kNeighbours[k][0], iz + kNeighbours[k][1]);
            if (n == nullptr || !n->known) continue;  // not measured (yet): look again next round
            // Can one stand in the neighbour below this cell's top? On its ground if it is lower,
            // or underneath it if it was found open.
            float stand;
            if (n->face == kFaceOpen && c.gtaTop - n->underZ > kMinRise) stand = n->underZ;
            else if (c.gtaTop - n->gtaTop > kMinRise) stand = n->gtaTop;
            else continue;  // may become open later: not marked as tested
            c.tested |= static_cast<std::uint8_t>(1u << k);
            // A GTA interior (Michael's house, a shop) cannot be measured from above: its rooms,
            // doors and floors are invisible to this grid, and guessed walls there only trap
            // him. So the ground level of an interior is left open; its roof still stands.
            // Only under a top as high as a room: lower is a step or a slope (kInteriorMinHeight).
            // Which interior: GET_INTERIOR_FROM_COLLISION answers only where the point lands on the
            // interior's collision (0 even at his feet in Michael's house and in a 24/7), so GTA's
            // interior box is asked too, once the interior is loaded (IS_INTERIOR_READY); while it is
            // still loading - right after a teleport - the cell waits for it (kInteriorWaitMs). The box
            // is coarse: around Michael's house it covers about 500 cells, so a tall wall in his yard
            // is left open under its top as well.
            if (c.gtaTop - stand >= kInteriorMinHeight) {
                const int box = INTERIOR::GET_INTERIOR_AT_COORDS(to[0], to[1], stand + 1.0f);
                const bool ready = box != 0 && INTERIOR::IS_INTERIOR_READY(box) != 0;
                if (ready || INTERIOR::GET_INTERIOR_FROM_COLLISION(to[0], to[1], stand + 1.0f) != 0) {
                    ++interiorCells_;
                    if (!open || stand < under) under = stand;
                    open = interior = true;
                    continue;
                }
                if (box != 0) {
                    if (c.interiorWaitMs == 0) c.interiorWaitMs = nowMs;
                    if (nowMs - c.interiorWaitMs < kInteriorWaitMs) {
                        waiting = true;
                        continue;
                    }
                }
            }
            float from[3];
            if (!cellToGta(ix + kNeighbours[k][0], iz + kNeighbours[k][1], from)) return;
            rays += 2;
            raysDone_ += 2;
            const RayHit hits[2] = {
                castRay(Vec3{from[0], from[1], stand + kRayLow}, Vec3{to[0], to[1], stand + kRayLow}, ped, 1,
                        kRayHitSeeThrough),
                castRay(Vec3{from[0], from[1], stand + kRayHigh}, Vec3{to[0], to[1], stand + kRayHigh}, ped, 1,
                        kRayHitSeeThrough)};
            if (hits[0].hit || hits[1].hit) {
                wall = true;
                // A wall under a top as high as a room, within 6 m of him: said, with what the interior
                // check answered there (why a shop's floor can become a column).
                if (c.gtaTop - stand >= kInteriorMinHeight) {
                    const Vector3 me = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
                    const float dx = me.x - to[0], dy = me.y - to[1];
                    if (dx * dx + dy * dy < 36.0f) {
                        BR_LOG_INFO("[feed] a wall under a top %.1f m up at gta (%.1f, %.1f) from side %d (stand %.2f): interior at +1 m %d, "
                                    "+2 m %d; hit at (%.1f, %.1f, %.1f)",
                                    c.gtaTop - stand, to[0], to[1], k, stand,
                                    INTERIOR::GET_INTERIOR_FROM_COLLISION(to[0], to[1], stand + 1.0f),
                                    INTERIOR::GET_INTERIOR_FROM_COLLISION(to[0], to[1], stand + 2.0f),
                                    (hits[0].hit ? hits[0] : hits[1]).position.x, (hits[0].hit ? hits[0] : hits[1]).position.y,
                                    (hits[0].hit ? hits[0] : hits[1]).position.z);
                    }
                }
                // How far from the neighbour's centre the wall stands (the nearer of the two hits):
                // half a cell would be exactly on the grid line.
                float d = kCell;
                const RayHit* nearest = nullptr;
                for (const RayHit& h : hits) {
                    if (!h.hit) continue;
                    const float hx = h.position.x - from[0], hy = h.position.y - from[1];
                    const float hd = std::sqrt(hx * hx + hy * hy);
                    if (hd < d) {
                        d = hd;
                        nearest = &h;
                    }
                }
                const float rx0 = to[0] - from[0], ry0 = to[1] - from[1];
                const float rl0 = std::sqrt(rx0 * rx0 + ry0 * ry0);
                if (rl0 > 0.1f) {
                    const float sx = -ry0 / rl0 * kRaySide, sy = rx0 / rl0 * kRaySide;
                    for (const float side : {1.0f, -1.0f}) {
                        rays += 1;
                        raysDone_ += 1;
                        const RayHit h = castRay(Vec3{from[0] + sx * side, from[1] + sy * side, stand + kRayMid},
                                                 Vec3{to[0] + sx * side, to[1] + sy * side, stand + kRayMid}, ped, 1,
                                                 kRayHitSeeThrough);
                        if (!h.hit) continue;
                        // Distance along the ray only: the side ray starts beside the centre.
                        const float hd = ((h.position.x - from[0] - sx * side) * rx0 + (h.position.y - from[1] - sy * side) * ry0) / rl0;
                        if (hd >= 0.0f && hd < d) d = hd;
                    }
                }
                long tenths = std::lround((kCell * 0.5f - d) * 10.0f);
                // A wall at an angle to the grid (its normal over 20 degrees off the ray): kept as
                // a facade, and this side of the column is pulled back behind it so the corners of
                // the staircase do not stand out of the real wall.
                if (nearest != nullptr) {
                    const float nh = std::sqrt(nearest->normal.x * nearest->normal.x + nearest->normal.y * nearest->normal.y);
                    const float rx = to[0] - from[0], ry = to[1] - from[1];
                    const float rl = std::sqrt(rx * rx + ry * ry);
                    if (nh > 0.7f && rl > 0.1f) {
                        const float nx = nearest->normal.x / nh, ny = nearest->normal.y / nh;
                        if (std::fabs(nx * ry - ny * rx) / rl > kFacadeMinSine && -(nx * rx + ny * ry) > 0.0f) {
                            facades_[key(ix, iz) * 4 + k] =
                                Facade{nearest->position.x, nearest->position.y, stand, c.gtaTop, nx, ny};
                            tenths -= kFacadeInsetDm;
                        }
                    }
                }
                edge[k] = static_cast<std::int8_t>((std::max)(-9L, (std::min)(9L, tenths)));
            } else {
                if (!open || stand < under) under = stand;
                open = true;
            }
        }
        // The cell's centre is inside an interior: open, whatever the rays from other neighbours hit
        // (a shop's counter made the cell a column up to the roof, and he ran up inside it).
        if (interior) wall = false;
        // A side still waits for the interior: no verdict yet, every side is looked at again.
        if (waiting && !interior) {
            c.tested = testedBefore;
            continue;
        }
        if (wall) {
            c.face = kFaceWall;
            for (int k = 0; k < 4; ++k) c.edge[k] = edge[k];
            dirty_ = true;
        } else if (open) {
            c.face = kFaceOpen;
            c.underZ = under;
            // How thick the top is: one ray up from the ground under it finds its underside. A
            // guessed 1 m slab let a jump from the street pass through a bridge's deck in one
            // physics step and land on top ("sometimes he jumps through it and lands on top").
            c.undersideZ = c.gtaTop - kSlab;
            const RayHit up = castRay(Vec3{to[0], to[1], under + 0.3f}, Vec3{to[0], to[1], c.gtaTop - 0.05f}, ped, 1 | 16,
                                      kRayHitSeeThrough);
            ++raysDone_;
            if (up.hit && up.position.z > under + 1.5f) c.undersideZ = (std::min)(up.position.z, c.gtaTop - kSlab);
            // Inside an interior, its upper floors: from the storey one stands in, a ray up finds the
            // underside of the next floor, a short ray down from just above that underside finds the
            // floor's top; again from that floor, until the ray reaches the roof. A hit within 1.5 m
            // of where a ray starts is the floor one stands on (the street is about 1 m under a
            // shop's floor): stepped onto, not counted. The roof's slab then reaches down only to the
            // roof's own underside, and every floor between is a slab of its own (rebuild).
            c.floors = 0;
            if (interior) {
                float from = under + 0.3f;
                bool roof = false;
                for (int step = 0; step < 2 * Cell::kMaxFloors + 2; ++step) {
                    const RayHit ceiling = castRay(Vec3{to[0], to[1], from}, Vec3{to[0], to[1], c.gtaTop - 0.05f}, ped, 1 | 16,
                                                   kRayHitSeeThrough);
                    ++raysDone_;
                    if (!ceiling.hit) break;
                    if (ceiling.position.z >= c.gtaTop - kSlab) {   // the roof itself
                        c.undersideZ = (std::min)(ceiling.position.z, c.gtaTop - kSlab);
                        roof = true;
                        break;
                    }
                    // The floor's top: the lowest of five short rays down (the centre and 0.6 m out each
                    // way). One ray at the centre found a bed's top, and a 2 m cell of the room became a
                    // half-metre block he would not walk up (seen 10-25b, Jimmy's room).
                    float floorTop = ceiling.position.z + kFloorThickGuess;
                    bool found = false;
                    for (int r = 0; r < 5; ++r) {
                        const float ox = r == 1 ? 0.6f : r == 2 ? -0.6f : 0.0f, oy = r == 3 ? 0.6f : r == 4 ? -0.6f : 0.0f;
                        const RayHit top = castRay(Vec3{to[0] + ox, to[1] + oy, ceiling.position.z + kFloorThickMax},
                                                   Vec3{to[0] + ox, to[1] + oy, ceiling.position.z - 0.3f}, ped, 1 | 16, kRayHitSeeThrough);
                        ++raysDone_;
                        if (top.hit && (!found || top.position.z < floorTop)) {
                            floorTop = top.position.z;
                            found = true;
                        }
                    }
                    floorTop = (std::max)(floorTop, ceiling.position.z + 0.05f);
                    if (ceiling.position.z > from + 1.5f && c.floors < Cell::kMaxFloors) {
                        c.floorUnderZ[c.floors] = ceiling.position.z;
                        c.floorTopZ[c.floors] = floorTop;
                        ++c.floors;
                    }
                    from = floorTop + 0.3f;
                    if (from >= c.gtaTop - kSlab) break;
                }
                if (c.floors == 0) {
                    // An interior's ceiling is not always found by that ray (a 24/7: a 1 m slab under
                    // its roof, and a jump from the shop floor went through it onto the roof). Its
                    // rooms are a storey high, so the top reaches down to that at least (`under` is
                    // the street beside it, about 1 m under the shop's floor).
                    c.undersideZ = (std::min)(c.undersideZ, (std::max)(under + kInteriorCeiling, c.gtaTop - 6.0f));
                } else {
                    if (!roof) c.undersideZ = c.gtaTop - kSlab;
                    ++floorCells_;
                }
            }
            dirty_ = true;
        }
    }
}

void WorldFeed::findWalkable(float guestFloorY, float shift, std::uint64_t nowMs) {
    walkable_.clear();
    if (onPlane_) {
        haveSeed_ = true;
        seedX_ = mercerCellX_;
        seedZ_ = mercerCellZ_;
        seedMs_ = nowMs;
    } else if (haveSeed_ && nowMs - seedMs_ > kSeedKeepMs) {
        haveSeed_ = false;
    }
    if (!haveSeed_) return;
    const Cell* seed = find(seedX_, seedZ_);
    const auto surf = [&](const Cell& c) { return walkLevel(c, guestFloorY, shift); };
    // The seed must be ground at plane height: not a roof he happens to stand under.
    if (seed == nullptr || !seed->known || std::fabs(surf(*seed) + shift - guestFloorY) > 1.0f) return;
    static const int kNeighbours[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    std::vector<std::pair<int, int>> frontier{{seedX_, seedZ_}};
    walkable_[key(seedX_, seedZ_)] = 0;
    for (std::size_t head = 0; head < frontier.size(); ++head) {
        const int ix = frontier[head].first, iz = frontier[head].second;
        const int steps = walkable_[key(ix, iz)];
        if (steps >= kWalkReach) continue;
        const Cell* c = find(ix, iz);
        for (const auto& d : kNeighbours) {
            const int nx = ix + d[0], nz = iz + d[1];
            if (walkable_.count(key(nx, nz)) != 0) continue;
            const Cell* n = find(nx, nz);
            if (n == nullptr || !n->known || std::fabs(surf(*n) - surf(*c)) > kWalkStep) continue;
            walkable_[key(nx, nz)] = steps + 1;
            frontier.emplace_back(nx, nz);
        }
    }
}

void WorldFeed::rebuild(int tx, int tz, const MercerState& state, float guestFloorY, float shift,
                        std::uint64_t nowMs) {
    // top/bottom in centimetres; o* = how far each outer face stands out from the grid line (cm).
    struct Rect { int ix0, ix1, iz0, iz1, top, bottom, oNx, oPx, oNz, oPz; };
    typedef std::tuple<int, int, int, int, int, int> RunKey;  // ix0, ix1, top, bottom, oNx, oPx
    const float feet = state.position.y - kOriginAboveFeet;
    // Columns start far below any ground, at a fixed height. Tied to the ground box they were
    // all re-cut whenever it dropped - which it does 300 ms into every wall-run - and the wall
    // under Mercer's feet was taken out and put back while he was on it.
    const float base = kLowestGround - 5.0f;
    findWalkable(guestFloorY, shift, nowMs);

    std::vector<Box> boxes;
    std::vector<Rect> rects;
    tilesIn_ = tilesWaiting_ = 0;
    // Fences. One fence is many hits, about 2 m apart, each with its own normal: sent as one
    // slab per hit it was a row of slightly turned slabs with seams, which stopped Mercer but
    // could not be run along. So hits on one straight line are joined: a line that is 6 m long
    // is fixed (lines_; its direction from its two end hits) and every later hit on it joins,
    // and it is cut into boxes at fixed 8 m marks of the world, so the box he is running on
    // does not change while more of the fence is found ahead of him.
    {
        struct Hit { float x, z, dx, dz, foot, top; };  // Prototype space; (dx, dz) along the fence
        std::vector<std::pair<std::int64_t, Hit>> keyed;
        std::vector<std::pair<float, Box>> posts;
        for (const auto& kv : panels_) {
            const Panel& f = kv.second;
            if (ignoredObject(f.entity)) continue;  // found before the mirror listed it
            if (f.narrow) {
                // A post: a small box behind the point that was hit.
                const float gp[3] = {f.x - f.nx * 0.25f, f.y - f.ny * 0.25f, f.z};
                float pp[3];
                if (!placement::gtaToProto(gp, pp)) continue;
                const float ddx = pp[0] - state.position.x, ddz = pp[2] - state.position.z;
                posts.emplace_back(ddx * ddx + ddz * ddz,
                                   Box{toCm(pp[0]), toCm(f.z + shift + f.height * 0.5f), toCm(pp[2]), kPanelHalfThickCm,
                                       toCm(f.height * 0.5f), kPanelHalfThickCm, 0, 10000, 0, 0});
                continue;
            }
            // Its foot and a point one metre along it (across the normal), in Prototype space.
            const float g0[3] = {f.x, f.y, f.z}, g1[3] = {f.x - f.ny, f.y + f.nx, f.z};
            float p0[3], p1[3];
            if (!placement::gtaToProto(g0, p0) || !placement::gtaToProto(g1, p1)) continue;
            float ax = p1[0] - p0[0], az = p1[2] - p0[2];
            const float len = std::sqrt(ax * ax + az * az);
            if (len < 0.5f) continue;
            ax /= len;
            az /= len;
            if (ax < 0.0f || (ax == 0.0f && az < 0.0f)) {
                ax = -ax;
                az = -az;
            }
            keyed.emplace_back(kv.first, Hit{p0[0], p0[2], ax, az, f.z + shift, f.z + shift + f.height});
        }
        std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<Hit> hits;
        for (const auto& k : keyed) hits.push_back(k.second);

        struct Group { FenceLine line; bool fixed; std::vector<int> members; float t0, t1; };
        std::vector<Group> groups;
        for (const FenceLine& l : lines_) groups.push_back(Group{l, true, {}, 0.0f, 0.0f});
        const auto along = [](const FenceLine& l, const Hit& h) { return h.x * l.dx + h.z * l.dz; };
        const auto across = [](const FenceLine& l, const Hit& h) { return -h.x * l.dz + h.z * l.dx; };
        for (int i = 0; i < static_cast<int>(hits.size()); ++i) {
            const Hit& h = hits[i];
            Group* home = nullptr;
            for (Group& g : groups) {
                if (std::fabs(g.line.dx * h.dz - g.line.dz * h.dx) > 0.5f) continue;  // 30 degrees: normals are rough
                if (std::fabs(across(g.line, h) - g.line.offset) > 0.4f) continue;
                const float t = along(g.line, h);
                // A line still being found only grows from its ends; a fixed one takes any hit on it.
                if (!g.fixed && (t < g.t0 - 3.2f || t > g.t1 + 3.2f)) continue;
                home = &g;
                break;
            }
            if (home == nullptr) {
                // A new line. One ray's normal is a poor direction (a net's is anything); the way
                // to the nearest hit that lies roughly along it is a good one.
                float sdx = h.dx, sdz = h.dz, best = 3.2f * 3.2f;
                for (int o = 0; o < static_cast<int>(hits.size()); ++o) {
                    if (o == i) continue;
                    const float ox = hits[o].x - h.x, oz = hits[o].z - h.z;
                    const float d2 = ox * ox + oz * oz;
                    if (d2 < 0.8f * 0.8f || d2 >= best) continue;
                    const float d = std::sqrt(d2);
                    if (std::fabs(h.dx * oz - h.dz * ox) / d > 0.5f) continue;  // more than 30 degrees off
                    if (std::fabs(hits[o].dx * oz - hits[o].dz * ox) / d > 0.5f) continue;
                    best = d2;
                    sdx = ox / d;
                    sdz = oz / d;
                }
                if (sdx < 0.0f || (sdx == 0.0f && sdz < 0.0f)) {
                    sdx = -sdx;
                    sdz = -sdz;
                }
                groups.push_back(Group{FenceLine{sdx, sdz, across(FenceLine{sdx, sdz, 0.0f}, h)}, false, {}, 0.0f, 0.0f});
                home = &groups.back();
                home->t0 = home->t1 = along(home->line, h);
            }
            const float t = along(home->line, h);
            home->t0 = home->members.empty() ? t : (std::min)(home->t0, t);
            home->t1 = home->members.empty() ? t : (std::max)(home->t1, t);
            home->members.push_back(i);
        }
        // A new line through its end hits; long enough, it is kept.
        for (Group& g : groups) {
            if (g.fixed || g.members.size() < 2 || g.t1 - g.t0 < 1.5f) continue;
            const Hit* lo = nullptr;
            const Hit* hi = nullptr;
            for (const int m : g.members) {
                const float t = along(g.line, hits[m]);
                if (lo == nullptr || t < along(g.line, *lo)) lo = &hits[m];
                if (hi == nullptr || t > along(g.line, *hi)) hi = &hits[m];
            }
            float dx = hi->x - lo->x, dz = hi->z - lo->z;
            const float len = std::sqrt(dx * dx + dz * dz);
            if (len < 1.5f) continue;
            dx /= len;
            dz /= len;
            if (dx < 0.0f || (dx == 0.0f && dz < 0.0f)) {
                dx = -dx;
                dz = -dz;
            }
            FenceLine fit{dx, dz, 0.0f};
            float sum = 0.0f;
            for (const int m : g.members) sum += across(fit, hits[m]);
            fit.offset = sum / static_cast<float>(g.members.size());
            g.line = fit;
            if (len >= kFenceFixLength) g.fixed = true;
        }
        lines_.clear();
        for (const Group& g : groups) {
            if (g.fixed && !g.members.empty()) lines_.push_back(g.line);
        }

        std::vector<std::pair<float, Box>> found = std::move(posts);
        const auto emit = [&](const FenceLine& l, float tLo, float tHi, float foot, float top) {
            if (tHi - tLo < 0.3f || top - foot < 0.2f) return;
            const float tc = (tLo + tHi) * 0.5f, half = (tHi - tLo) * 0.5f;
            const float cx = -l.dz * l.offset + tc * l.dx, cz = l.dx * l.offset + tc * l.dz;
            // Nearest point of the box's centre line to Mercer.
            const float tm = clampf(state.position.x * l.dx + state.position.z * l.dz, tLo, tHi);
            const float nx = -l.dz * l.offset + tm * l.dx - state.position.x;
            const float nz = l.dx * l.offset + tm * l.dz - state.position.z;
            found.emplace_back(nx * nx + nz * nz,
                               Box{toCm(cx), toCm((foot + top) * 0.5f), toCm(cz), toCm(half), toCm((top - foot) * 0.5f),
                                   kPanelHalfThickCm, 0, static_cast<std::int32_t>(std::lround(l.dx * 10000.0f)),
                                   static_cast<std::int32_t>(std::lround(l.dz * 10000.0f)), 0});
        };
        for (const Group& g : groups) {
            if (g.members.empty()) continue;
            std::vector<std::pair<float, int>> order;  // along the line
            for (const int m : g.members) order.emplace_back(along(g.line, hits[m]), m);
            std::sort(order.begin(), order.end());
            // Runs: a gap of more than 3.2 m between hits is an opening.
            for (std::size_t a = 0; a < order.size();) {
                std::size_t b = a;
                while (b + 1 < order.size() && order[b + 1].first - order[b].first <= 3.2f) ++b;
                const float reach = a == b ? 0.75f : 1.0f;  // a lone hit may be a post: keep it short
                const float runLo = order[a].first - reach, runHi = order[b].first + reach;
                // Foot and top of the hits between two points of the run (with a metre to spare).
                const auto extent = [&](float lo, float hi, float& foot, float& top) {
                    bool any = false;
                    for (std::size_t k = a; k <= b; ++k) {
                        if (order[k].first < lo - 1.2f || order[k].first > hi + 1.2f) continue;
                        const Hit& h = hits[order[k].second];
                        foot = any ? (std::min)(foot, h.foot) : h.foot;
                        top = any ? (std::max)(top, h.top) : h.top;
                        any = true;
                    }
                    return any;
                };
                float foot = 0.0f, top = 0.0f;
                if (!g.fixed) {
                    if (extent(runLo, runHi, foot, top)) emit(g.line, runLo, runHi, foot, top);
                } else {
                    // Cut at every kFenceCut metres of x (or z, whichever the line mostly follows).
                    const bool byX = std::fabs(g.line.dx) >= std::fabs(g.line.dz);
                    const float d = byX ? g.line.dx : g.line.dz;          // coordinate per metre along
                    const float c0 = byX ? -g.line.dz * g.line.offset : g.line.dx * g.line.offset;
                    const float cA = c0 + runLo * d, cB = c0 + runHi * d;
                    const int first = static_cast<int>(std::floor((std::min)(cA, cB) / kFenceCut));
                    const int last = static_cast<int>(std::floor((std::max)(cA, cB) / kFenceCut));
                    for (int bin = first; bin <= last; ++bin) {
                        const float tA = (bin * kFenceCut - c0) / d, tB = ((bin + 1) * kFenceCut - c0) / d;
                        const float lo = (std::max)(runLo, (std::min)(tA, tB)), hi = (std::min)(runHi, (std::max)(tA, tB));
                        if (hi - lo < 0.3f) continue;
                        if (extent(lo, hi, foot, top)) emit(g.line, lo, hi, foot, top);
                    }
                }
                a = b + 1;
            }
        }
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        if (found.size() > kMaxPanels) found.resize(kMaxPanels);
        for (const auto& f : found) boxes.push_back(f.second);
    }
    panelsIn_ = boxes.size();
    // Facades near him: hits on one plane (normals within 20 degrees, 0.5 m of it), in runs with
    // no gap over 3.2 m and about one height, as one turned box each, lying behind GTA's wall.
    {
        struct F { float x, z, nx, nz, foot, top; };  // Prototype space; n points out of the building
        std::vector<F> hits;
        std::vector<std::int64_t> order;
        for (const auto& kv : facades_) order.push_back(kv.first);
        std::sort(order.begin(), order.end());
        for (const std::int64_t k : order) {
            const Facade& f = facades_[k];
            const float g0[3] = {f.x, f.y, f.foot}, g1[3] = {f.x + f.nx, f.y + f.ny, f.foot};
            float p0[3], p1[3];
            if (!placement::gtaToProto(g0, p0) || !placement::gtaToProto(g1, p1)) continue;
            const float dx = p0[0] - state.position.x, dz = p0[2] - state.position.z;
            if (dx * dx + dz * dz > 28.0f * 28.0f) continue;
            float nx = p1[0] - p0[0], nz = p1[2] - p0[2];
            const float nl = std::sqrt(nx * nx + nz * nz);
            if (nl < 0.5f) continue;
            hits.push_back(F{p0[0], p0[2], nx / nl, nz / nl, f.foot + shift, f.top + shift});
        }
        std::vector<std::pair<float, Box>> found;
        std::vector<bool> used(hits.size(), false);
        for (std::size_t i = 0; i < hits.size(); ++i) {
            if (used[i]) continue;
            const F& h = hits[i];
            std::vector<std::size_t> members;
            float snx = 0.0f, snz = 0.0f;
            for (std::size_t j = i; j < hits.size(); ++j) {
                if (used[j]) continue;
                const F& o = hits[j];
                if (o.nx * h.nx + o.nz * h.nz < 0.94f) continue;
                if (std::fabs((o.x - h.x) * h.nx + (o.z - h.z) * h.nz) > 0.5f) continue;
                used[j] = true;
                members.push_back(j);
                snx += o.nx;
                snz += o.nz;
            }
            const float sl = std::sqrt(snx * snx + snz * snz);
            if (sl < 1e-3f) continue;
            const float nx = snx / sl, nz = snz / sl, ax = -nz, az = nx;   // the wall's normal and its run
            float offset = 0.0f;
            for (const std::size_t m : members) offset += hits[m].x * nx + hits[m].z * nz;
            offset /= static_cast<float>(members.size());
            std::vector<std::pair<float, std::size_t>> along;
            for (const std::size_t m : members) along.emplace_back(hits[m].x * ax + hits[m].z * az, m);
            std::sort(along.begin(), along.end());
            for (std::size_t a = 0; a < along.size();) {
                std::size_t b = a;
                float foot = hits[along[a].second].foot, top = hits[along[a].second].top;
                while (b + 1 < along.size() && along[b + 1].first - along[b].first <= 3.2f &&
                       std::fabs(hits[along[b + 1].second].top - hits[along[b].second].top) <= 1.5f) {
                    ++b;
                    foot = (std::min)(foot, hits[along[b].second].foot);
                    top = (std::min)(top, hits[along[b].second].top);
                }
                const float tLo = along[a].first - 1.0f, tHi = along[b].first + 1.0f;
                const float tc = (tLo + tHi) * 0.5f, half = (tHi - tLo) * 0.5f;
                const float cx = nx * (offset - kFacadeHalfThick) + ax * tc, cz = nz * (offset - kFacadeHalfThick) + az * tc;
                // Never around him.
                const float rx = state.position.x - cx, rz = state.position.z - cz;
                const bool inside = std::fabs(rx * ax + rz * az) < half && std::fabs(rx * nx + rz * nz) < kFacadeHalfThick &&
                                    feet < top - 0.3f;
                if (top - foot > 0.5f && !inside) {
                    found.emplace_back(rx * rx + rz * rz,
                                       Box{toCm(cx), toCm((foot + top) * 0.5f), toCm(cz), toCm(half), toCm((top - foot) * 0.5f),
                                           toCm(kFacadeHalfThick), 0, static_cast<std::int32_t>(std::lround(ax * 10000.0f)),
                                           static_cast<std::int32_t>(std::lround(az * 10000.0f)), 0});
                }
                a = b + 1;
            }
        }
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        if (found.size() > kMaxFacades) found.resize(kMaxFacades);
        for (const auto& f : found) boxes.push_back(f.second);
        facadesIn_ = found.size();
    }
    // Nearest tiles first; a tile is all in or all out, so the boxes near Mercer only change
    // when something in their own tile does.
    for (const auto& offset : tileOffsets()) {
        const int x0 = (tx + offset.first) * kTile, z0 = (tz + offset.second) * kTile;
        const bool coarse = std::abs(offset.first) > 1 || std::abs(offset.second) > 1;
        // Only a fully measured tile is cut into boxes.
        bool complete = true;
        for (int iz = z0; iz < z0 + kTile && complete; ++iz) {
            for (int ix = x0; ix < x0 + kTile && complete; ++ix) {
                const Cell* c = find(ix, iz);
                complete = c != nullptr && (c->known || c->retryMs != 0);
            }
        }
        if (!complete) continue;

        rects.clear();
        std::map<RunKey, std::size_t> open;  // runs of the previous row that can still grow
        for (int iz = z0; iz < z0 + kTile; ++iz) {
            std::map<RunKey, std::size_t> next;
            int runStart = 0, runTop = 0, runBottom = 0;
            int runNx = 0, runPx = 0, runNz = 0, runPz = 0;  // the run's outer faces
            bool inRun = false;
            const auto close = [&](int ixEnd) {
                if (!inRun) return;
                inRun = false;
                const RunKey k{runStart, ixEnd, runTop, runBottom, runNx, runPx};
                const auto it = open.find(k);
                // Rows join into one rectangle only across a face that sits on the grid line.
                if (it != open.end() && rects[it->second].oPz == 0 && runNz == 0) {
                    rects[it->second].iz1 = iz;
                    rects[it->second].oPz = runPz;
                    next[k] = it->second;
                } else {
                    rects.push_back(Rect{runStart, ixEnd, iz, iz, runTop, runBottom, runNx, runPx, runNz, runPz});
                    next[k] = rects.size() - 1;
                }
            };
            for (int ix = x0; ix < x0 + kTile; ++ix) {
                const Cell* c = find(ix, iz);
                bool solid = false;
                int top = 0, bottom = 0;
                int ePx = 0, eNx = 0, ePz = 0, eNz = 0;  // this cell's wall faces (cm out from the grid)
                // Gentle ground in reach is left to the plane; a top that is open underneath
                // (he walks below it) is still built - unless he walks on it: a bridge's deck
                // (its top at the plane's height), built as slabs, stood 0.25 m steps out of the
                // plane on a slope and he hurdled them ("him trying to hurdle and stuff sometimes
                // glitching him through", the human, on a curved bridge).
                const bool leftToPlane = walkable_.count(key(ix, iz)) != 0 &&
                                         (c->face != kFaceOpen || isDeck(*c, guestFloorY, shift));
                if (c->known && !leftToPlane) {
                    const float surface = c->gtaTop + shift;  // Prototype y of the cell's top
                    if (surface - guestFloorY >= kMinRise) {
                        const float t = coarse ? std::ceil(surface / kFarStep) * kFarStep
                                            : std::round(surface / kStep) * kStep;
                        const bool column = c->face != kFaceOpen;
                        // A slab reaches down to the top's underside as GTA has it (rounded down).
                        const float under = coarse ? t - kSlab : std::floor((c->undersideZ + shift) / kStep) * kStep;
                        const float b = column ? base : (std::max)((std::min)(under, t - kSlab), base);
                        if (!coarse && c->face == kFaceWall) {  // near Mercer: faces where the walls are
                            ePx = c->edge[0] * 10;
                            eNx = c->edge[1] * 10;
                            ePz = c->edge[2] * 10;
                            eNz = c->edge[3] * 10;
                        }
                        // Never build a box around Mercer: he is under or inside this cell's top.
                        // Measured against the box's real faces, and only well inside them: on
                        // a wall that stands inside its cell he runs within the cell's outline,
                        // and the grid-line test took that wall away from under him.
                        const float inset = 0.4f;
                        const bool over =
                            state.position.x > ix * kCell - eNx * 0.01f + inset &&
                            state.position.x < (ix + 1) * kCell + ePx * 0.01f - inset &&
                            state.position.z > iz * kCell - eNz * 0.01f + inset &&
                            state.position.z < (iz + 1) * kCell + ePz * 0.01f - inset;
                        if (!(over && feet < t - 0.8f && feet + 2.0f > b)) {
                            solid = true;
                            top = toCm(t);
                            bottom = toCm(b);
                        } else {
                            ePx = eNx = ePz = eNz = 0;
                        }
                    }
                }
                // A run goes on while height and side faces match and the face between the two
                // cells sits on the grid line.
                if (inRun && (!solid || top != runTop || bottom != runBottom || eNz != runNz ||
                              ePz != runPz || runPx != 0 || eNx != 0)) {
                    close(ix - 1);
                }
                if (solid && !inRun) {
                    inRun = true;
                    runStart = ix;
                    runTop = top;
                    runBottom = bottom;
                    runNx = eNx;
                    runNz = eNz;
                    runPz = ePz;
                }
                if (solid) runPx = ePx;
            }
            close(x0 + kTile - 1);
            open.swap(next);
        }
        // The ground under a top that is open underneath (the street under a bridge) was left to
        // the plane. When the plane is lower than that ground (after a jump it goes down to the
        // lowest ground around: a canal, the road below) nothing was there and he fell through
        // the street ("jumping on the street under the bridge still makes him fall through the
        // street", the human). So it is a column of its own, row by row.
        for (int iz = z0; iz < z0 + kTile; ++iz) {
            int runStart = 0, runTop = 0;
            bool inRun = false;
            for (int ix = x0; ix <= x0 + kTile; ++ix) {
                const Cell* c = ix < x0 + kTile ? find(ix, iz) : nullptr;
                int top = 0;
                if (c != nullptr && c->known && c->face == kFaceOpen && !isDeck(*c, guestFloorY, shift)) {
                    const float surface = c->underZ + shift;
                    if (surface - guestFloorY >= kMinRise) {
                        const float t = coarse ? std::ceil(surface / kFarStep) * kFarStep : std::round(surface / kStep) * kStep;
                        const bool over = state.position.x > ix * kCell + 0.4f && state.position.x < (ix + 1) * kCell - 0.4f &&
                                          state.position.z > iz * kCell + 0.4f && state.position.z < (iz + 1) * kCell - 0.4f;
                        if (!(over && feet < t - 0.8f)) top = toCm(t);
                    }
                }
                if (inRun && top != runTop) {
                    rects.push_back(Rect{runStart, ix - 1, iz, iz, runTop, toCm(base), 0, 0, 0, 0});
                    inRun = false;
                }
                if (top != 0 && !inRun) {
                    inRun = true;
                    runStart = ix;
                    runTop = top;
                }
            }
        }
        // An interior's upper floors: one slab each, from its underside to its top, merged along the
        // row where they match. Near Mercer only.
        for (int floor = 0; floor < Cell::kMaxFloors && !coarse; ++floor) {
            for (int iz = z0; iz < z0 + kTile; ++iz) {
                int runStart = 0, runTop = 0, runBottom = 0;
                bool inRun = false;
                for (int ix = x0; ix <= x0 + kTile; ++ix) {
                    const Cell* c = ix < x0 + kTile ? find(ix, iz) : nullptr;
                    int top = 0, bottom = 0;
                    if (c != nullptr && c->known && c->face == kFaceOpen && c->floors > floor) {
                        const float t = std::round((c->floorTopZ[floor] + shift) / kStep) * kStep;
                        const float b = (std::min)(std::floor((c->floorUnderZ[floor] + shift) / kStep) * kStep, t - kStep);
                        const bool over = state.position.x > ix * kCell + 0.4f && state.position.x < (ix + 1) * kCell - 0.4f &&
                                          state.position.z > iz * kCell + 0.4f && state.position.z < (iz + 1) * kCell - 0.4f;
                        if (!(over && feet < t - 0.8f && feet + 2.0f > b)) {
                            top = toCm(t);
                            bottom = toCm(b);
                        }
                    }
                    if (inRun && (top != runTop || bottom != runBottom)) {
                        rects.push_back(Rect{runStart, ix - 1, iz, iz, runTop, runBottom, 0, 0, 0, 0});
                        inRun = false;
                    }
                    if (top != 0 && !inRun) {
                        inRun = true;
                        runStart = ix;
                        runTop = top;
                        runBottom = bottom;
                    }
                }
            }
        }
        if (boxes.size() + rects.size() + vehicles_.size() > kMaxBoxes) {  // no room: this tile waits
            ++tilesWaiting_;
            continue;
        }
        ++tilesIn_;
        for (const Rect& r : rects) {
            const int cell = toCm(kCell);
            int bx0 = r.ix0 * cell - r.oNx, bx1 = (r.ix1 + 1) * cell + r.oPx;
            int bz0 = r.iz0 * cell - r.oNz, bz1 = (r.iz1 + 1) * cell + r.oPz;
            if (bx1 - bx0 < 20) bx1 = bx0 + 20;  // two walls inside one cell: keep a sliver
            if (bz1 - bz0 < 20) bz1 = bz0 + 20;
            boxes.push_back({(bx0 + bx1) / 2, (r.top + r.bottom) / 2, (bz0 + bz1) / 2, (bx1 - bx0) / 2,
                             (r.top - r.bottom) / 2, (bz1 - bz0) / 2, 0, 10000, 0, 0});
        }
    }
    // The ground Mercer walks on: one huge box around him, top at guestFloorY.
    boxes.push_back({toCm(groundX_), toCm(guestFloorY) - kGroundDepth, toCm(groundZ_), kGroundHalf,
                     kGroundDepth, kGroundHalf, 1, 10000, 0, 0});
    boxes.insert(boxes.end(), vehicles_.begin(), vehicles_.end());
    // Tiny re-fits: a building box that comes out within kHoldCm of one already sent, in its centre
    // and every half-extent (same kind, same axis), is sent as it was. Seen (2026-11-26): ~36 boxes a
    // second retuned in the guest, each one moved under the stand-ins and Mercer standing against it,
    // and the engine pushes those bodies out of it. Against the old box, not the last re-fit, so a
    // box is never more than kHoldCm off what GTA has. Exact matches are paired first, so one old
    // box is never kept twice. Not the ground (it moves with him) and not the vehicles (matched by id).
    if (holdSmall_ && !boxes_.empty()) {
        std::vector<bool> taken(boxes_.size(), false), settled(boxes.size(), false);
        for (std::size_t n = 0; n < boxes.size(); ++n) {
            if (boxes[n][6] != 0) continue;
            for (std::size_t i = 0; i < boxes_.size(); ++i) {
                if (!taken[i] && boxes_[i] == boxes[n]) {
                    taken[i] = settled[n] = true;
                    break;
                }
            }
        }
        for (std::size_t n = 0; n < boxes.size(); ++n) {
            Box& b = boxes[n];
            if (settled[n] || b[6] != 0) continue;
            for (std::size_t i = 0; i < boxes_.size(); ++i) {
                const Box& old = boxes_[i];
                if (taken[i] || old[6] != 0 || old[7] != b[7] || old[8] != b[8]) continue;
                bool within = true;
                for (int k = 0; k < 6 && within; ++k) within = std::abs(old[k] - b[k]) < kHoldCm;
                if (!within) continue;
                b = old;
                taken[i] = true;
                ++heldBoxes_;
                break;
            }
        }
    }
    vehiclesMoved_ = false;
    dirty_ = false;
    lastBuildMs_ = nowMs;
    builtShift_ = shift;
    builtFloorY_ = guestFloorY;
    // A new revision only when the set itself changed, not its order.
    std::vector<Box> sorted = boxes, had = boxes_;
    std::sort(sorted.begin(), sorted.end());
    std::sort(had.begin(), had.end());
    if (sorted != had) {
        // Sent nearest first (the ground and the cars before all): the guest places them in this
        // order and, short of room, leaves out the far end.
        const auto gap = [&](const Box& b) {
            if (b[6] == 1) return -2.0f;
            if (b[6] == 2) return -1.0f;
            float ax = b[7] * 0.0001f, az = b[8] * 0.0001f;
            const float len = std::sqrt(ax * ax + az * az);
            if (len < 0.5f) { ax = 1.0f; az = 0.0f; } else { ax /= len; az /= len; }
            const float dx = state.position.x - b[0] * 0.01f, dz = state.position.z - b[2] * 0.01f;
            const float u = (std::max)(std::fabs(dx * ax + dz * az) - b[3] * 0.01f, 0.0f);
            const float v = (std::max)(std::fabs(dz * ax - dx * az) - b[5] * 0.01f, 0.0f);
            return u * u + v * v;
        };
        std::vector<std::pair<float, std::size_t>> rank;
        for (std::size_t i = 0; i < sorted.size(); ++i) rank.emplace_back(gap(sorted[i]), i);
        std::stable_sort(rank.begin(), rank.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        boxes.clear();
        for (const auto& r : rank) boxes.push_back(sorted[r.second]);
        boxes_.swap(boxes);
        ++rev_;
    }
}

void WorldFeed::update(bool active, const MercerState& state, float guestFloorY, float pedHeight,
                       std::uint64_t nowMs) {
    const float o[3] = {0.0f, 0.0f, 0.0f};
    float po[3];
    if (!active || !placement::gtaToProto(o, po)) {
        if (active_) {
            active_ = false;
            boxes_.clear();
            cells_.clear();
            panels_.clear();
        facades_.clear();
            facades_.clear();
            lines_.clear();
            vehicles_.clear();
            haveSeed_ = false;
            haveFloor_ = false;
            BR_LOG_INFO("[feed] off");
        }
        return;
    }
    // A new anchor puts the grid somewhere else in Los Santos, and at another height: start
    // again from the guest's ground as it is now.
    if (!active_ || placement::anchorGeneration() != anchorGeneration_) {
        anchorGeneration_ = placement::anchorGeneration();
        cells_.clear();
        panels_.clear();
        facades_.clear();
        lines_.clear();
        probeCursor_ = faceCursor_ = 0;
        if (!boxes_.empty() || !active_) ++rev_;  // the old boxes are in the wrong place: drop them
        boxes_.clear();
        haveFloor_ = false;
        haveSeed_ = false;
        dirty_ = true;
        if (!active_) BR_LOG_INFO("[feed] on (guest floor y=%.2f)", guestFloorY);
        else BR_LOG_INFO("[feed] new anchor - measuring again (guest floor y=%.2f)", guestFloorY);
        active_ = true;
    }
    // Prototype y of a GTA surface Mercer can stand on: the ped root sits pedHeight above GTA's
    // ground where Mercer's origin sits kOriginAboveFeet above his.
    shift_ = po[1] + pedHeight - kOriginAboveFeet;
    pedHeight_ = pedHeight;
    // The ground starts where the guest's own plane is; from here on it is ours to move.
    if (!haveFloor_) {
        haveFloor_ = true;
        floorY_ = guestFloorY;
        groundX_ = std::round(state.position.x / kGroundSnap) * kGroundSnap;
        groundZ_ = std::round(state.position.z / kGroundSnap) * kGroundSnap;
        unsettledMs_ = settledMs_ = nowMs;
    }

    const int mx = static_cast<int>(std::floor(state.position.x / kCell));
    const int mz = static_cast<int>(std::floor(state.position.z / kCell));
    const int tx = floorDiv(mx, kTile), tz = floorDiv(mz, kTile);
    if (tx != centreX_ || tz != centreZ_) {
        centreX_ = tx;
        centreZ_ = tz;
        probeCursor_ = faceCursor_ = 0;  // nearest tiles first again
        dirty_ = true;
        for (auto it = cells_.begin(); it != cells_.end();) {
            const int ctx = floorDiv(static_cast<int>(it->first >> 32), kTile);
            const int ctz = floorDiv(static_cast<int>(static_cast<std::uint32_t>(it->first)), kTile);
            if (std::abs(ctx - tx) > kTileRadius + 1 || std::abs(ctz - tz) > kTileRadius + 1) {
                for (int slot = 0; slot < 8; ++slot) panels_.erase(it->first * 8 + slot);
                for (int side = 0; side < 4; ++side) facades_.erase(it->first * 4 + side);
                it = cells_.erase(it);
            } else {
                ++it;
            }
        }
    }
    probe(tx, tz, nowMs);
    classify(tx, tz, nowMs);
    findFences(mx, mz, nowMs);

    if (holdReadMs_ == 0 || nowMs - holdReadMs_ >= 2000) {
        holdReadMs_ = nowMs;
        bool hold = true;
        if (FILE* f = std::fopen("gta_standin_quiet.txt", "r"); f != nullptr) {
            int value = 1;
            if (std::fscanf(f, "%d", &value) == 1) hold = value != 0;
            std::fclose(f);
        }
        if (hold != holdSmall_)
            BR_LOG_INFO("[feed] a box that moves less than %d cm is %s", kHoldCm,
                        hold ? "sent as it was" : "sent re-fitted, as before (gta_standin_quiet.txt)");
        holdSmall_ = hold;
    }
    moveGround(state, mx, mz, nowMs);
    gatherVehicles(state, nowMs);
    if (std::fabs(state.position.x - groundX_) > kGroundRecentre ||
        std::fabs(state.position.z - groundZ_) > kGroundRecentre) {
        groundX_ = std::round(state.position.x / kGroundSnap) * kGroundSnap;
        groundZ_ = std::round(state.position.z / kGroundSnap) * kGroundSnap;
        BR_LOG_INFO("[feed] ground box re-centred on (%.0f, %.0f)", groundX_, groundZ_);
        dirty_ = true;
    }
    if (std::fabs(shift_ - builtShift_) > kRebuildShift || floorY_ != builtFloorY_) dirty_ = true;
    // Mercer moving changes which cells are left open for him and which ground is in reach;
    // so does stepping on or off the plane.
    const bool onPlane = state.position.y - kOriginAboveFeet <= floorY_ + kOnGroundBand;
    if (mx != mercerCellX_ || mz != mercerCellZ_ || onPlane != onPlane_) {
        mercerCellX_ = mx;
        mercerCellZ_ = mz;
        onPlane_ = onPlane;
        dirty_ = true;
    }
    if (haveSeed_ && !onPlane_ && nowMs - seedMs_ > kSeedKeepMs) dirty_ = true;  // reach expired
    if (dirty_ && nowMs - lastBuildMs_ >= (vehiclesMoved_ ? kVehicleMs : kRebuildMs)) {
        rebuild(tx, tz, state, floorY_, shift_, nowMs);
    }

    if (nowMs - lastLogMs_ >= 1000) {
        lastLogMs_ = nowMs;
        std::size_t known = 0, walls = 0, openCells = 0;
        float tallest = 0.0f;
        for (const auto& kv : panels_) tallest = (std::max)(tallest, kv.second.height);
        for (const auto& kv : cells_) {
            known += kv.second.known ? 1 : 0;
            walls += kv.second.face == kFaceWall ? 1 : 0;
            openCells += kv.second.face == kFaceOpen ? 1 : 0;
        }
        BR_LOG_INFO("[feed] rev=%u boxes=%zu cells=%zu known=%zu wall=%zu open=%zu walkable=%zu "
                    "probes=%u rays=%u interior=%u floors=%u shift=%.2f tile=(%d,%d) onPlane=%d ground=%.2f "
                    "tiles=%d waiting=%d vehicles=%zu fences=%zu boxes from %zu hits on %zu lines "
                    "tallest=%.1f wideOnly=%u facades=%zu boxes from %zu hits held=%u",
                    rev_, boxes_.size(), cells_.size(), known, walls, openCells, walkable_.size(),
                    probesDone_, raysDone_, interiorCells_, floorCells_, shift_, tx, tz, onPlane_ ? 1 : 0, floorY_,
                    tilesIn_, tilesWaiting_, vehicles_.size(), panelsIn_, panels_.size(), lines_.size(), tallest,
                    fenceWide_, facadesIn_, facades_.size(), heldBoxes_);
        probesDone_ = raysDone_ = heldBoxes_ = 0;
        fenceWide_ = 0;
        panelLogs_ = panelLogs_ > 8 ? panelLogs_ - 8 : 0;  // 8 panel lines a second at most, over time
    }
}

void WorldFeed::draw(const MercerState& state) const {
    if (!active_) return;
    const int mx = toCm(state.position.x), mz = toCm(state.position.z);
    for (const auto& b : boxes_) {
        if (b[6] == 1) continue;  // not the ground
        const int reach = (std::max)(b[3], b[5]);
        if (std::abs(mx - b[0]) - reach > 2500 || std::abs(mz - b[2]) - reach > 2500) continue;
        // Corners from the box's own axis (ax, az) and the one across it (-az, ax).
        const float ax = b[7] * 0.0001f, az = b[8] * 0.0001f;
        float top[4][3], low[4][3];
        bool ok = true;
        for (int i = 0; i < 4 && ok; ++i) {
            const float u = ((i == 0 || i == 3) ? -b[3] : b[3]) * 0.01f, w = (i < 2 ? -b[5] : b[5]) * 0.01f;
            const float pt[3] = {b[0] * 0.01f + u * ax - w * az, 0.0f, b[2] * 0.01f + u * az + w * ax};
            ok = placement::protoToGta(pt, top[i]);
            for (int k = 0; k < 2; ++k) low[i][k] = top[i][k];
            top[i][2] = (b[1] + b[4]) * 0.01f - shift_;  // back to GTA z
            low[i][2] = (b[1] - b[4]) * 0.01f - shift_;
        }
        if (!ok) return;
        const int green = b[6] == 2 ? 255 : 60;  // vehicles in yellow
        const bool panel = b[6] == 0 && b[5] == kPanelHalfThickCm;  // fence panels in cyan
        for (int i = 0; i < 4; ++i) {
            const int j = (i + 1) % 4;
            if (panel) {
                GRAPHICS::DRAW_LINE(top[i][0], top[i][1], top[i][2], top[j][0], top[j][1], top[j][2], 60, 220,
                                    255, 255);
                GRAPHICS::DRAW_LINE(top[i][0], top[i][1], top[i][2], low[i][0], low[i][1], low[i][2], 60, 220,
                                    255, 255);
                continue;
            }
            GRAPHICS::DRAW_LINE(top[i][0], top[i][1], top[i][2], top[j][0], top[j][1], top[j][2],
                                255, green, 60, 255);
            GRAPHICS::DRAW_LINE(top[i][0], top[i][1], top[i][2], low[i][0], low[i][1], low[i][2],
                                255, 160, 60, 255);
            GRAPHICS::DRAW_LINE(low[i][0], low[i][1], low[i][2], low[j][0], low[j][1], low[j][2],
                                255, 160, 60, 255);
        }
    }
}

}  // namespace bridge
