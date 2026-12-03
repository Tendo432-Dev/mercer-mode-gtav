#include "mercer_controller.hpp"

#include <algorithm>

// winsock2 (via bridge_client.hpp) must come before windows.h (main.h).
#include "bridge_client.hpp"

#include "clock.hpp"
#include "gta_util.hpp"
#include "input_capture.hpp"
#include "log.hpp"
#include "math.hpp"
#include "placement.hpp"
#include "proto_frame.hpp"
#include "../scene_light.hpp"

#include "main.h"
#include "natives.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>

namespace bridge {

bool MercerController::takeoverWanted() {
    static std::uint64_t last = 0;
    static bool wanted = true;
    const std::uint64_t now = nowMs();
    if (now - last < 1000) return wanted;
    last = now;
    wanted = true;  // default on
    if (FILE* f = std::fopen("gta_takeover.txt", "r"); f != nullptr) {
        wanted = (std::fgetc(f) != '0');
        std::fclose(f);
    }
    return wanted;
}

bool MercerController::wallsWanted() {
    static std::uint64_t last = 0;
    static bool wanted = true;
    const std::uint64_t now = nowMs();
    if (now - last < 1000) return wanted;
    last = now;
    wanted = true;  // default on
    if (FILE* f = std::fopen("gta_walls.txt", "r"); f != nullptr) {
        wanted = (std::fgetc(f) != '0');
        std::fclose(f);
    }
    return wanted;
}

int MercerController::worldFeedMode() {
    static std::uint64_t last = 0;
    static int mode = 1;
    const std::uint64_t now = nowMs();
    if (now - last < 1000) return mode;
    last = now;
    mode = 1;  // default on (it only runs while the guest reports its void world)
    if (FILE* f = std::fopen("gta_worldfeed.txt", "r"); f != nullptr) {
        const int c = std::fgetc(f);
        mode = c == '0' ? 0 : (c == '2' ? 2 : 1);
        std::fclose(f);
    }
    return mode;
}

// LAB: gta_goto.txt, written while the takeover runs = "x y z" (GTA world, z = the ground there):
// Mercer is put there once - the ped goes there and the anchor is solved again, as after a jump in
// Prototype - so a test can start at a chosen place with nobody at the keyboard. A file left from
// an earlier run does nothing.
void labGoto(int ped) {
    static std::uint64_t last = 0;
    static bool first = true;
    static FILETIME seen{};
    const std::uint64_t now = nowMs();
    if (now - last < 1000) return;
    last = now;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    const bool have = GetFileAttributesExA("gta_goto.txt", GetFileExInfoStandard, &info) != 0;
    const FILETIME stamp = have ? info.ftLastWriteTime : FILETIME{};
    const bool changed = stamp.dwLowDateTime != seen.dwLowDateTime || stamp.dwHighDateTime != seen.dwHighDateTime;
    seen = stamp;
    if (first) {
        first = false;
        return;
    }
    if (!have || !changed || ped == 0) return;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    bool got = false;
    if (FILE* f = std::fopen("gta_goto.txt", "r"); f != nullptr) {
        got = std::fscanf(f, "%f %f %f", &x, &y, &z) == 3;
        std::fclose(f);
    }
    // A review, 11-29: fscanf takes "nan" and "inf" too; only a place within Los Santos' bounds goes to GTA.
    if (got && (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || std::fabs(x) >= 10000.0f || std::fabs(y) >= 10000.0f ||
                z < -500.0f || z > 3000.0f)) {
        BR_LOG_WARN("[goto] gta_goto.txt: (%f, %f, %f) is not a place in Los Santos", x, y, z);
        return;
    }
    if (!got) {
        BR_LOG_WARN("[goto] gta_goto.txt: want \"x y z\"");
        return;
    }
    STREAMING::REQUEST_COLLISION_AT_COORD(x, y, z);
    // GTA's own ground there when it has it (a z typed in from memory buried him in a raised lawn).
    float ground = 0.0f;
    const bool found = GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(x, y, z + 3.0f, &ground, FALSE) != 0 && std::fabs(ground - z) < 6.0f;
    if (found) z = ground;
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ped, x, y, z + 1.0f, FALSE, FALSE, FALSE);
    placement::reanchor();
    BR_LOG_INFO("[goto] Mercer put at GTA (%.1f, %.1f, %.1f)%s", x, y, z, found ? " (GTA's ground)" : " (as asked: no ground found)");
}

// LAB: gta_spawn.txt, written while the takeover runs = "car [model]" or "ped [model]": one parked
// car (a Blista unless a model name is given) or one pedestrian (a random one unless a model name is
// given, e.g. s_m_y_cop_01) put 6 m in front of Mercer, so a test of grabbing, throwing or vaulting
// does not wait for traffic. Left to GTA afterwards. `ped <model> back` = 1.6 m in front of him,
// facing the way he faces and told to stand still for 30 s (a test of a stealth consume from behind).
// `boom [type]` = one of GTA's explosions 3 m in front of him (type 0 = a grenade unless given): what
// Los Santos does to him, for a test of his health and his adrenaline surge. `prop [model]` = one of
// GTA's loose objects (a wheelie bin unless named, e.g. prop_bench_01a) 2.5 m in front of him, on the
// ground, for a test of his grab and throw on loose objects.
void labSpawn(int ped) {
    static std::uint64_t last = 0;
    static bool first = true;
    static FILETIME seen{};
    static Hash pending = 0;
    static bool pendingPed = false;
    static bool pendingProp = false;
    static bool pendingBack = false;
    static bool pendingRifle = false;
    static bool pendingHeli = false;   // `heli [model]`: a helicopter with a pilot, chasing him 30 m up
    static Hash pilot = 0;
    static std::uint64_t pendingSinceMs = 0;
    const std::uint64_t now = nowMs();
    if (ped == 0) return;
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(ped, TRUE);
    const Vector3 ahead = ENTITY::GET_ENTITY_FORWARD_VECTOR(ped);
    const float reach = pendingBack ? 1.6f : pendingProp ? 2.5f : 6.0f;
    const float x = at.x + ahead.x * reach, y = at.y + ahead.y * reach;
    if (pending != 0) {   // a car model asked for: made once it is loaded
        if (pendingHeli && STREAMING::HAS_MODEL_LOADED(pending) && STREAMING::HAS_MODEL_LOADED(pilot)) {
            const float hx = at.x + ahead.x * 40.0f, hy = at.y + ahead.y * 40.0f, hz = at.z + 30.0f;
            Vehicle v = VEHICLE::CREATE_VEHICLE(pending, hx, hy, hz, ENTITY::GET_ENTITY_HEADING(ped) + 180.0f, FALSE, FALSE);
            VEHICLE::SET_HELI_BLADES_FULL_SPEED(v);
            Ped p = PED::CREATE_PED_INSIDE_VEHICLE(v, 26, pilot, -1, FALSE, FALSE);
            AI::TASK_HELI_CHASE(p, ped, 0.0f, 0.0f, 30.0f);
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, TRUE);
            STREAMING::SET_MODEL_AS_NO_LONGER_NEEDED(pending);
            STREAMING::SET_MODEL_AS_NO_LONGER_NEEDED(pilot);
            BR_LOG_INFO("[spawn] a helicopter (model 0x%08X) with a pilot at GTA (%.1f, %.1f, %.1f), chasing him 30 m up", static_cast<unsigned>(pending), hx,
                        hy, hz);
            Entity e = v, pe = p;
            ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
            ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&pe);
            pendingHeli = false;
            pending = 0;
        } else if (pendingHeli) {
            if (now - pendingSinceMs > 5000) {
                BR_LOG_WARN("[spawn] the helicopter or its pilot did not load");
                pendingHeli = false;
                pending = 0;
            }
        } else if (STREAMING::HAS_MODEL_LOADED(pending) && pendingPed) {
            float gz = at.z;
            GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(x, y, at.z + 3.0f, &gz, FALSE);
            Ped p = PED::CREATE_PED(26, pending, x, y, gz, ENTITY::GET_ENTITY_HEADING(ped) + (pendingBack ? 0.0f : 180.0f), FALSE, FALSE);
            if (pendingBack) AI::TASK_STAND_STILL(p, 30000);
            if (pendingRifle) WEAPON::GIVE_WEAPON_TO_PED(p, 0x83BF0278u, 120, FALSE, TRUE);   // `ped <model> rifle`: a carbine (lab: the gun drops)
            STREAMING::SET_MODEL_AS_NO_LONGER_NEEDED(pending);
            BR_LOG_INFO("[spawn] a pedestrian (model 0x%08X, ped type %d) at GTA (%.1f, %.1f, %.1f)%s", static_cast<unsigned>(pending),
                        PED::GET_PED_TYPE(p), x, y, gz, pendingBack ? ", its back to him" : "");
            Entity e = p;
            ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
            pending = 0;
        } else if (STREAMING::HAS_MODEL_LOADED(pending) && pendingProp) {
            float gz = at.z;
            GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(x, y, at.z + 3.0f, &gz, FALSE);
            Object o = OBJECT::CREATE_OBJECT(pending, x, y, gz, FALSE, FALSE, TRUE);
            ENTITY::SET_ENTITY_HEADING(o, ENTITY::GET_ENTITY_HEADING(ped) + 90.0f);
            OBJECT::PLACE_OBJECT_ON_GROUND_PROPERLY(o);
            STREAMING::SET_MODEL_AS_NO_LONGER_NEEDED(pending);
            BR_LOG_INFO("[spawn] a loose object (model 0x%08X) at GTA (%.1f, %.1f, %.1f)", static_cast<unsigned>(pending), x, y, gz);
            Entity e = o;
            ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
            pendingProp = false;
            pending = 0;
        } else if (STREAMING::HAS_MODEL_LOADED(pending)) {
            float gz = at.z;
            GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(x, y, at.z + 3.0f, &gz, FALSE);
            Vehicle v = VEHICLE::CREATE_VEHICLE(pending, x, y, gz + 0.5f, ENTITY::GET_ENTITY_HEADING(ped) + 90.0f, FALSE, FALSE);
            VEHICLE::SET_VEHICLE_ON_GROUND_PROPERLY(v);
            STREAMING::SET_MODEL_AS_NO_LONGER_NEEDED(pending);
            Entity e = v;
            ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
            BR_LOG_INFO("[spawn] a car (model 0x%08X) at GTA (%.1f, %.1f, %.1f)", static_cast<unsigned>(pending), x, y, gz);
            pending = 0;
        } else if (now - pendingSinceMs > 5000) {
            BR_LOG_WARN("[spawn] model 0x%08X did not load", static_cast<unsigned>(pending));
            pendingProp = false;
            pending = 0;
        }
    }
    if (now - last < 1000) return;
    last = now;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    const bool have = GetFileAttributesExA("gta_spawn.txt", GetFileExInfoStandard, &info) != 0;
    const FILETIME stamp = have ? info.ftLastWriteTime : FILETIME{};
    const bool changed = stamp.dwLowDateTime != seen.dwLowDateTime || stamp.dwHighDateTime != seen.dwHighDateTime;
    seen = stamp;
    if (first) {
        first = false;
        return;
    }
    if (!have || !changed) return;
    char what[16] = {}, model[32] = {}, how[16] = {};
    int got = 0;
    if (FILE* f = std::fopen("gta_spawn.txt", "r"); f != nullptr) {
        got = std::fscanf(f, "%15s %31s %15s", what, model, how);
        std::fclose(f);
    }
    if (got >= 2 && std::strcmp(what, "ped") == 0) {
        pending = GAMEPLAY::GET_HASH_KEY(model);
        pendingPed = true;
        pendingBack = got >= 3 && std::strcmp(how, "back") == 0;
        pendingRifle = got >= 3 && std::strcmp(how, "rifle") == 0;
        pendingSinceMs = now;
        STREAMING::REQUEST_MODEL(pending);
    } else if (got >= 1 && std::strcmp(what, "ped") == 0) {
        float gz = at.z;
        GAMEPLAY::GET_GROUND_Z_FOR_3D_COORD(x, y, at.z + 3.0f, &gz, FALSE);
        Ped p = PED::CREATE_RANDOM_PED(x, y, gz);
        Entity e = p;
        ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
        BR_LOG_INFO("[spawn] a pedestrian at GTA (%.1f, %.1f, %.1f)", x, y, gz);
    } else if (got >= 1 && std::strcmp(what, "heli") == 0) {
        pending = GAMEPLAY::GET_HASH_KEY(const_cast<char*>(got >= 2 ? model : "polmav"));
        pilot = GAMEPLAY::GET_HASH_KEY(const_cast<char*>("s_m_y_pilot_01"));
        pendingHeli = true;
        pendingPed = pendingProp = pendingBack = false;
        pendingSinceMs = now;
        STREAMING::REQUEST_MODEL(pending);
        STREAMING::REQUEST_MODEL(pilot);
    } else if (got >= 2 && std::strcmp(what, "clock") == 0) {
        // GTA's time of day, to judge the lighting passthrough at any hour: "clock <hour> [minute]".
        const int h = std::atoi(model) % 24, m = got >= 3 ? std::atoi(how) % 60 : 0;
        TIME::SET_CLOCK_TIME(h, m, 0);
        BR_LOG_INFO("[spawn] GTA's clock set to %02d:%02d", h, m);
    } else if (got >= 1 && std::strcmp(what, "boom") == 0) {
        const int type = got >= 2 ? std::atoi(model) : 0;
        const float bx = at.x + ahead.x * 3.0f, by = at.y + ahead.y * 3.0f;
        FIRE::ADD_EXPLOSION(bx, by, at.z, type, 1.0f, TRUE, FALSE, 1.0f);
        BR_LOG_INFO("[spawn] an explosion (type %d) at GTA (%.1f, %.1f, %.1f)", type, bx, by, at.z);
    } else if (got >= 1 && std::strcmp(what, "prop") == 0) {
        pending = GAMEPLAY::GET_HASH_KEY(const_cast<char*>(got >= 2 ? model : "prop_bin_01a"));
        pendingPed = false;
        pendingProp = true;
        pendingBack = false;
        pendingSinceMs = now;
        STREAMING::REQUEST_MODEL(pending);
    } else if (got >= 1 && std::strcmp(what, "car") == 0) {
        pending = GAMEPLAY::GET_HASH_KEY(const_cast<char*>(got >= 2 ? model : "BLISTA"));
        pendingPed = false;
        pendingProp = false;
        pendingBack = false;
        pendingSinceMs = now;
        STREAMING::REQUEST_MODEL(pending);
    } else {
        BR_LOG_WARN("[spawn] gta_spawn.txt: want \"car [model]\", \"ped [model]\", \"prop [model]\", \"boom [type]\" or \"clock <hour> [minute]\"");
    }
}

