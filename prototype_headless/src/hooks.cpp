#include "hooks.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

#include "log.hpp"
#include "mercer_state.hpp"
#include "prototype_d3d9.hpp"
#include "prototype_hook.hpp"
#include "prototype_reader.hpp"
#include "prototype_recon.hpp"

namespace bridge {
namespace hooks {
namespace {

MercerEntity g_mercer;
PrototypeReader g_reader;

// --- Repeated reconnaissance (does not touch player state) -----------------
// The player actor only exists in gameplay; menu-time Character*Behaviour
// objects are transient. Repeated scans let a persistent player object show up.
// An object seen in >=2 scans is a "persistent" candidate worth dumping.
std::uint64_t g_reconFirstMs = 0;
std::uint64_t g_reconNextMs = 0;
int g_reconScanIndex = 0;
bool g_reconDone = false;
bool g_reconTablesReady = false;
bool g_reconDeepDone = false;
std::vector<std::pair<std::uintptr_t, std::string>> g_reconVtables;
std::unordered_map<std::uintptr_t, int> g_reconSeen;

struct Watched {
    std::uintptr_t base;
    std::vector<unsigned char> snapshot;
};
std::vector<Watched> g_watch;

// GameObject world-transform tracking (double-vtable validated).
struct GOTransform {
    float row[3];
    float col[3];
};
std::unordered_map<std::uintptr_t, GOTransform> g_goPrev;
bool g_goLoggedFirst = false;

void maybeRunRecon(std::uint64_t nowMs) {
    if (g_reconDone || g_reader.reconClasses().empty()) return;
    if (g_reconFirstMs == 0) {
        g_reconFirstMs = nowMs;
        g_reconNextMs = nowMs + static_cast<std::uint64_t>(g_reader.reconDelayMs());
        return;
    }
    if (nowMs < g_reconNextMs) return;
    g_reconNextMs = nowMs + static_cast<std::uint64_t>(g_reader.reconIntervalMs());

    if (!g_reconTablesReady) {
        g_reconTablesReady = true;
        BR_LOG_INFO("recon: engine image [0x%llX, 0x%llX)",
                    static_cast<unsigned long long>(g_reader.engineBase()),
                    static_cast<unsigned long long>(g_reader.engineImageEnd()));
        for (const std::string& cls : g_reader.reconClasses()) {
            for (std::uintptr_t vt : recon::findVtables(g_reader.engineBase(),
                                                        g_reader.engineImageEnd(), cls)) {
                g_reconVtables.emplace_back(vt, cls);
            }
        }
        if (g_reconVtables.empty()) {
            g_reconDone = true;
            return;
        }
    }

    ++g_reconScanIndex;
    const std::vector<recon::Instance> found = recon::findInstancesNamed(g_reconVtables, 128);

    std::unordered_map<std::string, int> tallies;
    std::vector<std::uintptr_t> persistent;
    for (const recon::Instance& inst : found) {
        tallies[inst.cls]++;
        int& count = g_reconSeen[inst.object];
        ++count;
        if (count >= 2) persistent.push_back(inst.object);
    }

    BR_LOG_INFO("recon: scan #%d found %u verified instance(s)",
                g_reconScanIndex, static_cast<unsigned>(found.size()));
    for (const auto& kv : tallies) {
        BR_LOG_INFO("recon:   %s x%d", kv.first.c_str(), kv.second);
    }
    for (std::uintptr_t obj : persistent) {
        BR_LOG_INFO("recon:   PERSISTENT 0x%08llX", static_cast<unsigned long long>(obj));
    }

    // --- Identify the player actor -----------------------------------------
    // The active ChaseCamera/GameCamera and the controller's PlayerInfo both
    // reference the player. Collect referenced objects that are characters or
    // GameObjects, then watch them so movement reveals the transform.
    std::vector<std::uintptr_t> actors;
    auto addActor = [&](std::uintptr_t a) {
        if (a < 0x10000) return;
        for (std::uintptr_t o : actors) { if (o == a) return; }
        actors.push_back(a);
    };
    auto classOf = [&](std::uintptr_t addr) -> std::string {
        std::uint32_t vt = 0;
        if (!recon::readBytes(addr, &vt, 4)) return {};
        return recon::classNameFromVtable(g_reader.engineBase(), g_reader.engineImageEnd(), vt);
    };
    auto scanRefs = [&](const recon::Instance& inst, const char* label) {
        BR_LOG_INFO("recon: %s @ 0x%08llX refs:", label, static_cast<unsigned long long>(inst.object));
        for (std::size_t i = 0; i + 4 <= 0x400; i += 4) {
            std::uint32_t v = 0;
            if (!recon::readBytes(inst.object + i, &v, 4)) break;
            if (v < 0x10000) continue;
            const std::string cls = classOf(v);
            if (cls.empty()) continue;
            BR_LOG_INFO("recon:   +0x%X -> 0x%08X %s", static_cast<unsigned>(i), v, cls.c_str());
            if (cls.find("Character") != std::string::npos ||
                cls.find("GameObject") != std::string::npos) {
                addActor(v);
            }
        }
    };
    for (const recon::Instance& inst : found) {
        if (inst.cls == "proto::ChaseCamera" || inst.cls == "proto::GameCamera") {
            scanRefs(inst, inst.cls.c_str());
        }
    }
    for (const recon::Instance& inst : found) {
        if (inst.cls == "engine::controller::PlayerInfo") scanRefs(inst, "PlayerInfo");
    }
    BR_LOG_INFO("recon: %u candidate player actor(s)", static_cast<unsigned>(actors.size()));

    constexpr std::size_t kWindow = 0x400;
    for (std::uintptr_t actor : actors) {
        std::vector<unsigned char> snap(kWindow, 0);
        recon::readBytes(actor, snap.data(), kWindow);

        Watched* watch = nullptr;
        for (Watched& w : g_watch) { if (w.base == actor) { watch = &w; break; } }

        if (watch == nullptr) {
            g_watch.push_back(Watched{actor, snap});
            BR_LOG_INFO("recon:   actor 0x%08llX (new watch)", static_cast<unsigned long long>(actor));
        } else {
            BR_LOG_INFO("recon:   actor 0x%08llX changed fields:", static_cast<unsigned long long>(actor));
            int shown = 0;
            for (std::size_t i = 0; i + 4 <= kWindow && shown < 24; i += 4) {
                std::uint32_t a = 0, b = 0;
                std::memcpy(&a, &watch->snapshot[i], 4);
                std::memcpy(&b, &snap[i], 4);
                if (a == b) continue;
                float fa = 0.0f, fb = 0.0f;
                std::memcpy(&fa, &a, 4);
                std::memcpy(&fb, &b, 4);
                BR_LOG_INFO("recon:     +0x%03X  0x%08X -> 0x%08X  (%.3f -> %.3f)",
                            static_cast<unsigned>(i), a, b, fa, fb);
                ++shown;
            }
            watch->snapshot = snap;
        }
    }
    // --- GameObject world transform (double-vtable validated) --------------
    // GameObject + 0x1C -> Attribute<math::Matrix> (vtable 0x10DE25C4); the
    // 64-byte matrix is at attr + 0x04. Requiring both the GameObject and the
    // attribute vtable to match filters the heap false positives.
    std::uint32_t gameObjectVt = 0;
    for (const auto& entry : g_reconVtables) {
        if (entry.second == "engine::GameObject") {
            gameObjectVt = static_cast<std::uint32_t>(entry.first);
        }
    }
    const std::uint32_t attrVt =
        static_cast<std::uint32_t>(g_reader.engineBase() + (0x10DE25C4u - 0x10000000u));
    if (gameObjectVt != 0) {
        int valid = 0;
        int movedShown = 0;
        for (const recon::Instance& inst : found) {
            if (static_cast<std::uint32_t>(inst.vtable) != gameObjectVt) continue;
            std::uint32_t attrPtr = 0;
            if (!recon::readBytes(inst.object + 0x1C, &attrPtr, 4) || attrPtr < 0x10000) continue;
            std::uint32_t av = 0;
            if (!recon::readBytes(attrPtr, &av, 4) || av != attrVt) continue;

            float m[16];
            if (!recon::readBytes(attrPtr + 4, m, sizeof(m))) continue;
            ++valid;

            GOTransform t;
            t.row[0] = m[12]; t.row[1] = m[13]; t.row[2] = m[14];  // row-major last row
            t.col[0] = m[3];  t.col[1] = m[7];  t.col[2] = m[11];  // column-major last column

            auto prev = g_goPrev.find(inst.object);
            if (prev != g_goPrev.end()) {
                const float dr = std::fabs(t.row[0] - prev->second.row[0]) +
                                 std::fabs(t.row[1] - prev->second.row[1]) +
                                 std::fabs(t.row[2] - prev->second.row[2]);
                const float dc = std::fabs(t.col[0] - prev->second.col[0]) +
                                 std::fabs(t.col[1] - prev->second.col[1]) +
                                 std::fabs(t.col[2] - prev->second.col[2]);
                if ((dr > 0.5f || dc > 0.5f) && movedShown < 20) {
                    ++movedShown;
                    BR_LOG_INFO("recon: GO 0x%08llX attr 0x%08X row=(%.1f,%.1f,%.1f) dRow=%.1f "
                                "col=(%.1f,%.1f,%.1f) dCol=%.1f",
                                static_cast<unsigned long long>(inst.object), attrPtr,
                                t.row[0], t.row[1], t.row[2], dr,
                                t.col[0], t.col[1], t.col[2], dc);
                }
            } else if (!g_goLoggedFirst && valid <= 20) {
                BR_LOG_INFO("recon: GO 0x%08llX attr 0x%08X row=(%.1f,%.1f,%.1f) col=(%.1f,%.1f,%.1f)",
                            static_cast<unsigned long long>(inst.object), attrPtr,
                            t.row[0], t.row[1], t.row[2], t.col[0], t.col[1], t.col[2]);
            }
            g_goPrev[inst.object] = t;
        }
        g_goLoggedFirst = true;
        BR_LOG_INFO("recon: %d GameObject(s) with a valid Matrix attribute", valid);
    }

    // --- Player via PoiManager handle (0x1130D31C record -> handle) -------
    // 0x100B77B0: the player record stores a GameObject handle at +0x20
    // (u16 index, u16 generation). 0x1128348C is the handle table:
    //   entry = { GameObject* ptr (+0x00), u16 generation (+0x04) }.
    if (gameObjectVt != 0) {
        const std::uint32_t arrAddr =
            static_cast<std::uint32_t>(g_reader.engineBase() + (0x1130D31Cu - 0x10000000u));
        const std::uint32_t tableAddr =
            static_cast<std::uint32_t>(g_reader.engineBase() + (0x1128348Cu - 0x10000000u));
        std::uint32_t arr = 0, table = 0;
        recon::readBytes(arrAddr, &arr, 4);
        recon::readBytes(tableAddr, &table, 4);
        BR_LOG_INFO("recon: PoiManager array=0x%08X handleTable=0x%08X", arr, table);

        auto report = [&](const char* tag, std::uint32_t obj) {
            std::uint32_t attr = 0, av = 0;
            if (!recon::readBytes(obj + 0x1C, &attr, 4) || attr < 0x10000) return;
            if (!recon::readBytes(attr, &av, 4) || av != attrVt) return;
            float m[16];
            if (!recon::readBytes(attr + 4, m, sizeof(m))) return;
            BR_LOG_INFO("recon: PLAYER %s GameObject 0x%08X attr 0x%08X pos=(%.2f,%.2f,%.2f)",
                        tag, obj, attr, m[12], m[13], m[14]);
            auto prev = g_goPrev.find(obj);
            if (prev != g_goPrev.end()) {
                const float d = std::fabs(m[12] - prev->second.row[0]) +
                                std::fabs(m[13] - prev->second.row[1]) +
                                std::fabs(m[14] - prev->second.row[2]);
                BR_LOG_INFO("recon:   PLAYER move delta=%.2f", d);
            }
            GOTransform t;
            t.row[0] = m[12]; t.row[1] = m[13]; t.row[2] = m[14];
            t.col[0] = m[3];  t.col[1] = m[7];  t.col[2] = m[11];
            g_goPrev[obj] = t;
        };

        if (arr >= 0x10000) {
            std::uint16_t idx = 0, gen = 0;
            recon::readBytes(arr + 0x20, &idx, 2);
            recon::readBytes(arr + 0x22, &gen, 2);
            BR_LOG_INFO("recon: player0 handle idx=%u gen=%u", idx, gen);
            if (table >= 0x10000) {
                std::uint32_t obj = 0; std::uint16_t g = 0;
                recon::readBytes(table + static_cast<std::uint32_t>(idx) * 8, &obj, 4);
                recon::readBytes(table + static_cast<std::uint32_t>(idx) * 8 + 4, &g, 2);
                BR_LOG_INFO("recon:   handle[%u] obj=0x%08X gen=%u (want %u)", idx, obj, g, gen);
                if (obj >= 0x10000 && g == gen) report("handle", obj);
            }
        }

        if (table >= 0x10000) {
            for (std::uint32_t i = 0; i < 16; ++i) {
                std::uint32_t obj = 0;
                if (!recon::readBytes(table + i * 8, &obj, 4) || obj < 0x10000) continue;
                report("table", obj);
            }
        }
    }

    if (!g_reconDeepDone && !persistent.empty()) {
        g_reconDeepDone = true;
        const std::uintptr_t anchor = persistent.front();
        const std::uintptr_t lo = anchor > 0x8000 ? anchor - 0x8000 : 0;
        const std::uintptr_t hi = anchor + 0x2000;
        recon::dumpVtables(g_reader.engineBase(), g_reader.engineImageEnd(), lo, hi - lo);
        const std::vector<std::uintptr_t> refs = recon::findPointersInto(
            g_reader.engineBase(), g_reader.engineImageEnd(), lo, hi);
        BR_LOG_INFO("recon: %u static reference(s) into [0x%08llX,0x%08llX)",
                    static_cast<unsigned>(refs.size()),
                    static_cast<unsigned long long>(lo),
                    static_cast<unsigned long long>(hi));
        for (std::uintptr_t ref : refs) {
            const std::uint32_t target = *reinterpret_cast<const std::uint32_t*>(ref);
            BR_LOG_INFO("recon:   static 0x%08llX -> 0x%08X",
                        static_cast<unsigned long long>(ref), target);
        }
        recon::logInstance("persistent-anchor", anchor);
    }

    if (g_reconScanIndex >= g_reader.reconScans()) {
        g_reconDone = true;
        BR_LOG_INFO("recon: finished after %d scan(s)", g_reconScanIndex);
    }
}

// --- Backend telemetry (1 Hz) ----------------------------------------------
std::uint64_t g_lastTelemetryMs = 0;
Vec3 g_lastTelemetryPos{};
bool g_haveLastTelemetryPos = false;

void logTelemetry(const MercerState& state, std::uint64_t nowMs) {
    if (g_lastTelemetryMs != 0 && nowMs - g_lastTelemetryMs < 1000) return;
    g_lastTelemetryMs = nowMs;

    bool changed = false;
    if (g_haveLastTelemetryPos) {
        changed = state.position.x != g_lastTelemetryPos.x ||
                  state.position.y != g_lastTelemetryPos.y ||
                  state.position.z != g_lastTelemetryPos.z;
    }
    g_lastTelemetryPos = state.position;
    g_haveLastTelemetryPos = true;

    BR_LOG_INFO("[backend] source=%s pos=(%.1f,%.1f,%.1f) vel=(%.2f,%.2f,%.2f) "
                "heading=%.1f anim=%s flags=0x%02X fg=%d changed=%s",
                state.source.c_str(), state.position.x, state.position.y, state.position.z,
                state.velocity.x, state.velocity.y, state.velocity.z,
                state.heading, state.anim_id.c_str(), state.flags,
                static_cast<int>(g_reader.foreground()), changed ? "yes" : "no");
}

}  // namespace

void initialize() {
    g_mercer.reset();
    g_reader.initialize();
    // The backend is explicit, never auto-selected.
    BR_LOG_INFO("hooks: backend = %s",
                g_reader.playerCapture() ? "PROTOTYPE (real; ChaseCamera focus)"
                                         : "SIMULATED (dev model)");
    hook::installWorldMatrixHook();
    hook::applyBuildTypePatch();  // DEV MENU recon (gated by prototype_devmenu.txt)

    // Render-passthrough workstream: find the engine's live IDirect3DDevice9* and
    // copy+hook its vtable (GetViewport diagnostic first; no Present yet).
    d3d9hook::install();
}

void applyInputsToEngine(const ClientFrame& frame) {
    // The simulated backend consumes the frame directly.
    g_mercer.applyInputs(frame);

    // Verify the GTA -> Prototype direction: log inbound host frames 1 Hz while
    // Mercer mode is active.
    static std::uint64_t lastRecvMs = 0;
    const std::uint64_t now = frame.time_ms;
    if (frame.active && now - lastRecvMs >= 1000) {
        lastRecvMs = now;
        BR_LOG_INFO("[proto] recv active=1 move=(%.2f,%.2f) sprint=%d jump=%d attack=%d",
                    frame.inputs.move_vector.x, frame.inputs.move_vector.y,
                    static_cast<int>(frame.inputs.sprint), static_cast<int>(frame.inputs.jump),
                    static_cast<int>(frame.inputs.attack));
    }

    if (g_reader.playerCapture()) {
        // Default: the backend is PROTOTYPE AND controller input from the host is
        // enabled. Writes a synthetic XInput gamepad state that Prototype's own
        // input path consumes (verified), so real Mercer moves. No OS input, works
        // while GTA has focus.
        if (frame.active) {
            if (g_reader.injectTestForward()) {
                hook::setGamepadInput(0.0f, 1.0f, false);  // isolation test: forced forward
            } else {
                // GTA's INPUT_JUMP is the pad's X button; forwarding it injected Prototype's
                // jump (A) on X as a second jump. Unbound at the human's request: Mercer jumps
                // with Prototype's own A/Cross only. inputs.jump is still logged on the wire.
                hook::setGamepadInput(frame.inputs.move_vector.x, frame.inputs.move_vector.y,
                                      false);
            }
        } else {
            hook::clearGamepadInput();
        }
    }

    // Guest render camera: while active, write GTA's camera world transform (mapped
    // into Prototype world) so the guest renders Mercer from GTA's exact viewpoint.
    // Runtime kill-switch: prototype_camoverride.txt "0"/"off" disables (default on).
    //   prototype_camoverride.txt: 0/off = none, 1/on = legacy (+0x90 write; crashes),
    //   2/scoped = redirect the character via its world matrices (no engine-camera touch).
    static std::uint64_t lastOvCheck = 0;
    static bool ovEnabled = true;
    static bool ovScoped = false;
    static bool ovXformSub = true;
    if (GetTickCount64() - lastOvCheck >= 1000) {
        lastOvCheck = GetTickCount64();
        ovEnabled = true;
        ovScoped = false;
        ovXformSub = true;
        if (FILE* f = std::fopen("prototype_camoverride.txt", "r"); f != nullptr) {
            char b[16] = {};
            if (std::fgets(b, sizeof(b), f) == nullptr) b[0] = '\0';
            std::fclose(f);
            for (char* p = b; *p; ++p)
                if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p + 32);
            if (b[0] == '0' || std::strstr(b, "off") != nullptr) ovEnabled = false;
            else if (b[0] == '2' || std::strstr(b, "scoped") != nullptr) ovScoped = true;
        }
        // prototype_xformsub.txt: 1/on = feed GTA's transform into the engine's own render-view
        // push (consistent recompute, no +0x90 poke); 0/off = the legacy post-push +0x90 poke.
        if (FILE* f = std::fopen("prototype_xformsub.txt", "r"); f != nullptr) {
            char b[16] = {};
            if (std::fgets(b, sizeof(b), f) == nullptr) b[0] = '\0';
            std::fclose(f);
            for (char* p = b; *p; ++p)
                if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p + 32);
            ovXformSub = !(b[0] == '0' || std::strstr(b, "off") != nullptr);
        }
    }
    // Takeover: GTA follows Prototype's own camera instead, and sends no override.
    hook::setHostFollowsCamera(frame.active && frame.host_follows_guest_camera);
    // World feed: an active host either names a set of boxes or (rev 0) wants none. A silent
    // host changes nothing, so a hitch in GTA never drops the roof Mercer is standing on.
    if (frame.active) {
        if (frame.world_rev == 0) {
            hook::submitWorldFeed(0, nullptr, 0);
        } else if (frame.world_has_boxes) {
            hook::submitWorldFeed(frame.world_rev,
                                  frame.world_boxes.empty() ? nullptr : frame.world_boxes[0].data(),
                                  frame.world_boxes.size());
        }
    }
    if (frame.active) hook::submitHostDamage(frame.damage_taken);
    hook::submitHostWater(frame.active && frame.water_on, frame.water_y * 0.01f);
    hook::submitHostClock(frame.active && frame.clock_on, frame.clock_hours);
    // A silent or switched-off host has no people for us: an inactive frame ends the mirror.
    hook::submitHostPeople(frame.active && frame.people_on, frame.people.empty() ? nullptr : frame.people[0].data(),
                           frame.people.size());
    d3d9hook::setBodyHidden(frame.active && frame.hide_body);
    d3d9hook::setMenuShown(frame.active && frame.menu_open);
    hook::submitHostPause(frame.active && frame.gta_paused, frame.active && frame.menu_open);
    if (frame.active) {
        hook::submitHostHeal(frame.heal_seq);
        hook::submitHostMenu(frame.menu_seq, frame.menu_open);
    }
    hook::setCutByHost(frame.active && frame.cut_by_host);
    hook::submitHostGuns(frame.active ? frame.guns : std::vector<std::vector<std::int32_t>>{});
    if (frame.active && frame.wall_correction) {
        hook::requestWallCorrection(frame.wall_correction_pos.x, frame.wall_correction_pos.z,
                                    frame.wall_correction_seq);
    }
    const bool camValid = ovEnabled && frame.active && !frame.host_follows_guest_camera &&
                          frame.camera_xform[15] != 0.0f;
    hook::setCameraOverride(frame.camera_xform.data(), camValid);
    hook::setCameraScoped(ovScoped);
    hook::setCameraXformSub(ovXformSub);
    // Match the guest projection to GTA's (final-rendered FOV/aspect) so the mask is a
    // 1:1 render of GTA's view and the compositor can sample it directly.
    constexpr float kDeg2Rad = 3.14159265f / 180.0f;
    hook::setCameraProjection(frame.camera.fov * kDeg2Rad, frame.camera.aspect);
}

