/*
 * world_feed.hpp
 * -----------------------------------------------------------------------------
 * Los Santos for the guest. In takeover Mercer moves on Prototype's physics, and
 * with the guest's void world there is nothing there but a flat ground plane. This
 * measures GTA's map around him and describes it as axis-aligned boxes in
 * Prototype space, which the guest turns into building colliders (he is stopped by
 * them, wall-runs them and stands on them).
 *
 * The map is sampled on a grid laid out in Prototype space (so the boxes need no
 * rotation there): per cell, the highest GTA surface at the cell centre. Whatever
 * stands higher than the guest's ground plane becomes a box: a solid column from
 * the ground up, unless rays show it is open underneath. A tall cell is checked
 * from every neighbour Mercer could be standing in - a lower cell, or a cell
 * already found open - with two horizontal rays at walking height: a hit means a
 * wall; only misses mean open underneath (a bridge deck, an eave, an awning), and
 * then just a slab under the top surface is built. Open-ness spreads inwards cell
 * by cell, so the wall behind an overhanging roof is found too. Where a ray hits,
 * the distance says where the wall really is inside the 2 m cell, and near Mercer
 * the box's face is put there instead of on the grid line.
 *
 * Gentle ground near Mercer is not boxed while he walks on the plane: the anchor
 * follows GTA's ground there (movement.cpp), so a slope stays a slope instead of
 * a staircase of boxes.
 *
 * The ground itself is one more box (kind 1): a huge one whose top is where
 * Mercer walks. It moves in steps: up to his feet when he comes to rest on top of
 * something (a roof, a hillside he jumped onto), down to the ground below when he
 * walks off an edge (so he really falls), and down to the lowest ground around
 * while he is in the air (so whatever he lands on is there as a box). Small
 * differences - a slope - are followed by the anchor's vertical offset instead
 * (movement.cpp), from this grid's own heights; that shifts every box, so the set
 * is re-cut when it moves. Each distinct set gets a new revision number.
 *
 * Cells are grouped into tiles and boxes never span two tiles, so measuring a far
 * cell cannot reshape the box Mercer is standing on. A tile's boxes are sent once
 * the whole tile is measured, nearest tiles first, up to a fixed number of boxes.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "protocol.hpp"

namespace bridge {

class WorldFeed {
public:
    WorldFeed();

    // A vehicle that is not part of the world for now (what Mercer holds or has just thrown).
    void ignoreVehicle(int vehicle) { ignoredVehicle_ = vehicle; }
    // Cars that have a body of their own in Prototype (the mirror's stand-ins): no box for them.
    void ignoreVehicles(const std::vector<int>& vehicles) { ignoredVehicles_ = vehicles; }
    // Loose objects that have a body of their own in Prototype (the mirror's prop stand-ins): no
    // fence post for them (a wheelie bin was one, and its stand-in was put on top of it).
    void ignoreObjects(const std::vector<int>& objects) { ignoredObjects_ = objects; }
    // Call once per script tick. `active`: takeover is following Mercer and the guest stands in
    // its void world on a ground plane at guestFloorY (Prototype y). pedHeight: the GTA ped's
    // root above its ground (MovementController).
    void update(bool active, const MercerState& state, float guestFloorY, float pedHeight,
                std::uint64_t nowMs);

    // cx, cy, cz, h0, hy, h2 (cm), kind, ax, az (own axis in x/z, x 10000), id
    typedef std::array<std::int32_t, 10> Box;
    // The current set (Prototype world; kind 0 = building, 1 = ground, 2 = vehicle) and its
    // revision; 0 = no feed.
    std::uint32_t rev() const { return active_ ? rev_ : 0; }
    const std::vector<Box>& boxes() const { return boxes_; }
    // GTA z of the ground Mercer walks on at a Prototype position, from the measured grid
    // (blended between neighbouring cells of the same gentle surface).
    enum class Ground { Unknown, Measured, Covered };  // Covered: under a roof, height unknown
    Ground groundAt(const Vec3& protoPos, float& gtaZ) const;

    // Debug: outlines the nearby boxes in GTA's world (call every tick while wanted).
    void draw(const MercerState& state) const;

private:
    struct Cell {
        bool known = false;         // gtaTop is valid
        float gtaTop = 0.0f;        // highest GTA surface at the cell centre (world z)
        std::uint8_t face = 0;      // kFace*: what is under the top surface
        std::uint8_t tested = 0;    // neighbour directions already checked with rays
        float underZ = 0.0f;        // kFaceOpen: GTA z of the ground one walks on under it
        float undersideZ = 0.0f;    // kFaceOpen: GTA z of the top's underside (its thickness)
        // kFaceWall: where the wall really is on each side (+x, -x, +z, -z), in decimetres
        // outward from the cell's edge (negative = the wall stands inside the cell).
        std::int8_t edge[4] = {0, 0, 0, 0};
        std::uint8_t fenceTested = 0;  // bit 0: towards +x, bit 1: towards +z
        std::uint64_t retryMs = 0;  // set when a probe found no ground: next attempt
        // GTA's interior box is here but its collision has not answered (yet): when the cell was first
        // held back for it (0 = never).
        std::uint64_t interiorWaitMs = 0;
        // kFaceOpen inside a GTA interior: its upper floors between the ground storey and the roof,
        // lowest first - the GTA z of each floor's top (where one stands) and of its underside.
        static constexpr int kMaxFloors = 4;
        std::uint8_t floors = 0;
        float floorTopZ[kMaxFloors] = {};
        float floorUnderZ[kMaxFloors] = {};
    };
    static bool isDeck(const Cell& c, float guestFloorY, float shift);
    static float walkLevel(const Cell& c, float guestFloorY, float shift);
    static std::int64_t key(int ix, int iz) {
        return (static_cast<std::int64_t>(ix) << 32) | static_cast<std::uint32_t>(iz);
    }
    const Cell* find(int ix, int iz) const;
    // The GTA height one walks at in a cell: its top, or the ground underneath if open below.
    static float level(const Cell& c);
    void moveGround(const MercerState& state, int mx, int mz, std::uint64_t nowMs);
    // For the log only: is there anything of GTA's under his feet where he stands on a box, and
    // a wall beside him where he runs up one? (The human: "on some things like bridges it can
    // make him run in mid air", "inaccurate on some buildings".)
    void checkFooting(const MercerState& state, const Cell* here, int mx, int mz, bool onGround, bool onTop,
                      bool settled, std::uint64_t nowMs);
    // Thin things between two ground cells (fences, railings, low walls): a ray from one cell
    // centre to the next; where it hits, a thin panel along the obstacle.
    void findFences(int cx, int cz, std::uint64_t nowMs);
    // GTA's vehicles near Mercer as boxes that follow them.
    void gatherVehicles(const MercerState& state, std::uint64_t nowMs);
    int ignoredVehicle_ = 0;
    std::vector<int> ignoredVehicles_;
    std::vector<int> ignoredObjects_;
    bool ignoredObject(int entity) const;
    void probe(int tx, int tz, std::uint64_t nowMs);
    void classify(int tx, int tz, std::uint64_t nowMs);
    void rebuild(int tx, int tz, const MercerState& state, float guestFloorY, float shift,
                 std::uint64_t nowMs);
    // Cells of gentle ground around the last place Mercer stood on the plane.
    void findWalkable(float guestFloorY, float shift, std::uint64_t nowMs);

    bool active_ = false;
    std::uint32_t rev_ = 1;
    std::vector<Box> boxes_;
    std::vector<Box> vehicles_;              // kind 2, as last gathered
    std::uint64_t lastVehicleMs_ = 0;
    bool vehiclesMoved_ = false;             // re-cut sooner than the usual interval
    int standingOn_ = 0;                     // the vehicle Mercer is on top of (0 = none)
    float downSpeed_ = 0.0f;                 // his latest fall speed (m/s)...
    std::uint64_t downMs_ = 0;               // ...and when it was seen
    std::uint64_t lastStepMs_ = 0;           // last footstep dent
    float floorY_ = 0.0f;                    // top of the ground box (Prototype y)
    float groundX_ = 0.0f, groundZ_ = 0.0f;  // its centre (Prototype x/z); follows Mercer
    float pedHeight_ = 1.0f;                 // GTA ped root above its ground
    bool haveFloor_ = false;
    std::uint64_t unsettledMs_ = 0;          // last time his vertical speed was high
    std::uint64_t settledMs_ = 0;            // last time he was at rest vertically
    std::unordered_map<std::int64_t, Cell> cells_;
    // GTA: hit point at its foot, height, normal; narrow = nothing beside it (a post, a trunk).
    struct Panel { float x, y, z, height, nx, ny; bool narrow; int entity; };
    // A straight fence that has been found over 6 m or more: direction (unit, Prototype x/z)
    // and distance of the line from the origin. Hits on it are sent as long boxes.
    struct FenceLine { float dx, dz, offset; };
    std::vector<FenceLine> lines_;
    std::uint64_t fenceRetestMs_ = 0;
    unsigned fenceWide_ = 0;  // edges only the wide diagnostic ray saw, since the last log line
    unsigned panelLogs_ = 0;
    std::unordered_map<std::int64_t, Panel> panels_;  // key(cell) * 8 + side (0 = +x, 1 = +z) * 4 + n
    // A building's wall that is not along the grid (its normal more than 20 degrees off the ray):
    // the axis-aligned columns make a staircase of it, and he ran up their corners sideways. The
    // hit is kept (GTA: point, horizontal normal, the ground one stands on, the top) and walls
    // along one plane are sent as long turned boxes on it. key(cell) * 4 + side.
    struct Facade { float x, y, foot, top, nx, ny; };
    std::unordered_map<std::int64_t, Facade> facades_;
    std::size_t facadesIn_ = 0;           // facade boxes in the set
    // gta_standin_quiet.txt (absent / "1" = on): a building box that would change by less than
    // kHoldCm in every number is sent as it was, so the guest does not re-fit it under the bodies
    // standing against it. Read every 2 s.
    bool holdSmall_ = true;
    std::uint64_t holdReadMs_ = 0;
    unsigned heldBoxes_ = 0;              // boxes kept as they were, since the last log line
    std::uint64_t onTopSinceMs_ = 0;         // since when his feet have been on his cell's top
    std::uint64_t overDropSinceMs_ = 0;      // since when he has been on the ground box over lower ground
    std::uint64_t edgeLogMs_ = 0, floatLogMs_ = 0;
    std::uint64_t footCheckMs_ = 0, airLogMs_ = 0, wallLogMs_ = 0, buriedLogMs_ = 0;
    std::uint64_t climbSinceMs_ = 0;         // since when he has gone up like a wall run
    float climbVy0_ = 0.0f;                  // ...and his vertical speed then
    std::uint32_t airSeen_ = 0, wallOffSeen_ = 0, wallOnSeen_ = 0;
    std::uint32_t anchorGeneration_ = 0;  // placement::anchorGeneration() the grid was measured under
    int centreX_ = 0, centreZ_ = 0;          // Mercer's tile
    int mercerCellX_ = 0, mercerCellZ_ = 0;  // Mercer's cell
    bool onPlane_ = false;                   // he stands on the guest's ground plane
    bool haveSeed_ = false;                  // the last cell he stood in on the plane
    int seedX_ = 0, seedZ_ = 0;
    std::uint64_t seedMs_ = 0;
    std::unordered_map<std::int64_t, int> walkable_;  // cell -> steps from the seed
    std::size_t probeCursor_ = 0, faceCursor_ = 0;
    std::uint64_t lastSweepMs_ = 0;
    bool dirty_ = false;
    std::uint64_t lastBuildMs_ = 0;
    float builtShift_ = 0.0f, builtFloorY_ = 0.0f;
    float shift_ = 0.0f;  // Prototype surface y = GTA z + shift_ (latest)
    std::uint32_t probesDone_ = 0, raysDone_ = 0;
    int tilesIn_ = 0, tilesWaiting_ = 0;  // measured tiles in the set / left out for lack of room
    std::size_t panelsIn_ = 0;            // fence panels in the set
    std::uint32_t interiorCells_ = 0;  // cells left open because GTA has an interior there
    std::uint32_t floorCells_ = 0;     // interior cells found with upper floors
    std::uint64_t lastLogMs_ = 0;
};

}  // namespace bridge