void MercerController::fillWorldFeed(ClientFrame& frame) const {
    frame.world_rev = worldFeed_.rev();
    if (frame.world_rev != 0 && frame.world_rev != worldRevSeen_) {
        frame.world_has_boxes = true;
        frame.world_boxes = worldFeed_.boxes();
    }
}

void MercerController::fillPeople(ClientFrame& frame) const {
    frame.people_on = people_.on();
    if (frame.people_on) frame.people = people_.rows();
    // While he is dead in Los Santos nothing of him is drawn: GTA's wasted screen shows the street.
    frame.hide_body = people_.bodyShown() || dying_;
    frame.cut_by_host = dissection_.byHost();
    frame.guns = guns_.rows();
}

void MercerController::fillWater(ClientFrame& frame) const {
    frame.water_on = false;
    static int said = -1;   // which probe answered last (-1 none yet, 0 none)
    const float proto[3] = {remote_.position.x, remote_.position.y, remote_.position.z};
    float gta[3], height = 0.0f, surface[3];
    int how = 0;
    if (movement_.following() && guestLive() && placement::protoToGta(proto, gta)) {
        // GTA's water quads first, asked from just over his feet and from 20 m up (a surface over
        // his head); then a probe down through all water (rivers, the sea under a pier).
        if (WATER::GET_WATER_HEIGHT(gta[0], gta[1], gta[2] + 1.0f, &height) != 0) how = 1;
        else if (WATER::GET_WATER_HEIGHT(gta[0], gta[1], gta[2] + 20.0f, &height) != 0) how = 2;
        else if (WATER::TEST_VERTICAL_PROBE_AGAINST_ALL_WATER(gta[0], gta[1], gta[2] + 20.0f, 0, reinterpret_cast<Any*>(&height)) != 0) how = 3;
        if (how != 0 && !std::isfinite(height)) how = 0;
    }
    // Diagnostic: what GTA's interior queries answer at his feet, said when it changes.
    if (movement_.following() && guestLive() && placement::protoToGta(proto, gta)) {
        static int saidAt = -2, saidCol = -2, saidEnt = -2, saidReady = -2;
        const int at = INTERIOR::GET_INTERIOR_AT_COORDS(gta[0], gta[1], gta[2] + 1.0f);
        const int col = INTERIOR::GET_INTERIOR_FROM_COLLISION(gta[0], gta[1], gta[2] + 1.0f);
        const int ent = INTERIOR::GET_INTERIOR_FROM_ENTITY(PLAYER::PLAYER_PED_ID());
        const int ready = at != 0 && INTERIOR::IS_INTERIOR_READY(at) ? 1 : 0;
        if (at != saidAt || col != saidCol || ent != saidEnt || ready != saidReady) {
            saidAt = at, saidCol = col, saidEnt = ent, saidReady = ready;
            BR_LOG_INFO("[interior] at his feet gta (%.1f, %.1f, %.1f): at coords %d (ready %d), from collision %d, his ped's %d", gta[0],
                        gta[1], gta[2], at, ready, col, ent);
        }
    }
    if (how != 0) {
        const float at[3] = {gta[0], gta[1], height};
        if (placement::gtaToProto(at, surface)) {
            frame.water_on = true;
            frame.water_y = static_cast<std::int32_t>(std::lround(surface[1] * 100.0f));
        } else {
            how = 0;
        }
    }
    if (said != how) {
        said = how;
        static const char* const kHow[] = {"", "its water height over his feet", "its water height from 20 m up",
                                           "a probe down through all water"};
        if (how != 0) {
            BR_LOG_INFO("[water] GTA's water under Mercer (%s): surface at GTA z %.2f = Prototype y %.2f (his feet at y %.2f)",
                        kHow[how], height, frame.water_y * 0.01f, remote_.position.y);
        } else {
            BR_LOG_INFO("[water] no GTA water under Mercer");
        }
    }
}

bool MercerController::takeWallCorrection(Vec3& protoPos) {
    return movement_.takeWallCorrection(protoPos);
}

void MercerController::filterMoveAgainstWall(Vec2& move, float cameraYawDeg) {
    if (!wallsWanted()) return;
    movement_.filterMoveAgainstWall(move, cameraYawDeg, nowMs());
}

bool MercerController::protoCameraWanted() {
    static std::uint64_t last = 0;
    static bool wanted = true;
    const std::uint64_t now = nowMs();
    if (now - last < 1000) return wanted;
    last = now;
    wanted = true;  // default on
    if (FILE* f = std::fopen("gta_protocam.txt", "r"); f != nullptr) {
        wanted = (std::fgetc(f) != '0');
        std::fclose(f);
    }
    return wanted;
}

void MercerController::stopTakeover() {
    hostFollowsCamera_ = false;
    camera_.setMode(CameraController::Mode::Native);
    camera_.release();
    if (!movement_.following()) {
        placement::setAnchored(false);
        return;
    }
    movement_.release(PLAYER::PLAYER_PED_ID());
    placement::setAnchored(false);
    // A review, 11-29: guns_.tick stops with the takeover (a car entered, gta_takeover.txt 0, the link gone), so the
    // gun in his hands and the ones lying for the guest would stay.
    guns_.reset();
    notify("Mercer takeover ~r~OFF");
}

MercerController::MercerController(BridgeClient& client) : client_(client) { combat_.setPeople(&people_); }

void MercerController::toggle() {
    if (enabled_ && menuOpen_) {
        // The Start that closes Prototype's menu has to reach the guest first: ClientFrames stop with the mode.
        menuRequest_ = true;
        exitAfterMenuMs_ = nowMs() + 300;
        BR_LOG_INFO("mercer: F7 with Prototype's menu open - closing it first");
        return;
    }
    if (enabled_) {
        exit();
    } else {
        enter();
    }
}