MercerState readMercerState(std::uint64_t nowMs) {
    // Re-resolve the controlled GameObject / camera link from live memory.
    // Read-only and cheap; throttled to ~10 Hz.
    static std::uint64_t lastRefreshMs = 0;
    if (nowMs - lastRefreshMs >= 100) {
        lastRefreshMs = nowMs;
        hook::refreshPlayers();
        d3d9hook::poll();  // detect + hook the engine D3D9 device once it exists
    }

    static std::uint64_t lastHookLogMs = 0;
    Vec3 hookPos{};
    const bool haveHookPos = hook::playerPosition(hookPos);

    // No silent backend switching. The backend is chosen explicitly:
    //   player_capture=1 -> PROTOTYPE (real), always tagged PROTOTYPE.
    //   player_capture=0 -> SIMULATED, always tagged SIMULATED.
    // When the real position is momentarily unavailable we hold the last real
    // sample and mark the state paused rather than falling back to the model.
    static Vec3 lastRealPos{};
    static bool haveLastRealPos = false;

    MercerState state;
    state.type = "mercer_state";
    state.sample_ms = nowMs;

    // Runtime vertical calibration (prototype_feetoffset.txt, re-read ~1 Hz): the offset
    // from Prototype's reported player ORIGIN to Mercer's FEET, so the feet (not the model
    // origin) coincide with the GTA player anchor / ground. Tune live without re-injecting.
    static float runtimeFeetOffset = 0.0f;
    {
        static std::uint64_t lastFeetCheck = 0;
        if (nowMs - lastFeetCheck >= 1000) {
            lastFeetCheck = nowMs;
            if (FILE* f = std::fopen("prototype_feetoffset.txt", "r"); f != nullptr) {
                char b[32] = {};
                if (std::fgets(b, sizeof(b), f) == nullptr) b[0] = '\0';
                std::fclose(f);
                char* end = nullptr;
                const float v = static_cast<float>(std::strtod(b, &end));
                if (end != b) runtimeFeetOffset = v;
            }
        }
    }

    if (g_reader.playerCapture()) {
        state.source = source::kPrototype;
        state.flags = kMercerGrounded;
        if (haveHookPos) {
            hookPos.y += g_reader.feetOffsetY() + runtimeFeetOffset;  // origin -> feet
            state.position = hookPos;
            lastRealPos = hookPos;
            haveLastRealPos = true;
        } else if (haveLastRealPos) {
            state.position = lastRealPos;  // hold last known real position
            state.flags |= kMercerPaused;
        } else {
            state.flags |= kMercerPaused;   // no real sample yet
        }
        float heading = 0.0f;
        if (hook::playerHeading(heading)) {
            state.heading = heading;
        }
        Vec3 velocity{};
        if (hook::playerVelocity(velocity)) {
            state.velocity = velocity;
        }
        if (!g_reader.foreground()) state.flags |= kMercerPaused;

        if (!haveHookPos && nowMs - lastHookLogMs >= 1000) {
            lastHookLogMs = nowMs;
            BR_LOG_WARN("reader: real position unavailable - holding last sample (source stays PROTOTYPE)");
        }
    } else {
        const MercerEntity::Snapshot snapshot = g_mercer.read();
        state.position = snapshot.position;
        state.velocity = snapshot.velocity;
        state.heading = snapshot.heading;
        state.pitch = snapshot.pitch;
        state.anim_id = snapshot.anim;
        state.flags = snapshot.flags;
        state.source = source::kSimulated;
    }

    logTelemetry(state, nowMs);
    maybeRunRecon(nowMs);
    return state;
}

bool pollGameEvent(GameEvent& out) { return g_mercer.popEvent(out); }

void pushGameEvent(const GameEvent& event) { g_mercer.pushEvent(event); }

const char* backendStatus() { return g_reader.status().c_str(); }

}  // namespace hooks
}  // namespace bridge
