/*
 * protocol.hpp
 * -----------------------------------------------------------------------------
 * Shared IPC data contract for the GTA V <-> Prototype pass-through bridge.
 *
 * Design (informed by the universal-modder passthrough techniques):
 *
 *   CONTINUOUS STATE  is sent every frame and is *idempotent and stale-able*:
 *     it describes where Mercer is, how fast, and which way he faces. The
 *     receiver carries the newest sample forward in time by velocity and blends
 *     toward it; it never applies a hard positional snap for ordinary motion.
 *
 *   DISCRETE EVENTS   are sent only when they happen (attacks, teleports,
 *     swaps, ...). They are acted on once and are not part of the state stream.
 *
 *   TELEPORT          is a distinct event. Normal locomotion must never
 *     teleport the ped; an explicit teleport/resync is available separately.
 *
 * Everything is UTF-8 JSON over WebSocket, one message per frame.
 *
 * Clocks: both processes run on the same machine and use GetTickCount64()/the
 * steady clock, so `time_ms` / `sample_ms` are directly comparable. The receiver
 * uses them to age state: dt = now - sample_ms.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace bridge {

using json = nlohmann::json;

// ---------------------------------------------------------------------------
// Small math primitives (serialized as JSON arrays)
// ---------------------------------------------------------------------------
struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(const Vec3& v, float s) { return {v.x * s, v.y * s, v.z * s}; }
inline Vec3 operator*(float s, const Vec3& v) { return v * s; }

// ---------------------------------------------------------------------------
// Character-state flags (bitfield)
//   Describes the *kind* of motion so the host can pick animations/camera
//   behaviour and so future abilities (wall-run, climb, air control) can be
//   expressed without new message types.
// ---------------------------------------------------------------------------
enum MercerFlags : uint32_t {
    kMercerGrounded     = 1u << 0,
    kMercerSprinting    = 1u << 1,
    kMercerFalling      = 1u << 2,
    kMercerJumping      = 1u << 3,
    kMercerWallRunning  = 1u << 4,
    kMercerClimbing     = 1u << 5,
    kMercerAttacking    = 1u << 6,
    kMercerPaused       = 1u << 7,  // game is paused (e.g. Prototype lost focus)
};

// Where a MercerState came from. This is deliberately explicit so a simulated
// backend can never be mistaken for live gameplay data.
namespace source {
inline constexpr const char* kSimulated = "SIMULATED";     // in-DLL model
inline constexpr const char* kPrototype = "PROTOTYPE";     // read from prototypef.exe
}

// ---------------------------------------------------------------------------
// The people mirror: the people of Los Santos near Mercer exist in Prototype as stand-ins, so
// Prototype's own grab, carry, throw, consume, targeting and blows have someone to act on.
// The host says who is where (ClientFrame.people); the guest says what Prototype has done to
// each (ServerFrame.people). All positions are Prototype's world, centimetres; a facing is a
// unit vector in its x/z plane times 1000.
// ---------------------------------------------------------------------------
namespace people {
inline constexpr int kMax = 12;              // stand-ins at a time
// Who decides where the person is.
inline constexpr int32_t kFree = 0;          // the host: the stand-in is put where the person is
inline constexpr int32_t kHeld = 1;          // Prototype: in Mercer's grip
inline constexpr int32_t kFlung = 2;         // Prototype: thrown or knocked away, until it comes to rest
inline constexpr int32_t kConsumed = 3;      // gone: Mercer consumed them
inline constexpr int32_t kStateMask = 0xFF;
inline constexpr int32_t kDead = 0x100;      // or'ed into the state: Prototype killed them
inline constexpr int32_t kHostile = 0x200;   // or'ed in: Prototype's soldier has Mercer as its target in earnest
// ClientFrame.people row: {id, x, y, z, fx, fz, flags} (id = the host's entity).
inline constexpr int32_t kWoman = 1;         // flags: the person is a woman (which look a consume leaves him)
inline constexpr int32_t kCar = 2;           // flags: the entity is a car, not a person
inline constexpr int32_t kSoldier = 4;       // flags: police, SWAT or army (a soldier to Prototype)
inline constexpr int32_t kCarSizeShift = 4;  // flags >> 4 & 3, for a car: 0 a car, 1 a large one (SUV, pickup,
inline constexpr int32_t kCarSizeMask = 3;   // van), 2 a truck, 3 a bus
inline constexpr int kCarsMax = 4;           // cars among the kMax rows, at most
// flags: a loose object of Los Santos (a bin, a bench, a barrier); its kind (flags >> 8 & 7) is
// which of Prototype's own props stands in for it: 0 small (a traffic barrel), 1 a bin, 2 tall and
// narrow (a mailbox), 3 long and low (a bench), 4 large (a dumpster). Its place is the middle of
// its base, not GTA's origin.
inline constexpr int32_t kProp = 8;
inline constexpr int32_t kPropKindShift = 8;
inline constexpr int32_t kPropKindMask = 7;
inline constexpr int kPropKinds = 5;
inline constexpr int kPropsMax = 3;          // loose objects among the kMax rows, at most
// flags, with kCar: a helicopter of Los Santos (the human, 11-28: "add helicopters being targeted"), in
// the air as GTA has it, far further out than cars; its stand-in is a car (size 1) hung where it flies,
// for Prototype's own lock-on.
inline constexpr int32_t kHeli = 0x800;
inline constexpr int kHelisMax = 2;          // helicopters among the kMax rows, at most
using HostRow = std::array<int32_t, 7>;
// ServerFrame.people row: {id, state, x, y, z, fx, fz, vx, vy, vz, health} (velocity in cm/s;
// health in thousandths of the stand-in's full health). One row per stand-in the guest keeps.
using GuestRow = std::array<int32_t, 11>;
// ServerFrame.turned row: {id, fx, fy, fz, ux, uy, uz} - how a loose object's stand-in is turned while
// held or flung: its forward (-z of its matrix, as Mercer's) and up (+y) axes, x 1000, the guest's world.
using TurnRow = std::array<int32_t, 7>;
}  // namespace people

// ---------------------------------------------------------------------------
// GTA V -> Prototype
// ---------------------------------------------------------------------------
struct CameraState {
    Vec3 pos;
    std::array<float, 3> rot{0.f, 0.f, 0.f};  // [pitch, yaw, roll] degrees
    float fov = 50.0f;                        // vertical FOV, degrees
    float aspect = 1.7778f;                   // width / height
};

struct InputState {
    // Digital actions are sampled every frame, so held actions are represented
    // directly: `jump` is true for the entire press (rising edge = press, false =
    // release), which is what Prototype needs to charge a high jump. Receivers
    // derive edges by comparing consecutive frames; no separate `_held` bit is
    // required for continuous-hold semantics.
    bool sprint = false;
    bool jump = false;
    bool attack = false;
    // Analog stick in the bridge's semantic, analog-native convention:
    //   +x = right, +y = forward, both in [-1, 1].
    // GTA's screen-space MOVE_UD (negative = up) is converted to this in
    // input_capture.cpp; the Prototype side maps +y onto XInput sThumbLY.
    Vec2 move_vector;
};

struct EnvironmentState {
    bool wall_detected = false;
    float wall_distance = 0.0f;
    Vec3 wall_normal;
};

struct ClientFrame {
    std::string type = "client_frame";
    uint64_t seq = 0;
    uint64_t time_ms = 0;                      // sender clock at capture
    bool active = false;                       // Mercer mode engaged (F7)
    Vec3 player_pos;                           // controlled ped feet position
    float player_heading = 0.0f;               // degrees, GTA convention
    CameraState camera;
    // GTA gameplay-camera world transform mapped into Prototype world (row-major,
    // row-vector). The guest writes its render camera to this so it renders Mercer
    // from GTA's exact viewpoint (Minecraft-reference approach). Zero when unavailable.
    std::array<float, 16> camera_xform{};
    // The reverse: GTA's camera is following Prototype's own camera (takeover). The guest
    // then leaves its engine camera alone and marks published frames as "cameras coincide"
    // so the compositor overlays them directly. camera_xform is zero in this mode.
    bool host_follows_guest_camera = false;
    // Takeover walls: GTA held Mercer at a Los Santos wall. The guest moves him to this
    // position horizontally (Prototype world x/z; his own height is kept). Each new
    // correction bumps wall_correction_seq; the guest applies a given seq once.
    bool wall_correction = false;
    Vec3 wall_correction_pos;
    uint64_t wall_correction_seq = 0;
    // World feed (takeover while the guest stands in its void world): Los Santos around Mercer
    // as boxes in Prototype world space, centimetres: {cx, cy, cz, h0, hy, h2, kind, ax, az, id}
    // (centre; half-extents along the box's own axis, up, and across; kind 0 = building,
    // 1 = the ground Mercer walks on, which replaces the guest's own ground plane while it is
    // there, 2 = a vehicle; (ax, az) / 10000 = the box's own axis in the x/z plane, (10000, 0)
    // for an axis-aligned box; id = the GTA entity for a vehicle, so the guest moves the same
    // collider instead of making a new one). world_rev names the current set; 0 = no
    // feed, the guest removes
    // its feed boxes. The boxes ride along (world_has_boxes) only until the guest reports that
    // revision back in ServerFrame.world_rev_seen.
    uint32_t world_rev = 0;
    bool world_has_boxes = false;
    std::vector<std::array<int32_t, 10>> world_boxes;
    // What Los Santos has done to the controlled ped since the takeover began: health points
    // lost, added up (GTA's scale: a pistol round is about 25). It only grows; the guest takes
    // the difference out of Mercer's own health. A smaller number than the last one = a new
    // takeover, start counting from it.
    float damage_taken = 0.0f;
    // The people mirror: who is on foot near Mercer right now (at most people::kMax rows), every
    // frame while Mercer drives the ped. people_on false = no mirror: the guest removes its
    // stand-ins.
    bool people_on = false;
    std::vector<people::HostRow> people;
    // The host draws him itself for now (his disguise as a person of the host's): the guest
    // leaves his body out of the picture it sends; effects and HUD stay.
    bool hide_body = false;
    // The people Prototype cuts in two: true = the host draws its own person's halves (clones posed by
    // ServerFrame.cut) and the guest leaves Prototype's pieces out of its picture; false (default) =
    // the guest shows Prototype's pieces and the host only hides its whole person.
    bool cut_by_host = false;
    // Guns lying where GTA's people dropped them (GTA's own drop is stopped): per gun its id (the GTA
    // ped that dropped it), its kind (0 = a rifle: GTA's rifles, SMGs, machine guns, shotguns, snipers)
    // and where it lies (x, y, z: cm, the guest's world). Prototype puts one of its own guns there,
    // which Mercer grabs and fires by its rules. Sent while the gun lies there unclaimed.
    std::vector<std::vector<int32_t>> guns;
    // GTA's water under Mercer: the surface's height in Prototype's world (y, centimetres), sent
    // only while there is water there (water_on). The guest has Prototype's own water manager
    // treat him as in water while his feet are under it.
    bool water_on = false;
    int32_t water_y = 0;
    // GTA's clock (hours 0..24, GET_CLOCK_HOURS + minutes / 60), sent while the host has one
    // (clock_on). With prototype_timeofday.txt = host the guest sets Prototype's own time of
    // day (its TimeOfDayManager, which drives its sun, ambient and sky) to it.
    bool clock_on = false;
    float clock_hours = 0.0f;
    // His respawn: GTA killed its ped when Los Santos had taken him to the bottom of his health, and he
    // has come back where GTA respawns him. Each new value (not 0, not the first one the guest sees)
    // = the guest sets Mercer's health to the full bar once.
    uint64_t heal_seq = 0;
    // Prototype's pause menu (F5 in GTA): each new value (not 0, not the first one the guest sees) =
    // the guest presses Start on Prototype's pad once (opens its pause menu, or closes it).
    uint64_t menu_seq = 0;
    // While Prototype's pause menu is open (the host's F5 state): the guest publishes its whole picture, in
    // front of everything - Prototype's pause screen as Prototype shows it.
    bool menu_open = false;
    // GTA's own pause menu is up (not the F5 menu): the guest pauses Prototype's simulation with it (gameflow_Pause,
    // no menu of Prototype's) and lets it go when GTA goes on; Mercer is not drawn over GTA's pause screen.
    bool gta_paused = false;
    InputState inputs;
    EnvironmentState environment;
};

// ---------------------------------------------------------------------------
// Prototype -> GTA V
// ---------------------------------------------------------------------------
struct MercerState {
    std::string type = "mercer_state";
    Vec3 position;                             // absolute world position (feet)
    Vec3 velocity;                             // metres/second
    float heading = 0.0f;                      // degrees, GTA convention
    float pitch = 0.0f;                        // degrees
    std::string anim_id;                       // "dict:name" or bare name
    uint32_t flags = 0;                        // MercerFlags bitfield
    uint64_t sample_ms = 0;                    // when position/velocity were sampled
    std::string source = source::kSimulated;   // SIMULATED | PROTOTYPE
};

// A discrete, one-shot gameplay event.
struct GameEvent {
    // "MELEE" | "MELEE_VOLUME" | "WORLD_DAMAGE" | "GRAB" | "TELEPORT" | "AOE_DAMAGE" | "SWAP_MODEL" | "THROW_ENTITY"
    // GRAB: one of Mercer's grab buttons was pressed; `attack` = "grab" (B), "consume" (Y) or
    // "strike" (X). People are Prototype's to grab (the people mirror); the host uses "grab"
    // only for cars and loose objects, which have no stand-ins yet.
    std::string type;
    std::string attack;                        // MELEE variant: light/heavy/blade/hammerfist/tendrils/consume
    Vec3 position;                             // explicit target (teleport/aoe)
    bool has_position = false;
    float heading = 0.0f;                      // teleport facing
    float radius = 0.0f;
    float force = 0.0f;
    float damage = 0.0f;                       // MELEE_VOLUME: Prototype's own damage number for the attack
    uint32_t target = 0;                       // entity handle / model hash, event-specific
    // WORLD_DAMAGE: one of Prototype's world-damage rays, from `position` to `to` (Prototype's
    // world). `radius` is how wide the damage is where it lands, `damage` and `force` are the
    // attack's two strengths (about 0.4 for a sprint step, 1 for a blow, 4 for a slam).
    Vec3 to;
    bool has_to = false;
};

// The joints of Prototype's 67-joint biped (Mercer's, and its pedestrians') that cross the bridge,
// by their index in pure3d::Skeleton. Side A is joints 4-7 and 15-19, side B 8-11 and 43-47; which
// is the left one the host finds out from where they lie.
namespace skeleton {
enum Joint : int {
    kHips, kPelvis, kSpine0, kSpine1, kSpine2, kNeck, kHead,
    kClavicleA, kUpperArmA, kForearmA, kHandA, kClavicleB, kUpperArmB, kForearmB, kHandB,
    kThighA, kCalfA, kFootA, kToeA, kThighB, kCalfB, kFootB, kToeB,
    kJointCount
};
inline constexpr int kJoints[kJointCount] = {2, 3, 12, 13, 14, 36, 37, 15, 16, 17, 19, 43, 44, 45, 47, 4, 5, 6, 7, 8, 9, 10, 11};
inline constexpr int kNumbersPerJoint = 9;
inline constexpr int kSourceJoints = 67;
}  // namespace skeleton

struct ServerFrame {
    std::string type = "server_frame";
    uint64_t seq = 0;
    uint64_t time_ms = 0;                      // sender clock at emit
    MercerState mercer_state;
    std::vector<GameEvent> events;
    // Option B: Prototype's own camera (world transform, row-major) and vertical FOV in
    // degrees. GTA drives its gameplay/scripted camera from this so Prototype owns the look.
    std::array<float, 16> proto_camera_xform{};
    float proto_camera_fov = 0.0f;
    // Guest world: true while Mercer stands in the void world on the guest's own ground plane,
    // with that plane's height (Prototype world y). world_rev_seen is the newest
    // ClientFrame.world_rev whose boxes the guest has received.
    bool guest_void = false;
    float guest_floor_y = 0.0f;
    uint32_t world_rev_seen = 0;
    // The people mirror: every stand-in the guest keeps, and what Prototype has done to it.
    std::vector<people::GuestRow> people;
    // His disguise: 0 = he is himself; otherwise the id (a ClientFrame.people id) of the person
    // whose consume filled the disguise he wears now, or -1 if that is not known.
    int32_t disguise = 0;
    // His skeleton while he wears a disguise (the host poses the person it draws for him by it):
    // 9 numbers a joint, for the joints of skeleton::kJoints in that order - where the joint is
    // (cm, the guest's world) and its own x and y axes (x 1000, the guest's world). Empty otherwise.
    std::vector<int32_t> skeleton;
    // The people in his hand, posed by Prototype's own victim animation: per person its id (a
    // ClientFrame.people id) and then its joints as in `skeleton`. Only stand-ins that are whole
    // bodies have joints; empty otherwise.
    std::vector<std::vector<int32_t>> posed;
    // How the loose objects in his hand or just thrown are turned (people::TurnRow each), so GTA's
    // object turns and tumbles as Prototype's does. Empty otherwise.
    std::vector<people::TurnRow> turned;
    // The people Prototype has cut in two (its SpawnGibAction: a body replaced by two pieces, each a
    // whole skeleton with half the mesh): per piece its person's id (a ClientFrame.people id), which
    // piece (0 = the first one Prototype spawned, 1 = the second; +2 when the cut is down the middle, left /
    // right, not at the waist), then its joints as in `skeleton`.
    // Sent while the piece lasts in Prototype; empty otherwise.
    std::vector<std::vector<int32_t>> cut;
    // The gun in his hands (one of ClientFrame.guns, picked up): its id, kind, where it is (x, y, z: cm),
    // its matrix's three axis rows (x 1000 each, the guest's world) and a count that rises while he fires
    // (X held; the host fires GTA's gun while it rises - Prototype's own shot does not start), then who he has locked on (a ClientFrame.people id, 0 = nobody), then where his two hands are
    // (side A, side B: cm) - the host puts GTA's gun's grip in the rear one. Empty when he holds none.
    std::vector<int32_t> gun;
    // The guns lying about (ClientFrame.guns that Prototype made and he does not hold): per gun its id,
    // kind, place (cm) and three axis rows (x 1000) - the host draws GTA's model of it there.
    std::vector<std::vector<int32_t>> guns_lying;
    // Mercer's health as a share of his full bar (0..1); -1 = not read. The host lets GTA kill its ped
    // when this is at the bottom (the guest never takes him under 1% for GTA's damage) and Los Santos
    // keeps hurting him.
    float health = -1.0f;
    // Whether Prototype is paused: its own gameflow_IsPaused flag, 1 = paused, 0 = running, -1 = not read. The
    // host's F5 menu follows it once it has been seen set after an F5.
    int32_t proto_paused = -1;
};

// ---------------------------------------------------------------------------
// Serialization
// ---------------------------------------------------------------------------
// A review, 11-29: JSON has no NaN or infinity - nlohmann writes them as null, and the reader's get<float>() throws
// on null, so one bad number (a heading, a camera matrix) lost the whole frame. Every float is written finite: a
// number as 0, a matrix with any bad number in it as all zeros (what an absent one reads as, i.e. "none"). The
// format is otherwise unchanged; Vec2 / Vec3 also read a null as 0, for a peer built before this.
inline float finiteOr0(float v) { return std::isfinite(v) ? v : 0.0f; }
template <std::size_t N>
inline std::array<float, N> finiteOr0(const std::array<float, N>& a) {
    for (const float v : a)
        if (!std::isfinite(v)) return std::array<float, N>{};
    return a;
}
inline float floatOr0(const json& v) { return v.is_number() ? v.get<float>() : 0.0f; }

inline void to_json(json& j, const Vec2& v) { j = json::array({finiteOr0(v.x), finiteOr0(v.y)}); }
inline void from_json(const json& j, Vec2& v) {
    if (j.is_array() && j.size() >= 2) {
        v.x = floatOr0(j[0]);
        v.y = floatOr0(j[1]);
    }
}

inline void to_json(json& j, const Vec3& v) { j = json::array({finiteOr0(v.x), finiteOr0(v.y), finiteOr0(v.z)}); }
inline void from_json(const json& j, Vec3& v) {
    if (j.is_array() && j.size() >= 3) {
        v.x = floatOr0(j[0]);
        v.y = floatOr0(j[1]);
        v.z = floatOr0(j[2]);
    }
}

inline void to_json(json& j, const CameraState& c) {
    j = json{{"pos", c.pos}, {"rot", finiteOr0(c.rot)}, {"fov", finiteOr0(c.fov)}, {"aspect", finiteOr0(c.aspect)}};
}
inline void from_json(const json& j, CameraState& c) {
    c.pos = j.value("pos", Vec3{});
    c.rot = j.value("rot", std::array<float, 3>{0.f, 0.f, 0.f});
    c.fov = j.value("fov", 50.0f);
    c.aspect = j.value("aspect", 1.7778f);
}

inline void to_json(json& j, const InputState& i) {
    j = json{{"sprint", i.sprint},
             {"jump", i.jump},
             {"attack", i.attack},
             {"move_vector", i.move_vector}};
}
inline void from_json(const json& j, InputState& i) {
    i.sprint = j.value("sprint", false);
    i.jump = j.value("jump", false);
    i.attack = j.value("attack", false);
    i.move_vector = j.value("move_vector", Vec2{});
}

inline void to_json(json& j, const EnvironmentState& e) {
    j = json{{"wall_detected", e.wall_detected},
             {"wall_distance", finiteOr0(e.wall_distance)},
             {"wall_normal", e.wall_normal}};
}
inline void from_json(const json& j, EnvironmentState& e) {
    e.wall_detected = j.value("wall_detected", false);
    e.wall_distance = j.value("wall_distance", 0.0f);
    e.wall_normal = j.value("wall_normal", Vec3{});
}

inline void to_json(json& j, const ClientFrame& f) {
    j = json{{"type", f.type},
             {"seq", f.seq},
             {"time_ms", f.time_ms},
             {"active", f.active},
             {"player_pos", f.player_pos},
             {"player_heading", finiteOr0(f.player_heading)},
             {"camera", f.camera},
             {"camera_xform", finiteOr0(f.camera_xform)},
             {"host_follows_guest_camera", f.host_follows_guest_camera},
             {"wall_correction", f.wall_correction},
             {"wall_correction_pos", f.wall_correction_pos},
             {"wall_correction_seq", f.wall_correction_seq},
             {"world_rev", f.world_rev},
             {"damage_taken", finiteOr0(f.damage_taken)},
             {"inputs", f.inputs},
             {"environment", f.environment}};
    if (f.world_has_boxes) j["world_boxes"] = f.world_boxes;
    if (f.people_on) j["people"] = f.people;
    if (f.hide_body) j["hide_body"] = true;
    if (f.cut_by_host) j["cut_by_host"] = true;
    if (!f.guns.empty()) j["guns"] = f.guns;
    if (f.water_on) j["water_y"] = f.water_y;
    if (f.clock_on) j["clock_hours"] = finiteOr0(f.clock_hours);
    if (f.heal_seq != 0) j["heal_seq"] = f.heal_seq;
    if (f.menu_seq != 0) j["menu_seq"] = f.menu_seq;
    if (f.menu_open) j["menu_open"] = true;
    if (f.gta_paused) j["gta_paused"] = true;
}
inline void from_json(const json& j, ClientFrame& f) {
    f.type = j.value("type", std::string("client_frame"));
    f.seq = j.value("seq", uint64_t{0});
    f.time_ms = j.value("time_ms", uint64_t{0});
    f.active = j.value("active", false);
    f.player_pos = j.value("player_pos", Vec3{});
    f.player_heading = j.value("player_heading", 0.0f);
    f.camera = j.value("camera", CameraState{});
    f.camera_xform = j.value("camera_xform", std::array<float, 16>{});
    f.host_follows_guest_camera = j.value("host_follows_guest_camera", false);
    f.wall_correction = j.value("wall_correction", false);
    f.wall_correction_pos = j.value("wall_correction_pos", Vec3{});
    f.wall_correction_seq = j.value("wall_correction_seq", uint64_t{0});
    f.world_rev = j.value("world_rev", uint32_t{0});
    f.world_has_boxes = j.contains("world_boxes");
    if (f.world_has_boxes) f.world_boxes = j["world_boxes"].get<std::vector<std::array<int32_t, 10>>>();
    f.damage_taken = j.value("damage_taken", 0.0f);
    f.people_on = j.contains("people");
    if (f.people_on) f.people = j["people"].get<std::vector<people::HostRow>>();
    f.hide_body = j.value("hide_body", false);
    f.cut_by_host = j.value("cut_by_host", false);
    f.guns = j.value("guns", std::vector<std::vector<int32_t>>{});
    f.water_on = j.contains("water_y");
    f.water_y = j.value("water_y", int32_t{0});
    f.clock_on = j.contains("clock_hours");
    f.clock_hours = j.value("clock_hours", 0.0f);
    f.heal_seq = j.value("heal_seq", uint64_t{0});
    f.menu_seq = j.value("menu_seq", uint64_t{0});
    f.menu_open = j.value("menu_open", false);
    f.gta_paused = j.value("gta_paused", false);
    f.inputs = j.value("inputs", InputState{});
    f.environment = j.value("environment", EnvironmentState{});
}

inline void to_json(json& j, const MercerState& m) {
    j = json{{"type", m.type},
             {"position", m.position},
             {"velocity", m.velocity},
             {"heading", finiteOr0(m.heading)},
             {"pitch", finiteOr0(m.pitch)},
             {"anim_id", m.anim_id},
             {"flags", m.flags},
             {"sample_ms", m.sample_ms},
             {"source", m.source}};
}
inline void from_json(const json& j, MercerState& m) {
    m.type = j.value("type", std::string("mercer_state"));
    m.position = j.value("position", Vec3{});
    m.velocity = j.value("velocity", Vec3{});
    m.heading = j.value("heading", 0.0f);
    m.pitch = j.value("pitch", 0.0f);
    m.anim_id = j.value("anim_id", std::string{});
    m.flags = j.value("flags", uint32_t{0});
    m.sample_ms = j.value("sample_ms", uint64_t{0});
    m.source = j.value("source", std::string(source::kSimulated));
}

inline void to_json(json& j, const GameEvent& e) {
    j = json{{"type", e.type},
             {"attack", e.attack},
             {"position", e.position},
             {"has_position", e.has_position},
             {"heading", finiteOr0(e.heading)},
             {"radius", finiteOr0(e.radius)},
             {"force", finiteOr0(e.force)},
             {"damage", finiteOr0(e.damage)},
             {"target", e.target}};
    if (e.has_to) j["to"] = e.to;
}
inline void from_json(const json& j, GameEvent& e) {
    e.type = j.value("type", std::string{});
    e.attack = j.value("attack", std::string{});
    e.position = j.value("position", Vec3{});
    e.has_position = j.value("has_position", false);
    e.heading = j.value("heading", 0.0f);
    e.radius = j.value("radius", 0.0f);
    e.force = j.value("force", 0.0f);
    e.damage = j.value("damage", 0.0f);
    e.target = j.value("target", uint32_t{0});
    e.has_to = j.contains("to");
    if (e.has_to) e.to = j.value("to", Vec3{});
}

inline void to_json(json& j, const ServerFrame& f) {
    j = json{{"type", f.type},
             {"seq", f.seq},
             {"time_ms", f.time_ms},
             {"mercer_state", f.mercer_state},
             {"events", f.events},
             {"proto_camera_xform", finiteOr0(f.proto_camera_xform)},
             {"proto_camera_fov", finiteOr0(f.proto_camera_fov)},
             {"guest_void", f.guest_void},
             {"guest_floor_y", finiteOr0(f.guest_floor_y)},
             {"world_rev_seen", f.world_rev_seen}};
    if (!f.people.empty()) j["people"] = f.people;
    if (f.disguise != 0) j["disguise"] = f.disguise;
    if (std::isfinite(f.health) && f.health >= 0.0f) j["health"] = f.health;   // a bad number: "not read", not 0 (his death)
    if (f.proto_paused >= 0) j["proto_paused"] = f.proto_paused;
    if (!f.skeleton.empty()) j["skeleton"] = f.skeleton;
    if (!f.posed.empty()) j["posed"] = f.posed;
    if (!f.turned.empty()) j["turned"] = f.turned;
    if (!f.cut.empty()) j["cut"] = f.cut;
    if (!f.gun.empty()) j["gun"] = f.gun;
    if (!f.guns_lying.empty()) j["guns_lying"] = f.guns_lying;
}
inline void from_json(const json& j, ServerFrame& f) {
    f.type = j.value("type", std::string("server_frame"));
    f.seq = j.value("seq", uint64_t{0});
    f.time_ms = j.value("time_ms", uint64_t{0});
    f.mercer_state = j.value("mercer_state", MercerState{});
    f.events = j.value("events", std::vector<GameEvent>{});
    f.proto_camera_xform = j.value("proto_camera_xform", std::array<float, 16>{});
    f.proto_camera_fov = j.value("proto_camera_fov", 0.0f);
    f.guest_void = j.value("guest_void", false);
    f.guest_floor_y = j.value("guest_floor_y", 0.0f);
    f.world_rev_seen = j.value("world_rev_seen", uint32_t{0});
    f.people = j.value("people", std::vector<people::GuestRow>{});
    f.disguise = j.value("disguise", int32_t{0});
    f.health = j.value("health", -1.0f);
    f.proto_paused = j.value("proto_paused", int32_t{-1});
    f.skeleton = j.value("skeleton", std::vector<int32_t>{});
    f.posed = j.value("posed", std::vector<std::vector<int32_t>>{});
    f.turned = j.value("turned", std::vector<people::TurnRow>{});
    f.cut = j.value("cut", std::vector<std::vector<int32_t>>{});
    f.gun = j.value("gun", std::vector<int32_t>{});
    f.guns_lying = j.value("guns_lying", std::vector<std::vector<int32_t>>{});
}

// ---------------------------------------------------------------------------
// Envelope helpers (safe parse: never throws across the bridge boundary)
// ---------------------------------------------------------------------------
inline bool decodeClientFrame(const std::string& text, ClientFrame& out) {
    try {
        json j = json::parse(text);
        if (j.value("type", std::string("client_frame")) != "client_frame") return false;
        out = j.get<ClientFrame>();
        return true;
    } catch (...) {
        return false;
    }
}

inline bool decodeServerFrame(const std::string& text, ServerFrame& out) {
    try {
        json j = json::parse(text);
        if (j.value("type", std::string("server_frame")) != "server_frame") return false;
        out = j.get<ServerFrame>();
        return true;
    } catch (...) {
        return false;
    }
}

inline std::string encodeClientFrame(const ClientFrame& f) { return json(f).dump(); }
inline std::string encodeServerFrame(const ServerFrame& f) { return json(f).dump(); }

}  // namespace bridge