void MercerController::enter() {
    enabled_ = true;

    const Ped ped = PLAYER::PLAYER_PED_ID();
    const bool exists = ped != 0 && ENTITY::DOES_ENTITY_EXIST(ped) != 0;
    const bool playing = PLAYER::IS_PLAYER_PLAYING(PLAYER::PLAYER_ID()) != 0;
    BR_LOG_INFO("mercer: enter (forward-only) ped=%d exists=%d playing=%d",
                static_cast<int>(ped), static_cast<int>(exists), static_cast<int>(playing));

    movement_.reset();
    orientation_.reset(ped != 0 ? ENTITY::GET_ENTITY_HEADING(ped) : 0.0f);
    combat_.reset();
    effects_.reset();
    camera_.reset();
    // Legacy override: GTA keeps its own camera; Prototype's render camera is driven from
    // GTA's (handled on the guest side). Option B's scripted-cam Follow mode is disabled here.
    camera_.setMode(CameraController::Mode::Native);

    haveRemote_ = false;
    pendingEvents_.clear();

    // Forward-only mode: GTA keeps full control of the ped. We only forward the
    // host inputs/camera to Prototype and (for now) log the returned state. The
    // ped is never suppressed, re-positioned, or velocity-driven until
    // GTA->Prototype input injection is implemented.
    BR_LOG_INFO("mercer: mode ENABLED (forward-only; GTA controls remain active)");
    if (remote_.source != source::kPrototype) {
        BR_LOG_WARN("mercer: NOTE - state source is '%s', not live Prototype gameplay",
                    remote_.source.c_str());
    }
    notify("Mercer forward ~g~ON");
}

void MercerController::resetDeath() {
    dying_ = false;
    sawDead_ = false;
    controlBackMs_ = 0;
    atFloorTaken_ = 0.0f;
    lastTaken_ = combat_.damageTaken();
    healPending_ = false;
}

void MercerController::exit() {
    enabled_ = false;
    exitAfterMenuMs_ = 0;
    resetDeath();
    // A review, 11-29: tick() returns before its gripTick from now on, so a car over his head is let go here; and
    // GTA's police get back what the disguise's search took from them.
    combat_.gripTick(0, nowMs());
    policeReset("Mercer mode is off");
    stopTakeover();
    combat_.releaseHealth(PLAYER::PLAYER_PED_ID());
    people_.reset();
    dissection_.reset();
    guns_.reset();
    movement_.reset();
    haveRemote_ = false;
    pendingEvents_.clear();

    BR_LOG_INFO("mercer: mode DISABLED (forward-only)");
    notify("Mercer forward ~r~OFF");
}

void MercerController::onReconnect() {
    // A fresh link means any in-flight state is meaningless. Reset to a clean
    // slate; the next ServerFrame re-seeds position cleanly.
    haveRemote_ = false;
    pendingEvents_.clear();
    movement_.reset();
    combat_.reset();
    people_.reset();
    dissection_.reset();
    guns_.reset();
    guestGun_.clear();
    guestCut_.clear();
    guestPeople_.clear();
    guestVoid_ = false;
    worldRevSeen_ = 0;
    resetDeath();
    guestHealth_ = -1.0f;
    // Prototype may have restarted (new world position): re-solve the takeover anchor so
    // Mercer's new position maps onto where the GTA ped is now.
    placement::reanchor();
    BR_LOG_INFO("mercer: link (re)connected - state reset");
}

void MercerController::onServerFrame(const ServerFrame& frame) {
    // Forward-only mode: only consume/telemetry while Mercer mode is enabled.
    if (!enabled_) return;

    remote_ = frame.mercer_state;
    haveRemote_ = true;
    lastServerFrameMs_ = nowMs();
    // Discrete events (attacks, ...) are acted on once, in tick().
    for (const GameEvent& e : frame.events) {
        if (pendingEvents_.size() < 64) pendingEvents_.push_back(e);
    }
    for (int i = 0; i < 16; ++i) protoCam_[i] = frame.proto_camera_xform[i];
    protoFov_ = frame.proto_camera_fov;
    guestVoid_ = frame.guest_void;
    guestFloorY_ = frame.guest_floor_y;
    worldRevSeen_ = frame.world_rev_seen;
    guestPeople_ = frame.people;
    guestPosed_ = frame.posed;
    guestCut_ = frame.cut;
    guestGun_ = frame.gun;
    guestGunsLying_ = frame.guns_lying;
    guestTurned_ = frame.turned;
    guestDisguise_ = frame.disguise;
    guestHealth_ = frame.health;
    guestPaused_ = frame.proto_paused;
    if (guestPaused_ != 0) guestRunningSinceMs_ = 0;
    else if (guestRunningSinceMs_ == 0) guestRunningSinceMs_ = nowMs();
    // His joints: a frame without them (one tick his pose could not be read) keeps the last ones for
    // a moment, so the body is not left to GTA's own walk for that frame.
    if (!frame.skeleton.empty() || frame.disguise == 0 || nowMs() - guestSkeletonMs_ > 300) {
        guestSkeleton_ = frame.skeleton;
        if (!frame.skeleton.empty()) guestSkeletonMs_ = nowMs();
    }

    // [gta] telemetry: what the host is actually consuming, and from where.
    static std::uint64_t lastTelemetryMs = 0;
    const std::uint64_t now = nowMs();
    if (now - lastTelemetryMs >= 1000) {
        lastTelemetryMs = now;
        BR_LOG_INFO("[gta] recv source=%s pos=(%.1f,%.1f,%.1f) vel=(%.2f,%.2f,%.2f) "
                    "heading=%.1f anim=%s flags=0x%02X",
                    remote_.source.c_str(), remote_.position.x, remote_.position.y,
                    remote_.position.z, remote_.velocity.x, remote_.velocity.y,
                    remote_.velocity.z, remote_.heading, remote_.anim_id.c_str(), remote_.flags);
    }
}

// gta_skelpose.txt: "0" = the disguise's body is not posed by his joints. Read every 2 s.
static bool skeletonPoseOn() {
    static bool on = true;
    static std::uint64_t readMs = 0;
    if (const std::uint64_t now = GetTickCount64(); now - readMs >= 2000) {
        readMs = now;
        bool wanted = true;
        if (FILE* f = std::fopen("gta_skelpose.txt", "r"); f != nullptr) {
            wanted = std::fgetc(f) != '0';
            std::fclose(f);
        }
        on = wanted;
    }
    return on;
}

// [perf]: what each part of a script tick costs (avg / max ms over 3 s), and the time between
// ticks - to find what costs GTA its frames (the human: "running while holding someone causes fps
// drop"). QueryPerformanceCounter; a few calls a tick.
namespace {
enum PerfPart { kPerfFollow, kPerfFeed, kPerfCamera, kPerfCombat, kPerfPeople, kPerfCut, kPerfGuns, kPerfBody, kPerfRest, kPerfTick, kPerfParts };
const char* const kPerfNames[kPerfParts] = {"follow", "world feed", "camera", "combat", "people (+ held pose)", "dissection", "guns", "his body pose", "the rest", "whole tick"};
double g_perfSum[kPerfParts] = {}, g_perfMax[kPerfParts] = {};
double perfNowMs() {
    static LARGE_INTEGER freq{};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}
struct PerfSpan {
    PerfPart part;
    double from = perfNowMs();
    explicit PerfSpan(PerfPart p) : part(p) {}
    ~PerfSpan() {
        const double d = perfNowMs() - from;
        g_perfSum[part] += d;
        if (d > g_perfMax[part]) g_perfMax[part] = d;
    }
};
// The time since `from` to `part`; `from` moves on to now.
void perfMark(PerfPart part, double& from) {
    const double t = perfNowMs(), d = t - from;
    g_perfSum[part] += d;
    if (d > g_perfMax[part]) g_perfMax[part] = d;
    from = t;
}
void perfSay(std::uint64_t nowMs, bool held, float speed) {
    static std::uint64_t saidMs = 0;
    static std::uint32_t ticks = 0;
    static double lastTickMs = 0.0, gapSum = 0.0, gapMax = 0.0;
    const double t = perfNowMs();
    if (lastTickMs > 0.0) {
        gapSum += t - lastTickMs;
        if (t - lastTickMs > gapMax) gapMax = t - lastTickMs;
    }
    lastTickMs = t;
    ++ticks;
    if (nowMs - saidMs < 3000) return;
    saidMs = nowMs;
    char line[640];
    int used = std::snprintf(line, sizeof(line), "[perf] %u ticks, %.1f ms apart (max %.1f), holding %s, %.1f m/s | avg / max ms:", ticks,
                             gapSum / ticks, gapMax, held ? "someone" : "no one", speed);
    for (int k = 0; k < kPerfParts && used < static_cast<int>(sizeof(line)) - 48; ++k) {
        used += std::snprintf(line + used, sizeof(line) - used, " %s %.2f / %.1f;", kPerfNames[k], g_perfSum[k] / ticks, g_perfMax[k]);
        g_perfSum[k] = g_perfMax[k] = 0.0;
    }
    BR_LOG_INFO("%s", line);
    ticks = 0;
    gapSum = gapMax = 0.0;
}
}  // namespace

