# Prototype + GTA V Bridge — developing

The player guide is the repo's [`README.md`](../README.md). This page is for building and working on the mod.

A dual-engine "pass-through" mod (universal-modder `mashup-mods` Pattern 2):
**GTA V Legacy** is the host (Los Santos, camera, NPCs, depth, final image) and
the real **Prototype 2009** runs alongside it as the authoritative source of Alex
Mercer: simulation, movement, abilities and his rendered body. The two processes
exchange one JSON frame per tick over a local WebSocket (`ws://127.0.0.1:8080`),
and Prototype publishes Mercer's matte, colour, depth and camera through shared
memory (`Local\ProtoGtaFrame`). A ReShade add-on composites him into GTA's scene
with GTA's own depth.

Status: in progress. The journal is `MODLOG.md`, the bridge contract (who owns
what, units, channels, lifecycle) is `docs/CONTRACT.md`, the long-form handoff is
`notes/CHECKPOINT.md`, and the last verified baseline is the git tag `baseline-13`
(`notes/baseline-8j/` is an older file snapshot, kept for history).

```
 ┌────────────────────┐   ClientFrame (JSON)   ┌──────────────────────────┐
 │      GTA V         │ ─────────────────────► │  Prototype 2009 (headless)│
 │  gta_bridge.asi    │                        │  prototype_headless.dll   │
 │  (ScriptHookV)     │ ◄───────────────────── │  (injected, Win32)        │
 └────────────────────┘   ServerFrame (JSON)   └──────────────────────────┘
        host engine                                    background engine
```

Both sides use a self-contained, non-blocking RFC 6455 implementation
(`shared/websocket.hpp`). All socket I/O runs on a worker thread; the game
threads only push/pop mutex-guarded queues, so a stalled peer can never hitch
either game.

## Repository layout

