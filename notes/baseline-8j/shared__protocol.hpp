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
    // "MELEE" | "TELEPORT" | "AOE_DAMAGE" | "SWAP_MODEL" | "THROW_ENTITY"
    std::string type;
    std::string attack;                        // MELEE variant: light/heavy/blade/hammerfist/tendrils/consume
    Vec3 position;                             // explicit target (teleport/aoe)
    bool has_position = false;
    float heading = 0.0f;                      // teleport facing
    float radius = 0.0f;
    float force = 0.0f;
    uint32_t target = 0;                       // entity handle / model hash, event-specific
};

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
};

// ---------------------------------------------------------------------------
// Serialization
// ---------------------------------------------------------------------------
inline void to_json(json& j, const Vec2& v) { j = json::array({v.x, v.y}); }
inline void from_json(const json& j, Vec2& v) {
    if (j.is_array() && j.size() >= 2) {
        v.x = j[0].get<float>();
        v.y = j[1].get<float>();
    }
}

inline void to_json(json& j, const Vec3& v) { j = json::array({v.x, v.y, v.z}); }
inline void from_json(const json& j, Vec3& v) {
    if (j.is_array() && j.size() >= 3) {
        v.x = j[0].get<float>();
        v.y = j[1].get<float>();
        v.z = j[2].get<float>();
    }
}

inline void to_json(json& j, const CameraState& c) {
    j = json{{"pos", c.pos}, {"rot", c.rot}, {"fov", c.fov}, {"aspect", c.aspect}};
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
             {"wall_distance", e.wall_distance},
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
             {"player_heading", f.player_heading},
             {"camera", f.camera},
             {"camera_xform", f.camera_xform},
             {"inputs", f.inputs},
             {"environment", f.environment}};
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
    f.inputs = j.value("inputs", InputState{});
    f.environment = j.value("environment", EnvironmentState{});
}

inline void to_json(json& j, const MercerState& m) {
    j = json{{"type", m.type},
             {"position", m.position},
             {"velocity", m.velocity},
             {"heading", m.heading},
             {"pitch", m.pitch},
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
             {"heading", e.heading},
             {"radius", e.radius},
             {"force", e.force},
             {"target", e.target}};
}
inline void from_json(const json& j, GameEvent& e) {
    e.type = j.value("type", std::string{});
    e.attack = j.value("attack", std::string{});
    e.position = j.value("position", Vec3{});
    e.has_position = j.value("has_position", false);
    e.heading = j.value("heading", 0.0f);
    e.radius = j.value("radius", 0.0f);
    e.force = j.value("force", 0.0f);
    e.target = j.value("target", uint32_t{0});
}

inline void to_json(json& j, const ServerFrame& f) {
    j = json{{"type", f.type},
             {"seq", f.seq},
             {"time_ms", f.time_ms},
             {"mercer_state", f.mercer_state},
             {"events", f.events},
             {"proto_camera_xform", f.proto_camera_xform},
             {"proto_camera_fov", f.proto_camera_fov}};
}
inline void from_json(const json& j, ServerFrame& f) {
    f.type = j.value("type", std::string("server_frame"));
    f.seq = j.value("seq", uint64_t{0});
    f.time_ms = j.value("time_ms", uint64_t{0});
    f.mercer_state = j.value("mercer_state", MercerState{});
    f.events = j.value("events", std::vector<GameEvent>{});
    f.proto_camera_xform = j.value("proto_camera_xform", std::array<float, 16>{});
    f.proto_camera_fov = j.value("proto_camera_fov", 0.0f);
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