void MercerController::tick() {
    PerfSpan wholeTick(kPerfTick);
    const std::uint64_t now = nowMs();
    // GTA's pause menu stops this script (seconds without a tick): the ServerFrames were not read meanwhile, so the
    // link watchdog below would drop the takeover on the first tick back (seen 12-02, "link silent for 2 s" after
    // each pause). A stall counts as fresh contact.
    if (lastTickMs_ != 0 && now - lastTickMs_ > 500 && haveRemote_) lastServerFrameMs_ = now;
    const float dt = lastTickMs_ != 0
                         ? clampf(static_cast<float>(now - lastTickMs_) * 0.001f, 0.0f, 0.1f)
                         : 0.016f;
    lastTickMs_ = now;

    const bool connected = client_.connected();
    if (connected && !wasConnected_) onReconnect();
    wasConnected_ = connected;

    // Watchdog: if Prototype closes, crashes or its bridge thread stalls, don't leave the hidden,
    // frozen ped following stale state with GTA's controls disabled. Dropping the remote state
    // releases the takeover below; it resumes with the next ServerFrame.
    constexpr std::uint64_t kLinkSilentMs = 2000;  // the server pumps at ~60 Hz
    if (haveRemote_ && (!connected || now - lastServerFrameMs_ > kLinkSilentMs)) {
        haveRemote_ = false;
        guestVoid_ = false;
        pendingEvents_.clear();
        guestPeople_.clear();
        guestDisguise_ = 0;
        BR_LOG_WARN("mercer: link %s - takeover released until Prototype is back",
                    connected ? "silent for 2 s" : "lost");
    }

    // Auto-enable forward-only passthrough once Story Mode gameplay is detected
    // (the human no longer has to press F7). Still forward-only, not takeover;
    // F7 remains a manual toggle.
    if (!enabled_ && !autoEnabled_) {
        const Ped autoPed = PLAYER::PLAYER_PED_ID();
        const bool inGame = autoPed != 0 && ENTITY::DOES_ENTITY_EXIST(autoPed) != 0 &&
                            PLAYER::IS_PLAYER_PLAYING(PLAYER::PLAYER_ID()) != 0;
        if (inGame) {
            if (gameplaySinceMs_ == 0) {
                gameplaySinceMs_ = now;
            } else if (now - gameplaySinceMs_ >= 3000) {
                autoEnabled_ = true;
                BR_LOG_INFO("mercer: auto-enable (forward-only) - story mode detected");
                enter();
            }
        } else {
            gameplaySinceMs_ = 0;
        }
    }

    // Starting GTA starts the rest: no guest once story mode runs = start Prototype and the bridge.
    launcher_.tick(autoEnabled_, connected, now);

    if (!enabled_) {
        // Not our mode: drop anything queued and let GTA's controls run.
        pendingEvents_.clear();
        effects_.update(dt);
        if (menuOpen_) menuRequest_ = true;   // not left paused
        menuTick(now);
        return;
    }
    menuTick(now);
    if (exitAfterMenuMs_ != 0 && now >= exitAfterMenuMs_) {
        exit();
        return;
    }
    if (deathTick(now)) {
        // Dead in Los Santos: GTA's own wasted screen and respawn run; nothing of the takeover meanwhile.
        pendingEvents_.clear();
        effects_.update(dt);
        return;
    }

    // Forward-only mode: GTA keeps full control of the ped. We do not suppress
    // controls, re-position, or drive the ped; the remote state received in
    // onServerFrame() is used for telemetry only. Discrete events are dropped
    // until full takeover (GTA->Prototype input injection) is implemented.
    //
    // Keep GTA's native idle/cinematic camera from hijacking the view while
    // passthrough is active (GTA starts one after ~30s without input).
    CAM::_0xF4F2C0D4EE209E20();  // INVALIDATE_IDLE_CAM

    // Takeover: Mercer's real position drives the (hidden) GTA ped. GTA's own movement and
    // action controls are disabled so the ped doesn't act on them; input_capture reads them
    // through the DISABLED_ accessors and still forwards them. Only with real Prototype data.
    const Ped takeoverPed = PLAYER::PLAYER_PED_ID();
    const bool inVehicle = takeoverPed != 0 && PED::IS_PED_IN_ANY_VEHICLE(takeoverPed, FALSE) != 0;
    if (takeoverWanted() && haveRemote_ && remote_.source == source::kPrototype && !inVehicle) {
        placement::setAnchored(true);
        disableOwnedControls();
        const bool wasFollowing = movement_.following();
        labGoto(takeoverPed);
        labSpawn(takeoverPed);
        // Los Santos as colliders in the guest's void world replaces the teleport-back wall check.
        const int feedMode = worldFeedMode();
        const bool feed = feedMode != 0 && guestVoid_;
        float feedGround = 0.0f;
        {
            PerfSpan span(kPerfFollow);
            const bool haveFeedGround =
                feed && worldFeed_.groundAt(remote_.position, feedGround) == WorldFeed::Ground::Measured;
            movement_.follow(PLAYER::PLAYER_PED_ID(), remote_, now, dt, wallsWanted() && !feed, feed,
                             guestFloorY_, haveFeedGround, feedGround);
        }
        {
            PerfSpan span(kPerfFeed);
            worldFeed_.ignoreVehicle(combat_.heldOrThrown());
            worldFeed_.ignoreVehicles(people_.cars());
            {
                std::vector<int> ignored = people_.props();
                const std::vector<int> gunModels = guns_.objects();
                ignored.insert(ignored.end(), gunModels.begin(), gunModels.end());
                worldFeed_.ignoreObjects(ignored);
            }
            worldFeed_.update(feed && movement_.following(), remote_, guestFloorY_,
                              movement_.pedHeight(), now);
            if (feedMode == 2) worldFeed_.draw(remote_);
        }
        if (!wasFollowing && movement_.following()) notify("Mercer takeover ~g~ON");
        // The camera goes the other way too: GTA follows Prototype's own camera, so nothing
        // is written into Prototype's engine camera (that override pulled Mercer back).
        hostFollowsCamera_ = movement_.following() && protoCameraWanted();
        camera_.setMode(hostFollowsCamera_ ? CameraController::Mode::Follow
                                           : CameraController::Mode::Native);
    } else {
        stopTakeover();
        worldFeed_.update(false, remote_, guestFloorY_, movement_.pedHeight(), now);
    }
    {
        PerfSpan span(kPerfCamera);
        camera_.update(PLAYER::PLAYER_PED_ID(), protoCam_, protoFov_, dt);
    }
    perfSay(now, people_.heldPed() != 0, std::sqrt(remote_.velocity.x * remote_.velocity.x + remote_.velocity.z * remote_.velocity.z));

    // Feature 2: Mercer's attacks act on GTA's world. Michael (hidden) stands where Mercer is and
    // faces his way, so the combat resolver's reach/cone around the ped is Mercer's.
    double perfFrom = perfNowMs();
    combat_.update(now);
    if (movement_.following()) {
        combat_.guardHealth(PLAYER::PLAYER_PED_ID(), now);
    } else {
        combat_.releaseHealth(PLAYER::PLAYER_PED_ID());
        combat_.gripTick(0, now);  // nothing stays in his grip without him
    }
    // The people near him go to Prototype as stand-ins, and what Prototype does to those is
    // done to them here - before this side's own hits, which leave mirrored people alone.
    perfMark(kPerfCombat, perfFrom);
    people_.setPosed(&guestPosed_, [this](int ped, const std::vector<std::int32_t>& joints, std::uint64_t at) {
        return skeletonPoseOn() && skeletonLab_.poseFromGuest(ped, joints, at, true);
    });
    people_.setTurned(&guestTurned_);
    people_.ignorePeds(dissection_.clones());
    people_.ignoreObjectsOwn(guns_.objects());
    people_.update(PLAYER::PLAYER_PED_ID(), movement_.following(), guestPeople_, &effects_, now);
    perfMark(kPerfPeople, perfFrom);
    // The people Prototype cut in two: GTA's person drawn as two halves, posed by Prototype's pieces.
    dissection_.setKeptBody(people_.keptBody());
    if (haveRemote_) dissection_.tick(guestCut_, skeletonLab_, now, guestFloorY_);
    perfMark(kPerfCut, perfFrom);
    // GTA's guns, Prototype's fire: dropped guns for the guest, GTA's model in his hands, GTA's shots.
    if (haveRemote_ && movement_.following()) guns_.tick(PLAYER::PLAYER_PED_ID(), guestGun_, guestGunsLying_, now);
    perfMark(kPerfGuns, perfFrom);
    skeletonLab_.tick(people_.heldPed(), now);   // gta_skel.txt; nothing without it
    // His joints from the guest (while he wears a disguise): where they come out in Los Santos,
    // said now and then until the host poses a ped by them.
    if (static std::uint64_t saidMs = 0; haveRemote_ && guestSkeleton_.size() == static_cast<std::size_t>(skeleton::kJointCount * skeleton::kNumbersPerJoint) &&
                                         now - saidMs >= 3000) {
        saidMs = now;
        const auto joint = [&](int which, float out[3]) {
            const float proto[3] = {guestSkeleton_[which * 9] * 0.01f, guestSkeleton_[which * 9 + 1] * 0.01f, guestSkeleton_[which * 9 + 2] * 0.01f};
            return placement::protoToGta(proto, out);
        };
        float hips[3], head[3], handA[3], footA[3];
        if (joint(skeleton::kHips, hips) && joint(skeleton::kHead, head) && joint(skeleton::kHandA, handA) && joint(skeleton::kFootA, footA)) {
            const Vector3 self = ENTITY::GET_ENTITY_COORDS(PLAYER::PLAYER_PED_ID(), FALSE);
            BR_LOG_INFO("[skel] his joints from the guest, in Los Santos: hips (%.2f, %.2f, %.2f) head (%.2f, %.2f, %.2f) hand A (%.2f, %.2f, %.2f) "
                        "foot A (%.2f, %.2f, %.2f); his ped here is at (%.2f, %.2f, %.2f)",
                        hips[0], hips[1], hips[2], head[0], head[1], head[2], handA[0], handA[1], handA[2], footA[0], footA[1], footA[2], self.x,
                        self.y, self.z);
        }
    }
    people_.disguiseTick(PLAYER::PLAYER_PED_ID(), haveRemote_ ? guestDisguise_ : 0,
                         std::sqrt(remote_.velocity.x * remote_.velocity.x + remote_.velocity.z * remote_.velocity.z),
                         remote_.velocity.y, now);
    // A review, 11-29: GTA's police are only Mercer's while he is there (the mode is on by itself without a
    // Prototype): without him nothing is forced on them, and what was is undone once.
    if (guestLive() && movement_.following()) policeSearch(now);
    else policeReset("Mercer is not in Los Santos");
    perfMark(kPerfRest, perfFrom);
    // His own pose on the person drawn for him (gta_skelpose.txt = 0: GTA's own clips only).
    if (const int body = people_.bodyPed(); body != 0 && skeletonPoseOn()) {
        // Every tick the body is drawn without his pose is a frame of GTA's own walk: counted.
        static std::uint32_t ticks = 0, missed = 0;
        static std::uint64_t saidMs = 0;
        ++ticks;
        // His joints from the same Prototype frame as the camera GTA shows him from (the frame
        // export carries them): the joints of the ServerFrame are a frame or two ahead of that
        // camera, which put the body off by his speed times that against the camera (the human:
        // "moving weird" when he runs fast). The ServerFrame's are the fallback.
        static std::vector<std::int32_t> fromFrame;
        static int source = -1;
        // And from the very frame the camera was set from this tick (not a second read of the
        // newest frame: that can be the next one, a frame ahead of the camera).
        const CameraFrame& shown = cameraFrame();
        const bool inFrame = shown.setMs + 50 >= GetTickCount64() &&
                             shown.skeleton.size() == static_cast<std::size_t>(skeleton::kJointCount * skeleton::kNumbersPerJoint);
        // gta_skeldelay.txt = N (0 - 3): the body N ticks behind the camera's frame, to match a camera
        // GTA shows late (the [camera] line says by how many ticks).
        static std::vector<std::int32_t> history[4];
        static int delay = 0;
        static std::uint64_t delayReadMs = 0;
        if (now - delayReadMs >= 2000) {
            delayReadMs = now;
            delay = 0;
            if (FILE* d = std::fopen("gta_skeldelay.txt", "r"); d != nullptr) {
                const int c = std::fgetc(d);
                if (c >= '0' && c <= '3') delay = c - '0';
                std::fclose(d);
            }
        }
        if (inFrame) {
            for (int k = 3; k > 0; --k) history[k] = history[k - 1];
            history[0] = shown.skeleton;
            fromFrame = history[delay].empty() ? shown.skeleton : history[delay];
        }
        // For the log: from frame to frame, how far his hips move against the camera of the frame
        // (a body pulled back and forth shows as a large mean change of where it is from the camera).
        if (inFrame) {
            static std::int64_t lastPublished = -1;
            static double lastRel[3] = {}, relSteps = 0.0, hipsSteps = 0.0;
            static double lastHips[3] = {};
            static std::uint32_t frames = 0, ticksSeen = 0;
            static std::uint64_t relSaidMs = 0;
            ++ticksSeen;
            if (shown.published != lastPublished) {
                const double hips[3] = {shown.skeleton[0] * 0.01, shown.skeleton[1] * 0.01, shown.skeleton[2] * 0.01};
                const double rel[3] = {hips[0] - shown.cam[0], hips[1] - shown.cam[1], hips[2] - shown.cam[2]};
                if (lastPublished >= 0) {
                    double dr = 0.0, dh = 0.0;
                    for (int k = 0; k < 3; ++k) {
                        dr += (rel[k] - lastRel[k]) * (rel[k] - lastRel[k]);
                        dh += (hips[k] - lastHips[k]) * (hips[k] - lastHips[k]);
                    }
                    relSteps += std::sqrt(dr);
                    hipsSteps += std::sqrt(dh);
                    ++frames;
                }
                for (int k = 0; k < 3; ++k) {
                    lastRel[k] = rel[k];
                    lastHips[k] = hips[k];
                }
                lastPublished = shown.published;
            }
            if (frames > 0 && now - relSaidMs >= 3000) {
                BR_LOG_INFO("[skel] frames: %u new in %u ticks; his hips moved %.3f m a frame, against the frame's camera %.3f m", frames, ticksSeen,
                            hipsSteps / frames, relSteps / frames);
                relSaidMs = now;
                frames = ticksSeen = 0;
                relSteps = hipsSteps = 0.0;
            }
        }
        if ((inFrame ? 1 : 0) != source) {
            source = inFrame ? 1 : 0;
            BR_LOG_INFO("[skel] his joints for the body come from %s", inFrame ? "the frame GTA's camera comes from" : "the ServerFrame");
        }
        if (!haveRemote_ || !skeletonLab_.poseFromGuest(body, inFrame ? fromFrame : guestSkeleton_, now)) ++missed;
        if (now - saidMs >= 5000) {
            if (missed > 0) BR_LOG_INFO("[skel] the body went without his pose in %u of %u ticks", missed, ticks);
            saidMs = now;
            ticks = missed = 0;
        }
    }
    perfMark(kPerfBody, perfFrom);
    if (movement_.following()) {
        combat_.presence(PLAYER::PLAYER_PED_ID(), remote_.velocity, &effects_, now);
        combat_.gripTick(PLAYER::PLAYER_PED_ID(), now);
        for (const GameEvent& e : pendingEvents_) {
            combat_.handle(e, PLAYER::PLAYER_PED_ID(), &effects_, now);
            if (e.type == "MELEE") {
                BR_LOG_INFO("[combat] MELEE %s applied %u ms after the press", e.attack.c_str(),
                            static_cast<std::uint32_t>(GetTickCount64()) - e.target);
            }
        }
    }
    pendingEvents_.clear();
    effects_.update(dt);
    perfMark(kPerfRest, perfFrom);
}