| Path | Purpose |
| --- | --- |
| `docs/CONTRACT.md` | Bridge contract: ownership, units/axes, channels, protocol identity, lifecycle |
| `docs/FEATURES.md` | Prototype's mechanics by category: what is bridged 1:1, what is an imitation, what is open, and the order of work |
| `shared/protocol.hpp` | The WebSocket wire format (continuous state + discrete event list) |
| `shared/websocket.hpp` | Header-only async WebSocket client + server |
| `shared/clock.hpp/.cpp` | System-wide ms clock (state carry-forward across processes) |
| `shared/math.hpp` | Vector/angle helpers, frame-rate independent smoothing |
| `shared/log.hpp` | Thread-safe logging to `OutputDebugString` + file |
| `gta_bridge/` | Part A — ScriptHookV ASI host client (`gta_bridge.asi`) |
| `gta_bridge/src/controller/` | Character-control layer (movement/combat/camera/effects/F7) |
| `gta_compositor/` | ReShade add-on (`ProtoCompositor.asi`) + `ProtoPassthrough.fx` composite shader |
| `prototype_headless/` | Part B — injected background server (`prototype_headless.dll`) |
| `tools/injector/` | Same-bitness remote-thread injector (`injector32.exe` / `injector64.exe`) |
| (separate project) | The reverse engineering of `prototypeenginef.dll` (names, notes, query scripts) lives in its own decomp project, not in this repo |
| `tests/` | Standalone tests that need no game (`ws_origin_test.cpp`) |
| `notes/` | Recon notes, checkpoint handoff, the old 8j file baseline |
| `docs/FIELD-NOTE.md` | Our field note on how this mod was built (for universal-modder's knowledge base) |
| `scripts/fetch-deps.ps1` | Downloads nlohmann/json + ScriptHookV SDK |
| `scripts/build.ps1` | Configures/builds with the MSVC x64 + Win32 toolsets |
| `scripts/Start-Bridge.ps1` | Part C — deploy → launch → inject → wait → launch orchestrator |
| `third_party/` | Vendored dependencies (json.hpp, ScriptHookV SDK) |
| `dist/` | Build output (`gta_bridge.asi`, `prototype_headless.dll`, `injector32/64.exe`) |

## Data contract

`docs/CONTRACT.md` is the full contract; this section is the wire format only
(`shared/protocol.hpp` is authoritative, and the examples below omit some fields:
`camera_xform`, `host_follows_guest_camera`, `wall_correction*`, `world_rev` /
`world_boxes`, `damage_taken`, `people`, `hide_body`, `water_y`, `clock_hours` in ClientFrame;
`proto_camera_xform` / `proto_camera_fov`, `guest_void` / `guest_floor_y` /
`world_rev_seen`, `people`, `disguise`, `skeleton`, `posed`, `turned` in
ServerFrame - all described in `docs/CONTRACT.md`).

The link carries two deliberately separated kinds of thing:

- **Continuous state** — sent every frame, idempotent and stale-able. The
  receiver carries the newest sample forward in time by its velocity.
- **Discrete events** — sent only when they happen, acted on exactly once.

**ClientFrame** (GTA V → Prototype)

```json
{
  "type": "client_frame", "seq": 1234, "time_ms": 918273, "active": true,
  "player_pos": [x,y,z], "player_heading": 123.4,
  "camera":      { "pos": [x,y,z], "rot": [pitch,yaw,roll], "fov": 50.0 },
  "inputs":      { "sprint": false, "jump": false, "attack": false, "move_vector": [x,y] },
  "environment": { "wall_detected": true, "wall_distance": 3.2, "wall_normal": [x,y,z] }
}
```

**ServerFrame** (Prototype → GTA V)

```json
{
  "type": "server_frame", "seq": 1234, "time_ms": 918300,
  "mercer_state": {
    "position": [x,y,z], "velocity": [x,y,z], "heading": 90.0, "pitch": 0.0,
    "anim_id": "move_m@run:run", "flags": 3, "sample_ms": 918280
  },
  "events": [
    { "type": "MELEE", "attack": "light", "position": [0,0,0], "has_position": false,
      "heading": 0, "radius": 3.0, "force": 10.0, "target": 0 }
  ]
}
```

`position`/`velocity` are absolute and stamped with `sample_ms`, so the host can
integrate `position + velocity * (now - sample_ms)`; that is how state is carried
forward between updates. `flags` is a bitfield (`grounded`, `sprinting`,
`falling`, `jumping`, `wall_running`, `climbing`, `attacking`) so future motion
states are expressed without new message types.

`events[]` types the guest sends: `MELEE_VOLUME` (an attack's hit sphere with
Prototype's damage number), `WORLD_DAMAGE` (one of Prototype's world-damage rays),
`GRAB` (`attack` = `grab` / `consume` / `strike`) and the `MELEE` fallback
(`attack` = `light` / `heavy` / ...). The host also handles `AOE_DAMAGE` and
`THROW_ENTITY`, which nothing sends now; `TELEPORT` and `SWAP_MODEL` are no longer
handled (logged as unknown).

## Build

Requirements: Windows 10/11, Visual Studio Build Tools with the **Desktop
development with C++** workload (MSVC x86 + x64 toolsets, Windows SDK), and
CMake 3.20+.

The two artifacts have different bitness requirements, so the build script
configures two CMake trees:

| Artifact | Bitness | Why |
| --- | --- | --- |
| `gta_bridge.asi` | x64 | GTA V is a 64-bit process |
| `prototype_headless.dll` | Win32 | Prototype 2009 (`prototypef.exe`) is 32-bit |

```powershell
# 1. Fetch nlohmann/json and the ScriptHookV SDK
powershell -ExecutionPolicy Bypass -File scripts\fetch-deps.ps1

# 2. Configure + build both components (Release)
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Configuration Release

#    ...or a single component:
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Component GTA        # gta_bridge.asi + ProtoCompositor.asi
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Component Prototype  # prototype_headless.dll + injector32
```

Close Prototype before rebuilding `prototype_headless.dll` (the injector loads it
from `dist\`). Windows Defender may quarantine `dist\injector32.exe`; if
Start-Bridge says it's missing, that's why.

Artifacts are written to `dist\`. Manual CMake is equivalent:

```powershell
cmake -S . -B build\gta_x64   -A x64   -DBRIDGE_BUILD_PROTOTYPE=OFF
cmake --build build\gta_x64   --config Release

cmake -S . -B build\proto_x86 -A Win32 -DBRIDGE_BUILD_GTA=OFF
cmake --build build\proto_x86 --config Release
```

> **SDK version note.** `fetch-deps.ps1` pulls the last publicly available
> ScriptHookV SDK (`1.0.617.1a`). ScriptHookV performs native hash translation
> at runtime, so plugins built against this SDK continue to load in current GTA
> V Legacy builds; the hash constants in the bundled `natives.h` are stable.

## Release

Players use the release zip, not this repo: the repo's `README.md` is the player guide and goes into the zip as its README.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\fetch-deps.ps1   # also pins Ultimate ASI Loader v10.0.2 (hash-checked)
powershell -ExecutionPolicy Bypass -File scripts\build.ps1
powershell -ExecutionPolicy Bypass -File scripts\package.ps1      # -> release\out\MercerMode-GTAV-<VERSION>.zip
```

The zip mirrors this repo's layout (`dist\`, `scripts\`, `third_party\`, `release\baseline\`), so `Install.ps1`,
`Uninstall.ps1` and `Start-Bridge.ps1` run from it unchanged. `release\baseline\` holds the only settings files a
player gets (the tested baseline); every other `*_*.txt` toggle is a lab switch and is absent for players.
`um publish check release\out\<name>` passes clean; checked against a dev machine's game folders it reports our
own files already deployed there, which is expected.

## Run

The orchestrator ships with the Steam defaults already filled in:

| Setting | Default |
| --- | --- |
| GTA V | `C:\Program Files (x86)\Steam\steamapps\common\Grand Theft Auto V` (`GTA5.exe`) |
| Prototype | `C:\Program Files (x86)\Steam\steamapps\common\Prototype` (`prototypef.exe`) |

```powershell
# Full pipeline: deploy ASI -> launch GTA V (host) -> Story Mode -> launch Prototype -> inject -> connect
powershell -ExecutionPolicy Bypass -File scripts\Start-Bridge.ps1

# Skip the ASI copy, or override paths:
powershell -ExecutionPolicy Bypass -File scripts\Start-Bridge.ps1 -NoDeploy
powershell -ExecutionPolicy Bypass -File scripts\Start-Bridge.ps1 `
    -GtaPath 'D:\Games\GTAV' -PrototypePath 'D:\Games\Prototype' -UseSteam:$false
```

The orchestrator:

1. validates the game paths and built artifacts (and their bitness),
2. copies `dist\gta_bridge.asi` into the GTA V root, next to `dinput8.dll` /
   `ScriptHookV.dll`, warning if the ScriptHookV ASI loader is missing, and adds
   `-nobattleye` to GTA's `commandline.txt` (story mode only; see below),
3. launches GTA V (Steam AppID `271590`, the host) and waits for `gta_bridge.log`
   to report Story Mode. **You pick Story Mode yourself**; the script never drives
   GTA's landing page,
4. launches Prototype 2009 (Steam AppID `10150`, the guest) and injects
   `dist\prototype_headless.dll` via the same-bitness native injector
   (`injector32.exe`), confirming the Win32 DLL matches the 32-bit `prototypef.exe`
   process first,
5. polls `127.0.0.1:8080` until the injected server is up, then waits for the GTA
   client to connect.

Startup order is not a protocol dependency: the GTA ASI reconnects with backoff, so
either game can be restarted alone. `-AutoLoadSave` sends keys to Prototype's menu
(it focuses that window, so don't use it while you're typing).

> **Why a native injector?** A 64-bit injector (e.g. 64-bit PowerShell) resolves
> the 64-bit `LoadLibraryA` address and passes it to a 32-bit target's
> `CreateRemoteThread`; the thread is created but cannot execute, so the DLL
> silently never loads. `tools/injector` guarantees the injector's bitness
> matches the target, so the remote `LoadLibraryA` address is valid.

`gta_bridge.asi` auto-connects and reconnects with backoff if the server
restarts. Runtime logs are written next to each game's executable
(`gta_bridge.log`, `prototype_headless.log`) and to `OutputDebugString`.

### Controls

| Key | Action |
| --- | --- |
| **F7** | Toggle passthrough forwarding on/off |

Passthrough turns on automatically once Story Mode gameplay is detected, and F7
toggles it. Your controller drives the real Prototype, which drives Mercer
(this works while GTA has focus), and in takeover mode Mercer in turn drives
GTA's player and camera. There is no simulated fallback. F7 is handled locally
in the ASI, so it works even while Prototype is disconnected.

### Runtime toggles

Small text files next to each game's executable, re-read about once a second
(`prototype_headless.ini` is read once, at injection). The Baseline column is the
verified `baseline-13` setup plus the SESSION 14 defaults; restore it after an
experiment. Diagnostic and dead-end toggles not listed here (`prototype_camslave`,
`_yawslave`, `_mirror`, `_fovoverride`, `_scoped*`, `_xformdump`, `_devmenu`,
`_inject_button`, `_bootstrap`) should stay absent or at their file's current value.

| File (folder) | Baseline | Meaning |
| --- | --- | --- |
| `prototype_diag.txt` (Prototype) | `mercer_matte` | Publish Mercer's matte/colour/depth to GTA (set only after gameplay loads) |
| `prototype_feetoffset.txt` (Prototype) | `0.15` | Player origin → feet offset (m) |
| `prototype_camoverride.txt` (Prototype) | `1` | Legacy: render Prototype from GTA's camera. Inactive under takeover (GTA follows Prototype's camera instead) |
| `prototype_xformsub.txt` (Prototype) | `1` | Legacy override detail: feed GTA's transform into the engine's own view push |
| `prototype_disable_select.txt` (Prototype) | `1` | Swallow Select/Back; its menu isn't needed and hides Mercer while open |
| `prototype_drawlab.txt` (Prototype) | absent (= off) | Diagnostic. `on` = count Prototype's draws per engine site and render state, table in the log every 5 s (`[lab] ...`). More words leave draws out, live: `s10` (site 10), `c10.3` (site 10, state 3), `mesh40` (mesh elements further than 40 m from Mercer; `mesh0` = all but him), `clear202020` (depth clears also clear the colour to this), `x3` (site 3 is not an effect), `w0`..`w3` (which single-mesh draws count as world: none, by the last world matrix uploaded, the same plus "no matrix", by the mesh's own matrix = the default), `dump1` (any new number: one frame's near single-mesh and HUD draws with their state), `dumpfar1` (any new number: every far single mesh of one frame with its matrix, vertex buffer and the bounds of its vertices), `keepbox60` (far single meshes whose vertices lie within 60 m of Mercer are kept and given coverage). Sites are listed in `prototype_d3d9.cpp` |
| `prototype_matte_extras.txt` (Prototype) | absent (= on) | `0` = send Mercer only and draw Prototype's world as usual. Otherwise, in matte mode, Prototype's own frame has no world (no sky, no far city, no far smoke, black background) and Mercer's effects and the HUD (not the radar) ride along with the matte; log `d3d9: matte extras: N px over background 0xRRGGBB | in 5 s: ... left out, ... mirrored` |
| `prototype_mattedump.txt` (Prototype) | absent (= off) | Diagnostic. `1` = the old 1 Hz matte/depth dump: `d3d9_mercer.bmp` + `d3d9_mercer_depth.bmp` in Prototype's folder and 3 log lines a second (a synchronous GPU readback, a stall). Off by default since 11-29 |
| `prototype_readback.txt` (Prototype) | absent / `deferred` | Matte readback: `deferred` (default, ~3 ms/frame, 1 frame late) or `sync` (~13 ms/frame) |
| `prototype_bgpad.txt` (Prototype) | absent | `0` stops forcing Prototype's pad active while unfocused (default: forced while the bridge is active) |
| `proto_compositor.txt` (GTA) | `guest_reproject` | Compositor mode (`off`, `matte`, `depth`, ...) |
| `proto_lighting.txt` (GTA) | absent (= `on`, since 11-28) | Lighting passthrough (`split` seen in GTA 11-28): Mercer's shadow cast on GTA's surfaces by GTA's sun (see `gta_sun.txt`), and his colour graded by GTA's scene light before he is composited, in `guest_reproject` only. `<mode> [strength] [reference]`: `on` (= `auto`: GTA's picture around him + GTA's clock / weather / interior), `screen` (the picture only), `clock` (the clock only), `split` (on for the right half of the screen, Prototype's own light on the left - an A/B on him), `debug` (auto + the sample dots around him and three swatches top right: screen estimate with its confidence bar, clock prior, result), `off`. `strength` 0 - 1 (default 1), `reference` = GTA's linear luminance around him that counts as full daylight (default `0.12`; lower = he stays brighter). ReShade.log: `ProtoCompositor: light ...` every 5 s; gta_bridge.log: `[light] clock ...` every 10 s. Tuning constants are at the top of `ProtoPassthrough.fx` (edit + Reload) |
| `gta_hide_player.txt` (GTA) | `1` | Hide GTA's own player ped |
| `gta_takeover.txt` (GTA) | absent | `0` = forward-only (GTA's ped moves on its own); default: Mercer drives it |
| `gta_protocam.txt` (GTA) | absent | `0` = old camera override (GTA's camera fed into Prototype; makes Mercer snap back); default: GTA follows Prototype's camera |
| `prototype_cullflip.txt` (Prototype) | absent | `1` = old SESSION 8j cull flip under the override (not needed with the corrected `T_align`) |
| `gta_walls.txt` (GTA) | `0` | `1` (or absent) = LS walls block/slide Mercer via teleport corrections. Off: it can't give parkour and made him bounce |
| `prototype_teleportdir.txt` (Prototype) | absent | `-` flips the facing passed to `go_Teleport` for wall corrections (read once at start) |
| `prototype_buildingcollision.txt` (Prototype) | `1` | `0` = Mercer's building collision off (he passes through Manhattan buildings, but the parkour sensor still sees them) |
| `prototype_voidworld.txt` (Prototype) | `0` | `x y z` = move the stream focus there; anything else restores. Use an on-map point ~1 km away (e.g. `0 16 1200`): Manhattan then unloads around Mercer; set `prototype_floor.txt` first or he falls into the sea. Off-map points evict nothing |
| `prototype_floor.txt` (Prototype) | `off` | a number (LAB: then a surface material, default 6) = our own ground plane at that Prototype height; anything else removes it. Set it **before** the void. Use `600` with the world feed: Prototype's sea is at height 0, the Los Santos copy needs room below Mercer, and at 600 he is above every Manhattan building, so none of it shows on him (the save then loads him straight onto the plane; if he ever ends up 3 m under the ground he is put back on it). Street level is `15.1` if you want him at Manhattan's height. Covers +-1000 units around the origin |
| `prototype_wall.txt` (Prototype) | `off` | `x <coord>` or `z <coord>` = our own infinite building wall on that axis, solid on the lower side (add ` -` for the higher side); anything else removes it. Needs `prototype_buildingcollision.txt` = `1`, or Mercer ignores it |
| `gta_worldfeed.txt` (GTA) | absent (= on) | Los Santos around Mercer is sent to Prototype as building boxes, but only while Prototype reports its void world + floor. `0` = off, `2` = also outline the boxes in GTA (debug) |
| `gta_goto.txt` (GTA) | absent | LAB, once per write while the takeover runs: `x y z` (GTA world, z = the ground) puts Mercer there (the ped goes there, the anchor is solved again); log `[goto] ...`. With `prototype_labpad.txt` a test needs nobody at the keyboard |
| `prototype_goto.txt` (Prototype) | absent | LAB, once per write while the bridge runs: `x z` or `x y z` (Prototype space, as `[backend] source=PROTOTYPE pos=` prints it) puts Mercer there in Prototype's world; GTA re-anchors (`[follow] Prototype position jumped`), so in Los Santos he stays put. `900 -8` = past Prototype's map edge (the air-dash test); log `[goto] ...` |
| `gta_spawn.txt` (GTA) | absent | LAB, once per write while the takeover runs: `car [model]` (a parked Blista unless named) or `ped [model]` (a random pedestrian unless named, e.g. `s_m_y_cop_01`) 6 m in front of Mercer, or `boom [type]` (one of GTA's explosions 3 m in front of him, a grenade unless a type is given), or `prop [model]` (one of GTA's loose objects 2.5 m in front of him, a wheelie bin unless named, e.g. `prop_bench_01a`, `prop_dumpster_01a`); `ped <model> back` = 1.6 m in front of him, facing the way he faces, standing still for 30 s (a stealth consume from behind; with `prototype_labgo.txt` `person <ms>` he walks up to it); log `[spawn] ...` |
| `gta_carmirror.txt` (GTA) | absent (= on) | `0` = the cars and loose objects next to Mercer get no stand-ins in Prototype: his grab on cars is then the old GTA-side imitation and every car keeps its box in the world feed. Read every 2 s |
| `gta_heldcar.txt` (GTA) | absent (= 3) | Lab: how GTA's car in his hands is carried - `0` put at its stand-in each tick, frozen, no collision; `1` attached to his ped; `2` put at its stand-in each tick, solid; `3` steered to the stand-in by its velocity, solid, no gravity (no warp). GTA removed the cars and people a warped held car landed in (11-29). Read every 2 s |
| `gta_holdpose.txt` (GTA) | absent (= on) | `0` = a person in his hand is put there stiff, without the struggling clip (`move_fall` / `fall_high`). Read every 2 s |
| `gta_skel.txt` (GTA) | absent | The skeleton bridge's lab, acting only on the person in Mercer's hand: `probe` = find that ped's bone matrices in GTA's memory (a pointer search that checks itself against `GET_PED_BONE_COORDS`; logged as `[skel]`), `turn o\|l\|b <bone tag hex> <degrees>` = turn one bone every tick in its object matrix, its local matrix or both, to see whether a write from the script tick reaches the picture. Remove it after a lab run |
| `gta_skelpose.txt` (GTA) | absent (= on) | `0` = the person drawn for his disguise is not posed by Mercer's own joints (the skeleton bridge): it moves by GTA's walk / run / fall clips only, as before. The fallback if the posed body looks wrong. Read every 2 s |
| `gta_skeldelay.txt` (GTA) | absent (= 0) | Lab: `0` - `3` = the disguise body is posed from his joints N script ticks behind the published frame's, to match a camera GTA shows late (the `[camera]` line says by how many ticks). Read every 2 s |
| `gta_skelforce.txt` (GTA) | absent (= off) | Lab, a dead end kept as a switch: `1` = a forced GTA animation update before each pose; with it the body showed GTA's own walk, not his moves (the human: "mercers animations dont work anymore"). Read every 2 s |
| `gta_heldanchor.txt` (GTA) | absent (= 2) | Lab: how a held person is put against Prototype's victim joints - `0` the hips matched, `1` GTA's neck bone on Prototype's neck joint, `2` GTA's head bone on Prototype's neck joint (the baseline; the one that lies on Prototype's own drawing), `c` the three in turn, 1.5 s each. Read every second |
| `gta_autostart.txt` (GTA) | the full path of `scripts\Start-Bridge.ps1` (written by that script the first time it runs) | Starting GTA starts the rest: once story mode gameplay is up and no guest is connected, the plugin runs the start script for Prototype and the bridge only (`-SkipGtaLaunch -NoStoryModeWait -NoDeploy`, hidden; its output goes to `gta_autostart.log`). Never in a network session, never while a start script or a Prototype is already running, at most 3 times a GTA session and 2 minutes apart (so a Prototype that crashed comes back). `0` = off, and the script leaves it at that. A rebuilt plugin still has to be deployed by running the script by hand with GTA closed |
| `prototype_vehiclemask.txt` (Prototype) | absent (= `87E`) | hex collider-type mask for the host's vehicle boxes, applied live. `87E` is what Prototype's own cars report; its bit 1 (SimulatedObject) is what makes Mercer vault a car instead of climbing it |
| `gta_carhits.txt` (GTA) | absent (= `10 1 1 0`) | `<dent> <push> <radius> <tries>`: what Mercer's blows and the rays under his feet do to a car, live - a scale for the dent's damage, a scale for how far the car is knocked, the dent's radius as a multiple of its damage, and how many more passes a dent gets that GTA does not show (each 1.3 times harder). `0 1` = no dents; log `[combat] dents: ...` with the depth GTA measured |
| `prototype_damage.txt` (Prototype) | absent (= 4) | How much of Mercer's full health 100 GTA health points cost, in percent (a pistol round is about 25 points). `0` = Los Santos cannot hurt him. He is never taken below 1% of his health (under his adrenaline surge's 200 of 2700); log `[hurt] GTA took N points off the ped: X off Mercer's health ...` |
| `prototype_timeofday.txt` (Prototype) | absent (= `host`, since 11-28) | Lighting passthrough, engine side (SEEN 11-28: Prototype's clock was at 2:18 am - he was night-lit in GTA's day; on GTA's 10:30 he is daylit): `host` = Prototype's own time of day (its TimeOfDayManager, which drives its sun, ambient and sky) is set to GTA's clock (`ClientFrame.clock_hours`, 5-minute steps) and held there; a number = LAB: that hour, held; `off` = Prototype's own clock, restored at the speed it ran. The frames then carry flag 16 and the compositor's `proto_lighting.txt` grade leaves out its clock prior (only shade / lamps / inside are graded on top). A `LockTimeOfDay` option in `args.txt` locks Prototype's clock and wins. Log `[tod] ...` |
| `prototype_water.txt` (Prototype) | absent (= the host's) | `off` / `0` = no water from the host (`ClientFrame.water_y` ignored); a number = LAB water, its surface at that Prototype y under him wherever he is. While his feet are under the surface Prototype's own water manager has him in water (`[water]` lines) |
| `prototype_heal.txt` (Prototype) | absent | Diagnostic, one shot: write `<percent>` while the game runs and Mercer's health is set to that share of his bar, 1 - 100 (log `[hurt] prototype_heal.txt ...`); critical mass (over 100%) only comes from consuming people. A file left from an earlier run does nothing. His health is logged whenever it moves by 2% (`[hurt] Mercer's health: ...`), and every press of LB, and of A / B / X / Y / RB while he is off the ground, gets a `[dash] press #n ...` line with his speed before and after |
| `prototype_peopletest.txt` (Prototype) | absent (= off) | `N` = self-test of the people mirror without GTA: N made-up people as if the host listed them (the first 1.3 m in front of Mercer, the others walking circles); the dead and the consumed are replaced after 12 s. Read the `[people] ...` log lines; use with `prototype_labpad.txt` `N M` = also M made-up cars in a row ahead of him (the first within reach, sizes in turn); `N M S`: S bit 0 = the made-up people are police or army (flags bit 2), bit 1 = the first one has its back to him, bit 2 = target priority: a civilian 1.3 m in front of him and a soldier standing 3 m in front, 1 m to one side; `N M S P` = also P made-up loose objects (1 - 5) in a row ahead of him, the first 1.6 m off, kinds in turn (barrel, bin, mailbox, bench, dumpster); one he threw is listed again in its place 8 s later |
| `prototype_spiketarget.txt` (Prototype) | absent (= on) | `0` = leave Groundspike as Prototype answers on our ground (no target, no spike); otherwise Groundspike's master spike is put 4.5 m under his ground in its first second when Prototype's ground probe found none (else its graph never starts the cluster), and a cluster with no target is given the stand-in standing on its master spike, as on Manhattan's street |
| `prototype_spiketrace.txt` (Prototype) | absent (= off) | Diagnostic: `1` = log Groundspike's conditions (`[fight] GroundSpikeParentConditionGroup ...`, `GroundSpikeTestState ...`), the conditions inside its groups, a one-time RTTI dump of its fight graph (`[fight] near the groups ...`) every condition list of that graph with its answer (`[fight] spike list ...`) and, for 2.5 s after each Y, the four target tests on whoever they ask about (`[fight] target check ...`) |
| `prototype_fullbody.txt` (Prototype) | absent (= on) | `0` = the people mirror's stand-ins for people are the bare pedestrian template (no model, no pose); otherwise whole bodies: a civilian's model and Prototype's own victim animation, whose joints go to GTA while he holds them (`ServerFrame.posed`) |
| `prototype_standin_quiet.txt` (Prototype) | absent (= on) | `0` = a car stand-in is put where GTA has its car, as before. Otherwise a car stand-in is lifted out of the world feed's solid like people and loose objects (its origin 0.25 m over its wheels; the host's vehicle boxes do not count), log `[people] car N: put X m higher, on top of the feed's solid`. Read every second. Either way the guest logs every 5 s `[people] contacts in 5 s: N put back over 1 m/s (people a, cars b, objects c), fastest X m/s; M lifted out of the feed`, and each `put back with its physics going >3 m/s` line ends `at <GetTickCount64> ms`, to match it to a sound recording |
| `gta_standin_quiet.txt` (GTA) | absent (= on) | `0` = the old listing and feed. Otherwise a person, car or loose object already listed for the people mirror stays listed until 2 m beyond its range (25 / 10 / 8 m), so stand-ins at the edge are not removed and made again; and a building box of the world feed that would move less than 5 cm in its centre and every half-extent is sent as it was (no new revision for it), so the guest does not re-fit it under the bodies against it; the `[feed] rev=...` line ends `held=N` (boxes kept in the last second). Read every 2 s |
| `gta_cut.txt` (GTA) | absent (= `1` with the draw hook, else `2`) | Dissection of GTA's people: `0` off, `1` GTA's own person drawn in two (clones with half of each left out by the draw hook), `2` Prototype's own pieces in his picture. Read every 2 s |
| `gta_cutupper.txt` (GTA) | absent (= `0`) | `1` = the two pieces swapped (piece 0 drawn as the lower / right half) |
| `gta_cutshow.txt` (GTA) | absent | Lab: `upper` / `lower` = only that half of a cut person drawn |
| `gta_gore.txt` (GTA) | absent (= on) | `0` = no GTA blood on the halves and no spurts or spatter at the cut |
| `prototype_showcut.txt` (Prototype) | absent | Lab: `1` = both of Prototype's pieces left in his picture, `0` = only piece 0 |
| `prototype_soldierfire.txt` (Prototype) | absent (= hold fire) | `1` = Prototype's soldier stand-ins fire again (Prototype's rifle as the damage); otherwise their ShootAction does not start and GTA's officers shoot with GTA's guns |
| `gta_officerdamage.txt` (GTA) | absent (= on) | `0` = GTA's officers' hits on the ped he drives are not counted on Mercer |
| `gta_guns.txt` (GTA) | absent (= on) | `0` = no GTA guns to pick up (GTA's own drop at death is left alone) |
| `gta_gunaxes.txt` (GTA) | absent | Lab: `<fwd> <up> [<metres along the barrel>]` (rows 0-2 of Prototype's rifle matrix, `-` flips one) overrides which rows are the barrel and up (otherwise learned while he aims at a locked-on person; default row 2 / row 1); the third number moves GTA's model along the barrel |
| `gta_sun.txt` (GTA) | absent (= `0 1`) | `<degrees> [<elevation scale>]`: the bridge's sun (a Los Santos sun path from GTA's clock, which casts Mercer's shadow) turned about the vertical / made higher or lower, to line his shadow up with GTA's own. Read every second, live |
| `gta_gunlift.txt` (GTA) | absent (= `0.05 0`) | `<metres up> [<metres along the barrel>]`: GTA's gun model moved from Prototype's rifle so his rear hand sits on its grip. Read every 2 s, live |
| `prototype_spikefield.txt` (Prototype) | absent (= on) | `0` = a Groundspike cluster with no target (the critical-mass field's, nobody near) is left empty as Prototype leaves it in the void - no spikes. Otherwise it is given its own master as the handle its spikes grow round, the master put 4.5 m under his ground. Log `[fight] GroundSpikeSpawnCluster with no target: ...` |
| `prototype_gunbullets.txt` (Prototype) | absent (= off) | `1` = Prototype's own shot from the gun in his hands starts again (its bullets, tracers and hits, besides GTA's) |
| `prototype_showheld.txt` (Prototype) | absent (= off) | Lab: `1` = a whole-body stand-in in his hand is drawn in his picture (so GTA shows Prototype's own victim beside its ped); hidden again once out of his hand. Read every second |
| `prototype_standin.txt` (Prototype) | absent | LAB, one shot per write while the game runs: a template key (hex, 64 bit; empty = the pedestrians' template; `<key> back` = facing away from him) makes one Prototype object 1.3 m in front of Mercer, a stand-in for a person of Los Santos; `front` puts the newest one in front of him again; `remove` destroys them all. `follow` toggles putting the newest one on a 3 m circle every tick; `msg q|c <descriptor> <id> <sub> [w0..w7]` (hex) sends one engine message to the newest stand-in (`msgm`: to Mercer) and logs the payload that comes back. Every change of a stand-in (where it is, what it is attached to, its health) and of what Mercer's grab and targeting aim at is logged as `[standin] ...`. Can crash Prototype Also (all hex): `ped <n> [flag]` = ask Prototype's own pedestrian manager for a pedestrian of type bit n (in the void it makes nobody: it is switched off and has no pavement to put one on); `look <description key> <package key> [name]` = give a TransformationDescription that look and name; `disguise <description key> [flag]` = what the script call go_PutDescriptionInDisguiseSlotAndTransform does to Mercer, `slot <description key>` = the slot only; `assign <field> <object>` = the engine's counted-pointer assignment (0x102EA390) of that object into that field, on the game thread; `faction <name>` = go_SetFaction (0x1028CFF0) on the newest stand-in, logged with go_IsFactionMilitary before and after; `descfaction <description key> <name>` = that TransformationDescription's faction (+0x50), what a consume leaving it makes him pass for; `unlockable <id> ...` (hex, up to 8) = whether the save owns those upgrades (0x105793F0); `package <name>` = stream_PackageLoad of an art.rcf package (e.g. `Soldier`), then what it added to the content manager; `lod <level> [force]` = ai_SetGameObjectLOD on the newest stand-in, its AI mode watched for 10 s; `promote [budget]` = the AI LOD manager's promote (0x10388030); `aibudget <value> <category>` = ai_SetCharacterBudget; `lodkeep` (toggle) = the newest stand-in's AI manager entry +0x28 cleared every frame, so the void does not freeze its AI; `lodtrace` / `lodwatch` = debugging: LODAIBehaviour's id 0x3A messages and hardware write breakpoints on its manager entry, logged with engine addresses (until Prototype closes) |
| `prototype_labpad.txt` (Prototype) | absent | LAB, one run per write while the game runs: a script for pad 0, one line per step, `<start ms> <length ms> <buttons> [<stick x> <stick y> [<look x> <look y>]]` (look = the right stick, his camera; buttons joined by `+`: `A B X Y LB RB LT RT LS RS UP DOWN LEFT RIGHT START BACK`, or `-`). While it runs the real pad is ignored and Prototype reads the pad unfocused, with or without GTA, and with no pad plugged in (the guest's own pad 0 stands in, log `[pad] no pad 0 plugged in ...`); log `[labpad] ...` |
| `prototype_labgo.txt` (Prototype) | absent | LAB, once per write: `at X Z MS` (a point of Prototype's world, pushing on past it), `person MS`, `car MS` or `prop MS` (the nearest free stand-in of that kind, stopping 1.4 m off), `stop`. Steers his left stick every pad read from his place and Prototype's camera; buttons come from `prototype_labpad.txt`. `tools/labtest.py go ...` writes both; log `[labgo] ...` |
| `prototype_striketest.txt` (Prototype) | absent | LAB, once per write: one call of Prototype's strike-team spawn test on Mercer (0x1037D6E0, what `ai_TestStrikeTeamSpawn` calls), logged `[strike] spawn test ...` with how many times each test inside it said yes, the AI director's ground grid and the strike-team template count |
| `prototype_obstacle_survey.txt` (Prototype) | absent (= off) | `1` = log every change of verdict of Mercer's parkour conditions (height, length, width, face height, collider type) with what the sensor measured: `[obstacle] #N ... -> PASS/fail`. The conditions' thresholds are logged once either way |
| `prototype_feedtest.txt` (Prototype) | `off` | a number N = self-test of the world-feed box pool without GTA: once a second a different set of N boxes far from Mercer; read the `[feed] rev ... applied` log lines |
| `prototype_box.txt` (Prototype) | `off` | `cx cy cz hx hy hz [g]` or `... m<hex>` (`g` = a ground box, as the feed's; `m<hex>` = a box with that collider-type mask, material 6 - lab) = our own axis-aligned building box (centre, half-extents, Prototype units); anything else removes it |
| `prototype_physdump.txt` (Prototype) | `0` | `1` = dump the static physics objects once to `prototype_physdump.log` |
| `prototype_intersect_survey.txt` (Prototype) | absent | `1` = install the send-message survey tap (hot path; diagnostics only) |

## What this installs, and how to remove it

Nothing here modifies a game executable or archive. Everything below is a loose
file or a setting, and can be removed.

| Where | Added / changed | To undo |
| --- | --- | --- |
| GTA V folder | `gta_bridge.asi`, `ProtoCompositor.asi`, `ReShade64.asi`, `ReShade.ini`, `ReShadePreset.ini`, `reshade-shaders\`, `proto_compositor.txt`, `proto_lighting.txt`, `gta_hide_player.txt`, `gta_takeover.txt`, `gta_protocam.txt`, logs | delete them; delete `dinput8.dll` + `ScriptHookV.dll` too if ScriptHookV was installed only for this |
| GTA V folder | `commandline.txt` gains `-nobattleye` | remove that line before playing GTA Online |
| `Documents\Rockstar Games\GTA V\settings.xml` | `PauseOnFocusLoss` set to `0` | set back to `1` (or toggle "Pause game on focus loss" in Settings) |
| Prototype folder | `args.txt` (`nofocus`, `NoSleepOnLostFocus`, optional `Level=`), `prototype_headless.ini`, `prototype_*.txt`, `d3d9_*.bmp`, logs | delete them |
| Windows Security | a Defender exclusion for this repo folder (so `injector32.exe` isn't quarantined) | remove it under Virus & threat protection → Exclusions |

The bridge only touches story mode / single-player. **Before playing GTA Online,
remove `-nobattleye` and the `.asi` files.**

## Character-control architecture

> **Current mode: takeover.** Mercer is the real Prototype character, composited
> in. His real position drives GTA's (hidden, frozen) player ped through an
> anchored `T_align`, settling onto Los Santos ground, and GTA's camera follows
> Prototype's own camera (nothing is written into Prototype's camera). GTA's own
> movement/action controls are disabled while it runs. `gta_takeover.txt` = `0`
> returns to forward-only. Mercer's X/Y presses become `MELEE` events that the
> GTA-side combat resolver below applies around the hidden ped. The
> velocity-based movement below is not used in takeover. If either game goes
> quiet, the other releases control (`docs/CONTRACT.md`, Lifecycle).

The host control layer lives in `gta_bridge/src/controller/` and is built so the
Prototype abilities (walk / sprint / jump / fall / air control / wall-run / climb
/ attacks) can be added without reshaping the plumbing:

| File | Responsibility |
| --- | --- |
| `input_capture.*` | Samples camera/ped/inputs; owns the disabled-control list |
| `world_query.*` | Ground probes + ray casts from GTA's world (never trusts remote collision) |
| `movement.*` | Carries remote state forward; velocity command + bounded correction (no teleport) |
| `orientation.*` | Frame-rate independent heading/pitch smoothing, separate from movement |
| `combat.*` | Resolves event attacks: cone/distance filtering, target cooldowns, force/ragdoll |
| `people_mirror.*` | The people mirror: lists the people near Mercer for Prototype and does to them what Prototype did to their stand-ins |
| `camera_controller.*` | Camera ownership; native by default, chase-cam hook for high-speed states |
| `effects.*` | Impact/speed presentation, decoupled from gameplay |
| `mercer_controller.*` | Lifecycle + F7, reconnect reset, per-frame scheduling |

Key behaviours:

- **Continuous movement is state, not teleports.** Remote `position` is carried
  forward by `velocity` and applied as a velocity command plus a bounded
  positional correction; GTA keeps vertical/ground. Horizontal error is removed
  smoothly, so the ped does not snap. A resync (teleport) only fires past a large
  divergence threshold and is logged separately.
- **Attacks are events.** A rising attack edge produces one `MELEE` event; melee
  is a distance + facing-cone query over nearby peds/vehicles with per-target
  cooldowns. Punching no longer creates explosions.
- **Input ownership is focused.** While active a short list of controls is
  suppressed and read through the DISABLED variants, so values can still be
  forwarded to the engine while GTA does not act on them.
- **Reconnect resets state.** A disconnected→connected transition clears carried
  state so stale samples are never applied.

## How each requirement is met

**Part A — `gta_bridge.asi`** (`gta_bridge/src`)
- `BridgeClient` wraps the async WebSocket client (Winsock2), reconnect + backoff.
- `MercerController` gates everything behind F7 and schedules the sub-controllers.
- `input_capture` reads the camera (`GET_GAMEPLAY_CAM_COORD/ROT/FOV`), the ped
  transform, controller inputs (through the DISABLED variants) and a forward ray
  cast (`WORLDPROBE::_CAST_RAY_POINT_TO_POINT`).
- `MovementController` applies carried state as velocity + correction;
  `CombatController` resolves `MELEE` / `MELEE_VOLUME` / `WORLD_DAMAGE` / `GRAB` /
  `AOE_DAMAGE` / `THROW_ENTITY`; `EffectsController` presents impacts.

**Part B — `prototype_headless.dll`** (`prototype_headless/src`)
- `DllMain` spawns the bridge thread with `CreateThread` on `DLL_PROCESS_ATTACH`.
- `BridgeServer` hosts the WebSocket server and the 60 Hz frame pump, emitting
  `mercer_state` (continuous) + `events` (discrete). It accepts only the native
  GTA client: handshakes carrying a browser `Origin` header are refused.
- `prototype_reader.*` / `prototype_hook.*` read the real Mercer state from
  `prototypeenginef.dll` (no simulated fallback), inject GTA's controller input
  at engine level, and feed GTA's camera into the engine's own view push.
- `prototype_d3d9.*` hooks the D3D9 device: it isolates Mercer's draw, renders his
  matte/colour/depth, publishes them with the guest camera to
  `Local\ProtoGtaFrame`, and flips cull mode while the camera override is active.

**Part C — `Start-Bridge.ps1`** implements launch, injection, port polling, and
GTA V launch with configurable paths.

**GTA compositor — `ProtoCompositor.asi`** (`gta_compositor/`) is a ReShade 6.8
add-on that maps `Local\ProtoGtaFrame` into textures, and `ProtoPassthrough.fx`
reprojects Mercer into GTA's camera and occludes him against GTA's depth.

Engine addresses are resolved against one pinned `prototypeenginef.dll` build
(sha256 in `MODLOG.md`); other builds need the recon redone. Prototype is
32-bit, so `prototype_headless.dll` stays x86; `gta_bridge.asi` and
`ProtoCompositor.asi` stay x64.

## Credits

- [ScriptHookV](http://www.dev-c.com/gtav/scripthookv/) and its ASI loader (Alexander Blade).
- [ReShade](https://reshade.me) 6.8 add-on API (crosire).
- [nlohmann/json](https://github.com/nlohmann/json).
- Pattern and lessons from [universal-modder](https://github.com/rehan-remade/universal-modder)'s
  Minecraft × GTA V passthrough example.
- Built with AI coding agents (opencode, then Claude Code), directed and tested by a human.

No game files, extracted assets or decompiled code are included; everything runs
against your own installs of both games.

## Disclaimer

For single-player, offline modification only. Do not use in GTA Online. Respect
each game's EULA and local law.