// GTA's police and his disguise. GTA's wanted level runs beside Prototype's alert, and GTA's officers saw through
// every disguise (the human, 11-29: "when they walk up on me they will act like they found me ... we need them to act
// like they are still searching like prototype"). Three ways to blind GTA's own spotting failed (11-29, logged):
// SET_POLICE_IGNORE_PLAYER; FORCE_START_HIDDEN_EVASION (grey for ~10 s, then solid again); seeing / hearing range 0
// on every officer within 250 m (stars still solid). So while he is disguised and recognised by no Prototype soldier,
// GTA's wanted level is held back and the search is run here: the stars stay on the HUD (GTA's fake wanted level),
// the officers on foot near him search where he was last seen, and when the search time runs out he has got away.
// Recognised (a soldier stand-in turns hostile, Prototype's own rule) or himself again during the search: GTA's
// wanted level comes back as it was, and its police are on him. While disguised GTA reports no new crimes (max
// wanted 0): whether he is noticed is Prototype's to say.
bool MercerController::deathTick(std::uint64_t now) {
    const Player player = PLAYER::PLAYER_ID();
    const Ped self = PLAYER::PLAYER_PED_ID();
    if (!dying_) {
        const float taken = combat_.damageTaken();
        // After a respawn the guest still reports the old 1% until it has healed him (it reads his health every 500 ms):
        // not counted until a full-ish bar comes back, or he died again at once.
        if (healPending_ && (guestHealth_ > 0.5f || now - healPendingMs_ >= kHealWaitMs)) healPending_ = false;
        const bool low = !healPending_ && movement_.following() && guestHealth_ >= 0.0f && guestHealth_ <= kDownShare;
        atFloorTaken_ = low ? atFloorTaken_ + (taken - lastTaken_) : 0.0f;
        lastTaken_ = taken;
        // GTA may also have killed the ped itself (more than the guard holds in one blow).
        const bool killedByGta = movement_.following() && self != 0 && ENTITY::IS_ENTITY_DEAD(self);
        if (atFloorTaken_ < kDownTaken && !killedByGta) return false;
        dying_ = true;
        sawDead_ = false;
        dyingSinceMs_ = now;
        atFloorTaken_ = 0.0f;
        BR_LOG_INFO("[death] %s: GTA kills its ped - its wasted screen and respawn",
                    killedByGta ? "GTA's ped died" : "Mercer is at the bottom of his health and Los Santos keeps hurting him");
        // Nothing is held, worn or searched for through his death.
        people_.reset();
        dissection_.reset();
        guns_.reset();
        // A review, 11-29: a car over his head is let go too (tick() returns before its gripTick while he is dead).
        combat_.gripTick(0, now);
        // GTA's respawn clears its wanted level; nothing held back comes back.
        policeReset("he died");
        stopTakeover();
        combat_.releaseHealth(self);
        if (self != 0 && ENTITY::DOES_ENTITY_EXIST(self) && !ENTITY::IS_ENTITY_DEAD(self)) ENTITY::SET_ENTITY_HEALTH(self, 0);
        return true;
    }
    if (self == 0 || ENTITY::IS_ENTITY_DEAD(self) || PLAYER::IS_PLAYER_DEAD(player)) {
        sawDead_ = true;
    } else if (!sawDead_ && now - dyingSinceMs_ > 2000) {
        static std::uint64_t retryMs = 0;
        if (now - retryMs >= 2000) {
            retryMs = now;
            BR_LOG_WARN("[death] the ped is not dead yet: health to 0 again");
            ENTITY::SET_ENTITY_HEALTH(self, 0);
        }
    }
    // Back once GTA's respawn is over: the screen faded in and the player given control again, a moment after. At
    // the fade-in GTA's ped is still walking out of the hospital's doors, and he was taken over there - inside the
    // building, falling back into it (seen 11-29: "mercer gets stuck in the hospital building after respawn").
    const bool alive = sawDead_ && self != 0 && !ENTITY::IS_ENTITY_DEAD(self) && PLAYER::IS_PLAYER_PLAYING(player) &&
                       CAM::IS_SCREEN_FADED_IN() && PLAYER::IS_PLAYER_CONTROL_ON(player);
    if (!alive) controlBackMs_ = 0;
    else if (controlBackMs_ == 0) controlBackMs_ = now;
    const bool back = alive && now - controlBackMs_ >= kRespawnSettleMs;
    if (!back) {
        // GTA's ped never died (made invincible by something else): he lives on, healed, where he is.
        if (!sawDead_ && now - dyingSinceMs_ >= kNoDeathGiveUpMs) {
            BR_LOG_WARN("[death] GTA's ped would not die in %.0f s: he carries on where he is, healed",
                        static_cast<double>(kNoDeathGiveUpMs) / 1000.0);
            dying_ = false;
            healPending_ = true;
            healPendingMs_ = now;
            ++healSeq_;
            movement_.reset();
            placement::reanchor();
            return false;
        }
        return true;   // dead, or GTA's respawn (or a mission-failed screen) still has him: wait for it
    }
    dying_ = false;
    controlBackMs_ = 0;
    healPending_ = true;
    healPendingMs_ = now;
    ++healSeq_;   // the guest: his full bar again
    // Outdoors, on the pavement nearest the respawn (GET_SAFE_COORD_FOR_PED flags 1 pavement + 16 not in an
    // interior; then not in an interior alone), so he does not start inside the hospital.
    {
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(self, FALSE);
        Vector3 safe{};
        const bool found = PATHFIND::GET_SAFE_COORD_FOR_PED(p.x, p.y, p.z, TRUE, &safe, 1 | 16) ||
                           PATHFIND::GET_SAFE_COORD_FOR_PED(p.x, p.y, p.z, TRUE, &safe, 16);
        const float dx = safe.x - p.x, dy = safe.y - p.y;
        if (found && dx * dx + dy * dy < 80.0f * 80.0f) {
            // The ped's root stands about 1 m over its feet; the safe coord is the ground itself.
            ENTITY::SET_ENTITY_COORDS(self, safe.x, safe.y, safe.z + 1.0f, FALSE, FALSE, FALSE, FALSE);
            BR_LOG_INFO("[death] the respawn at (%.1f, %.1f, %.1f) moved %.1f m to the pavement outside (%.1f, %.1f, %.1f)", p.x, p.y, p.z,
                        std::sqrt(dx * dx + dy * dy), safe.x, safe.y, safe.z);
        } else {
            BR_LOG_INFO("[death] no pavement found near the respawn at (%.1f, %.1f, %.1f): he starts there", p.x, p.y, p.z);
        }
    }
    movement_.reset();
    placement::reanchor();   // he carries on from where GTA put its ped
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(self, FALSE);
    BR_LOG_INFO("[death] he respawned at (%.1f, %.1f, %.1f) after %.1f s: Mercer's health to the full bar, the takeover again",
                at.x, at.y, at.z, static_cast<double>(now - dyingSinceMs_) / 1000.0);
    return false;
}

void MercerController::menuTick(std::uint64_t now) {
    // GTA's own pause menu (the human, 11-30: "pressing the gta pauses prototype aswell and if I unpause fast it makes
    // me have to unpause again to see mercer ... i dont want mercer to be visible on the pause screen though so maybe
    // just have it synced"): the pad's Start no longer reaches Prototype (the guest takes it out), Prototype's
    // simulation is paused with GTA's menu instead (ClientFrame.gta_paused, no menu of its own), and the compositor
    // draws nothing of him meanwhile. Not for the F5 menu, which pauses GTA without its pause menu.
    {
        const bool gtaPaused = enabled_ && !menuOpen_ && UI::IS_PAUSE_MENU_ACTIVE() != FALSE;
        if (gtaPaused != gtaPaused_) {
            gtaPaused_ = gtaPaused;
            BR_LOG_INFO("[menu] GTA's pause menu %s: Prototype %s", gtaPaused ? "is up" : "closed",
                        gtaPaused ? "paused with it and hidden" : "goes on");
        }
        scenelight::setHideGuest(gtaPaused_);
    }
    bool pulse = false;
    if (menuRequest_) {
        menuRequest_ = false;
        if (!menuOpen_ && (!enabled_ || !guestLive())) {
            BR_LOG_INFO("[menu] F5: no Prototype to open the menu of");
        } else {
            menuOpen_ = !menuOpen_;
            pulse = true;
            // Set here, not at the change below: the "running again" check further down ran first in this same
            // tick against the time of the last open, so every F5 after the first one closed the menu again
            // before its Start went out (seen 11-30: "[menu] Prototype is running again" at each F5, nothing else).
            if (menuOpen_) {
                menuOpenedMs_ = now;
                menuSawPaused_ = false;
            }
        }
    }
    if (menuOpen_ && !guestLive()) {
        menuOpen_ = false;   // Prototype is gone: GTA goes on
        BR_LOG_WARN("[menu] Prototype went away with its menu open: GTA goes on");
    }
    if (menuOpen_) {
        // GTA keeps none of the controls (the pad's Start would open GTA's own pause menu). The pad itself reaches
        // Prototype directly; the stick and jump GTA forwards keep working through the DISABLED_ accessors.
        CONTROLS::DISABLE_ALL_CONTROL_ACTIONS(0);
        CONTROLS::DISABLE_ALL_CONTROL_ACTIONS(1);
        CONTROLS::DISABLE_ALL_CONTROL_ACTIONS(2);
        // Start on the pad (not the keyboard) went to Prototype as well and closes its menu: GTA goes on, nothing
        // pressed for it.
        if (now - menuOpenedMs_ > 400 && CONTROLS::IS_DISABLED_CONTROL_JUST_PRESSED(2, 199) && !CONTROLS::_GET_LAST_INPUT_METHOD(2)) {   // true = keyboard and mouse
            menuOpen_ = false;
            BR_LOG_INFO("[menu] Start on the pad closed Prototype's menu: GTA goes on");
        }
        // Prototype runs again by itself (Resume picked in its menu, or backed out of it): its own pause flag was set
        // after this F5 and has been clear for a while since. GTA goes on, nothing pressed (it would open the menu
        // again). A flag never seen set (a build where it does not follow the menu) leaves the menu to F5.
        if (guestPaused_ == 1) menuSawPaused_ = true;
        if (menuOpen_ && menuSawPaused_ && guestRunningSinceMs_ != 0 && now - guestRunningSinceMs_ >= 600) {
            menuOpen_ = false;
            BR_LOG_INFO("[menu] Prototype is running again (its menu closed in Prototype): GTA goes on");
        }
    }
    static bool paused = false;
    if (menuOpen_ != paused) {
        paused = menuOpen_;
        if (pulse) ++menuSeq_;
        GAMEPLAY::SET_GAME_PAUSED(menuOpen_ ? TRUE : FALSE);
        BR_LOG_INFO("[menu] Prototype's pause menu %s: GTA %s", menuOpen_ ? "opened (F5)" : "closed", menuOpen_ ? "paused" : "goes on");
        notify(menuOpen_ ? "Prototype menu ~g~open~s~ (F5 to close)" : "Prototype menu ~r~closed");
    }
}

void MercerController::policeSearch(std::uint64_t now) {
    const Player player = PLAYER::PLAYER_ID();
    // Transforming in an officer's sight does not fool them (the human, 11-29: "if I transform in their sight it
    // shouldnt work", as in Prototype): with a wanted level, an officer within kSightReach with a clear line to him
    // at the change keeps GTA's police on him until no officer has had him in sight for kLoseSightMs.
    const std::int32_t disguise = haveRemote_ ? guestDisguise_ : 0;
    if (disguise != lastDisguise_) {
        lastDisguise_ = disguise;
        if (disguise != 0 && PLAYER::GET_PLAYER_WANTED_LEVEL(player) > 0 && copSeesHim()) {
            seenTransforming_ = true;
            sightMs_ = now;
            BR_LOG_INFO("[disguise] he changed in an officer's sight: the disguise does not fool GTA's police until they lose him");
        }
    }
    if (seenTransforming_) {
        static std::uint64_t lookedMs = 0;
        if (disguise == 0) {
            seenTransforming_ = false;
        } else if (now - lookedMs >= 300) {
            lookedMs = now;
            if (copSeesHim()) sightMs_ = now;
            else if (now - sightMs_ >= kLoseSightMs) {
                seenTransforming_ = false;
                BR_LOG_INFO("[disguise] no officer has seen him for %.0f s: they have lost him, the disguise holds",
                            static_cast<double>(kLoseSightMs) / 1000.0);
            }
        }
    }
    const bool blind = disguise != 0 && !people_.anyHostile() && !seenTransforming_;
    policeActive_ = true;
    const auto release = [this](const char* why) { searchRelease(why); };
    if (blind != policeBlind_) {
        policeBlind_ = blind;
        const int wanted = PLAYER::GET_PLAYER_WANTED_LEVEL(player);
        if (blind) {
            // A review, 11-29: GTA's own max (a mission may have lowered it) comes back afterwards, not a 5.
            if (maxWantedSaved_ < 0) maxWantedSaved_ = PLAYER::GET_MAX_WANTED_LEVEL();
            PLAYER::SET_MAX_WANTED_LEVEL(0);
            if (wanted > 0) {
                searchWanted_ = wanted;
                // Where GTA's police last knew him (they lose him there), not where he is now (the human, 11-29:
                // "they dont search my last spot if they see me").
                Vector3 at = PLAYER::GET_PLAYER_WANTED_CENTRE_POSITION(player);
                if (at.x == 0.0f && at.y == 0.0f) at = ENTITY::GET_ENTITY_COORDS(PLAYER::PLAYER_PED_ID(), FALSE);
                searchAt_[0] = at.x;
                searchAt_[1] = at.y;
                searchAt_[2] = at.z;
                searchUntilMs_ = now + kSearchBaseMs + kSearchPerStarMs * static_cast<std::uint64_t>(wanted);
                // The officers near him now are taken before the wanted level goes, so GTA has not let them go yet.
                searchTakeCops(now);
                PLAYER::SET_PLAYER_WANTED_LEVEL(player, 0, FALSE);
                PLAYER::SET_PLAYER_WANTED_LEVEL_NOW(player, FALSE);
                GAMEPLAY::SET_FAKE_WANTED_LEVEL(wanted);
            }
            BR_LOG_INFO("[disguise] disguised, recognised by no soldier: GTA's police lose him - %s",
                        wanted > 0 ? "they search where he was last seen" : "no wanted level, nothing to search");
        } else {
            if (maxWantedSaved_ >= 0) PLAYER::SET_MAX_WANTED_LEVEL(maxWantedSaved_);
            maxWantedSaved_ = -1;
            if (searchWanted_ > 0) {
                const int back = searchWanted_;
                PLAYER::SET_PLAYER_WANTED_LEVEL(player, back, FALSE);
                PLAYER::SET_PLAYER_WANTED_LEVEL_NOW(player, FALSE);
                release(disguise == 0 ? "he is himself again" : "a soldier recognised him");
                BR_LOG_INFO("[disguise] GTA's wanted level %d is back: its police are on him", back);
            } else {
                BR_LOG_INFO("[disguise] GTA's police see him again");
            }
        }
    }
    if (!blind) policeEngage(now);
    else policeDisengage();
    PLAYER::SET_POLICE_IGNORE_PLAYER(player, blind ? TRUE : FALSE);   // nothing else sets it
    if (!blind || searchWanted_ == 0) return;
    if (now >= searchUntilMs_) {
        release("he got away");
        return;
    }
    // The stars flash while they search (GTA's own search greys them; a fake level cannot, so it blinks).
    GAMEPLAY::SET_FAKE_WANTED_LEVEL(((now / kSearchFlashMs) & 1u) == 0 ? searchWanted_ : 0);
    if (now - searchCopsMs_ < 500) return;
    searchTakeCops(now);
    static std::uint64_t saidMs = 0;
    if (now - saidMs >= 5000) {
        saidMs = now;
        int onFoot = 0, leaving = 0, flying = 0, driving = 0;
        for (const SearchCop& cop : searchCops_) {
            if (cop.stage == SearchCop::kOnFoot) ++onFoot;
            else if (cop.stage == SearchCop::kLeaving) ++leaving;
            else if (cop.stage == SearchCop::kDriving) ++driving;
            else ++flying;
        }
        BR_LOG_INFO("[disguise] GTA's police search (%d star(s) held back): %zu officer(s) - %d on foot searching, %d on their "
                    "way by car, %d getting out of their cars, %d in helicopters over the place; %.0f s left",
                    searchWanted_, searchCops_.size(), onFoot, driving, leaving, flying,
                    static_cast<double>(searchUntilMs_ - now) / 1000.0);
    }
}

// Officers given the search are kept (mission entities, with their cars): with the wanted level held back GTA
// sent the ones in cars home and they despawned (the human, 11-29: "a lot of cops despawn ... they arent really
// searching the area"). Let go: no longer ours, GTA's own police AI has them again.
void MercerController::searchRelease(const char* why) {
    for (SearchCop& cop : searchCops_) {
        if (cop.vehicle != 0 && ENTITY::DOES_ENTITY_EXIST(cop.vehicle)) {
            Entity v = cop.vehicle;
            ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&v);
        }
        if (!ENTITY::DOES_ENTITY_EXIST(cop.ped)) continue;
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(cop.ped, FALSE);
        PED::SET_PED_KEEP_TASK(cop.ped, FALSE);   // a review, 11-29: set with every search order
        if (cop.gunner) {   // its gun back
            PED::SET_PED_CAN_SWITCH_WEAPON(cop.ped, TRUE);
            WEAPON::SET_CURRENT_PED_WEAPON(cop.ped, WEAPON::GET_BEST_PED_WEAPON(cop.ped, FALSE), TRUE);
        }
        // The one that recognised him keeps the fight the people mirror has just given it.
        if (!ENTITY::IS_ENTITY_DEAD(cop.ped) && !people_.isHostile(cop.ped)) AI::CLEAR_PED_TASKS(cop.ped);
        Entity e = cop.ped;
        ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(&e);
    }
    BR_LOG_INFO("[disguise] the search ends: %s (%zu officer(s) let go)", why, searchCops_.size());
    searchCops_.clear();
    searchWanted_ = 0;
    GAMEPLAY::SET_FAKE_WANTED_LEVEL(0);
}

void MercerController::policeReset(const char* why) {
    if (!policeActive_) return;
    policeActive_ = false;
    if (!searchCops_.empty() || searchWanted_ != 0) searchRelease(why);
    policeDisengage();
    if (maxWantedSaved_ >= 0) PLAYER::SET_MAX_WANTED_LEVEL(maxWantedSaved_);
    maxWantedSaved_ = -1;
    PLAYER::SET_POLICE_IGNORE_PLAYER(PLAYER::PLAYER_ID(), FALSE);
    GAMEPLAY::SET_FAKE_WANTED_LEVEL(0);
    policeBlind_ = false;
    seenTransforming_ = false;
    searchWanted_ = 0;
    BR_LOG_INFO("[police] GTA's police are its own again: %s", why);
}

// While GTA's police want him and know him (no disguise, or one they saw him put on), the officers near him fight
// him: GTA's own police AI only tries to arrest at low stars, and an unarmed player is arrested, not shot - so they
// barely attacked until he did (the human, 11-29: "they dont attack much until I attack"). Prototype's soldiers fire
// on sight once they are after him.
void MercerController::policeEngage(std::uint64_t now) {
    static std::uint64_t lastMs = 0;
    if (now - lastMs < 500) return;
    lastMs = now;
    const Player player = PLAYER::PLAYER_ID();
    const int wanted = PLAYER::GET_PLAYER_WANTED_LEVEL(player);
    if (wanted == 0) {
        policeDisengage();
        return;
    }
    // One star is GTA's arrest: they shoot Mercer (the human, 11-29: "id rather they just shoot for mercer mode").
    if (wanted == 1) {
        PLAYER::SET_PLAYER_WANTED_LEVEL(player, 2, FALSE);
        PLAYER::SET_PLAYER_WANTED_LEVEL_NOW(player, FALSE);
        BR_LOG_INFO("[police] one star is an arrest: two, so they shoot");
    }
    const Ped self = PLAYER::PLAYER_PED_ID();
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(self, FALSE);
    static int found[1024];
    const int count = worldGetAllPeds(found, 1024);
    int told = 0, madeShoot = 0;
    static const Hash combatTask = GAMEPLAY::GET_HASH_KEY(const_cast<char*>("SCRIPT_TASK_COMBAT"));
    const int body = people_.bodyPed();
    const int bodyType = body != 0 ? PED::GET_PED_TYPE(body) : -1;
    const bool copBody = bodyType == 6 || bodyType == 27 || bodyType == 29;
    struct Shown {
        int ped;
        float distance;
        bool inCombat, shooting, sees;
        int combatStatus;
    };
    std::vector<Shown> shown;
    // A review, 11-29: the officers told to fight that are gone or dead are dropped each pass (their handles are
    // GTA's to reuse), and no more than kMaxEngaged are kept.
    for (auto it = engaged_.begin(); it != engaged_.end();) {
        if (ENTITY::DOES_ENTITY_EXIST(*it) && !ENTITY::IS_ENTITY_DEAD(*it)) {
            ++it;
            continue;
        }
        engageTold_.erase(*it);
        holdSince_.erase(*it);
        shootUntil_.erase(*it);
        it = engaged_.erase(it);
    }
    for (int i = 0; i < count; ++i) {
        const int ped = found[i];
        if (ped == self || ped == people_.keptBody() || PED::IS_PED_A_PLAYER(ped) || ENTITY::IS_ENTITY_DEAD(ped)) continue;
        const int type = PED::GET_PED_TYPE(ped);
        if (type != 6 && type != 27 && type != 29) continue;
        if (people_.isHeldOrFlung(ped)) continue;
        // A review, 11-29: a story mission's officers (mission entities) are the mission's, not told anything here.
        if (ENTITY::IS_ENTITY_A_MISSION_ENTITY(ped)) continue;
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        const float dx = p.x - at.x, dy = p.y - at.y, dz = p.z - at.z;
        if (dx * dx + dy * dy + dz * dz > kEngageReach * kEngageReach) continue;
        const bool tracked = std::find(engaged_.begin(), engaged_.end(), ped) != engaged_.end();
        if (!tracked && engaged_.size() >= kMaxEngaged) continue;   // nothing done to an officer that could not be undone
        // GTA's officers hold fire while a fellow officer is in the line of fire, and the body of a cop disguise
        // stands where his ped is (its ped type stays police whatever is done to it): disguised as a cop and standing
        // still he was barely shot (the human, 11-29: "they are reluctant to shoot me ... there's a clear
        // difference"). Every officer near him while GTA wants him may fire past a friendly; lifted in policeDisengage.
        PED::SET_CAN_ATTACK_FRIENDLY(ped, TRUE, FALSE);
        if (!tracked) engaged_.push_back(ped);
        const bool inCombat = PED::IS_PED_IN_COMBAT(ped, self) != 0;
        const bool shooting = PED::IS_PED_SHOOTING(ped) != 0;
        const bool sees = ENTITY::HAS_ENTITY_CLEAR_LOS_TO_ENTITY(ped, self, 17) != 0;
        const int combatStatus = AI::GET_SCRIPT_TASK_STATUS(ped, combatTask);
        if (shown.size() < 4) shown.push_back({ped, std::sqrt(dx * dx + dy * dy + dz * dz), inCombat, shooting, sees, combatStatus});
        // Still holding fire (seen 11-29 after SET_CAN_ATTACK_FRIENDLY too: "they still start to hold theyre fire for my
        // police peds"): an officer that has had him in sight a while without a shot, with his cop body where he is,
        // is made to shoot at him for a few seconds, then fights again.
        if (copBody) {
            auto shot = shootUntil_.find(ped);
            if (shot != shootUntil_.end()) {
                if (now < shot->second) continue;
                shootUntil_.erase(shot);
                holdSince_.erase(ped);
                AI::TASK_COMBAT_PED(ped, self, 0, 16);
                engageTold_[ped] = now;
                continue;
            }
            if (sees && !shooting) {
                auto& since = holdSince_[ped];
                if (since == 0) since = now;
                if (now - since >= kHoldFireMs) {
                    AI::TASK_SHOOT_AT_ENTITY(ped, self, kShootBurstMs, GAMEPLAY::GET_HASH_KEY(const_cast<char*>("FIRING_PATTERN_FULL_AUTO")));
                    shootUntil_[ped] = now + kShootBurstMs;
                    ++madeShoot;
                    continue;
                }
            } else {
                holdSince_.erase(ped);
            }
        }
        if (inCombat) continue;
        // Not again within kEngageAgainMs: told twice a second (seen 11-29, the same two officers every time) the
        // fight restarted before they could shoot.
        auto& toldMs = engageTold_[ped];
        if (toldMs != 0 && now - toldMs < kEngageAgainMs) continue;
        toldMs = now;
        PED::SET_PED_COMBAT_ATTRIBUTES(ped, 46, TRUE);   // always fight
        // As the people mirror does for an officer whose soldier is hostile: GTA's own police events otherwise took
        // the fight back (seen 11-29: never "in combat", told again every 8 s; disguised as a cop - which Prototype's
        // soldiers accept, so none turns hostile - they were "reluctant to shoot"). Lifted in policeDisengage.
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(ped, TRUE);
        AI::TASK_COMBAT_PED(ped, self, 0, 16);
        ++told;
    }
    if (engageTold_.size() > 256) {
        for (auto it = engageTold_.begin(); it != engageTold_.end();)
            it = now - it->second > kEngageAgainMs ? engageTold_.erase(it) : std::next(it);
    }
    static std::uint64_t saidMs = 0;
    if (told > 0 && now - saidMs >= 5000) {
        saidMs = now;
        BR_LOG_INFO("[police] wanted level %d: %d officer(s) near him told to fight him", PLAYER::GET_PLAYER_WANTED_LEVEL(player), told);
    }
    static int madeShootSince = 0;
    madeShootSince += madeShoot;
    // What the officers near him are doing (to tell GTA dropping the fight from holding fire).
    static std::uint64_t stateMs = 0;
    if (!shown.empty() && now - stateMs >= 3000) {
        stateMs = now;
        char line[512];
        int at2 = std::snprintf(line, sizeof line, "[police] his body: %s; officers:", body == 0 ? "none" : copBody ? "an officer" : "a civilian");
        for (const Shown& s : shown) {
            at2 += std::snprintf(line + at2, sizeof line - at2, " %d at %.0f m (%s, %s, %s, task %d);", s.ped, static_cast<double>(s.distance),
                                 s.inCombat ? "in combat" : "not in combat", s.shooting ? "shooting" : "not shooting",
                                 s.sees ? "sees him" : "no sight", s.combatStatus);
            if (at2 >= static_cast<int>(sizeof line) - 1) break;
        }
        BR_LOG_INFO("%s %d made to shoot since the last line", line, madeShootSince);
        madeShootSince = 0;
    }
}

// The officers policeEngage made fight him are GTA's again (the wanted level is gone, or the disguise hides him).
void MercerController::policeDisengage() {
    if (engaged_.empty()) return;
    for (const int ped : engaged_) {
        if (!ENTITY::DOES_ENTITY_EXIST(ped)) continue;
        PED::SET_CAN_ATTACK_FRIENDLY(ped, FALSE, FALSE);
        if (people_.isHostile(ped)) continue;
        if (std::any_of(searchCops_.begin(), searchCops_.end(), [&](const SearchCop& c) { return c.ped == ped; })) continue;
        // A review, 11-29: one a mission (or the people mirror, holding it) has taken since is left to it.
        if (ENTITY::IS_ENTITY_A_MISSION_ENTITY(ped)) continue;
        PED::SET_PED_COMBAT_ATTRIBUTES(ped, 46, FALSE);   // a review, 11-29: "always fight" lifted as well
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(ped, FALSE);
        if (!ENTITY::IS_ENTITY_DEAD(ped)) AI::CLEAR_PED_TASKS(ped);
    }
    BR_LOG_INFO("[police] %zu officer(s) told to fight him are GTA's again", engaged_.size());
    engaged_.clear();
    engageTold_.clear();
    holdSince_.clear();
    shootUntil_.clear();
}

bool MercerController::copSeesHim() const {
    const Ped self = PLAYER::PLAYER_PED_ID();
    const Vector3 at = ENTITY::GET_ENTITY_COORDS(self, FALSE);
    static int found[1024];
    const int count = worldGetAllPeds(found, 1024);
    for (int i = 0; i < count; ++i) {
        const int ped = found[i];
        if (ped == self || ped == people_.keptBody() || PED::IS_PED_A_PLAYER(ped) || ENTITY::IS_ENTITY_DEAD(ped)) continue;
        const int type = PED::GET_PED_TYPE(ped);
        if (type != 6 && type != 27 && type != 29) continue;
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        const float dx = p.x - at.x, dy = p.y - at.y, dz = p.z - at.z;
        if (dx * dx + dy * dy + dz * dz > kSightReach * kSightReach) continue;
        if (ENTITY::HAS_ENTITY_CLEAR_LOS_TO_ENTITY(ped, self, 17)) return true;
    }
    return false;
}

// Officers near where he was last seen join the search (and stay in it): on foot they search round the place; in a
// car they get out first; in a helicopter it holds over the place.
void MercerController::searchTakeCops(std::uint64_t now) {
    searchCopsMs_ = now;
    const Ped self = PLAYER::PLAYER_PED_ID();
    const auto holster = [](int ped) {
        static const Hash unarmed = GAMEPLAY::GET_HASH_KEY(const_cast<char*>("WEAPON_UNARMED"));
        PED::SET_PED_CAN_SWITCH_WEAPON(ped, FALSE);
        if (WEAPON::GET_SELECTED_PED_WEAPON(ped) != unarmed) WEAPON::SET_CURRENT_PED_WEAPON(ped, unarmed, TRUE);
    };
    // Walking about the place was too casual (the human, 11-29: "they casually walk to the last spot searching for me
    // they need to be more aggressive"): they run there with their guns up, then from point to point round it, each
    // a new one when they reach it or after kSearchLegMs, aiming where they go.
    const auto search = [&](SearchCop& cop, bool first) {
        float goal[3] = {searchAt_[0], searchAt_[1], searchAt_[2]};
        if (!first) {
            const float a = GAMEPLAY::GET_RANDOM_FLOAT_IN_RANGE(0.0f, 6.2831853f);
            const float r = GAMEPLAY::GET_RANDOM_FLOAT_IN_RANGE(6.0f, kSearchRadius);
            goal[0] += std::cos(a) * r;
            goal[1] += std::sin(a) * r;
        }
        cop.goal[0] = goal[0];
        cop.goal[1] = goal[1];
        cop.goal[2] = goal[2];
        cop.legMs = now;
        AI::CLEAR_PED_TASKS(cop.ped);
        AI::TASK_GO_TO_COORD_WHILE_AIMING_AT_COORD(cop.ped, goal[0], goal[1], goal[2], goal[0], goal[1], goal[2] + 1.0f, 2.0f, FALSE,
                                                   2.0f, 0.5f, TRUE, 0, FALSE, 0);
        PED::SET_PED_KEEP_TASK(cop.ped, TRUE);
    };
    int gunnersStopped = 0;
    for (SearchCop& cop : searchCops_) {
        if (!ENTITY::DOES_ENTITY_EXIST(cop.ped) || ENTITY::IS_ENTITY_DEAD(cop.ped)) continue;
        if (cop.gunner) {
            if (PED::IS_PED_SHOOTING(cop.ped) || PED::IS_PED_IN_COMBAT(cop.ped, self)) {
                AI::CLEAR_PED_TASKS(cop.ped);
                ++gunnersStopped;
            }
            holster(cop.ped);
            continue;
        }
        if (cop.stage == SearchCop::kDriving) {
            // On their way: out at the place (or when the car has stopped short of it for a while).
            const Vector3 p = ENTITY::GET_ENTITY_COORDS(cop.ped, FALSE);
            const float dx = p.x - searchAt_[0], dy = p.y - searchAt_[1];
            const bool there = dx * dx + dy * dy < kArriveM * kArriveM;
            const bool stuck = cop.vehicle != 0 && ENTITY::DOES_ENTITY_EXIST(cop.vehicle) && ENTITY::GET_ENTITY_SPEED(cop.vehicle) < 1.0f &&
                               now - cop.legMs > 8000;
            if (there || stuck || !PED::IS_PED_IN_ANY_VEHICLE(cop.ped, FALSE)) {
                cop.stage = SearchCop::kLeaving;
                AI::CLEAR_PED_TASKS(cop.ped);
                if (PED::IS_PED_IN_ANY_VEHICLE(cop.ped, FALSE)) AI::TASK_LEAVE_VEHICLE(cop.ped, cop.vehicle, 0);
            }
        } else if (cop.stage == SearchCop::kLeaving) {
            // Out of the car: searching.
            if (PED::IS_PED_IN_ANY_VEHICLE(cop.ped, FALSE)) continue;
            cop.stage = SearchCop::kOnFoot;
            search(cop, true);
        } else if (cop.stage == SearchCop::kOnFoot) {
            const Vector3 p = ENTITY::GET_ENTITY_COORDS(cop.ped, FALSE);
            const float dx = p.x - cop.goal[0], dy = p.y - cop.goal[1];
            if (dx * dx + dy * dy < 3.0f * 3.0f || now - cop.legMs >= kSearchLegMs) search(cop, false);
        }
    }
    if (gunnersStopped > 0) BR_LOG_INFO("[disguise] %d helicopter gunner(s) were fighting him in the search: stopped", gunnersStopped);
    static int found[1024];
    const int count = worldGetAllPeds(found, 1024);
    for (int i = 0; i < count && searchCops_.size() < kSearchMaxCops; ++i) {
        const int ped = found[i];
        if (ped == self || ped == people_.keptBody() || PED::IS_PED_A_PLAYER(ped) || ENTITY::IS_ENTITY_DEAD(ped)) continue;
        const int type = PED::GET_PED_TYPE(ped);
        if (type != 6 && type != 27 && type != 29) continue;
        if (std::any_of(searchCops_.begin(), searchCops_.end(), [&](const SearchCop& c) { return c.ped == ped; })) continue;
        // A review, 11-29: a story mission's officers and cars (mission entities already) are not taken, or letting
        // them go at the search's end (no longer needed, tasks cleared) breaks the mission.
        if (ENTITY::IS_ENTITY_A_MISSION_ENTITY(ped)) continue;
        if (PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE)) {
            const Vehicle in = PED::GET_VEHICLE_PED_IS_IN(ped, FALSE);
            // (A car a crewmate was taken in is a mission entity of ours: its other officers still join.)
            const bool ourCar = std::any_of(searchCops_.begin(), searchCops_.end(), [&](const SearchCop& c) { return c.vehicle == in; });
            if (in != 0 && !ourCar && ENTITY::DOES_ENTITY_EXIST(in) && ENTITY::IS_ENTITY_A_MISSION_ENTITY(in)) continue;
        }
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        const float dx = p.x - searchAt_[0], dy = p.y - searchAt_[1];
        const bool driving = PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE) && !PED::IS_PED_IN_ANY_HELI(ped);
        // Cars still on their way are taken from further out: they keep coming until the search runs out (the human,
        // 11-29: "I just want the police to continue en route until the search expires").
        const float reach = driving ? kSearchReachCars : kSearchReach;
        if (dx * dx + dy * dy > reach * reach) continue;
        SearchCop cop;
        cop.ped = ped;
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(ped, TRUE, TRUE);
        // Searching, not reacting: nothing they see or hear turns them on his ped (GTA's AI sees it since 11-29).
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(ped, TRUE);
        if (PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE)) {
            cop.vehicle = PED::GET_VEHICLE_PED_IS_IN(ped, FALSE);
            if (cop.vehicle != 0 && ENTITY::DOES_ENTITY_EXIST(cop.vehicle)) ENTITY::SET_ENTITY_AS_MISSION_ENTITY(cop.vehicle, TRUE, TRUE);
            if (PED::IS_PED_IN_ANY_HELI(ped)) {
                cop.stage = SearchCop::kFlying;
                if (VEHICLE::GET_PED_IN_VEHICLE_SEAT(cop.vehicle, -1) == ped) {
                    AI::CLEAR_PED_TASKS(ped);
                    // Mission 4 (go to), held 40 m over the place it searches.
                    AI::TASK_HELI_MISSION(ped, cop.vehicle, 0, 0, searchAt_[0], searchAt_[1], searchAt_[2] + 40.0f, 4, 15.0f,
                                          kSearchRadius, -1.0f, -1, 40, -1.0f, 0);
                    PED::SET_PED_KEEP_TASK(ped, TRUE);
                } else {
                    // Its gunners: their fight with him is over (they kept shooting at him through the search -
                    // the human, 11-29: "the helicopters still shoot at me when they are searching for me"). Clearing
                    // their tasks once did not hold ("the helicopter gunner again was shooting at me"): their guns are
                    // put away until the search ends, and any that fires is stopped again (the loop above).
                    AI::CLEAR_PED_TASKS(ped);
                    holster(ped);
                    cop.gunner = true;
                }
            } else if (dx * dx + dy * dy > kArriveM * kArriveM) {
                // Still on the way: the driver drives on to the place, siren on; the others ride along.
                cop.stage = SearchCop::kDriving;
                cop.legMs = now;
                if (VEHICLE::GET_PED_IN_VEHICLE_SEAT(cop.vehicle, -1) == ped) {
                    AI::CLEAR_PED_TASKS(ped);
                    VEHICLE::SET_VEHICLE_SIREN(cop.vehicle, TRUE);
                    AI::TASK_VEHICLE_DRIVE_TO_COORD_LONGRANGE(ped, cop.vehicle, searchAt_[0], searchAt_[1], searchAt_[2], 30.0f,
                                                             kRushedDriving, kArriveM * 0.5f);
                    PED::SET_PED_KEEP_TASK(ped, TRUE);
                }
            } else {
                cop.stage = SearchCop::kLeaving;
                AI::CLEAR_PED_TASKS(ped);
                AI::TASK_LEAVE_VEHICLE(ped, cop.vehicle, 0);
            }
        } else {
            cop.stage = SearchCop::kOnFoot;
            search(cop, true);
        }
        searchCops_.push_back(cop);
    }
}

}  // namespace bridge
