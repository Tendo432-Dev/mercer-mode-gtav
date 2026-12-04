# MODLOG — Prototype (2009) <-> GTA V passthrough bridge

Journal for this project. Append-only; newest facts at the top of each section.
Full history: `notes/CHECKPOINT.md`, `notes/prototype-recon.md`.
Agents: opencode (deepseek-flash) for sessions 1-8, Claude Code (Opus 5.5) from session 9.
Human: the project owner. Offline/single-player only. Bridge contract: `docs/CONTRACT.md`.

## Goal / done

FINAL: a TRUE LIVE PASSTHROUGH/MASHUP. REAL Prototype 2009 runs alongside the game
and stays the AUTHORITATIVE source of Mercer: simulation, movement, abilities, combat,
animation and rendering. GTA V is the HOST / visible game: Los Santos, camera, NPCs
and vehicles, host depth, collision/environment, and final composition. A local
WebSocket bridge (127.0.0.1:8080) carries state, input, render/depth, collision/events
and watchdog/reconnect.

Desired final control loop:
    GTA controller -> bridge -> Prototype input injection -> REAL Mercer
    -> Prototype state/render -> bridge -> GTA presentation

Desired final rendering (Universal Modder Minecraft x GTA V passthrough pattern):
    Prototype -> Mercer render output + depth/mask -> shared transport -> GTA
    compositor, placed into the GTA scene with GTA's camera/projection + depth
    (NOT a flat screen-space overlay).

NOT the goal: a GTA-native Mercer reimplementation; never remove Prototype from the
final experience.

Done now: real Prototype -> GTA state (position/heading/velocity, source=PROTOTYPE)
verified in-game; engine-level GTA_input -> Prototype injection proven while Prototype
is focused. Workstreams, in order:
  1. drive the real Prototype controller while GTA has focus (the unfocused gate).
  2. capture/isolate the real Mercer render output from Prototype.
  3. transfer Mercer render + depth into GTA.
  4. place it using the already-verified Mercer state.
  5. host/guest collision and interaction synchronization.
  6. map Prototype actions/events into GTA presentation/effects.

## Versions / paths

- Prototype: Steam appid 10150, `C:\Program Files (x86)\Steam\steamapps\common\Prototype`.
  Engine `prototypeenginef.dll` sha256 `d331be20...7071`, image base `0x10000000`,
  size `0x01424000`, x86 MSVC8. Launcher `prototypef.exe`.
- GTA V: Steam appid 271590, ScriptHookV ASI loader (`dinput8.dll`) + `ScriptHookV.dll`.
- Bridge: `gta_bridge.asi` (x64) + `prototype_headless.dll` (Win32) injected by
  `dist\injector32.exe`. Orchestrator `scripts\Start-Bridge.ps1`.
- Decomp reference (not an SDK): `%USERPROFILE%\Documents\prototype-decomp-master`
  (annotations empty; use as source snapshot). Also `...\Temp\...\prototype-decomp`.
- Ghidra project (pinned build): `...\Temp\opencode\ghidra-tools\projects\ProtoTest`.
  Query scripts archived in `tools\ghidra_scripts\`.
- Config: `prototype_headless.ini` (next to the game). Options file `args.txt`
  (Prototype reads it; one option per line).

## Route

Passthrough/mashup (mashup-mods skill, Pattern 2). Native hooks:
- Prototype: 32-bit DLL injected with a same-bitness remote-thread injector; inline
  detours with trampolines; engine addresses from the pinned decomp build, resolved
  as `engineBase + (ghidraAddr - 0x10000000)`.
- GTA V: ScriptHookV ASI; reads native controls, camera, ped.

## Current status (2026-10-10, after SESSION 27)

- Verified in game (tag `baseline-22`): Mercer composites into Los Santos with GTA's depth; GTA's stick
  drives the real Mercer while GTA has focus; takeover (Mercer drives the hidden Michael, GTA's camera
  follows Prototype's); X/Y presses hit GTA peds and cars; both link watchdogs release control when the
  other game dies.
- **Feature 3 (LS solid for Mercer): works in both games, judged by the human piece by piece.** Prototype
  runs in its void world; GTA measures Los Santos around Mercer and feeds it to Prototype as boxes (the
  "world feed"): buildings from a 2 m grid, the ground itself (one box GTA moves under him), vehicles,
  fences. Human verdicts so far: walls "pretty accurate", wall-running no longer goes through buildings,
  slopes fixed, glide works, **car vault works** (SESSION 27: vehicle boxes carry collider type 0x87E -
  the SimulatedObject bit is what the motion tree asks for), **fences collide** and the golf net can be
  run along (SESSION 27: rays that stop on see-through collision, panels as tall as the fence, one fence
  = long boxes on one line). Built and not yet judged: fences behind bushes, posts as posts (6525185).
  To run it: `prototype_floor.txt` = `600`, `prototype_voidworld.txt` = `0 16 1200`,
  `prototype_buildingcollision.txt` = `1`; the feed starts by itself (`gta_worldfeed.txt` = `0` stops it,
  `2` outlines the boxes in GTA: buildings orange, vehicles yellow, fences cyan).
- How to find out what Mercer's parkour wants from an obstacle: `prototype_obstacle_survey.txt` = `1` and
  read `[obstacle] condition #N ...` / `[obstacle] #N ... -> PASS/fail` (SESSION 27). It found the car
  vault in one minute of play after two rounds of guessing had not.
- Hard limits found: the guest's physics context holds 512 objects in all (its hash link arrays;
  past that it hangs) and Manhattan around the far stream point takes up to ~170 of them, so the
  feed sends at most 239 boxes plus the ground; the copy is coarse (2 m cells); peds are not in it; the
  stream point sits at z = 1200; Prototype's sea is at y ~ 0, so the guest's ground starts high (600,
  above every Manhattan building) and never goes below 20. GTA interiors are left open at ground level.
- Next: (1) the human's verdict on fences behind bushes; (2) diagonal walls (wall panels turned to the
  hit normal, as the fences now are); (3) box budget (15-21 of 25 tiles fit; fences take up to 60);
  (4) workstream 6, Prototype actions as GTA effects, and GTA damage to Mercer.
- Also open: ~30-min engine crash soak, radar overlap, vehicles with Mercer and missions;
  `prototype_headless.log` is appended across runs and has reached 186 MB.

## Status (2026-10-03 late; history)

- Transport works; both directions verified live:
  - GTA -> Prototype: `[proto] recv active=1 move=(..) sprint=.. jump=.. attack=..`
  - Prototype -> GTA: `[gta] recv source=.. pos=(..) vel=(..) flags=..`
- **F7 is FORWARD-ONLY** (explicit product decision): it enables forwarding/telemetry
  only. It does NOT suppress GTA controls, does NOT drive/puppet the ped, and does NOT
  use SIMULATED as an automatic fallback. Full takeover waits for GTA->Prototype input
  injection. See the spec the human wrote (forward-only) — this is intentional.
- Real Prototype position source: the **active `proto::ChaseCamera`** follow target
  (`camera + 0xE4`), located by vtable scan (`0x10DF29A4`). `player_capture=1` ->
  `source=PROTOTYPE`. Character render actors have NO `Attribute<Drawable>`, so the
  GameObject->Drawable route cannot identify the player.

## Confirmed facts (pinned build d331be20...)

- Handle = `(gen<<16)|index`; valid iff `handleTable[index].gen == gen` and ptr != 0.
  (Enforced in 0x100B77B0/7840, 0x10826330, 0x10896E40, go_PlayerTeleport.)
  A gen mismatch means STALE; never use the bare index.
- PoiManager records are `0xE0` bytes; `record+0x20` is a WorldStreamerPOI float, NOT a
  handle. (Earlier sessions wrongly used it; corrected.)
- `engine::GameObject` typed attributes: `0x107E0C00(this, name)`; entries `0x10`
  bytes `{u64 name, value@+8}`, inline at `go+0x08..+0x0C`, overflow list `*(go+0x18)`.
  Matrix attr name key `0x11283510`; Drawable attr name key `0x112834C8` (via
  `go_SetDrawable` handler `0x1028B800`). Attribute payload at `attr+0x04`.
- World matrix broadcast `0x107ED9B0(this, matrix)`: `*(uint32*)this` = the
  `engine::render::Drawable*`. Hook installed (diagnostic).
- `proto::ChaseCamera` vtable `0x10DF29A4`; follow target Vec3 at `+0xE4`
  (copies at +0x118/+0x124/+0x13C/+0x16C/+0x190/+0x23C; `+0x1EC` = camera pos).
  Live-verified: tracks the character (running changes it; jumping ~13-unit y swings).

## Dead ends (do not repeat)

- Guarded reads (`__try` around a pointer that may be stale) in `prototype_headless.dll`: the crash handler
  logs every access violation, caught or not - 33 MB of `prototype_crash.log` and 100 ms hitches from one
  loop. Check the address first (VirtualQuery once per region), never fault.

- Blind heap vtable scanning; PoiManager record+0x20 handle; SimulationDriver `+0x20`
  (always 0); `0x10896E40` owner hook (never fires in the tested state);
  GameObject->Attribute<Drawable> for the player (characters have no Drawable attr).
- Unfocused input: forcing `EngineWindowFocus` flags or topmost tricks. The gate is the pad manager's
  active byte (SESSION 10).
- Writing GTA's camera into Prototype's engine camera (the "camera override"): it disturbs gameplay
  (Mercer snaps back). GTA follows Prototype's camera instead (SESSION 11).
- A proper rotation (det +1) for the Prototype → GTA map; it must be a reflection (SESSION 11).
- GTA-side wall blocking as Los Santos collision (`gta_walls.txt`): teleport corrections bounce him,
  flip him 180 degrees, GTA's map collision is bulkier than the buildings, and it can never give parkour
  (SESSION 13).
- Finding wall-run's Building check through the obstacle/vault sensor (context 0x21007), the cached
  wall-collision message, or ravenphysics' broad-phase query slots: the player's wall-run uses none of
  them (four misses, circuit breaker tripped; SESSION 13).
- (CORRECTED in SESSION 18: Manhattan's collision IS in the physics context's static list - big cells
  of mesh volumes. SESSION 12's "only 144 static props" dump decoded the wrong offsets.)
- A runtime "ghost" preset via `go_SetMovementCollisionProperties` (never sent during moves; SESSION 14b).
- Looking for a retail dev room or test level (none exists) and for stripped content-template names by
  text search (hash only; use the recovered name hash instead).
- `psm_SetStreamerPOI`'s own handler in single player: it activates player slot 1's proxy GameObject
  and crashes (SESSION 15).
- Whole-DLL capstone scans while the games run (out of memory, GTA hang).
- Pumping engine-thread jobs only from the world-matrix hook: it goes quiet in a void world, so no job
  runs (not even leaving the void). Pump from the pad hook as well (SESSION 18).
- An off-map stream point as the void (evicts nothing), and raising a floor plane past Mercer's waist in
  one step (the plane is solid from both sides; he ends up under it).
- A collider of ours without an owner GameObject at PO+0x48: the engine messages the owner unchecked
  when Mercer is about to land on it (crash in 0x107E0850; SESSION 19).
- More objects in the physics context than its fixed tables hold (about 768): adds are not checked and
  the next remove loops forever in a corrupted hash chain. Remove before adding, check the room
  (`contextRoom`), keep the pool small (SESSION 19).
- Testing a collider with a toggle left over from another experiment (`prototype_buildingcollision.txt`
  = 0 made Mercer ignore our Building wall): put toggles at baseline before a test too (SESSION 19).
- More than 511 objects (static + moving) in the physics context: its tables hold 768 but the hash link
  arrays beside them hold 512 ({ptr, 0x200} at [tables+0x34/+0x44/+0x54]); past that the chains go
  cyclic and the engine hangs. Count the ENGINE's objects too: Manhattan around the far stream point
  grows to ~170 over a few minutes. ("About 255" was a wrong guess from two data points; SESSION 20.)
- A guest ground below Prototype's sea (y ~ 0): Mercer falls in wherever a box is missing and bounces.
  Start the guest high (`prototype_floor.txt` = 150) and never lower the ground past 20 (SESSION 20).
- A "put him back on the ground" safety net that does not check there IS ground where he is: past the
  ground box's edge it lifted Mercer 94 times in a row, each lift a re-anchor in GTA, and his Prototype
  height ratcheted from 600 to 1379 (SESSION 22).
- GET_INTERIOR_AT_COORDS as "is this an interior": it answers for whole bounding boxes (1182 of 2112
  cells open in one area, 17 boxes left). Use GET_INTERIOR_FROM_COLLISION (SESSION 22).
- GTA's ground probe as the only authority for Mercer's height: it sees through some interior floors,
  and from below the terrain it finds whatever lies deeper, which pulled the anchor 28 m down in 30 s.
  Believe it only when it finds ground within 1 m of his feet (SESSION 20).
- Pushing the void-world stream point before the save has loaded: it ends up under the player's own
  entry, nothing unloads, and the host feeds Los Santos into a fully loaded Manhattan (SESSION 20).
- Killing a game to deploy a build without checking that the human is idle RIGHT NOW (one position
  sample is not enough; SESSION 20).
- Judging what a single mesh is from the shader constants uploaded before it (world matrix at c0 / c4,
  bones at c105, any transform near Mercer) or from its vertex format: the whipfist's segments get no
  world matrix uploaded, nothing in this game is skinned on the GPU, and they share the city's format.
  Read the mesh's own matrix where the engine draws it (mesh + 0x2C in 0x10623420; SESSION 28).

## Run log — first end-to-end oracle (2026-10-03 ~19:23)

Run 2 (post-fix, ~19:33) - SUCCESS (first trustworthy end-to-end oracle):
- Fixes applied: `PauseOnFocusLoss=0` in `settings.xml` (BOM stripped), and
  `GAMEPLAY::SET_THIS_SCRIPT_CAN_BE_PAUSED(FALSE)` every frame in the ASI.
- Prototype: 305 `[backend] source=PROTOTYPE`, **0 SIMULATED**.
- GTA: 156 `[gta] recv source=PROTOTYPE`, **0 SIMULATED**.
- GTA mirrored Prototype movement while GTA was unfocused (z tracks):
  proto z: -0.8 -> 0.1 -> 7.8 -> 17.0 -> 26.3 -> 27.8
  gta   z: -0.8 -> -0.7 -> 6.6 -> 15.7 -> 25.5 -> 27.8 -> 26.8 -> 23.5
- F7 forward-only: Michael controllable; `[proto] recv active=1` (input forwarding).
- Focus-loss test PASSED: with GTA focused (`fg=0`), Prototype kept simulating - the
  character carried its falling motion for ~8 consecutive 1 Hz samples
  (y 179 -> 151 -> 97 -> 20 -> 16) with `fg=0 changed=yes`. So both games keep
  running while unfocused (settings.xml PauseOnFocusLoss=0 + args.txt nofocus).
- Remaining: feet offset (camera focus is chest/head), then velocity/heading, then
  GTA->Prototype input injection. Note: 1 Hz telemetry cannot measure the engine's
  exact unfocused tick rate.

Run 1 (pre-fix, ~19:23):
CONFIRMED:
- Transport both directions.
- Prototype: 299 `[backend] source=PROTOTYPE`, **0 SIMULATED** (no fallback).
- GTA: `[gta] recv source=PROTOTYPE` with the same values.
- GTA->Prototype: `[proto] recv active=1 move=(..) sprint/jump/attack`.
- F7 forward-only: Michael controllable, no freeze.
- Prototype tracked movement while focused (`fg=1`): z 5.4->19.1 walking, and a jump
  y 33->66.4->69.7->44.6->33 (camera focus follows vertical motion).

BLOCKER FOUND (focus/pause):
- GTA only received the static `(9.2,33.2,5.4)`. When the human focused Prototype to
  move, GTA lost focus and PAUSED its script loop, so it never drained the moving
  samples. Cause: `Documents\Rockstar Games\GTA V\settings.xml`
  `<PauseOnFocusLoss value="1" />`. Fix: set to 0 (or the in-game setting).
- Prototype `changed=no` while `fg=0` is ambiguous (character was idle). The effect of
  `args.txt` `nofocus`/`NoSleepOnLostFocus` is not yet confirmed.

## Open issues (next)

1. **GTA pause-on-focus-loss** = 1 -> set 0 so GTA keeps running while Prototype is
   focused (required for the movement oracle).
2. **Prototype background simulation:** confirm whether Prototype keeps updating when
   unfocused (`fg=0`), independent of the GTA setting; the engine sleeps ~100 ms/frame
   when unfocused unless `NoSleepOnLostFocus` / `windowed` / `nofocus` is honored.
3. ChaseCamera rescan hardened (1 s); watch for losses.
4. Feet offset (`+0xE4` chest/head), then velocity/heading, then input injection.
5. Explicit backend DONE (no auto-fallback); `player_capture` selects
   PROTOTYPE vs SIMULATED.

## Phase 1-2 - position calibration + heading (2026-10-03 ~19:50)

Position calibration:
- Engine-faithful finding: `proto::ChaseCamera` vtable slot [11] (`0x10341EE0`)
  reads a followed-GameObject handle at `camera+0x20`, resolves it through
  `0x1128348C` (engine gen rule), then compares `camera+0xE4` to
  `GameObject+0x1C -> Attribute<Matrix>` translation (`+0x34`). Slot [7] references
  `"Character_Root"`.
- Verified live: `camera+0x20` handle `0x021F` -> GameObject `0x1AAE0730` ->
  `Attribute<Matrix>`; matrix translation EXACTLY equals the camera focus and carries
  rotation. So the follow target is the player ROOT; the earlier "chest/head +14"
  guess was wrong. Offset default 0.
- Implemented `feet_offset_y` in the ini (default 0), applied to the real position.
  Position path otherwise unchanged (regression preserved).

Heading:
- Read from the followed GameObject's world matrix: `heading = atan2(m[2], m[0])`
  degrees (row0 = forward axis). Exposed via `hook::playerHeading`, streamed in
  `MercerState.heading`, logged by both sides.
- Verified turn-in-place: heading 173.6 -> 124.5 (dh=49.1) with `dpos=0.10`.
  Walking/falling still track (y 33 -> 44 -> 30 -> 16).
- Regression: 191 `[backend] source=PROTOTYPE`, 0 SIMULATED; GTA mirrored pos and
  heading. Note: absolute axis/sign convention not yet mapped to GTA (later step).

## Phase 3 - velocity + camera-selection fix (2026-10-03 ~20:00)

- Velocity: engine exposes no trustworthy velocity here, so it is derived from
  successive timestamped position samples (light EMA), exposed via
  `hook::playerVelocity` and streamed in `MercerState.velocity`. `sample_ms` already
  carries the timestamp, so sample age is available host-side.
- Regression bug found and fixed: `scanForChaseCamera` returned the FIRST ChaseCamera
  vtable hit, which could be a non-active instance whose `+0x20` follow handle does
  not resolve (heading stayed 0 and the position came from the wrong camera). The
  scan now prefers the camera whose followed GameObject handle resolves (engine gen
  rule) to a GameObject with a valid `Attribute<Matrix>` (`cameraFollowValid`).
- Verified: `[hook] follow GameObject ... heading=-23.6`; turn-in-place
  `pos=(9,34.2,-0.6) dpos=0.30 heading -23.6 -> -141.5`; backend/GTA stream
  `heading=`; 217 `[backend] source=PROTOTYPE`, 0 SIMULATED; GTA mirrors pos/vel/heading.
- Note: absolute heading axis/sign convention not yet mapped to GTA (later step);
  GTA-side interpolation only matters once takeover is enabled.

## Phase 4 recon - Prototype input subsystem (2026-10-03 ~20:05)

Entry points (all exported from the engine DLL, called by the exe's Win32 pump):
- `EngineKeyboardService` 0x1085E560 -> `obj = *(0x11318A28)` then
  `__thiscall 0x108D6AD0(obj, msg, vk, flags, shift, ctrl)`.
  - msg 0x100 = WM_KEYDOWN, 0x101 = WM_KEYUP; vk = virtual key; flags bit
    0x20000000 = extended. Events are appended to `obj+0x30` (stride 0x14:
    {type, vk, modifierBits, 0x108A20C0(vk,bits), 0x108D6AB0(vk)}); count at
    `obj+0x2c`; modifier/held bits at `obj+0x38`; enabled flag at `obj+0x34`.
- `EngineMouseService` 0x1085E590 switch on Win32 msg:
  0x200 move -> `0x10864390(x,y)` (pos globals `0x11315C6C/70`);
  0x201..0x208 -> `0x10864350(button,down,x,y)` (button state `0x11315C58[button]`);
  0x20A wheel -> `0x108643B0(x,y,delta)`.
- `engine::controller::InputSystem` ctor `0x107DFAD0`, singleton `0x11283290`;
  per-controller (stride 0x2C8) and map-entry (stride 0x18) arrays; `PlayerInfo`
  factory referenced. XInput + DirectInput both exist (per decomp notes).
- `EngineInitialize` calls `0x10848CF0("args.txt")` - CONFIRMED Prototype reads
  our `args.txt` (nofocus/NoSleepOnLostFocus).

Unknown to resolve before implementing injection:
1. Does gameplay MOVEMENT read the Win32 `EngineKeyboardService` path, or the
   DirectInput/XInput `InputSystem` path? The Win32 service may drive menus/console.
2. If the InputSystem path: which function sets the held axis/action value per frame
   (candidate: the per-controller record `+0x10`/stack, or the map-entry apply).
Injection must target whichever layer the player controller consumes, at engine level
(no OS focus faking). Do NOT cache heap addresses; re-resolve via `0x11318A28` /
`0x11283290` and the engine handle rules.

### Phase 4 determination (DONE)

- **The human plays with a controller** (gamepad), and Prototype's Win32 keyboard
  recorder object `*(0x11318A28)` was **disabled** during gameplay (`+0x34=0`).
  So `EngineKeyboardService` is NOT the gameplay movement path (it is the
  win32/focus-gated event recorder). Do not use it for injection.
- Gameplay input is the **gamepad -> `engine::controller::InputSystem`** path
  (vtable `0x10E684C0`, singleton `0x11283290`).
- InputSystem layout: `+0x14` count, `+0x18` count, `+0x1c` -> per-controller array
  (stride `0x2C8`), `+0x04` -> slot array (8-byte entries), `+0x20` a list,
  `+0x38` a counter. Per-controller record ctor `0x108A15F0`: fields at
  `+0x04/0x08/0x4c/0x50/0x54/0x2b8/0x2bc(0x2bc=-1)/0x2c0/0x2c4`. `0x108A1290`
  does further record init. Sub-managers: `engine::controller::SlotManager`
  (`0x108A1CA0`), `engine::controller::PhysicalControllerManager`
  (`0x108A0BB0`).
- Live sampler while the human moved the stick: changing fields concentrated at
  `InputSystem+0xB0..+0x128` (and scattered clusters), i.e. the InputSystem caches
  the current processed input/state near its base.

### Next bounded step (not yet done)

Correlate a specific InputSystem field to a known stick direction (hold forward,
sample; hold back, sample) to name the axis, then either (a) write that axis before
the player controller consumes it, or (b) hook the device-apply that fills it
(likely near `0x108A1290` / a per-frame InputSystem update). Keep it engine-level;
no OS focus faking. Then wire the semantic `ClientFrame.inputs` (forward/back/left/
right/jump) into that seam and validate held input per the phase-4 plan.

Sampling result: a forward/back stick test sampling `InputSystem+0x00..0x200` found
NO clean [-1,1] axis (that region is pointers/mixed int data; max|float| 3e38). The
axis is not in the InputSystem's first 0x200 bytes. Also, `InputSystem+0x1c` (the
0x2C8-stride controller array) showed no change over 1 s. Route not yet found;
next: trace `0x108A1290` / the per-frame InputSystem/physical-controller update to
locate where gamepad axes are written (candidate owners:
`engine::controller::PhysicalControllerManager` ctor `0x108A0BB0`,
`SlotManager` `0x108A1CA0`). Do not guess fields.

## Phase 4 - controller injection WORKS (engine-level, 2026-10-03 ~20:30)

Seam chosen: hook the engine's own **`XInputGetState`** import (IAT at Ghidra
`0x11332378`, ordinal 2), not the raw axis storage and not the win32 keyboard path.
- Prototype imports `XINPUT1_3.dll`; the only `XInputGetState` caller is the poll at
  `0x10649D90` (`XInputGetCapabilities` -> `XInputGetState` -> process state).
- `prototype_hook.cpp` overwrites the IAT pointer with `HookedXInputGetState`, which
  calls the original then, when active, overrides `sThumbLX/sThumbLY` and the A
  button from a synthetic state set by the bridge (`hook::setGamepadInput`).
- `applyInputsToEngine` maps `ClientFrame.inputs` (move_vector x/y, jump) to that
  state while `frame.active` (F7 on); clears otherwise. Focus-independent, no OS input.

Verification (forced-forward isolation test, `inject_test=forward`, no controller
input):
- F7 on -> Mercer walks forward on its own: pos z -13.8 -> -16.9 -> -22.9 -> ... ->
  -60.2, vel ~ -5.9, `changed=yes`, `source=PROTOTYPE`, no SIMULATED.
- This proves the engine-level gamepad injection drives real Mercer.

Open issue (focus gate): the forced-forward walking was observed at `fg=1`
(Prototype focused); at `fg=0` the character stayed idle even with injection active,
suggesting Prototype processes gameplay input only while focused. Next: confirm
whether input is focus-gated and, if so, bypass the gate (or inject below it) so GTA
can drive Prototype while Prototype is unfocused. Keep F7 forward-only meanwhile.

### Focus-gate diagnosis (2026-10-03 ~20:35)

- Instrumented the XInput hook with a call counter. At `fg=0` (GTA focused) with
  `padActive=1`, `xinput calls` rises ~80/s - so Prototype POLLS the pad unfocused.
- Yet at `fg=0` Mercer does not walk (velocity ~0); at `fg=1` (Prototype focused) the
  injected forward drives him. So the gate is DOWNSTREAM of the device read: the
  engine reads XInput but does not apply gameplay input while unfocused.
- `0x111CA914` (focus flag) is referenced only inside `EngineWindowFocus`
  (`0x1085E6D0`); `0x1131558C` (focus state: 3=focused, 1=unfocused) is read by
  `EngineService`. `EngineWindowFocus(p1)` on focus calls InputSystem update helpers
  (`0x107DF530/FE70/F810/F840`), i.e. input is bound to the focus transition.
- Next bounded step: find the exact gate (candidate: the input/InputSystem apply is
  part of a task that is skipped when `0x1131558C != 3`), then either (a) keep the
  focus state set while injecting (engine-level, but review side effects), or (b)
  inject below the gate (the character intention/action the sim applies even
  unfocused). Do not blindly force engine internals; verify unfocused input end to end.
  Revert `inject_test=forward` to the real per-axis mapping once the gate is solved.

### Option 2 (below-gate) - time-boxed, THEN fall back to option 1 (2026-10-03 ~20:45)

Below-gate investigation (time-boxed): traced `engine::CharacterIntentionBehaviour`
(vtable `0x10E87E4C`) and `engine::CharacterIntentionInputMap` (`0x10E6E268`). The
behaviour is driven by the engine message/behaviour system (methods are message
handlers such as `0x1091C580`/`0x1091C770`), not a clean device-independent
movement-intent vector that can be written directly. No low-pain below-gate seam
found within the time-box -> documented blocker, fall back to option 1.

Option 1 (pragmatic, engine API): call the engine's own `EngineWindowFocus(1)`
(export `0x1085E6D0`) while injection is active, so the engine treats gameplay input
as focused while GTA holds OS focus. This is the engine's focus-notification API (not
a memory patch, not OS focus stealing); simulation already runs unfocused.
Implementation: a throttled call from the XInput hook (game input thread) when
`padActive`. Validate: injection forward while GTA focused -> Mercer walks; neutral
-> Mercer stops; position flows to GTA; no SIMULATED. If side effects appear
(audio/render), gate or revisit. Keep F7 forward-only.

Option 1 RESULT: FAILED. With auto-enable + injection active and GTA focused,
`EngineWindowFocus(1)` (throttled 1 Hz from the input hook) did not change the engine
state - live read still `0x111CA914=0`, `0x1131558C=1` (unfocused). The engine
re-asserts unfocused (the exe calls EngineWindowFocus(0) and/or the state is
recomputed), so a periodic re-focus is overridden. Prototype stayed static at `fg=0`.

Also shipped this cycle: F7 no longer required - Mercer forward-only mode
auto-enables ~3 s after Story Mode gameplay is detected (`mercer: auto-enable`).

Status: unfocused GTA->Prototype input still NOT achieved. Options to revisit:
(a) neutralise the focus-loss path so the engine stays focused (more invasive;
weigh against "do not bypass invariants"); (b) inject below the gate (option 2,
buried in the behaviour/message system); (c) accept focused-only for now.
Keep the baseline and forward-only F7/auto mode.

### Option 1 refinement (hook EngineWindowFocus) - also FAILED (2026-10-03 ~21:00)

- Hooked `EngineWindowFocus` (`0x1085E6D0`) to drop `(0)` while injecting, and forced
  a one-time `EngineWindowFocus(1)` when injection starts.
- Live read then showed `0x111CA914 = 1` (engine focus flag forced ON) - yet
  Prototype STILL did not process input at `fg=0` (position static, `changed=no`).
- Conclusion: the gameplay-input gate is NOT the engine focus flag. The engine reads
  XInput and holds focus, but the input -> gameplay-intent step is still skipped while
  the window is unfocused. Option 1 (both variants) fails; option 2 seam not found.
- Also shipped: auto-enable forward-only mode ~3 s after Story Mode is detected.
- True blocker: input consumption appears tied to the OS/foreground state at a layer
  below the focus flag (or the exe's input dispatch), not reachable by these two routes.
  Revisit with a different approach (e.g. trace what calls the InputSystem per-frame
  and whether it is the exe or a focus-gated task; or accept focused-only).

## Step 1 DONE - real GTA stick mapping drives real Mercer (2026-10-03 ~21:17)

- Removed `inject_test=forward` from the deployed `prototype_headless.ini` (now the real
  per-axis mapping path). Restarted Prototype only (exact PID) and re-injected `dist\
  prototype_headless.dll` with `injector32.exe`; GTA V was relaunched (it had exited when
  Prototype was killed). GTA auto-reconnected (1 s backoff) and Mercer auto-enabled.
- Prototype save loaded; real source live (`source=PROTOTYPE`, pos (38.3,165.6,24.8)).
- Real stick mapping confirmed as CARRIED on the wire while GTA focused: `[proto] recv`
  showed genuine vectors - forward `(0,-1)`, left `(-1,0)`, right `(1,0)`, back `(0,1)`
  and smooth diagonals - i.e. NOT the forced-forward test.
- Gate reconfirmed: at `fg=0` (GTA focused) the same held stick left Mercer static.
- Focused drive confirmed (the step-1 goal): with GTA still sending `move=(0.00,-1.00)`
  while the human focused Prototype (`fg=1`), real Mercer moved (38.3,165.6,24.8) ->
  (35.4,165.8,28.0). Then across directions:
    left  move=(-1,0) -> vel=(-1.64,0,5.48)
    back  move=(0,1)  -> z 26.1 -> 9.1, vel z -5.79
    vertical y 165.6 -> 171.8 (stick held)
  All `changed=yes`, `source=PROTOTYPE`, no SIMULATED. The earlier "frozen forward" was
  geometry, not a stuck seam (a direction change resumed motion).
- NOTE: GTA keeps capturing + sending the controller while unfocused, so once the
  unfocused input gate is solved, takeover needs no GTA-side change.
- Baseline locked in: real GTA stick -> engine-level controller injection -> real Mercer,
  focused. Unfocused gate (section 7 above) remains the only blocker.

## Input mapping: axis inversion fixed + jump button identified (2026-10-03 ~21:30)

- Chain traced end to end:
  GTA `GET_CONTROL_NORMAL(30=LR, 31=UD)` -> `ClientFrame.inputs.move_vector`
  (`input_capture.cpp`) -> `hook::setGamepadInput` -> XInput `sThumbLX/LY`.
- Root cause of "forward walks backward": GTA reports the left stick in screen
  space - `MOVE_UD` is NEGATIVE for stick-up/forward (measured raw UD=-1 for
  forward), while XInput `sThumbLY` is POSITIVE for forward. The old code mapped
  them 1:1, so forward injected a downward stick.
- Fix at exactly ONE layer: `input_capture.cpp` now converts to the bridge
  semantic, analog-native convention (+x=right, +y=forward) by negating UD;
  `setGamepadInput` maps +y straight to `sThumbLY`. Semantic is documented in
  `protocol.hpp` (held actions are the per-frame bools, so no `_held` field needed).
- Three-layer logging added so any future inversion is pinned to one layer:
  `[input] gta raw LR/UD -> sem=(x,y) ...` (GTA side), `[inject] pad lx ly ...`
  (Proto side), and the existing `[proto] recv move=(x,y)`.
- Jump button identified empirically with a temporary probe: the hook reads a file
  `prototype_inject_button.txt` next to the game and forces one XInput button while
  injection is active. Forcing `A` launched Mercer vertically (y 33 -> 117 with the
  button held = a charged high jump); B gave a smaller rise (grab/climb); X/Y/LB/RB
  did nothing vertical. So **Prototype's jump (and charge) is the XInput A button**.
- GTA nuance: the controller A button sets BOTH `INPUT_JUMP`(22, tap) and
  `INPUT_SPRINT`(21, hold). A temporary attempt to OR the two into `jump` was REVERTED
  at the human's request (it did not fix jump in play and, more importantly, the hook
  was masking the physical A). The hook no longer clears the physical A button, so A
  works in Prototype directly again. (CORRECTED GOAL NOTE: the final architecture is
  true live passthrough with the control loop GTA controller -> bridge -> Prototype
  input injection -> REAL Mercer, so GTA->Prototype input mapping DOES matter long
  term; it is refined alongside workstream #1 (unfocused input), not by guessing.)
- Probe file and its read are TEMPORARY diagnostics - remove before shipping.
- These changes (input_capture jump OR; the probe) are built into dist where noted;
  the axis fix is already deployed and running. Confirm a rebuild before relying on
  the jump change.

## Startup architecture: GTA host first, Prototype guest second (2026-10-03 ~21:40)

- Roles (unchanged, now made explicit): GTA V is the HOST / visible game; Prototype
  is the GUEST / authoritative Mercer gameplay source. GTA renders/reproduces Mercer.
- Transport roles (unchanged): GTA's ASI is a reconnecting WebSocket CLIENT; the
  injected Prototype DLL hosts the WebSocket SERVER on 127.0.0.1:8080. This is the
  same host-client / guest-server shape as the Universal Modder Minecraft x GTA V
  passthrough (GTA script client <-> guest server) and is what makes startup order a
  non-dependency.
- `scripts\Start-Bridge.ps1` reordered to the documented Minecraft x GTA passthrough
  run pattern (host first):
    1. validate + deploy ASI + BattlEye off
    2. launch GTA V, wait for its process
    3. wait for Story Mode + ASI ready (tails gta_bridge.log for the new
       "story mode detected" line; only matches content appended after launch so a
       stale line cannot pass)
    4. launch Prototype, inject prototype_headless.dll, optional AutoLoadSave
    5. wait for the server port, then wait for the GTA client to connect
- Robustness (either process may start first; a restart recovers without restarting
  the other):
    - GTA client auto-reconnects (1 s backoff) and the server re-arms after a
      disconnect, so order/restarts are handled at runtime (verified earlier: GTA
      reconnected when Prototype was restarted).
    - The orchestrator detects already-running games and joins them instead of
      double-launching; if the IPC port is already up it skips Prototype
      launch/injection; missing Story Mode is a warning, not a hard failure.
- New orchestrator params: -GtaProcessName, -StoryModeTimeoutSec, -PeerTimeoutSec,
  -NoStoryModeWait, -SkipGtaLaunch, -SkipPrototypeLaunch. -AutoLoadSave etc. unchanged.
- IMPORTANT: this is orchestration/roles only. The verified real Prototype -> GTA
  state pipeline (position/heading/velocity, source=PROTOTYPE only), the
  auto-enable/forward-only dev behavior, and F7 semantics are UNCHANGED.

## Focus-gate RE: structure localized (2026-10-03 late, Ghidra pinned build)

Workstream #1 (GTA input -> real Prototype while GTA is focused). Static pass with the
Ghidra project (Query31..34 in `...\Temp\opencode\ghidra-tools\scripts\`), all addresses
Ghidra-base 0x10000000:

- `engine::controller::InputSystem` singleton: `0x107DF530` = get, ctor
  `0x107DFAD0` (sets `0x11283290`), destroy `0x107DF540`. Vtable `0x10E684C0` has
  4 virtuals: `[0]` dtor `0x107E0080`; `[1]` `0x107DF960` = per-frame update (bumps a
  counter at +0x38, then calls `(**(InputSystem+0x44)+8)` = PhysicalControllerManager
  update); `[2]` `0x107DFF50` = dispatch to a listener list at +0x4C; `[3]`
  `0x107E0400` = bind controller slot -> handle.
- Focus state `0x1131558C` (3=focused, 1=unfocused, 2=transitional, 0) is WRITTEN only
  by `EngineWindowFocus` (`0x1085E6D0`) and `EngineService` (`0x1085EB20`), and READ only
  by those two (Query31). Focus flag `0x111CA914` is touched only by
  `EngineWindowFocus`. => No gameplay code branches on the focus global directly; the
  gate is NOT a flag we can flip (matches the earlier forced-focus failure).
- `EngineWindowFocus` on any focus change also calls InputSystem handlers:
  `0x107DFE70` (zero every controller, via `0x108A0A20(...,0,...)`), `0x107DF810`
  and `0x107DF840` (reset per-controller records via `0x108A1290`).
- `GetForegroundWindow` is used only in window init `0x10647CC0`; not a per-frame gate.
- The XInput device poll (`0x10649EC0` -> `0x10649D90`) runs unfocused (verified
  live earlier, ~80 Hz), so the device layer is not the gate; the gate is downstream in
  the mapped-input -> player-intent path, or Prototype deliberately releases player
  control on focus loss.

Next step (bounded, dynamic): hook and count, at fg=0 vs fg=1, `0x107DF960`
(InputSystem update), `0x108A0A20` (per-controller apply), the XInput device poll, and
the character intention input map. That localizes where the input is dropped so we can
inject below it (keep the engine seam, no OS focus faking).

Dynamic probe result (2026-10-03 ~21:53): detoured `0x107DF960` (vtable[1]) with a
call counter. Over a run where the XInput device polled ~12,000 times, `inputUpdate=9`
total. => `0x107DF960` is NOT the per-frame input update; it fires only on rare
events. The per-frame input consumption is elsewhere. Combined with the earlier live
evidence (device polled unfocused; focus globals read only by the engine service), this
points at the PLAYER CONTROLLER being disabled/released on focus loss (or a per-frame
consumer we have not located), rather than the input device or a flag. Do not assume
`0x107DF960` is the seam. The GTA-first orchestrator change was validated this run
(GTA launched -> Story Mode detected -> Prototype launched+injected -> client connected).

## Bounded pass RESULT: no player-control disable on focus loss (2026-10-03 late)

Hypothesis: focus loss disables/releases the local player controller (a flag we could
keep set while injecting). Tested by following every branch of the focus-change path
(Ghidra Query35..39, pinned build, base 0x10000000).

Evidence - what the focus path actually does:
- `EngineWindowFocus` sets `0x1131558C` (3/1) and `0x111CA914`, then:
  - `0x10894830/d0`: `0x11317800` is `engine::OnlineAdvert`; +0x80 is an
    online-advert-update focus flag. NOT input. Dead end.
  - InputSystem handlers `0x107DFE70` -> `0x108A0A20(...,0,...)` (zero every
    controller) and `0x107DF810/FE840` -> `0x108A1290` (reset per-controller
    records). These run ONLY on the focus transition, not per frame.
  - `0x10877B00`: an event/message sender (time-based), not player control.
- `EngineService`'s param-gated call `0x10838B40(0,2,0)` is the engine TASK
  dispatcher (`0x108389D0`); `0x10838ED0` is the task/event pump. Not input.
- GameFlow pause lives at `engine::SimulationDriver + 0x88` (`0x10897DC0(1)` via
  `0x10836D10`, registered as `gameflow_Pause`). But `EngineService` only calls it
  when NEITHER `NoSleepOnLostFocus` NOR `windowed` is set - and our args.txt sets
  `NoSleepOnLostFocus`, so it is SKIPPED. Not our gate.
- `0x107DF960` (candidate InputSystem per-frame update) is not per-frame (9 calls
  total, earlier probe).

Conclusion: there is no clean "player controller active = false" state set on focus
loss that we can flip. Combined with earlier findings (device polled unfocused; focus
globals read only by the engine service; the engine focus flag forced ON still did not
re-enable input), the gate is NOT a player-control flag in the focus path - it is
below/around it at a layer we have not located (likely the exe's message/input
dispatch or an unlocated per-frame consumer). Per the agreed plan: STOP this pass, do
NOT escalate into another broad input search, and move on to the rendering workstream.

## Render workstream bring-up: D3D9 capture (2026-10-03 late)

Architecture target (from the Minecraft x GTA reference): guest Prototype exports
colour + mask + depth -> shared transport -> GTA ReShade add-on composites into GTA's
scene with GTA camera/projection + depth.

Facts and attempts:
- Prototype renders **Direct3D 9**: `prototypeenginef.dll` imports only
  `d3d9.dll!Direct3DCreate9` (IAT slot at engine+`0x1133242C`, orig `0x6AE716B0`).
- RenderDoc does NOT support D3D9, so a custom hook is required.
- Attempt 1 (inline-hook the COM Present/EndScene function addresses taken from a
  throwaway device): installed, but **crashed prototypef (0xc0000005)**. D3D9 COM
  prologues are not 5-byte hotpatchable -> installing a 5-byte jmp corrupted them.
  DO NOT inline-hook these functions.
- Attempt 2 (IAT-hook `Direct3DCreate9` + patch the created device's vtable in a
  `CreateDevice` hook): safe, but the engine creates its device BEFORE injection, so
  `CreateDevice` never fires afterwards -> the real device is never patched.
- Attempt 3 (current, safe): create a dummy device and patch its
  Present(17)/EndScene(42)/SwapChain Present(3) vtable slots. No crash, BUT the
  counters stayed `present=0 endscene=1 swappresent=0` while unfocused AND after the
  human focused Prototype -> the dummy vtable is NOT the game device's vtable
  (per-instance), or Prototype does not present through `IDirect3DDevice9::Present`.
- Current state: the safe vtable/IAT hooks are installed and harmless; the bridge and
  the real Prototype -> GTA state path are unaffected. Diagnostic `d3d9: calls` line
  logs the counters.

Next steps for the render workstream (not done):
1. Find the engine's live `IDirect3DDevice9*` (RE the pure3d render/context layer;
   candidate `0x107107F0` sets `0x11281390` = hwnd via GetWindowLongA) and patch
   ITS vtable, or use CreateDevice after forcing a device re-init.
2. Determine whether Prototype presents at all while unfocused (if it does not, the
   passthrough needs it to keep rendering in the background).
3. Mercer isolation: a mask for the player draw (stencil or a dedicated mask pass).

## Render recon DONE: live D3D9 device found, Present confirmed (2026-10-03 late)

Followed the ordered plan (find the object that owns the live device; do NOT widen the
hook surface). Ghidra Query40-44, pinned build, base 0x10000000:

- D3D9 init path: the engine calls `Direct3DCreate9` through a thunk `0x10A89FD0`
  (`jmp [IAT 0x1133242C]`), sole caller `0x1061BBC0`, which wraps the returned
  `IDirect3D9*` in a 0x10 object at `0x11276D40` (wrapper[0]=IDirect3D9*). The pure3d
  context singleton is `0x1127F350` (ctor `0x107103E0`, init `0x107107F0`; hwnd
  global `0x11281390`).
- **The live `IDirect3DDevice9*` is stored at `0x11276D38`** (engine+0x276D38):
  `0x106182C0` calls `IDirect3D9::CreateDevice` and stores the result there; released
  and zeroed in `0x10617BF0`. Confirmed by the many vtable calls on it across the
  pure3d DX9 layer (e.g. `GetAvailableTextureMem` = +0x10, `CreateTexture` = +0x5C).
- Runtime validation (in `prototype_headless/src/prototype_d3d9.*`): read the global,
  check vtable[0..2] are inside d3d9.dll, call GetCreationParameters/GetViewport/
  GetDeviceCaps. Live: device 0x16593100, vtable heap 0x1659605C, viewport 1920x1200,
  DeviceType 1 (HAL). All sane.
- The device vtable is PER-INSTANCE (heap). **Swapping the object's vtable pointer
  crashed prototypef (null call, 0xc0000005)** - do not swap. Patching the slot IN
  PLACE on the per-instance vtable is safe and is what we now do (no shared D3D9 memory
  touched).
- Intercepted slots in place: `GetViewport` (48) and `Present` (17). Result (live):
  `GetViewport` thousands/s and `Present` ~hundreds/s, both from ONE render thread id.
  => **Prototype DOES present while unfocused, and `Present` is the frame boundary.**
  No crash; the bridge + real Prototype->GTA state path are unaffected.

Next (render workstream):
1. At `Present`, grab the backbuffer (colour) - extend `prototype_d3d9.cpp` with the
   capture path (already prototyped as writeBmp32/captureFrame in earlier iterations).
2. Mercer mask: first a trivial diagnostic overlay, then determine the screen-space
   region of Mercer (stencil or a dedicated mask pass), then the occlusion mask.
3. Transport colour+mask+depth to the GTA ReShade compositor.

## Render capture stage DONE + depth/stencil found (2026-10-03 late)

Diagnostic render-capture stage built on the verified live device
(`prototype_headless/src/prototype_d3d9.cpp`, instance-local in-place vtable patch,
no ownership/lifetime changes; `GetX` only AddRefs then Releases):

- Runtime toggle (no restart): `prototype_diag.txt` next to the game; first token
  `capture` enables, anything else disables. Read every 500 ms on the bridge thread.
- At `Present` (throttled 2 s, render thread), when enabled, it reads the current
  backbuffer via `GetBackBuffer` + `CreateOffscreenPlainSurface(SYSTEMMEM)` +
  `GetRenderTargetData` + `LockRect` and writes `d3d9_frame.bmp`.
- Live surface report:
    backbuffer / render-target: 1920x1200 `X8R8G8B8` (fmt 22), **no MSAA**
    depth-stencil:            1920x1200 `D24S8` (fmt 75)  <-- full depth + 8-bit STENCIL
    viewport:                 1920x1200, minZ 0 maxZ 1
- Frame captured successfully (valid 1920x1200 32bpp BMP). No crash; bridge and the
  real Prototype -> GTA state path unaffected. Prototype presents while unfocused.

Implication: Prototype exposes a usable **D24S8** buffer, so Mercer can likely be
isolated via a stencil/mask pass or by identifying his draw submission - far cleaner
than screen-space colour segmentation. Next: find Mercer's draw path (Pure3D draw
submission) and implement a reversible "Mercer hidden" diagnostic.

## Render architecture recon: pass-based Pure3D (2026-10-03 late)

Looking for Mercer's draw submission (preferred over pixel segmentation). RTTI survey
of the DLL strings shows Pure3D renders through a **render-pass / pddi layer**, not via
direct `IDirect3DDevice9::Draw*` calls from game code:
- `pure3d::pddi::src\base\basecontext.cpp`, `pure3d::pddi\src\dx9\*` (dxdefaultpool,
  dxvertexdeclaration), `pure3d::pass\src\rendertargetmanager.cpp`,
  `pure3d::shadows\...shadowrendermanager.cpp`, `pure3d\src\context.cpp`.
- Pass types: `ProtoLitRootPass`, `ProtoMotherPass`, `ProtoColourMatrixPass`,
  `ProtoFogPass`, `ProtoTranslucentPassBase`, `ProtoBloomPass`, `ShadowDebugPass`,
  `Debug2DPass`/`Debug3DPass`, plus `RenderParams`/`PassDesc`/`SelectRenderParams`.
- `proto::ProtoRenderManager` drives passes (`pddiAntialiasMode` render events).
- The raw device (`0x11276D38`) is called through register-loaded vtable methods, so
  byte-matching `call [reg+off]` finds nothing; Draw* slots are vtable 81/82.
Next (bounded, next session): identify the character/main pass and the function that
submits the player Drawable's primitives (likely in `pddi::basecontext` /
`ProtoRenderManager`), then implement the reversible "Mercer hidden" by skipping only
that draw. The D24S8 stencil is the fallback/confirmation route.

## Mercer draw-path RE: heuristic dead end, Drawable path located (2026-10-03 late)

Goal: skip only Mercer's draw submission (reversible `mercer_hidden`) rather than
segment his pixels. Built a runtime draw-state diagnostic in `prototype_d3d9.cpp`
(instance-local in-place vtable patch): hooks `SetVertexShaderConstantF`(94),
`DrawPrimitive`(81), `DrawIndexedPrimitive`(82), `Draw*UP`(83/84), `SetTransform`(44),
`Present`(17), `GetViewport`(48). Toggle via `prototype_diag.txt` (off/capture/
mercer_hidden), no restart.

Findings:
- The engine does NOT use fixed-function `SetTransform(D3DTS_WORLD)` (worldSets=0);
  the world matrix is uploaded via vertex-shader constants.
- Heuristic: when an uploaded 4x4 constant matches Mercer's tracked position
  (either row-major m[12..14] or column-major m[3/7/11], within 1 unit, m[15]~1),
  stay "Mercer active" until another object overwrites that register, and skip all
  draws meanwhile. matchCount increments; matched register is `c0` or `c4` depending
  on the pass.
- RESULT (in-game, human-verified): **skipping those draws removes Mercer's TEXTURE but
  not his geometry** - his silhouette stays, untextured. => the matched draw is NOT the
  player geometry submission. The heuristic is a DEAD END for a clean hide. Do not
  pursue shader-constant/position matching further.
- Repeated on/off toggling: stable, no crash (good - the toggle + in-place patch design
  is sound; only the discriminator is wrong).

Static RE anchors for the real path (pinned build):
- `pure3d::Drawable::vftable` @ 0x10E55238 (methods 0x106E2A00, 0x106E2A10, 0x106E28C0);
  RTTI Type_Descriptor 0x110C6E18. Only 3 virtuals - render is driven by the pass/
  render-manager layer, not a Drawable virtual.
- `proto::ProtoRenderManager` render-event/Method vtables around 0x10DEB1B4..0x10DEB2C4
  (`ObjRenderEvent0/1/2`, `Method0/1`, `Closure0`); passes are `Proto*Pass`
  (ProtoLitRootPass, ProtoMotherPass, ...) via `pure3d::pddi::basecontext` +
  `pass::RenderTargetManager`.

Next (bounded): trace the character/main pass in `proto::ProtoRenderManager` to the
function that submits the player Drawable's primitives (the geometry draw), then hook
THAT function (or its Draw call) for a clean `mercer_hidden`, and reuse it for the
stencil mask. The D24S8 stencil remains the fallback.

## Geometry submission function FOUND: 0x1061FB40 (2026-10-03 late)

Continued the engine-side trace. Dynamic return-address capture in the D3D9 Draw*
hooks (raw caller logged once per unique address) yielded engine call sites
`0x1061FCFE` / `0x1061FCA9`, both inside **`0x1061FB40`** @ `0x1061FB40`
(__thiscall, virtual - its only xref is the vtable slot `0x10E34180`). This is the
actual geometry submission:

`0x1061FB40(deviceCtx /*arg1*/, arg2, primStream /*arg3*/, arg4)`
- Reads the material/state object: `stateObj = *primStream` (or `*(deviceCtx+0x664)`),
  then `stateObj->vtable[+0x10](...)` (begin/bind) and `[+0x18](state, ...)`.
- Binds the stream source via `0x11276D38->vtable[+0x1A0]`.
- Submits:
    non-indexed: `0x11276D38->vtable[+0x144](device, primType, 0, primCount)` = `DrawPrimitive`
    indexed:     `0x11276D38->vtable[+0x148](device, primType, baseVert, 0, numVerts,
                 startIndex, indexBuffer)` = `DrawIndexedPrimitive`
- primStream layout (int*): `+0x00` material/state ptr; `+0x04` (state helper);
  `+0x2C` index-buffer handle (0 => non-indexed path); `+0x34` primitive type;
  `+0x44`/`+0x48` counts; indexed offsets come from `0x1061F150`.

So the D3D9 `DrawPrimitive`/`DrawIndexedPrimitive` activity maps 1:1 to calls of
`0x1061FB40`, once per primitive stream, driven by the render pass that owns the
`0x10E34180` vtable.

NOT yet isolated: the discriminator that says "this prim stream is the player/Mercer".
The prim-stream struct does not directly expose a GameObject/Drawable identity, so per
the agreed rule I STOP here rather than add another heuristic.

Next (bounded): identify the class owning vtable slot `0x10E34180` (the pass/context
that iterates drawable streams and calls `0x1061FB40`), find the element list, and
the element -> `pure3d::Drawable`/GameObject link, so the player's stream can be
recognised structurally. Then a clean reversible `mercer_hidden` = skip only that
stream at `0x1061FB40`, and reuse it for the D24S8 stencil mask.

## Draw-chain above 0x1061FB40 verified (2026-10-03 late)

Continued the identity trace. Dynamic hook of 0x1061FB40 capturing its caller's
return address (naked thunk -> `_ReturnAddress`) plus static RE:

- `0x1061FB40` is **`pure3d::dxContext::vftable[1]`** (vtable base `0x10E3417C`,
  slot index 1). `pure3d::dxContext` ctor = `0x1061F410` (sets the vtable, zeroes
  fields through +0x1A3); dtor-ish `0x10622A50`. The dxContext SINGLETON is
  **`0x1127F354`** (used as `(**(code**)(*0x1127F354 + 4))` to submit streams).
- Callers of `drawPrimStream` (return-address capture): `0x106F3690`, `0x1095FA65`,
  `0x1095FEC1`.
  - `0x106F3690` -> `0x106F3630(builder)`: the GENERIC prim-stream submit. Builds a
    state block and calls `dxContext::drawPrimStream(builder+0xC, builder+0x10)`, then
    releases the temp. This is the per-Drawable/per-element submission wrapper; it has
    ~dozens of callers (the pure3d element renderers: 0x102D8170, 0x10779700,
    0x1077A630, 0x1075BF50, 0x1076EA30, ...). => the Drawable->stream link runs
    through `0x106F3630`.
  - `0x1095FA65` (`0x1095F9A0`) and `0x1095FEC1` (`0x1095FB30`) are PARTICLE system
    stream submits (`this+0x3554`, `+0x34C8`...). Not the character.
- So the verified chain is:
    element renderer (one of 0x106F3630's callers)
      -> 0x106F3630 (build/bind prim stream)
      -> dxContext::drawPrimStream = 0x1061FB40
      -> IDirect3DDevice9::DrawPrimitive/DrawIndexedPrimitive
  and the concrete object identity lives in `0x106F3630`'s `builder` (arg1) and its
  caller. Not yet attached to the player Drawable.

Next (bounded): hook `0x106F3630` to capture (a) its caller (`_ReturnAddress`) and
(b) its `builder` (arg1) + the material/state pointer; enumerate the callers and find
the one that renders the main character / player, then walk `builder` back to the owning
`pure3d::Drawable`/GameObject. Only then skip just the player's stream at
`0x106F3630`/`0x1061FB40` for the clean reversible `mercer_hidden`, and reuse that
boundary for the D24S8 stencil mask. Per the agreed rule, stopped at this strongest
verified call-chain finding rather than adding another heuristic.

## 0x106F3630 instrumentation: gameplay callers enumerated (2026-10-03 late)

Hooked `0x106F3630` (safe 6-byte prologue; builder in ECX) capturing caller return
address + builder + builder fields (+0x0C stream, +0x10 n, +0x64 owner). Runtime, in
gameplay (player at (18.9,33.2,37.6)), the ACTIVE callers are exactly 7:
  `0x102D1464` (0x102CFF50 - heavy vector/effect routine), `0x105A0700`
  (0x105A06F0), `0x1076EDFD` (0x1076EA30), `0x107ACC90` (0x107AC550),
  `0x108FD5A8` and `0x108FD68F` (FUN_108FDxxx), `0x10B89733`.
Key structural finding: the `builder` pointer is the SAME shared object
(`0x0B698910`) for all callers; only `builder+0x64` differs per caller and points into
static .rdata (0x110C70B8/0x110C70F0/0x110C710C). => `0x106F3630` is a shared
"flush" and the per-element/per-Drawable identity is carried by the CALLER (and the
element state it installs before flushing), NOT by the builder pointer.

=> To reach "player Drawable/GameObject" we must identify the character renderer among
those 7 callers and its element->Drawable link. Per the agreed rule, STOP here rather
than guess among the 7 or correlate by proximity.

Next (bounded): decompile the 7 callers (start with the ones that look like
character/skinned-mesh renderers), identify the main-character renderer, find how its
element links to a `pure3d::Drawable`/GameObject, then compare that GameObject handle to
the known player handle (from the ChaseCamera) - a DATA relationship, not a heuristic -
and skip only Mercer's stream at `0x106F3630`. Enumerate all of the player's streams
via that same relationship.

## 0x106F3630 caller identities (2026-10-03 late)

Decompiled/identified the 7 gameplay callers referenced by their containing functions
(no assert/source-path strings inside them, so subsystem can't be read off by name):
- 0x102D1464 -> 0x102CFF50 @ 0x102CFF50 (size 6678) heavy vector/effect math; single
  thunk caller (100385d2).
- 0x105A0700 -> 0x105A0330 @ 0x105A0330 (1007) references shader/texture names
  `y_tex`/`cr_Tex`/`cb_tex`/`a_tex` (YCrCb colour conversion; likely video/post effect).
- 0x1076EDFD -> 0x1076EA30 @ 0x1076EA30 (1050).
- 0x107ACC90 -> 0x107AC550 @ 0x107AC550 (2055) many material/technician callers
  (0x1075DB30/E660/E390/E910/F670, 0x107AD630, 0x107AE470...).
- 0x108FD5A8 & 0x108FD68F -> 0x108FD2E0 @ 0x108FD2E0 (1073) two call sites; callers
  0x108BCC50 / 0x108BC8B0.
- 0x10B89733 -> 0x10B891D0 @ 0x10B891D0 (1484) vtable callers (0x10EAF368/0x10EAF3A8).

None is self-evidently the character renderer, and the shared-builder finding means the
identity is in the caller/element state. Per the agreed rule, STOP rather than guess.

Next (bounded): body-RE 0x1076EA30 / 0x107AC550 / 0x108FD2E0 / 0x10B891D0,
following their element/object fields to a `pure3d::Drawable`/GameObject pointer, and
compare that GameObject handle against the known player handle (ChaseCamera+0x20) - a
DATA relationship. Then skip only the player's stream(s) at 0x106F3630 and reuse the
boundary for the D24S8 stencil mask.

## Body pass on 2 of 4 candidate callers (2026-10-03 late)

- `0x1076EA30` (caller 0x1076EDFD): IMMEDIATE-MODE line/debug drawer. Emits 4 lines
  via `0x102CBEC0 (thunk)(&vec,0,..)` after setting dxContext state
  (`0x1127F354->+0x90/+0x9c`), uses `arg1+0xC0` as the stream object, then flushes
  with `0x106F3630()`. NOT the character.
- `0x108FD2E0` (callers 0x108FD5A8/0x108FD68F): IMMEDIATE-MODE vertex-buffer writer.
  Takes a buffer `buf = *(0x1127F350 + 0x20)` and writes colour+position per vertex
  (`*(buf+0x20)+*(buf+0x28)`, counts at +8), using `arg1[0..4]` colour fields;
  sets up with `0x106F4100`/`0x106F3480`. Overlay/immediate style. NOT obviously the
  character.
- Note: because ALL device Draw* calls funnel through `0x1061FB40`, and its only
  non-particle caller is `0x106F3630`, the character MUST be submitted via a
  `0x106F3630` caller. Of the 7, the two examined are immediate/debug; the strongest
  remaining candidate for material/mesh (character) submission is `0x107AC550`
  (material/technician, many callers) and `0x10B891D0`.
- Per the rule: no guessing. Remaining body-RE: `0x107AC550`, `0x10B891D0`; if
  neither exposes a Drawable/GameObject pointer, trace ONE layer up from the function
  that supplies their element/object parameter (the pass that iterates elements).

## Remaining candidates are immediate-mode; character likely elsewhere (2026-10-03)

Body-RE of the last two strong candidates:
- `0x107AC550` (2055): immediate-mode/HUD drawer. Sets dxContext state
  (0x1127F354->+0x90/0x98/0x9c/0xa0/0xa8), copies matrices via 0x10614870/40/50,
  computes screen-space scale (`0x10D96678/x`), uses `arg1+0xC0` as the stream and
  `arg1+0xCC` as state, primitive flag `0x2021`, then 0x106F3630. NOT a character
  mesh submission.
- `0x10B891D0` (1484): large immediate-mode virtual method (callers are vtable slots
  0x10EAF368/0x10EAF3A8), same dxContext-state + matrix-copy shape.
- Pattern across ALL examined 0x106F3630 callers (0x102CFF50 vector/effect,
  0x105A0330 YCrCb video, 0x1076EA30 debug lines, 0x108FD2E0 immediate VB,
  0x107AC550 HUD, 0x10B891D0 immediate): they are immediate-mode / HUD / debug /
  particle / video - NONE is the character mesh submission.

CONCLUSION / NEW LEAD: `0x106F3630` (dxContext::drawPrimStream's caller) is the
IMMEDIATE-MODE path. The character (a static/skinned INDEXED mesh) is almost certainly
submitted by a DIFFERENT `pure3d::dxContext` virtual method (or a different device
Draw path) - not slot-1 drawPrimStream. We only hooked device Draw* and slot-1, so the
character's submit site was not captured. Next: enumerate the `pure3d::dxContext`
vtable (base 0x10E3417C) methods and find the STATIC/INDEXED-MESH submit that calls
`IDirect3DDevice9::DrawIndexedPrimitive` with a static index/vertex buffer, OR hook the
remaining device Draw* entry points and capture ALL engine callers (not just the
slot-1 path) to locate the character's distinct submit function. Then follow that
function's element/object fields to a `pure3d::Drawable`/GameObject and compare the
GameObject handle against the player handle (ChaseCamera+0x20).

(Also logged earlier: a device Draw* caller at 0x592D3A0C outside the engine image -
worth classifying; could be another module's D3D9 path.)

## Mesh (indexed) submit found: dxContext vtable slot [5] = 0x10621060 (2026-10-03)

Scanned every function referencing `0x11276D38` that loads a Draw* vtable slot. Found
additional device-Draw submitters besides the immediate 0x1061FB40:
- **`0x10621060`** (only xref = vtable slot `0x10E34190` = dxContext slot [5]): BATCH
  INDEXED-MESH DRAW. Signature `(int this /*ecx*/, int* elementArray /*arg2*/,
  uint count /*arg3*/)`. Loops `elem = *(elementArray + n*4)` over `count`, and per
  element: binds the element's stream/index buffer
  (`0x11276D38->+0x1A0(*(elem+0x24)+0xC)`), sets VS constants (+0x178), then calls
  **`IDirect3DDevice9::DrawIndexedPrimitive` (+0x148)** with element fields
  `elem+0x70` (prim type), `elem+0x78` (index count), `elem+0x7C`. After the batch it
  unbinds streams (+0x1A0(0)) and clears 8 streams (+400). => this is the STATIC/SKINNED
  INDEXED MESH path (character). Each element `elem` is a mesh/primitive object.
- `0x10623250` (xref slot `0x10E34184` = dxContext slot [2]) and `0x10623420`
  (slot ~[6]) are per-stream submits; `0x1062AA90`/`0x1062AC90` also DrawPrim.
- dxContext vtable (base 0x10E3417C) slots so far: [1]=0x1061FB40 (immediate
  drawPrimStream), [2]=0x10623250, [5]=0x10621060 (batch indexed mesh).

NEW LEAD / NEXT: hook `0x10621060` (safe prologue check) to capture `elementArray` +
`count` and the per-element mesh pointer `elem`; inspect the element struct
(`elem+0x00..`, `+0x24` stream, `+0x70/+0x78/+0x7C`) for a back-pointer to a
`pure3d::Drawable`/GameObject, and compare that GameObject handle against the known
player handle (ChaseCamera+0x20) - a DATA relationship. Then skip only the player's
element in the batch at 0x10621060 for a clean reversible `mercer_hidden`, and reuse
that boundary for the D24S8 stencil mask.

## 0x10621060 batch draw captured live (2026-10-03 late)

Hooked 0x10621060 (naked, patchLen 5: sub esp,0x44; push ebx; push esi) - dxContext
vtable slot [5], `__thiscall(dxContext, int* elementArray, uint count)`. Live in gameplay:

- self (dxContext) = 0x0B151580; elementArray = 0x0B98F0BC (same array across batches);
  counts observed 442, 63, 38 (different element lists/passes).
- Element struct fields (from dump):
    +0x00 = type id (1 or 2)   +0x04 = buffer/stream object ptr
    +0x08 = 0 (or ptr for type 2)  +0x0C = 0
    +0x24 = index sub-object ptr   +0x70 = prim type (ushort; 0 here)
    +0x78 = index count (0 -> computed)   +0x7C = draw count (e.g. 0x4B0/0x552/0x177C)
- The `self`/array/count are stable => 0x10621060 is a global batched mesh submit
  (all indexed meshes incl. characters) called by the pass; the player is one element.

Next (bounded): extend the element dump to +0x10..+0x60 to locate a Drawable/GameObject
back-pointer (look for a vtable-pointer'd object or a handle), then compare that object's
GameObject handle against the known player handle (ChaseCamera+0x20) - a DATA
relationship. Then, in the batch loop, skip only the element(s) whose identity maps to
the player (narrowest safe point: inside 0x10621060, per-element), and reuse that
boundary for the D24S8 stencil mask.

## Oracle / verification

- Logs are the oracle so far (both sides, 1 Hz telemetry). Logs are shared-read
  (`_fsopen(_SH_DENYNO)`) so they can be read while the games run.
- Scripted launch: `scripts\Start-Bridge.ps1` (optionally `-AutoLoadSave`).
- Not yet an automated in-game oracle (screenshot/measurement scene). Needed before
  claiming locomotion works.
- Circuit breaker: after ~3 identical failures on one problem, stop and change
  approach (we hit this repeatedly on the player-anchor hunt).

## Safety / hygiene

- Single-player only; never GTA Online. Start-Bridge writes `-nobattleye` to GTA's `commandline.txt`
  and never automates GTA's landing page.
- Kill by exact PID; never by name pattern.
- Never commit game files/decompiles. Decomp lives outside the repo.
- Don't auto-focus a game with an online mode while the human is active.
- Bridge server: `127.0.0.1:8080` only; browser handshakes (`Origin` header) refused (2026-10-06).
- Install footprint + undo steps: README "What this installs, and how to remove it". Changed outside
  the game folders: `settings.xml` `PauseOnFocusLoss` 1 -> 0, and a Defender exclusion on the repo.
- BACKUPS (2026-10-06; none were taken before the first modded launches):
  `%USERPROFILE%\Documents\IPC Bridging Projects\backups\2026-10-06-prototype-gta\`
  - `Prototype-saves\` = `Documents\Prototype` (profile + slots A-D). Older partial copy:
    `Documents\prototype save backup\` (profile + slot A, 2026-10-03).
  - `GTA-V-documents\` = `Documents\Rockstar Games\GTA V` (settings.xml, Profiles saves).
    `settings.xml.bak` there is probably the pre-`PauseOnFocusLoss` original.
  - Restore (games closed): `Copy-Item -Recurse -Force <backup>\Prototype-saves\* "$env:USERPROFILE\Documents\Prototype"`
    and the same for `GTA-V-documents\*` -> `Documents\Rockstar Games\GTA V`.

## Mesh element identity: +0x10..+0x60 dump -> player match -> per-element skip (2026-10-04)

Implemented the next bounded step on top of the captured `0x10621060` batch draw
(dxContext vtable[5]). The old naked entry hook was replaced by a real `__fastcall`
hook (same ABI trick as `Hooked3630`: this=ECX, scratch=EDX, then array/count on the
stack) so it can inspect and rebuild the batch before submitting it.

Ground truth (a DATA relationship, not a heuristic): added
`hook::playerGameObject()` and `hook::playerHandle()` in `prototype_hook.cpp`. They
expose the active ChaseCamera's `+0x20` follow handle and the GameObject* it
resolves to via the engine gen-rule table (`g_followObject`/`g_followHandle`, set
every `refreshPlayers`). This is the same player identity the position/heading path
already trusts.

In `prototype_d3d9.cpp`:
- `noteMesh21060` now dumps each of the first 4 elements' `+0x10..+0x60` (three
  log lines) for the first 3 batches, and logs `playerGo/playerDrawable/playerHandle`
  alongside.
- It scans ALL elements over `+0x10..+0x60` (bounded to while the offset is
  unknown) comparing each dword to the player GameObject*, Drawable*, raw handle,
  and to pointers whose vtable is engine::GameObject `0x10E686C0` (with `+0x20`
  handle == player handle) or pure3d::Drawable `0x10E55238`. Any match logs
  `PLAYER ELEMENT el[i] +0xOFF=... type=...` and learns `g_playerElementOffset`.
- With `prototype_diag.txt = mercer_hidden`, `Hooked10621060` rebuilds the element
  array (thread-local buffer) excluding every element whose learned-offset dword
  matches the player, and submits the filtered batch; otherwise it calls the
  original unchanged. Reversible via the toggle; narrowest safe point (per element).
- Telemetry line adds `mesh21060`, `playerOff`, `elMatches`, `elSkipped`,
  `elBatches`, `playerGo`.

Status: `prototype_d3d9.cpp` COMPILES clean (Win32). The dist link is blocked only
by the running game (LNK1104: `prototype_headless.dll` held by prototypef PID
15364) - close Prototype and rebuild to deploy. Awaiting an in-game run to read the
`PLAYER ELEMENT` offset, then confirm the `mercer_hidden` skip removes only Mercer's
mesh and reuse the boundary for the D24S8 stencil mask.

## RESULT: player element identity found = element world position (2026-10-04)

Ran the widened diagnostic in gameplay. Findings:
- The `+0x10..+0x60` direct-pointer window was empty, and the `DRAWABLE-vt` rule was
  a FALSE POSITIVE (it matched every Drawable; the character has no
  Attribute<Drawable>). Removed.
- The element struct carries the object's own WORLD POSITION as a float triple at
  byte `+0x5C` (el[0] dump: `+5C=C31493B0 +60=425AB254 +64=C2D5D007`). Verified:
  three player elements matched exactly -
  `PLAYER ELEMENT POS el[0..2] +0x5C=(9.15,33.81,-0.71) player=(9.15,33.84,-0.71)`.
  `g_playerElementOffset` learned `0x5C`; `elMatches=3` per batch (body parts).
- Identity is a DATA relationship: the element's stored position == the tracked
  player position (ChaseCamera follow target). Learned at runtime, no hardcoding.
- `Hooked10621060` in `mercer_hidden` rebuilds the batch excluding elements whose
  `+0x5C` triple is within 1.0 of the live player position, then submits it. Switched
  to fixed stack buffers (no `std::vector`/TLS) to avoid C++ runtime in the
  render-thread hot path (a prior run crashed in VCRUNTIME140 at the menu, before any
  mesh call; hardening removes that vector/TLS variable regardless).
- Live toggle (`prototype_diag.txt = mercer_hidden`): `mode=2`, `elSkipped=2724`
  over 681 batches (~4 elements/batch), `skipped=` (old heuristic) also non-zero.
  Reversible via the same toggle.
- HUMAN-CONFIRMED (2026-10-04): Mercer is "completely invisible" with `mercer_hidden`,
  clean and reversible (toggling back to `off` restored him). The per-element skip is a
  working Mercer-hide.
- Next: reuse this exact boundary for the D24S8 stencil mask (or a two-frame
  hidden-vs-shown diff) to produce a per-frame Mercer mask, then transport
  colour+mask+depth to the GTA compositor.

## Mercer matte RT extraction (2026-10-04)

Direction chosen (human): render ONLY the player's elements into a dedicated colour
render target (matte) at the Mercer-only draw boundary, plus GPU-side depth export
from the same boundary.

Implemented (mode `prototype_diag.txt = mercer_matte`, `kDiagMercerMatte`):
- On device hook, `ensureMatteTargets` creates a 1920x1200 `A8R8G8B8` render target
  (`g_maskRT`) and a `D24S8` depth-stencil (`g_maskDS`), stored with the live device.
- In `Hooked10621060`, when the mode is matte it splits each batch into the player's
  element(s) (position match at `+0x5C`) and the rest. It binds the mask RT+DS, draws
  ONLY the player elements, restores the pass's RT/DS, then draws the rest to the main
  RT (so the main frame has no Mercer). Reversible.
- At Present, `readbackMatte` copies the mask RT to system memory, counts
  alpha/colour coverage, writes `d3d9_mercer.bmp`, then `resetMatteTargets` clears the
  mask RT+DS for the next frame.

Verified live: `mode=3`, `matteBatches` rising (~3.5k over the interval),
`alphaPx == colorPx` (clean coverage), e.g. `alphaPx=55808` then `130969` as Mercer
moves. `d3d9_mercer.bmp` analysis: bbox `(898,368)-(1030,940)` = a single 132x572
character silhouette, ~46k covered px. The matte is working.

Next: GPU-side depth export from the mask depth-stencil (depth texture + resolve
pass to a readable colour RT), then transport colour+mask+depth to GTA.

## GPU-side depth export from the matte boundary (2026-10-04)

Implemented the depth half of the hybrid:
- `ensureMatteTargets` now creates the mask depth as a SAMPLEABLE depth texture
  (`D3DFMT_INTZ`, fallback `D24S8`-as-texture; plain DS if neither works) and a
  readable `g_depthRT`. Live: `depthFmt=0x5A544E49` (INTZ) created OK.
- At Present (throttled 1 Hz): `readbackMatte` (colour+alpha), then `resolveDepth`
  unbinds the depth texture from the DS, binds `g_depthRT`, and draws a
  fixed-function fullscreen quad sampling the depth texture (depth replicated to
  RGB), then `readbackDepth` writes `d3d9_mercer_depth.bmp` and logs min/max.
  `resetMatteTargets` clears mask RT+DS for the next frame.
- Verified live: `mode=3`, `depthFrames` rising, `depthMin=128 depthMax=255` (255 =
  cleared far background). Histogram of the depth BMP: background 255
  (~560k/576k sampled), a cluster at R=233..235 (~13k, the main colour-pass body),
  and a smaller cluster at R=128..129 (~2k, a depth-only pass that also renders the
  player's elements - e.g. a shadow pass - so its depth lands in the mask DS too).
  The matte BMP remains a tight 132x572 silhouette.
- CAVEAT: because every pass that draws the player's elements writes the mask DS,
  the exported depth can include a depth-only pass. For transport, select the
  colour/main pass (or keep the depth-only pass out) - a refinement, not a blocker.
- Toggle back to `off` restores normal rendering (Mercer visible, `mode=0`).

Next: transport colour (g_maskRT), coverage (alpha), and depth (g_depthRT) over the
IPC to the GTA compositor; pick the main colour pass for depth.

## Frame transport: shared-memory matte export (2026-10-04)

Implemented the Prototype-side transport, mirroring the Minecraft x GTA example's
`MCPassthroughFrame` conventions:
- New module `prototype_headless/src/frame_export.{hpp,cpp}`: creates a
  pagefile-backed mapping `Local\ProtoGtaFrame` (4096-byte header, 3 slots,
  max 2560x1440, `stride = 2 * w*h*4`). Per slot: colour RGBA8 (coverage in A) then
  depth float32, with a seqlock'd descriptor (seq, frame no., w/h, near/far/fov,
  flags) and a header publish counter + latest-slot.
- `prototype_d3d9.cpp` calls `frame_export::initialize()` in `install()` and, in
  `mercer_matte` mode at Present, `publishMatte(device)` copies `g_maskRT` (colour)
  and `g_depthRT` (depth, R channel) into the mapping. `exportFrames` added to
  telemetry.
- Verified live from an external Python reader (no in-GTA code yet):
  `magic=0x46544750 version=1 slots=3 stride=29491200 max=2560x1440`;
  latest slot valid, seq even, `1920x1200`, colour covered ~18k (sampled) with
  bbox `(834,358)-(1086,944)` = the Mercer silhouette. Transport is working.
- CAVEAT: depth over covered pixels is nearly flat (0.9216..0.9294) because the
  depth resolve target is A8R8G8B8 (8-bit). Next: resolve depth into an `R32F`
  target for usable precision, then build the GTA ReShade add-on + .fx compositor.

Reader used for validation (temp): `%TEMP%\opencode\protoframe.py`.

## R32F depth upgrade: full-precision player depth (2026-10-04)

Bounded upgrade of the depth half of the matte export. Everything else (bridge,
input, orchestrator, Present, RGBA8 matte) left unchanged.

### Format / resource flags
- Resolve target `g_depthRT`: `D3DFMT_R32F` (=114 / `0x72`), created with
  `IDirect3DDevice9::CreateRenderTarget(w, h, D3DFMT_R32F, D3DMULTISAMPLE_NONE, 0,
  FALSE, &g_depthRT, nullptr)`.
- Support is verified BEFORE creation with
  `IDirect3D9::CheckDeviceFormat(AdapterOrdinal, DeviceType, AdapterFormat,
  D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, D3DFMT_R32F)`; AdapterOrdinal/DeviceType
  come from `GetCreationParameters`, AdapterFormat from `GetAdapterDisplayMode`.
  On this RTX 3070 it returns S_OK (`R32F render target SUPPORTED`). Fallback is
  `D3DFMT_A8R8G8B8` (8-bit, old behaviour) if unsupported or creation fails.
- Mask depth source `g_maskDepthTex`: `D3DFMT_INTZ` (`0x5A544E49`), a sampleable
  depth TEXTURE (`CreateTexture(..., D3DUSAGE_DEPTHSTENCIL, D3DFMT_INTZ,
  D3DPOOL_DEFAULT, ...)`); its level-0 surface is used as the mask depth-stencil.

### Depth encoding / convention
- Window-space depth in `[0, 1]`, **0 = near plane, 1 = far plane**, NOT reversed Z.
- Sampling the INTZ texture returns depth in the `.r` channel; the resolve writes
  that `.r` verbatim into the R32F target (no quantisation).
- **Background value = 1.0 exactly** (the mask depth-stencil is `Clear`ed to 1.0 at
  `resetMatteTargets`; nothing drawn there). `readbackDepth`/the reader treat
  `depth >= 1.0` as empty/background and exclude it from "covered".
- Shared-memory flag byte = `1` (`zZeroToOne`, top-down rows, not reversed).

### Resolve shader / math
- Fixed-function fullscreen quad, no shader program: `SetVertexShader(NULL)`,
  `SetPixelShader(NULL)`, `SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1)`, viewport =
  mask size, vertices `(-0.5,-0.5)..(w-0.5,h-0.5)`, triangle strip (2 tris).
- Texture stage 0 `COLOROP/ALPHAOP = SELECTARG1`, `ARG1 = TEXTURE`; stage 1
  disabled; point sampling (MIN/MAG=POINT, MIP=NONE). The depth texture is unbound
  from the DS (`SetDepthStencilSurface(NULL)`) before being sampled.
- The formula is simply `out.r = tex2D(depthTex, uv).r` - a raw depth copy.

### Pass gating (depth-only/shadow exclusion)
- Only the **main colour pass** feeds the mask. In `Hooked10621060`, capture modes
  query `D3DRS_COLORWRITEENABLE`; if it is `0` (shadow / z-prepass) the player's
  elements are drawn normally into that pass's own target and are NOT redirected
  into the mask (counter `depthOnlySkipped`). This removed the previous extra
  depth cluster (~0.5) from the shadow pass.

### Readback timing & order (render thread, at Present, throttled 1 Hz)
`readbackMatte` (colour) -> `resolveDepth` (R32F) -> `readbackDepth` (float stats)
-> `publishMatte` (shared memory) -> `resetMatteTargets` (clear mask RT+DS). All
five read the SAME frame, so matte and depth are frame-locked and spatially aligned.
`resolveDepth` now saves and restores every RenderState/SamplerState/TextureStage/
texture/FVF/VS/PS/RT/DS/viewport it touches (no render-state leakage).

### Readback diagnostics (logged)
`d3d9: depth R32F WxH covered=.. min=.. max=.. range=.. hist=[8 buckets] samples=[5]`
and `d3d9: align matteBBox=(..) depthBBox=(..)`. `covered` counts pixels with
`depth < 1.0`; samples are 5 points down the covered bbox centre. Telemetry adds
`depthTexFmt`, `depthRtFmt`, `depthCovered`, `depthMin/Max`, `depthOnlySkipped`.
Runtime modes preserved; new `prototype_diag.txt = depth_diag` captures matte+depth
but leaves Mercer VISIBLE in the main frame (mercer_matte hides him).

### Verification (live)
- `depthTexFmt=0x5A544E49` (INTZ), `depthRtFmt=0x72` (R32F).
- `depth R32F covered=106414 min=0.897969 max=0.923825 range=0.025856`; later
  `covered=73431 min=0.917352 max=0.934924 range=0.017572` - real float variation,
  no longer a single 8-bit band. Final run:
  `covered=66217 min=0.914799 max=0.933997 range=0.019198
  hist=[6384 14192 12978 12496 7422 6582 5156 1007]` (histogram bucketed over the
  observed [min,max], so the body's depth spread is visible across all 8 buckets).
- `depthOnlySkipped` rises (e.g. 1702) -> shadow pass excluded.
- `depthCovered == mattePx` exactly (e.g. 72999 == 72999) and
  `matteBBox == depthBBox` exactly -> same frame, aligned.
- External reader (`%TEMP%\opencode\protoframe.py`): `frame=31 1920x1200`, colour
  bbox `(876,356,1058,978)`, depth bbox `(876,355,1059,978)`, covered 65754,
  `min=0.916026 max=0.934885 range=0.018859`, histogram spread across buckets.
- No crash; `prototypef` stayed alive through the test. Final mode left at `off`.

### Updated shared-memory layout (`Local\ProtoGtaFrame`)
Unchanged structure; only the depth layer semantics changed:
- header 4096: `+0 magic 0x46544750`, `+4 version`, `+8 header`, `+12 slots=3`,
  `+16 long stride`, `+24 maxW`, `+28 maxH`, `+32 long publish counter`,
  `+40 latest slot`, `+44 pid`.
- slot descriptor at `256 + 128*i`: `+0 long seq` (odd = writing), `+8 long frame`,
  `+16 long publish ms`, `+24 w`, `+28 h`, `+32 near`, `+36 far`, `+40 fov`,
  `+44 flags`, `+48/56/64 double x/y/z`, `+72/76/80 float yaw/pitch/roll`.
- slot data at `4096 + i*stride` = `layer` = `w*h*4`: **colour RGBA8** (coverage in
  A, unchanged) then **depth float32** (now copied verbatim from R32F; previously
  the A8R8G8B8 R channel quantised to 8 bits). `stride = 2 * 2560*1440*4 =
  29491200`.

## RESULT: R32F depth upgrade verified (2026-10-04)

Meets the bounded spec: CheckDeviceFormat gate + R32F RT; full-precision player
depth resolve; shadow/depth-only pass excluded via the colour-write gate; float
distribution logged (min/max/range/histogram/covered/samples); matte and depth
frame-locked and bbox-aligned; shared memory publishes unquantised float32 depth;
RGBA8 matte unchanged; modes preserved (+`depth_diag`); no crash / no state
leakage; runtime mode left at `off`. GTA ReShade compositor NOT started, per the
spec - this is the gate for it.

## GTA ReShade compositor: bring-up (steps 1-2) (2026-10-04)

Started the GTA-side stage. Incremental, per plan; Prototype exporter untouched.

Deps (not committed): ReShade 6.8.0 add-on headers fetched from GitHub into
`third_party/reshade/` (+ `ReShade.fxh`/`ReShadeUI.fxh`); `ReShade64.dll` (6.8.0
add-on build) extracted from `ReShade_Setup_6.8.0_Addon.exe` into a temp runtime
dir. ScriptHookV SDK already at `third_party/sdk/`.

New GTA-side project `gta_compositor/` (x64, added to the GTA CMake tree):
- `src/proto_frame.{hpp,cpp}`: non-blocking reader for `Local\ProtoGtaFrame`
  (maps read-only; seqlock per slot; validates magic/version, slots, stride,
  frame id, w/h; skips mid-write frames; returns layer pointers; `age_ms()` for
  stale detection; clean no-op when the producer is absent).
- `src/addon.cpp`: header-only ReShade add-on. DllMain spawns a retry thread that
  calls `reshade::register_addon` until ReShade is present (both are `.asi` loaded
  by the ASI loader, order not guaranteed). On `reshade_begin_effects` it reads the
  latest frame, uploads it into `PROTOCOLOR` (RGBA8) + `PROTODEPTH` (R32F) textures,
  binds them, and sets uniforms. GTA gameplay untouched; passthrough until enabled.
  Runtime diag file `proto_compositor.txt` (missing/`off` = passthrough; `color`,
  `matte`, `bbox`, `depth`) re-read ~2 Hz -> `ProtoDebug`.
- `shaders/ProtoPassthrough.fx`: stage-1 flat overlay. Debug modes 0 color
  (coverage-composited), 1 matte, 2 bbox outline, 3 depth tint. Full-screen rect
  for now (`ProtoRect = (0,0,1,1)`) - positioning waits for camera alignment.
- Built `dist/ProtoCompositor.asi` (x64, static CRT, no ReShade import lib).

Installed into GTA V: `ReShade64.asi` (add-on build), `ProtoCompositor.asi`,
`reshade-shaders/Shaders/ProtoPassthrough.fx` (+ `ReShade.fxh`/`ReShadeUI.fxh`),
`ReShade.ini` (effect search path + preset, overlay tutorial suppressed),
`ReShadePreset.ini` (`Techniques=ProtoPassthrough@ProtoPassthrough.fx`),
`proto_compositor.txt = color`.

VERIFIED (steps 1-2): `asiloader.log` loads `ProtoCompositor.asi` + `ReShade64.asi`;
`ReShade.log` shows `Registered add-on "ProtoCompositor" ... API version 20`,
`ProtoCompositor: registered with ReShade`, `Successfully compiled
'ProtoPassthrough.fx'`, and `[ProtoCompositor] ProtoCompositor: layers 1920x1200
created` - i.e. the reader opened the mapping and uploaded a real frame. GTA
reached Story Mode. No add-on/effect errors.

NEXT (step 3 visual oracle): confirm the transported Mercer silhouette is visible
in GTA via the flat overlay, then step 4 camera alignment (measure position/proj/
FOV/aspect/latency; do NOT assume the two depth/projection conventions match).

### STEP 3 CONFIRMED - transported silhouette renders in GTA (2026-10-04)

Human-confirmed: the Mercer silhouette appears in GTA via the flat overlay (it was
"flashing"). The flashing was the consumer's freshness gate (500 ms) being shorter
than the Prototype exporter's ~1 Hz publish interval, so `ProtoActive` toggled off
between frames. Fixed GTA-side (consumer only; exporter untouched) by widening the
fresh window to 2500 ms. Rebuilt/redeployed `ProtoCompositor.asi`; ReShade reload
log confirms `Registered add-on "ProtoCompositor" API version 20` +
`layers 1920x1200 created`. Overlay is full-screen stretched for now (`ProtoRect =
(0,0,1,1)`); correct screen placement is step 4 (camera alignment).

### STEP 3 - transport rate, menu crash fix, stale mapping (2026-10-04 late)

Human-confirmed the silhouette renders and now runs noticeably smoother. Follow-ups:

- Transport rate (Prototype side; required for a usable compositor feed):
  `HookedPresent` matte path was throttled to 1 Hz; split into a fast transport path
  (~30 Hz target, `>= 33 ms`) doing `resolveDepth` + `publishMatte`, and a heavy
  diagnostics path (BMPs, distribution, histogram) kept at 1 Hz. Consumer freshness
  window lowered to 300 ms. Measured ~10-20 publishes/s (limited by the synchronous
  readback, not the 33 ms cap).
- MENU CRASH (mitigated): running the matte pipeline at the main menu (matte mode
  active before a player exists) faulted prototypef in VCRUNTIME140 (0xc0000005 at
  VCRUNTIME140+0x161ee). The Present matte work now runs only when the player was
  actually drawn into the mask this frame (`g_maskDirty`, set in `Hooked10621060`
  when player elements are redirected). At the menu `0x10621060` never runs, so the
  mask is never touched. Not a root-cause fix - a bounded gate; worst case it only
  affects menu-time behavior.
- STALE MAPPING (fixed): the add-on cached the mapping view; after Prototype
  restarted, it kept reading the dead producer's section (the view alone keeps it
  alive), so the overlay went blank. `addon.cpp` now detects "no new frame for >2 s",
  closes the view and re-opens the named mapping; `protoframe::close()` resets its
  cached timestamps. Verified: the external reader saw the live producer
  (`published=1412`) while the add-on was stuck, then the fix restored the overlay.
- KNOWN LIMITATION: Prototype's synchronous `GetRenderTargetData` readbacks cause a
  visible frame-time hit in Prototype. Async/ring-buffer readback is a later
  performance step, not blocking step 4.

NEXT (step 4): camera alignment - read Prototype's and GTA's camera (position,
projection, FOV, aspect, viewport, rotation) and frame latency, and derive the
screen-placement transform. Do NOT assume the two depth/projection conventions match.

### STEP 4 - camera alignment: guest-camera investigation (2026-10-04)

GTA side already reads the game camera: `CAM::GET_GAMEPLAY_CAM_COORD`,
`GET_GAMEPLAY_CAM_ROT(2)`, `GET_GAMEPLAY_CAM_FOV` (in `gta_bridge/src/controller/
input_capture.cpp`), streamed to the guest in `ClientFrame.camera`. Near/far clip
(`GET_FINAL_RENDERED_CAM_NEAR_CLIP/FAR_CLIP`) still to add.

Prototype side: dumped the located `proto::ChaseCamera` instance (0x1AABCFF0) to
find the guest camera transform. Layout observed:
- +0x00 vtable `10DF29A4`; +0x14 and +0x1C heap pointers; +0x20 follow handle
  (`0x0000FFFF` at the menu, i.e. invalid -> no player);
- floats: +0x90=60, +0x94=1, +0x98=1.0, +0x9C=0.1 (near clip), +0xA4..+0xAC small
  values, +0x1E8=4.0, +0x288=4.0.
CONCLUSION: `ChaseCamera` carries clip/FOV-ish scalars but NO 16-float view/proj
matrix. The render view/projection is elsewhere - `proto::GameCamera` (vtable
0x10DF3F24) or the matrices the engine uploads to the VS constants (we already hook
`SetVertexShaderConstantF`). Next: capture the view/projection from the GPU constants
(projection block has m[15]=0; view is rigid m[15]=1 with the camera translation) or
locate the GameCamera global, then publish the guest camera pose in the frame
descriptor's currently-zero cam fields (+48/+56/+64 x/y/z, +72/76/80 yaw/pitch/roll).

CRASH NOTE: enabling `mercer_matte` during the menu/loading (before/while a player
exists) faults prototypef in VCRUNTIME140 (0xc0000005 @ +0x161EE); it is reliable in
gameplay. Current workflow: launch with `prototype_diag.txt = off`, enable
`mercer_matte` only once in gameplay. A stronger gameplay gate (require a stable
player/mesh feed before touching the mask targets) is still wanted.

Guest projection capture (GPU VS constants): added a one-shot diagnostic in
`HookedSetVertexShaderConstantF` that logs 4x4 blocks shaped like a D3D perspective
projection (m[15]==0, |m[11]|>0.5, m[3]==m[7]==0), once per register. In gameplay:
- `c0` = `[2000 0 0 0][0 2000 0 0][0 0 1 1][0 0 -0.01 0]` - projection-shaped but
  x=y=2000 (near-orthographic / likely a shadow or 2D pass, not the main gameplay
  perspective).
- `c16`, `c24`, `c28` = arbitrary-looking values (not clean projections).
No clean main-camera perspective matrix surfaced with this shape test, so the main
view/projection is either uploaded combined (view*proj, m[15]!=0), transposed, or
from a different register range. NEXT: locate `proto::GameCamera` (vtable 0x10DF3F24)
or capture the full constant uploads around the player's main-pass draw and identify
the view*proj there.

(At this point the flat overlay is re-enabled and stable in gameplay; matte
`exportFrames` climbing, `mattePx=90819`.)

Guest camera RE - recon + broader GPU capture (2026-10-04):
- Enabled the existing recon (`prototype_headless.ini: recon=proto::GameCamera,
  proto::ChaseCamera`). It found 8 `proto::GameCamera` and 5 `proto::ChaseCamera`
  verified instances (e.g. GameCamera trio 0x16D11C6C/8C/AC + a manager 0x171B4CC8
  with refs to several cameras). Dumped the first GameCamera vtable hit
  (`[camdump2]`, vtable 0x10DF3F24) - it did NOT show a clean view/proj matrix (the
  scan hit vtable-shaped data/embedded pointers, not the render camera record).
- Broadened the VS-constant capture: log any non-trivial `m[15]==0` block
  (projection OR combined view*proj) and any non-trivial rigid (`m[15]==1`,
  orthonormal 3x3) block with its translation, first meaningful upload per register.
  Result in gameplay:
    `[rigid] c0 t=(-0.25,15.03,-45.55) = Y-rot(0.970,0,-0.242 / 0.242,0,0.970)` ->
    a VIEW-matrix candidate (camera position ~(0,15,-45); player at ~(10,33,2)).
    `[proj] c0 = (2000,2000,1,-0.01)` (reappears) and large zero blocks c228..c252.
- CONCLUSION: the guest VIEW matrix is locatable (rigid c0 block whose translation
  is the camera, distinct from the player world matrix). The main PERSPECTIVE
  projection is still not identified - c0's 2000/2000/1/-0.01 looks like an
  ortho/shadow pass; the main projection may be transposed, combined, or in the
  zero-filled ranges. NEXT: correlate the register used by the player's main-pass
  draw with the view+projection uploads (log the constant calls in the frame window
  around a `g_mercerReg` match), or read the projection from the GameCamera manager's
  actual camera record.

STATE: flat overlay (step 3) stable; step 4 partial (guest view found, projection
pending). Prototype exporter crash-safety: enable matte only in gameplay.

Guest camera RE - VS-constant readback + decomp (2026-10-04):
- Added a one-shot readback of the live VS constant state (`GetVertexShaderConstantF`,
  c0..c255) at the exact moment a player world matrix is uploaded. Observed only
  `c0 = (2000,2000,1,-0.01)` and `c4 = (..,0.5,0.5)` non-zero; the rest of c0..c255
  empty. So the main camera's view AND projection are NOT held as plain VS constants
  at the player draw (Pure3D likely keeps them in the camera object and combines on
  the CPU, or uses a shader path we don't see as constants).
- `prototype-decomp-master` is METADATA ONLY (empty types/functions/data jsonl;
  annotations/types.h 161 bytes) - no camera source to read. The Ghidra `ProtoTest`
  project still exists at `%TEMP%\opencode\ghidra-tools\projects\ProtoTest`, and the
  existing `query*.out` files contain no `GameCamera`/`ViewMatrix` hits.
CONCLUSION: a clean guest view/projection requires either a new Ghidra pass over
`proto::GameCamera` (find its view/proj fields) or the pragmatic impostor route
(project the streamed player world position through GTA's camera and place/scale the
matte). The rigorous 6-DoF reprojection is blocked on the guest camera matrices,
which are not runtime-accessible via the cheap seams tried so far.

### STEP 4 (scaffolding): impostor placement (2026-10-04)

Per the human: temporary scaffolding, NOT final reprojection. Prototype exporter and
matte/depth transport unchanged.

- `gta_bridge/src/placement.{hpp,cpp}`: each `ScriptMain` tick projects the latest
  streamed Mercer world position through GTA's gameplay camera and writes the named
  block `Local\ProtoGtaPlacement` (magic 'PGTP'): screen UV, view distance, FOV,
  aspect, cam pos/rot, mercer world, frame id, timestamp, scale. Projection is a
  plain basis build from `GET_GAMEPLAY_CAM_COORD/ROT(2)/FOV` + `GET_SCREEN_RESOLUTION`
  (explicit and isolated, to be replaced by guest-camera reprojection later).
- `main.cpp`: stores the latest `ServerFrame.mercer_state.position` and calls
  `placement::update(...)` each tick. `gta_bridge.asi` rebuilt + deployed.
- `gta_compositor/src/addon.cpp`: reads the placement block, and computes the matte's
  coverage bbox (~1 Hz) from the colour alpha. Sets `ProtoValid`, `ProtoScreenUV`,
  `ProtoMatteCenter/Half`, `ProtoScale`, `ProtoDepth/Fov/Aspect/Latency`.
- `ProtoPassthrough.fx`: places the matte so its coverage box centre maps to the
  projected screen point (`muv = ProtoMatteCenter + (uv - ProtoScreenUV)/ProtoScale`).
  New `bbox` debug mode draws the projected point (cyan cross) + placed box outline
  (green). `color`/`matte`/`depth` unchanged.

VERIFIED live: bridge logs `placement: block ready`; Prototype streams
`[gta] recv ... pos=(9.9,33.2,2.7)`; add-on uploaded `layers 1920x1200`; Prototype
`mode=3 mattePx=72793 exportFrames=71`. The impostor overlay is live.

NOT true 6-DoF reprojection. Next: human observation + error characterisation
(constant offset? scale? FOV? rotation? latency? parallax?) per the plan, recorded
rather than compensated with constants.

### IMPOSTOR PLACEMENT WORKING (2026-10-04)

Human-confirmed: the transported Mercer silhouette now appears roughly over Michael
(GTA's player) with `proto_compositor.txt = color`. This is the impostor-scaffolding
milestone - the compositor pipeline (Prototype matte+depth -> shared memory -> GTA
ReShade add-on -> placed overlay) runs end to end.

Placement target changed from the streamed Prototype Mercer world position (which put
the matte "down the street") to GTA's own `PLAYER_PED_ID` position (the entity the
gameplay camera follows), per the human. `gta_bridge.asi` rebuilt/deployed
(197632 bytes). No cyan cross was seen because the mode file was still `color`
(bbox mode not active).

Next: switch `proto_compositor.txt` to `bbox` to see the projected point (cyan) +
placed coverage box (green), then characterise the residual error (offset/scale/
aspect/rotation/latency/parallax) while turning/pitching/moving. Still NO depth
occlusion and NOT final reprojection.

### IMPOSTOR ALIGNMENT DIAGNOSTIC (bbox) - measurement (2026-10-04)

Ran the bbox diagnostic (`proto_compositor.txt = bbox`) and captured the primary
screen (2048x1152, DPI-scaled from the 1920x1200 render) for programmatic
measurement (`%TEMP%\opencode\gta_shot.bmp` + `analyze_shot.py`):
- Cyan cross: full-frame plus, arms span the frame; intersection (max-density column
  x=1151, row y=262) -> **~ (1151,262) = 56% across, 23% down** in the capture.
  (Centroid 1049,381 differs because it averages both arms.)
- Green box: detection polluted by scene greenery/HUD; by construction the box is
  centred on the cross (boxmin/max = S -/+ MatteHalf*scale), so the compare that
  matters is cross-vs-Michael, not cross-vs-box.
- Method caveat: DPI-scaled capture vs 1920x1200 render -> exact UV mapping approx.
- PRELIMINARY READ: the projected point is upper-centre (~23% down); a GTA
  third-person player is normally lower-centre. If the cross sits above Michael, the
  error is a SYSTEMATIC VERTICAL/PROJECTION mismatch (FOV/axis/pitch convention or
  GET_GAMEPLAY_CAM_* convention), i.e. class (B)/(C), not a constant offset (A).
  Awaiting human confirmation of cross-vs-Michael before recording a firm signature.
- Still no tuning applied; transport/compositor unchanged.

### GTA-PROJECTION VALIDATED (custom == native) (2026-10-04)

Per the human: before blaming the guest camera, validate the GTA-side world->screen
projection. Added `GRAPHICS::_WORLD3D_TO_SCREEN2D` (native) alongside the custom
projection in `gta_bridge/src/placement.cpp`, stored both UVs in the placement block,
and drew a magenta native cross next to the cyan custom cross in bbox mode.
(NOTE: an initial `GRAPHICS::DRAW_MARKER` 3D marker crashed the bridge -
ScriptHookV.log "An exception occurred while executing 'gta_bridge.asi'"; removed.)

Read the placement block directly (`%TEMP%\opencode\placement.py`) instead of pixel
detection (which was noisy):
  screen(GET_SCREEN_RESOLUTION)=1280x720  active(_GET_SCREEN_ACTIVE_RESOLUTION)=2560x1440
  cam_pos=(-811.7,181.5,73.3)  cam_rot=(-13.2,0.0,128.2)  fov=50.0  aspect=1.7778
  world point = GTA ped via GET_ENTITY_COORDS(PLAYER_PED_ID, TRUE) = (-813.6,179.5,72.2), depth=2.91
  CUSTOM uv=(0.4173,0.6772)   NATIVE uv=(0.4175,0.6772)
  DELTA (custom-native) = (-0.0001,+0.0000) uv = (-0.4,0.0) px @ 2560x1440.
CONCLUSION: the custom GTA projection is CORRECT (sub-pixel agreement with GTA's own
native). The earlier -525 px pixel-detect discrepancy was a capture/detection artifact.
Projected UV (0.42,0.68) is lower-centre-left = normal GTA third-person player spot.

IMPLICATION: do NOT touch the GTA projection. The residual impostor error is
guest-vs-host (Prototype camera/FOV/scale) plus a real ASPECT/SCALE mismatch: GTA
renders 2560x1440 (16:9) while the Prototype matte is 1920x1200 (16:10). Class (B)/(C),
not (A). Next: characterise the scale/aspect term and/or return to guest-camera
reprojection. No tuning applied; transport/compositor unchanged.

### GUEST-CAMERA GHIDRA PASS - progress (2026-10-04)

Ran targeted Ghidra queries against the pinned `prototypeenginef.dll` (ProtoTest
project, `%TEMP%\opencode\ghidra-tools`, scripts Query57-61; outputs query57..61.out).

`proto::GameCamera` (vtable 0x10DF3F24) - 16 slots:
  [0] 0x10351540 (thunk)  [1] 0x1084D8D0  [2] 0x1084D8F0  [3] 0x103537E0 (thunk)
  [4] 0x1032A380 (thunk)  [5] 0x10351140 (thunk) (returns 7)  [6] 0x1084D920
  [7] 0x1084D930  [8] 0x1084D940  [9] 0x103512A0 (thunk)  [10] 0x10351570 (thunk)
  [11] 0x10351150 (thunk)  [12] 0x10351160 (thunk)  [13] 0x10324C30 (thunk)
  [14] 0x10351190 (thunk)  [15] 0x10351130 (thunk).
- Ctors / vtable writers: 0x10351120 (direct; sets `proto::GameCamera::vftable`
  then 0x1084DAA0), 0x10351790 (with param; 0x1084D9E0 -> vftable ->
  0x1084D920(param) -> 0x10351570 (thunk)).
- 0x1084DAA0 sets the vtable to `engine::camera::Camera::vftable` (i.e. GameCamera
  derives from `engine::camera::Camera`) and calls 0x1084D8F0 + 0x106E2920.
- 0x1084D920(this, v) = `*(this+0x10) = v`. 0x1084D8D0/f0 call
  0x107DDB70 (returns singleton `0x11283258`) then 0x107DDF30 / 0x107DDF80.
- Camera manager pair (slots list): 0x107DDF30(manager, camera) registers a camera
  into an array at `manager+0x10` (end +0x14, max +0x1c, counter +0x28), storing the
  slot index at `camera+0x3c` and a value at `camera+0x40`; 0x107DDF80 unregisters
  via `camera+0x3c`. 0x103512A0 clears `this+0x4c`.
- 0x11283258 (the GameCamera/singleton getter target) users: 0x107DDB30 (release:
  calls vtbl[2](1) and nulls it) and 0x107DE860 (list/allocator; 0x1063A8D0 alloc).
- Base-class thunk targets 0x10351540/537e0/2a380/51140/24c30 are trivial
  (dtors/getters/clear) - NO view/projection matrix here.

CONCLUSION (bounded): `proto::GameCamera` is a thin behaviour over
`engine::camera::Camera`; the render view/projection is NOT held in the GameCamera
class methods. It is built/consumed in the render module (the `engine::camera::Camera`
base or the main pass). The RTTI name `engine::camera::Camera::vftable` is not in the
Ghidra symbol table (getSymbols found 0), so the base vtable must be located by
scanning the image for the run of FUN_1035xxxx pointers, or by reading the reference
written in 0x1084DAA0.

NEXT (Ghidra): (a) resolve the `engine::camera::Camera` base vtable address (scan for
a slot run matching the FUN_1035xxxx targets, or read the data ref in 0x1084DAA0);
(b) decompile its matrix/projection builders; (c) trace into the main world/character
pass (already bounded: Mercer = 0x10621060) to confirm the exact view*proj used;
(d) verify against a known Prototype world point + its observed screen position.
RUNTIME CLUES already in hand: ChaseCamera holds fov~60 (+0x90) and near~0.1 (+0x9C);
GPU VS constant `c0` sometimes carries the rigid view matrix (translation = camera,
e.g. (-0.25,15.03,-45.55)). No changes made to GTA projection / transport / identity /
overlay. Aspect 16:10->16:9 correction deferred to the real reprojection.

### GUEST-CAMERA GHIDRA PASS - render-view object found (2026-10-04)

Resolved the base vtable: `0x1084DAA0` writes `*arg1 = engine::camera::Camera::
vftable` at data address **0x10e70e00** (Query62). Slots: [0]0x1084DB50 [1]0x1084D8D0
[2]0x1084D8F0 [3]0x1084D970 [4]0x1032A380 (thunk) [5]0x1084D910(=6) [6]0x1084D920
(=this+0x10=v) [7]0x1084D930 (=this+0x20=v) [8]0x1084D940 (=this+0x2c=v)
[9]0x1084D950 [10]0x1084D980 [12]0x1084DB20 [13]0x1084DB30.

The transform flows into a RENDER-VIEW object (Query63/64):
- `0x1084D980(camera)`: if `camera+0x14 != 0` -> `0x106DCE40(&0x111BB9E0)`.
- `0x106DCE40(view, xform)`: copies `xform` into `view+0` and `view+0x90` (64-byte
  copies via 0x100600B0 (thunk) = two 4x4 matrices), then `0x107CF530(view)`.
- `0x106DD2B0(view, fov, flag)`: FOV setter - stores `view+0x1c = fov`, computes
  `view+0x14 = 2*atan(fov)` (or `fov*const`), aspect scale at `view+0x28/+0x2c`,
  then `0x106DC940(view)`.
- `0x106DC940(view)`: builds a cos/sin matrix at `view+0x30..0x4c` from the fov
  angles at `view+0x14/+0x18`.
- `0x107CF530(view)`: matrix-vector transform updating `view+0x30/+0x34/+0x38`
  (camera position extraction from the matrix).
- `0x111BB9E0` is read by render functions 0x107EFC20, 0x1028AB90, 0x100727F0,
  0x107F2CC0, 0x10949930.

CONCLUSION: the render camera/view lives in a single object addressed via the engine
global **`0x111BB9E0`** (engine RVA 0x11bb9e0), holding two 4x4 matrices (`+0x00`
and `+0x90`), FOV fields at `+0x14/+0x18/+0x1c`, an aspect-scaled FOV at `+0x28/+0x2c`,
and a frustum/rotation block at `+0x30..0x4c`. The `engine::camera::Camera` behaviour
pushes its world transform + fov into it each frame.

NEXT (concrete runtime verification): read engine+0x11bb9e0 (the render-view object),
dump `+0x00` and `+0x90` (two 4x4s), `+0x14/+0x18/+0x1c/+0x28/+0x2c`, and `+0x30..0x4c`;
identify which matrix is the view (rigid, translation = camera) vs projection
(perspective: m[15]=0, m[11]=+/-1); convert a known Prototype world point through
view*proj and compare to its screen position in the matte (validating the convention);
then expose the verified camera/view/projection in the frame descriptor. Still no
changes to GTA projection / transport / identity / overlay; aspect correction deferred.

### RUNTIME CHECK: 0x111bb9e0 is NOT the render view (2026-10-04)

Dumped engine+0x11bb9e0 at runtime (Prototype `[rv]`, one-shot): value at the global
is 0x3F800000 (1.0f) and the memory is an IDENTITY matrix at +0 followed by a COLOR
TABLE (FF8B0000, FFFF0000, FF00FF00, FF0000FF, FFFF00FF, ...), +0x90 also colors, and
a pointer array at +0xF0. So 0x111bb9e0 is a default identity/color constant block,
NOT the render camera. The earlier `0x1084D980 -> 0x106DCE40(&0x111BB9E0)`
reading was misleading (the param-1 there is a scratch/constant, and 0x106DCE40's
real this/ECX comes from the 0x100600B0 (thunk) calls). Lead RETRACTED.

Refined next step (static): find the true render-view INSTANCE - decompile the CALLERS
of the FOV setter `0x106DD2B0(this, fov, flag)` and of `0x106DC940`/`0x107CF530`;
each caller's `this` is a live render-view object. Also decompile the thunk target
`0x100600B0` (the 4x4 copy) to learn the object's matrix layout. Then dump that
instance at runtime (two 4x4s, FOV fields) and validate against a known world point.

STATUS of the Ghidra pass: camera CLASS hierarchy + transform-push helpers located
(GameCamera/engine::camera::Camera, 0x106DCE40, FOV setter 0x106DD2B0, matrix
builders 0x106DC940/0x107CF530), but the specific render-view instance/global is
not yet identified with a verified view/proj. No verified guest camera data exposed
yet; frame descriptor unchanged. GTA projection / transport / identity / overlay
untouched.

### GUEST-CAMERA GHIDRA PASS - view-setter callers (2026-10-04 continued)

Callers of the FOV setter `0x106DD2B0`: 0x1073A1D0, 0x108510D0, 0x1073A300,
0x108D53A0, 0x1084EF00. `0x1084EF00` is the `engine::camera::DramaticCamera`
ctor: sets `engine::camera::DramaticCamera::vftable`; allocates a **0xf0-byte** object
(`0x107DEF70 (thunk)(0xf0)` -> `0x106DD480()`) stored at ctor+0x4a, and a 0x120-byte
object (`0x107B43C0()`) at ctor+0x49; then `0x106DD2B0(<view>, 0)` (FOV),
`0x106DCE40(&0x111BB9E0)`, `0x107B5170(ctor[0x4a])`, `0x107CEAE0()`.
- `0x106DD480` (the 0xf0 factory) is the strongest render-view candidate: 0xf0 bytes
  matches the layout (matrices at +0x00 and +0x90, FOV at +0x14/+0x18/+0x1c,
  aspect at +0x28/+0x2c, frustum at +0x30..0x4c). `0x106DC940`'s callers
  (0x106DD2B0/d220/d190/d160) are the fov->matrix builders in the 0x106ddxxx family.

NEXT (static, precise): decompile `0x106DD480` (the 0xf0 view factory) and its
vtable to get the exact render-view field layout; decompile `0x100600B0 (thunk)` (the
4x4 copy) to confirm the matrix stride/convention; then find the global/singleton
holding the active view (the `_DAT_10deb1c0` used in the DramaticCamera ctor, near the
`ProtoRenderManager` vtables ~0x10DEB1xx). Then runtime-dump that object and validate
the view/proj against a known world point. STILL no verified guest camera data
exposed; frame descriptor, GTA projection, transport, identity and overlay unchanged.

### RENDER CAMERA FOUND: pure3d::Camera (2026-10-04)

`0x106DD480` (the 0xf0 factory from the DramaticCamera ctor) sets
`*arg1 = pure3d::Camera::vftable` -> the render camera is a **`pure3d::Camera`
object (0xf0 bytes)**. Ctor initializes: `+0x10`(byte)=0, `+0x14=+0x18=0`,
`+0x1C=+0x20=0x10D946E0`, `+0x24=0x10D977E4`, `+0xE8=+0xEC=0`; then 0x106DC810,
0x107CEAE0 x2, 0x106DD190(0x10D95D54).
`0x100600B0(dst, src)` = plain **16-float (4x4) copy** (confirms two 4x4 matrices are
copied by 0x106DCE40 into the view struct at `+0x00` and `+0x90`).
FOV/matrix helpers on this object: `0x106DD2B0` (FOV -> `+0x14/+0x18`, fov param
`+0x1c`, aspect `+0x28/+0x2c`), `0x106DC940` (builds cos/sin frustum block
`+0x30..0x4c`), `0x107CF530` (matrix-vector update of `+0x30/+0x34/+0x38`).

STATUS: the RENDER CAMERA CLASS is identified (`pure3d::Camera`, factory
`0x106DD480`, 0xf0 bytes; matrices at +0/+0x90; FOV fields +0x14..+0x2c; frustum
+0x30..0x4c). Still to do: (1) read `pure3d::Camera::vftable` to resolve class funcs;
(2) find the global/singleton holding the ACTIVE pure3d::Camera (the DramaticCamera
ctor passes `_DAT_10deb1c0` to the FOV setter; also check `ProtoRenderManager` ~
0x10DEB1B4..); (3) runtime-dump that object and validate view*proj against a known
world point (matte screen position); (4) expose in the frame descriptor. No verified
camera data exposed yet; GTA projection/transport/identity/overlay unchanged.

`pure3d::Camera::vftable` = **0x10E54E94** (the vtable data ref written by the ctor
`0x106DD480` at `106dd499`; the other refs there are float constants
`0x10d946e0`/`0x10d977e4`/`0x10d95d54`). Next: dump the 0x10E54E94 slots; scan
Prototype memory for a `pure3d::Camera` vtable instance (the 0xf0-byte active camera);
read its view/proj matrices (`+0x00`, `+0x90`) and FOV (`+0x14..`); validate against a
known world point's screen position in the matte; then expose in the frame descriptor.

### RUNTIME pure3d::Camera dump - offsets wrong (2026-10-04)

Scanned Prototype memory for the `pure3d::Camera` vtable (0x10E54E94) and dumped the
first instances (`[p3d]`). Menu-time instances looked like DEFAULT cameras:
  +0x14=+0x18=3FC90FDB (pi/2), +0x1C=3F800000 (1.0), +0x20=3C23D70A (0.01 near),
  +0x24=447A0000 (1000 far), +0x28=+0x2C=3F800000; the 16 floats from +0x90 were an
  IDENTITY 4x4. Gameplay-gated re-dump returned garbage/pointer-looking values and
  false positives (the vtable bytes appear inside other structures), and the game was
  still at menu/loading (mesh21060=0). So:
- The `+0x00/+0x90` two-4x4 layout belongs to `0x106DCE40`'s separate "view" struct,
  NOT to `pure3d::Camera` (whose +0x00 is the vtable and +0x90 read as identity).
- The live render view/proj is therefore on that OTHER struct (the one `0x106DCE40`
  fills), or computed per-pass - not directly on the pure3d::Camera object I scanned.

STATUS: the Ghidra pass mapped the camera class hierarchy and located the render camera
CLASS (pure3d::Camera) + its factory/vtable and the transform-push path, but the exact
LIVE view/projection storage was not verified. To finish: (1) find the object
`0x106DCE40` actually writes (its `this`/ECX) and where the ACTIVE one lives (the
DramaticCamera ctor passes `_DAT_10deb1c0`; also the `ProtoRenderManager` pass ~
0x10DEB1B4); (2) runtime-dump THAT buffer and read the two 4x4s; (3) validate a known
world point -> view*proj -> matte screen position. No guest-camera data exposed yet;
GTA projection/transport/identity/overlay and the aspect correction all untouched.
(Prototype left running normally; `prototype_headless.dll` includes the temporary
`[camdump]`/`[camdump2]`/`[rv]`/`[p3d]` diagnostics - remove before shipping.)

`0x10DEB1C0` RETRACTED too: runtime dump = an aspect-ratio + debug-string data table
(3FE38E39=1.7778, 3FCCCCCD=1.6, 3FAAAAAB=1.3333, "ShowDebug..."), not the render view.
The decompiler's `0x106DD2B0(_DAT_10deb1c0, 0)` arg attribution was misleading.

### NEXT METHOD (dynamic - decisive): hook 0x106DCE40 / 0x106DD2B0

Static leads are exhausted (two candidate globals retracted). The reliable way to
recover the LIVE render-view buffer and its two 4x4s:
1. Inline-hook `0x106DCE40` (and/or the FOV setter `0x106DD2B0`) on the pinned
   build (engine+0x06dce40 / +0x06dd2b0), capturing the `this` pointer (ECX) once per
   frame; that IS the live view struct.
2. Read `this+0x00` and `this+0x90` (two 4x4s per 0x100600B0) and the FOV fields
   `this+0x14/+0x18/+0x1c/+0x28/+0x2c` at runtime.
3. Identify which 4x4 is the view (rigid, translation = camera) vs projection
   (perspective m[15]~0, m[11]~+/-1); convert a known Prototype world point through
   view*proj and compare to its matte screen position (validate the convention).
4. If it holds up, publish the guest view+projection in the frame descriptor.
This uses the same safe inline-hook machinery already used for the D3D9/mesh hooks.
No guest camera data exposed yet; GTA projection / transport / identity / overlay and
the 16:10->16:9 aspect correction remain untouched.

### GUEST RENDER CAMERA CAPTURED (2026-10-04) - fields decoded

Implemented the dynamic capture: inline-hook `0x106DCE40` (engine RVA 0x06DCE40;
prologue `mov eax,[esp+4]; push esi`, 5-byte patch; ECX = the live render-view object).
`HookedViewPush` stores ECX; `dumpViewOnce` reads it. Hook installs OK
(`render-view push detour installed=1`) and fired once the player was in gameplay.

Live object (pure3d::Camera, e.g. 0x1AA60740) dump decoded:
  +0x00 vtable (10E54E94); +0x04.. ints.
  +0x14 = HORIZONTAL FOV (rad)  3FA5959F = 1.293 -> 74.1 deg
  +0x18 = VERTICAL FOV (rad)    3F61C9C5 = 0.882 -> 50.5 deg
  +0x1C = ASPECT                3FCCCCCD = 1.600  (matches Prototype 1920x1200 = 16:10)
  +0x20 = NEAR                  3E99999A = 0.3
  +0x24 = FAR                   45EA6000 = 7500.0
  +0x28 = tan(hfov/2)           3F41541D = 0.7556
  +0x2C = tan(vfov/2)           3EF1A924 = 0.4721
  (check: atan(0.7556)=37.1 -> hfov 74.1 deg; atan(0.4721)=25.3 -> vfov 50.6; tan ratio 1.6 = aspect. Consistent.)
  +0x90 = a rigid 4x4 TRANSFORM (rows 0..2 orthonormal basis, row 3 translation,
  m[15]=1). The one-shot dump caught it mid-load at translation (10.71,34.43,2.93).

So the guest camera is: projection params (hfov/vfov/aspect/near/far) + a rigid world
transform (+0x90). This is the render camera state the Ghidra pass was after.

REMAINING (verify + expose): the dump runs once; re-dump periodically to correlate
`+0x90` (and whether it is the camera or the followed object) with the live player
position on the SAME frame (the one-shot value (10.7,34.4,2.9) did not match the
current player (-78,178,107), so it was a load-time frame). Then compute the view
(inverse of +0x90 basis) + projection (from the fov fields) and publish in the frame
descriptor; final reprojection (with the 16:10->16:9 correction) comes after. No
changes to GTA projection / transport / identity / overlay. Temporary diagnostics
(`[camdump]`/`[camdump2]`/`[rv]`/`[p3d]`/`[view]`) still in prototype_headless.dll -
strip before shipping.

### GUEST CAMERA VALIDATED (2026-10-04)

Made the `[view]` dump periodic (2 s) with the player position on the same line, so
the camera transform could be correlated. Same-frame sample:
  player = (138.35, 202.42, 4.78)
  view object +0x90 translation = (139.70, 202.59, 7.21)  -> ~2.8 m from the player
  (behind/above) = a chase camera; orthonormal basis.
  projection: +0x14 hfov=1.294 rad (74.1 deg), +0x18 vfov=0.900 rad (51.6 deg),
  +0x1C aspect=1.6, +0x20 near=0.3, +0x24 far=7500, +0x28 tan(hfov/2)=0.856,
  +0x2C tan(vfov/2)=0.535 (ratio 1.6 = aspect; consistent).
CONCLUSION: `pure3d::Camera+0x90` IS the live camera WORLD transform (row-major,
orthonormal basis rows + translation = camera position), and `+0x14..+0x2C` are its
projection params. The guest render camera is RECOVERED and validated against the
player. Convention recorded: aspect = 1.6 (16:10) matches the 1920x1200 render.

NEXT: (1) expose camera position/orientation + hfov/vfov/near/far/aspect in the frame
descriptor (alongside matte/depth); (2) derive the view matrix (inverse of +0x90 basis)
and the projection matrix; (3) implement true reprojection of the matte using the
guest camera -> GTA camera, including the 16:10->16:9 aspect handling (no baked
impostor constant). No changes yet to GTA projection / transport / identity / overlay;
the flat overlay and impostor scaffolding remain. Strip the temporary `[camdump]`/
`[camdump2]`/`[rv]`/`[p3d]`/`[view]` diagnostics before shipping.

### GUEST CAMERA IN THE FRAME DESCRIPTOR (2026-10-04) - steps 1+2 done

(1) Extended the transport: slot descriptor 128 -> **256 bytes**
(`prototype_headless/src/frame_export.{hpp,cpp}` and `gta_compositor/src/proto_frame.*`).
New slot-descriptor fields: `+88 float aspect`, `+128 float view[16]`, `+192 float
proj[16]` (row-major), plus the existing `+48/56/64` camera x/y/z and `+32/36/40`
near/far/fov.
(2) `prototype_hook` exposes the recovered camera: `cameraWorldMatrix()` (render-view
object `+0x90`, row-major world transform), `cameraProjectionParams()` (hfov `+0x14`,
vfov `+0x18`, near `+0x20`, far `+0x24`, aspect `+0x1C`), and `renderViewObject()`.
`prototype_d3d9::publishMatte` derives view = inverse of the rigid world transform
(rows = transposed basis, translation = -R^T*t) and proj (D3D perspective from
vfov/hfov + near/far), and publishes them.

EXTERNALLY VERIFIED from `Local\ProtoGtaFrame` (`%TEMP%\opencode\proto_cam.py`):
  cam pos = (39.76, 193.95, 20.31)  hfov=1.2936 rad (74.1 deg) aspect=1.600
  near=0.30 far=7500
  view = [[-0.3194 0.7143 0.6227 0];[0 0.6571 -0.7538 0];[-0.9476 -0.2408 -0.2099 0];
          [31.9455 -150.9486 125.7069 1]]
  proj = [[1.3242 0 0 0];[0 2.1187 0 0];[0 0 1 1];[0 0 -0.3000 0]]
  sanity: campos * view (row-vector) = ~(0,0,0); proj[0]=1/tan(hfov/2), proj[5]=1/tan(vfov/2),
  proj[10]=far/(far-near)~1, proj[14]=-near. Valid.

NEXT (3): implement true reprojection - use the guest view/proj + matte depth + the GTA
camera (from the bridge placement block) to place/warp the matte (replacing the
impostor), handling the guest aspect 1.6 (16:10) vs GTA 16:9 explicitly. Requires
deploying the rebuilt `ProtoCompositor.asi` into GTA and a GTA-side run. GTA projection/
transport/identity/overlay otherwise unchanged; temp diagnostics still present.

## STEP 3 - guest-depth reprojection (intermediate, no host depth) (2026-10-04)

Implemented the agreed intermediate stage: prove the world alignment, camera conventions
and guest->GTA mapping using a backward ray march into the guest surface. NOT the final
compositor (host-depth occlusion is the next stage). Prototype exporter, shared-memory
transport, GTA native projection, impostor fallback, bridge/input and orchestrator are
UNCHANGED.

### World alignment T_align (solved, not hardcoded)
- Bridge (`gta_bridge/src/placement.*`) publishes a v2 block (256 bytes; v1 was the
  impostor point only) with: the GTA gameplay-camera basis (right/up/forward + pos) and
  tan(fov/2), and T_align. `Block` offset map: cam_right 128, cam_up 140, cam_fwd 152,
  tan_half_v 164, tan_half_h 168, align_scale 172, align_r[9] 176, align_t[3] 212,
  proto_pos 224, proto_heading 236, gta_pos 240, gta_heading 252.
- T_align is a row-vector rigid transform `P_gta = (P_proto . R) * scale + t`. The
  ROTATION is solved ONCE from the first valid correspondence and then HELD; only the
  translation tracks the player each tick (the bridge also carries the streamed
  `MercerState.heading`; the block carries the raw correspondence + det for logs):
  - FIX: re-solving the yaw every tick from `GET_ENTITY_HEADING` made the guest scene
    spin/jitter ("bugging out"). Live `inst_delta` swung between ~-49 and ~-131 deg
    while the ped barely moved (the heading is unusable per-frame from that native).
    Holding R (translation still per-tick) keeps Mercer's orientation stable while
    still placing him on the moving GTA ped.
  - proto forward (heading = atan2(m[2],m[0])): `(cos h, 0, sin h)`; proto up = +Y.
  - GTA forward (GET_ENTITY_HEADING, CCW from +Y): `(-sin h, cos h, 0)`; GTA up = +Z.
  - Q maps proto up -> GTA up: `Q(x,y,z) = (x, -z, y)`. The yaw is then SOLVED about
    GTA +Z from the two forward vectors (`delta = atan2(cross, dot)`), so only the
    up-axis mapping is a convention; no heading offset is hardcoded.
  - `R = Q then Rz(delta)`; `t = gta_pos - R(proto_pos)`; scale 1 (units match).
- Live evidence (bridge log `[align]`): `det=1.000` consistently (proper rotation),
  and `anchorNew == gtaPlayer` exactly (T_align(proto player) == GTA ped, by
  construction). Guest camera mapped to GTA world `guestCamGta` landed ~1.5-4 m from
  `gtaCam` (both are chase cameras behind the corresponding player), plausible.
- Movement check: proto forward `(-sin,cos)` convention is consistent with observed
  ped motion vs GET_ENTITY_HEADING.

### Reprojection math (addon)
- `gta_compositor/src/addon.cpp` builds the combined transform
  `W = inv(V_host) * inv(T_align) * V_guest` (row-vector), where V_host is built from
  the placement camera basis, V_guest is the frame's `view` (proto world->camera), and
  T_align is inverted from `align_r/align_scale/align_t`. Uploaded to the effect as
  columns `WarpC0/C1/C2` + `WarpT`: `pm = (dot(p,WarpC0),dot(p,WarpC1),dot(p,WarpC2)) + WarpT`
  maps a GTA camera-space point p (z = +forward) to the guest camera.
- Effect `ProtoPassthrough.fx`: new mode `guest_reproject` (ProtoDebug 4) and
  `guest_reproject_debug` (5). For each GTA pixel, march the ray
  `((2u-1)*tanHalfH_host, (1-2v)*tanHalfV_host, 1)` from `zNear..zFar` (~ProtoDepth
  +/-12 m), map into guest space, project to guest UV via `1/proj[0]`, `1/proj[5]`,
  reconstruct the guest distance from window depth `z = n*f/(f - d*(f-n))`, and on the
  first crossing sample PROTOCOLOR. 3-step fixed-point refine. NO host depth test yet.
- Mode 5 overlays the reprojected coverage (white) + projected anchor cross (cyan) +
  the old impostor screen box (green) for comparison.

### Verification (live, human-visible)
- ReShade compiled the .fx cleanly (only a benign `pow` warning; `zFar/zNear` > 0).
- ReShade.log: `reproject guestCamGta=... gtaCam=... anchorNew==gtaPlayer ...`
  with hostTan=(0.829,0.466)=tan(50/2)*aspect, guestTan=(0.755,0.472) (guest 16:10).
- Screenshots (GTA window): the reprojected Mercer silhouette appears ON/at Michael
  (feet near his, similar height), and when the GTA camera moves/walks, the silhouette
  stays placed in the world and moves with it. => the guest depth + guest camera +
  T_align + GTA camera produce geometrically correct placement (not a 2D billboard).
- RESIDUAL (observed, not yet numerically measured): a small lateral offset of the
  silhouette from Michael in some frames (~sub-metre on screen); to be measured
  (root-vs-mesh / pose / heading noise), NOT tuned with constants per the plan.
- NOTE: the shader marker-visibility tweak (overwrite instead of additive) was made
  AFTER the run and is not yet loaded (ReShade does not hot-reload the .fx here);
  needs a GTA restart to take effect. Modes 4/5 are uniform-only and worked live.
- `proto_compositor.txt` left at `guest_reproject`. Prototype stays `mercer_matte`.

## SYNC DIAGNOSTIC: does Prototype follow GTA? (2026-10-04)

Before treating the reprojection as validated, ran a same-frame synchronized test
(`%TEMP%\opencode\sync_diag.py`): reads `Local\ProtoGtaPlacement` (GTA player, proto
player, headings, guest cam) AND `Local\ProtoGtaFrame` (frame id, publish counter,
guest cam, matte bbox from the colour alpha) every 200 ms while the human walked
Michael in GTA (GTA focused, Prototype unfocused, `mercer_matte`).

Result (25 s, ~120 samples):
- GTA Michael MOVED: range x=22.35, y=20.48, z=6.97 m.
- Prototype Mercer world position: range x=0.00, y=0.00, z=0.00 -> **STATIC: does NOT
  follow GTA** (the known unfocused-input gate; gta_bridge does not drive the guest).
- Prototype render camera: range 0 -> static. It DOES track Mercer (guest cam
  `(42.0,168.0,19.8)` vs Mercer `(42.0,166.2,16.2)`, ~3 m behind), but Mercer was static
  so the camera was too.
- Frame id advanced 67295 -> 67727 (+432 over 25 s, ~17/s) and publish counter follows
  it: **the compositor is consuming successive new frames, not one cached frame.**
- Matte bbox changes frame to frame (idle pose), e.g. 138x540 c=(969,726) -> 198x516
  c=(957,738): **successive exported frames contain a changing Mercer view.**

CONCLUSION (per the agreed decision tree): the capture/export/camera/compositor pipeline
is live and advancing, but **GTA->Prototype world/state synchronization is absent** (the
unfocused-input gate, section 7). So the reprojection cannot yet be validated as a live
passthrough: the matte repaints from Prototype's own static Mercer, and T_align only
re-anchors that static image onto the moving GTA ped. Per the plan: fix the existing
state synchronization FIRST; do not tune the impostor/reprojection appearance with 2D
constants. The reprojection implementation (14.4) stays as the geometric stage; its
flicker root cause (warp rebuilt only on new guest frames instead of from the cached
guest camera each GTA frame) was fixed and deployed just before this test.

Compositor/impostor distinction to keep recorded: the TEMP impostor anchors to Michael's
GTA SCREEN position / box scale (cannot change Mercer's appearance); the guest-depth
reprojection reconstructs 3D from guest depth + guest view/proj, applies T_align, then
projects through the validated GTA camera - it does not use Michael's screen position as
the anchor.

## SYNC FIX - bounded input-gate re-investigation (2026-10-04, Ghidra queries 70-73)

Targeted static pass to localize the unfocused-input gate (per the decision tree).
Findings (pinned build, base 0x10000000):
- `0x10649D90` (the SOLE `XInputGetState` caller) is the XInput device/VIBRATION
  manager, not the movement mapper: it reads capabilities+state, then either maps
  vibration (`0x10649BA0`, tables `0x110BD178/184/18c/190`) or, on `arg2==0`,
  takes a `0x10649C90` neutralize path, and finally calls `XInputSetState`. Its
  `arg2` comes from `0x10648790()` = a byte on the device-manager object
  (`+0x100` gated by `+0x101`). Called in a 4x loop by `0x10649EC0`.
- `EngineService` (`0x1085EB20`, the per-frame service) reads the focus state
  `0x1131558C` (1=unfocused/2=transitional/3=focused) but its focus branches are
  SKIPPED when `NoSleepOnLostFocus`/`windowed` is set (our args.txt), so it does not
  gate input; the task/`GameStateRequest` dispatcher (`0x10838B40/0x108389D0`) and
  the event pump (`0x10838ED0`) are game-state/event machinery, not input.
- `engine::CharacterIntentionBehaviour` (vtable `0x10E87E4C`) and
  `CharacterIntentionInputMap` (vtable `0x10E6E268`, 7 slots) handlers are
  combat/message-index management (e.g. `0x1091C770` builds a FightEventMessage),
  with no clean movement-intent vector to write.
- => No flippable gate found here; matches the prior bounded conclusion. The gate sits
  in the device->InputSystem->player-intent path at a seam not yet located.
STATUS: sync still ABSENT. Next options (decide with the human): (A) dynamic
localization - hook candidate per-frame input functions and diff fg=0 vs fg=1 to find
the exact drop-point, then patch/call it; (B) analyze the exe `prototypef.exe` per-frame
driver / message loop (untried); (C) pragmatic: keep Prototype focused (injection works)
and make GTA visible/topmost so both read the same controller (not the target
architecture); (D) drive Mercer via a higher-level engine movement API instead of raw
input.

## SYNC FIX - dynamic localization (approach A) - did not converge (2026-10-04)

Human chose approach A (dynamic localization). Work done:
- Instrumented the injected DLL (`prototype_headless`) to capture the call chain + thread
  + focus state at `XInputGetState` (raw stack scan; the engine omits frame pointers, so
  `RtlCaptureStackBackTrace` yields one frame). Live: the poll comes from engine
  `0x10649D90` (RVA 0x649DBB in the first run) on one thread (0x13A4/0x1BD8) at
  `focus=0` - i.e. the engine DOES poll the pad unfocused, confirming the gate is after
  the device read. `0x10649D90` is the device binding/VIBRATION manager (writes motor
  values, calls `XInputSetState`), so it is not the gameplay mapper.
- External `ReadProcessMemory` probe (`%TEMP%\opencode\probe_is2.py`, `modbase.py`):
  engine base CONFIRMED 0x10000000 (no ASLR, via EnumProcessModules). Reading the
  InputSystem singleton (pointer at 0x11283290) and scanning `+0x00..0x1000` while the
  human moved the left stick (injection active) showed only two changing floats
  (`+0x10C`, `+0x114`, smooth hundreds-scale values - not an axis). No stick axis appears
  in the InputSystem region.
- Note: the focus-state global `0x1131558C` read 0 at runtime, not 1/3, so it is not a
  usable focus tag as documented (address/meaning to re-check).
CONCLUSION: gameplay input does not surface as a clean axis in the InputSystem region,
and the gate/consumer is not a flippable focus flag. CIRCUIT BREAKER: stop approach A
(three-plus attempts, no convergence). Diagnostics added to `prototype_headless`
(`[hook] xinput ... stack(RVA)=...`) are temporary - strip before shipping. Recommend
switching to (B) the exe, (C) the pragmatic focused workaround, or (D) a higher-level
movement API, rather than more static/dynamic search.

## SYNC FIX - exe analysis (approach B) - gate is NOT in the exe (2026-10-04)

Imported `prototypef.exe` (sha256 ac154251... matches the pinned exe) into a new Ghidra
project `ProtoExe` and analyzed it.
- The exe statically imports ONLY GDI32 / KERNEL32 / MSVCR80 / OLE32 / OLEAUT32 /
  USER32 / WS2_32 - no XInput, no DirectInput, no GetForegroundWindow/GetActiveWindow/
  GetFocus. So the exe does not read input or detect focus itself.
- It does NOT import the engine; `0x004012D0` (the exe's main, body
  0x4012d0..0x401c71) does LoadLibrary + GetProcAddress for exactly 6 engine exports:
  `EngineInitialize`, `EngineService`, `EngineTerminate`, `EngineWindowFocus`,
  `EngineMouseService`, `EngineKeyboardService` (strings at 0x403344/0x403384/...).
  It checks all 6 resolve, builds a struct, and runs the window/message loop.
- The WndProc is `0x401000`; it forwards window messages to `EngineWindowFocus` /
  `EngineMouseService` / `EngineKeyboardService`. `EngineService` is called per-frame
  unconditionally (matches: the engine polls the pad and runs unfocused).
=> The exe does not gate input. The gate/consumer is definitively INSIDE
`prototypeenginef.dll` (consistent with approach A). Both A and B exhausted without a
simple fix.
RECOMMENDATION: to unblock a working demo, take (C) the pragmatic focused workaround
(keep Prototype focused so injection works; make GTA visible/topmost; the same physical
controller drives both, bridge keeps streaming state + compositor). A true unfocused
input fix now needs a deeper engine trace (e.g., a debugger watchpoint on the character
intent/velocity write) - a dedicated effort. Ghidra exe project: `ProtoExe` in
`%TEMP%\opencode\ghidra-tools\projects`.

## SYNC - pragmatic workaround (option C) (2026-10-04)

Human approved C. Design: keep Prototype FOCUSED (its injected-input path then works)
and float GTA's window on top so the human still sees it; the same physical controller
drives GTA (read directly) and Prototype (via the bridge). Temporary scaffold.

Implementation: `scripts\Set-GtaTopmost.ps1` (external helper) finds the real GTA window
by class `grcWindow` (via EnumWindows + GetClassNameA only) and `SetWindowPos(HWND_TOPMOST,
SWP_NOACTIVATE)`. `-Off` restores normal z-order. Run order: launch both (Start-Bridge),
run the helper (GTA on top), then Alt+Tab to Prototype (focus stays on Prototype; GTA
remains visible on top).

CRASH LESSON (important): an earlier version did this INSIDE the GTA ASI and called
`EnumWindows + GetWindowTextA` from the game's script thread. `GetWindowText` on another
process's window sends WM_GETTEXT and BLOCKED, hanging GTA's main thread -> Windows
logged an Application Hang and closed GTA ("stopped interacting with Windows"). The
in-ASI topmost code was REVERTED (`gta_bridge` is back to the stable build); the helper
is external so it can never hang the game, and uses GetClassName only (no message sends).

Set up now: GTA story mode running (topmost via helper), Prototype injected + focused-able
in gameplay, `prototype_diag.txt = mercer_matte`, `proto_compositor.txt = guest_reproject`.
Verified: matte exporting (`mode=3`, `exportFrames` rising, `mattePx~76000`). To use:
run the helper, Alt+Tab to Prototype, move the controller; Michael moves (GTA) and Mercer
moves (injected -> reprojected in GTA). This is NOT the target architecture (the true
unfocused-input fix remains open).

## REPROJECTION residual under motion (2026-10-04)

Under C (both players now driven by the same controller), the human confirmed both move,
but the reprojected Mercer "isn't rigged correctly". Diagnosis:
- Shared-memory matte (`Local\ProtoGtaFrame` colour alpha, `matte_ascii.py`) is a CLEAN
  compact character: bbox (890,435)-(1110,885), ~220x450 in 1920x1200. So the SMEAR is in
  the REPROJECTION, not Prototype's mask pass.
- `guest_reproject_debug` (coverage white + cyan anchor cross + green impostor box):
  the reprojected coverage is a large diagonal SMEAR, i.e. many GTA pixels map onto the
  guest surface.
- The heading-based T_align yaw is UNUSABLE: `inst_delta` swings 15..172 deg even though
  both players are driven by the same controller (protoH and gtaH do not correlate -
  latency + noisy GET_ENTITY_HEADING). The rotation is HELD from the first sample, so it
  is arbitrary.
- Static Mercer (earlier, before C) reprojected as a clean silhouette; the smear appears
  only when MOVING, so it is a motion/desync issue: the guest `view` (render-view object
  +0x90 captured by the 0x106DCE40 hook) is read at Present and may not be the exact
  camera/moment that rendered the matte, OR the held yaw is wrong, so the warp folds
  space across the frame.
NEXT (dedicated): (1) make T_align's yaw robust from the MOTION trajectory (2D Procrustes
on the proto-vs-GTA position history) instead of noisy headings; (2) verify the guest
view used by the warp is the SAME object/frame that rendered the matte (capture the
render-view at the mask draw, not at Present); (3) re-test still vs moving to isolate
desync. `proto_compositor.txt` left at `guest_reproject`.

## REPROJECTION fix: camera-based T_align yaw (2026-10-04)

Root-caused the smear by reproducing the reprojection in Python
(`%TEMP%\opencode\reproj_test.py`) from the same shared blocks:
- The warp W = inv(V_h)*inv(A)*V_g was CORRECT: `anchor via W == anchor direct V_g ==
  (-0.001,-0.098,4.02)`.
- The bug was the yaw of A. The trace showed the mapped guest z DECREASING as the GTA
  ray marched forward (7.37 -> 2.90 -> 1.08), i.e. the guest camera was mapped to the
  FRONT of the character instead of behind it: the heading-based yaw was ~180 deg wrong
  (held from a bad first sample; `GET_ENTITY_HEADING` is unusable).
- FIX: solve the yaw from the player->camera correspondence - both are chase cameras
  behind their player. `v_proto = guestCam - protoPlayer` (proto world), up-mapped via
  Q; `v_gta = gtaCam - gtaPlayer`; `delta = atan2(cross,dot)` of their horizontal parts.
  Implemented in `gta_compositor/src/addon.cpp` `computeReprojection` (the addon has
  both cameras + the streamed proto player); the bridge's heading-based align_r is kept
  only as a degenerate fallback.
- Python verification (live): with the camera-based yaw `delta~=84..90 deg`, `pm.z`
  increases along the ray and the covered silhouette becomes a compact upright person
  (86 cells vs 508 for the wrong yaw). Deployed; the GTA result changed from a diagonal
  smear to a person-shaped blob.
REMAINING: the blob still sits somewhat up/left of Michael and may be over-scaled;
need the human's read while moving, then compare coverage vs the anchor cross in
`guest_reproject_debug`, and consider the trajectory (Procrustes) yaw/scale for
robustness and a possible streamed-proto-pos lag in the addon's A translation.

## REPROJECTION: forward-based yaw + guest-camera-drive attempt (2026-10-04)

- Yaw source comparison (all measured live against the shared blocks):
  - heading (`GET_ENTITY_HEADING`): unusable (inst_delta swings 15..172 deg in lockstep).
  - player->camera POSITIONS: swings (-43..94 deg) - the two sims' cameras orbit
    independently.
  - motion-trajectory 2D Procrustes: also inconsistent (fit gave yaw -22.9 then +77.2,
    scale 0.36 then 2.03 across runs) - the two independent sims do not trace a mappable
    path.
  - cameras' VIEW directions (`q = Q(guestFwd)` vs GTA `cam_fwd`): STABLE (~88 deg) and
    produced a clean compact silhouette (Python `reproj_test.py`: 122 covered cells vs
    508 for a wrong yaw). **Chosen**: addon computes the yaw from `f.view[2]/[10]` vs
    `pl.cam_fwd`. Result: a person-shaped matte at Michael's scale/location (human: "much
    more lined up ... close but still distorted").
- The residual distortion is inherent to single-layer reprojection from a DIFFERENT
  camera position (disocclusion). The fix is to drive the guest camera to GTA's:
  `cameraToProto(out) = gtaCamWorld * inv(T_align)` (bridge `placement.cpp`, sent in
  `ClientFrame.camera_xform`), written by the guest into `pure3d::Camera +0x90`. With the
  SAME A on both sides the warp `W = inv(V_h)*inv(A)*V_g` becomes IDENTITY (yaw value
  then irrelevant).
- ATTEMPTED and REVERTED: implementing the write by converting the `0x106DCE40` hook
  from a naked tail-`jmp` to a `__fastcall` call-through BROKE THE STACK - `0x106DCE40`
  is `__thiscall` and its `ret 4` pops the hook's pushed arg while the engine caller also
  expects to clean it -> Prototype black-screened on entering gameplay. Reverted the hook
  to the safe naked tail-jump; override disabled. Re-enabling needs a naked wrapper that
  SAVES/RESTORES ESP around the call (or a MinHook-style trampoline), then writing +0x90.
- Current state (stable): C workaround, forward-based reprojection, matte exporting
  (`mode=3`). NEXT: implement the ESP-safe camera-override wrapper; then the warp is
  identity and the distortion should vanish.

## GUEST-CAMERA OVERRIDE - synchronized implementation (2026-10-04, end of session)

Per the human's guidance ("don't blindly write the camera every ~1 ms; use a coherent
snapshot synchronized with the render/update lifecycle"), implemented the override
properly:
- `prototype_hook.cpp`: `0x106DCE40` hook is a NAKED wrapper that saves
  `ebp/ebx/esi/edi`, runs the ORIGINAL via its trampoline (ECX=view, stack arg xform),
  then calls `applyCameraOverride(view)`, then `ret 4` so the __thiscall callee-clean arg
  is consumed exactly once. (The earlier `__fastcall` call-through double-cleaned the
  stack -> Prototype black screen; this wrapper fixes that.)
- `applyCameraOverride` writes `g_camOverride[16]` to `view+0x90` - i.e. at the exact
  point the engine pushes the camera for the frame (synchronized, not a timer).
- Coherent snapshot: `setCameraOverride` uses a seqlock (`g_camOverrideSeq` odd while
  copying); `applyCameraOverride` skips odd/torn snapshots.
- `addon.cpp`: the addon uses the bridge's `align_r/align_t` VERBATIM (same A that
  `placement::cameraToProto` uses), so `W = inv(V_h)*inv(A)*V_g` becomes IDENTITY - the
  matte aligns exactly and the yaw value no longer matters.
- Bridge: `placement::cameraToProto(out) = gtaCamWorld * inv(T_align)`; `main.cpp` puts it
  in `ClientFrame.camera_xform`; `hooks.cpp` calls `setCameraOverride` (valid only when
  `active && camera_xform[15]!=0`).
- Built (Both) at 10:55 and DEPLOYED (gta_bridge.asi 10:39, ProtoCompositor.asi 10:55,
  ProtoPassthrough.fx, prototype_headless.dll via the injector). NOT YET RUNTIME-TESTED.
- If Prototype black-screens on entering gameplay, suspect the naked wrapper's stack/ABI:
  revert `HookedViewPush` to the old naked tail-`jmp` and disable `setCameraOverride`, and
  restore the addon's forward-based yaw (all in this session's history). Games are left
  STOPPED; no topmost applied.
- NEXT SESSION: launch, load Prototype into gameplay, set `prototype_diag.txt =
  mercer_matte`, focus Prototype + `Set-GtaTopmost.ps1`, and check whether the reprojected
  matte is now clean/aligned (warp identity). Also verify Prototype is not black.

## IDENTITY-WARP FIX - motion smear root-caused and fixed (2026-10-04, session 2)

Tested the (previously untested) guest-camera override. Result: **the override is correct
and Prototype does NOT black-screen**, but the reprojection still smeared during motion.
Root-caused numerically with an external shared-memory probe (`%TEMP%\opencode\warp_diag.py`
reads `Local\ProtoGtaPlacement` + `Local\ProtoGtaFrame` and builds `W = inv(V_h)*inv(A)*V_g`):
- Standing still: `|W - I| = 0.0000`, `dCamPos = 0` -> warp IS identity, clean.
- Walking: `|W-I|rot` up to ~0.49, `|Wt|` up to ~2.9 m, `dCamPos` up to ~2.9 m -> smear.
- Cause: the guest publishes the matte at only **~15.5 fps**, so `V_g` embeds the GTA camera
  from ~65 ms ago, while `computeReprojection` rebuilds `W` from the LIVE GTA camera. Thus
  `W = inv(V_host_now) * V_host_then`, which is identity only when the camera is still. The
  guest `view` matches its own frame exactly (`dCamPos == |Wt|`), so there is no extra
  view/matte desync beyond the latency.
- ALSO: the bridge log confirms the override took: `guestCamGta == gtaCam` exactly.

FIX (built + deployed + verified): when the camera override is active, the addon uses an
**identity warp** - the guest already rendered from the (mapped) GTA camera, so no
host-camera reprojection is needed; it becomes an FOV-correct straight overlay (`ray` from
`HostTan`, sample via `GuestTan`). Wired with a spare transport flag bit, no descriptor
size change:
- `prototype_hook.{hpp,cpp}`: `cameraOverrideActive()` (reads `g_camOverrideValid`).
- `frame_export.{hpp,cpp}`: `publish(...)` takes `bool camera_override`; sets flag bit 8
  (`kFlagCameraOverride`) at descriptor `+44` alongside `kFlagDepthZeroToOne`.
- `prototype_d3d9.cpp` `publishMatte`: passes `bridge::hook::cameraOverrideActive()`.
- `gta_compositor/src/addon.cpp` `computeReprojection`: if `f.flags & 8`, set
  `WarpC0/1/2 = identity`, `WarpT = 0` and return.
- Built Both 11:07; deployed `ProtoCompositor.asi` into the GTA folder (`prototype_headless.dll`
  is injected from `dist\`).
VERIFIED LIVE: descriptor `flags=0x9` (bit 3 = override) while `mercer_matte`; human:
"**clean but laggy**" - i.e. the smear is gone, residual is latency only.

NOTE / crash: the first relaunch died at the MAIN MENU with the KNOWN
`VCRUNTIME140.dll` crash (fault offset 0x161ee) because `prototype_diag.txt = mercer_matte`
was left on at the menu and auto-load could not focus Prototype. Fix in workflow: set
`prototype_diag.txt = off` before injection, load into gameplay, THEN set `mercer_matte`.
Confirmed unrelated to the override (guest never published a frame; menu crash matches the
documented one).

REMAINING: the ~15.5 fps guest feed is the lag source (synchronous `GetRenderTargetData`
readback of 1920x1200 RGBA + R32F). Candidate fixes: async/double-buffered staging readback
and/or lower matte resolution; or camera-motion reprojection (small-baseline, using guest
depth) to track the current GTA camera. True unfocused-input sync is still the deep blocker.

### Lag fix: downscaled mask + per-frame transport (2026-10-04, session 2)

Measured the guest counters (`prototype_headless.log`, d3d9 line, sampled over 10 s):
- Baseline (matte OFF): Prototype **~138 fps**.
- Full-res matte ON: **~17.8 fps**, transport ~16.8 fps. So the matte/readback path - not the
  game or GPU contention - was throttling the guest by ~7x. The two synchronous
  `GetRenderTargetData` calls of 1920x1200 RGBA + R32F per publish dominated.
Fixes (all in `prototype_headless/src/prototype_d3d9.cpp`):
1. **Mask targets at half res.** `kMatteDownscale = 2`; `ensureMatteTargets` now creates the
   mask RT/DS at 960x600, and `Hooked10621060` saves the engine viewport, sets a
   `{0,0,g_maskW,g_maskH}` viewport around the player-only mask draw, then restores both the
   viewport and the RT/DS. The matte is sampled by normalized UV, so resolution is
   transparent to the compositor; aspect is unchanged (960x600 == 1920x1200 * 0.5).
   `resolveDepth`/readback/publish all key off `g_maskW/H`, so everything shrank with it.
   Result: guest **17.8 -> ~72-82 fps**.
2. **Transport every frame** (`HookedPresent`): the 33 ms (~30 Hz) throttle was then the
   limiting factor (mask drawn every frame at ~82 fps but published ~21.7/s). Changed to
   `now - lastTransport >= 1` (effectively every mask frame). Result: **transport ~45 fps**
   (mask-draw-bound), Present ~51 fps (readback now blocks every frame, acceptable).
VERIFIED: descriptor `flags=0x9` (override bit) throughout; human: "**a lot better**".
The matte is now <= ~22 ms stale (was ~60 ms).

Open perf headroom: `kMatteDownscale` could go to 3 (640x400) or 4 (480x300) to cut the
readback further and publish every frame without the Present dip; depth precision for the
future host-depth occlusion step should be checked first. True unfocused-input sync remains
the deep blocker.

## HOST-DEPTH OCCLUSION attempt + revert; camera-override breaks the guest world (2026-10-04, session 2)

Tried the final compositing stage (host-depth occlusion) and hit several problems; per the
human's call, **reverted the occlusion additions and stabilized** on the verified wins.
- ReShade depth IS available for GTA: `hostdepth` debug (raw `ReShade::DepthBuffer` inverse-
  projected with GTA near/far) showed a correct grayscale depth of the scene. Implemented
  `ProtoOcclude` + `HostDepthParams` + `HostDepthBias` in the .fx and add-on (occlude token).
- BUT GTA renders Michael at the same spot, so he self-occludes Mercer; clean occlusion needs
  the host ped hidden (added a `gta_hide_player.txt` bridge toggle, then reverted).
- Whole-scene masking bug: when the guest live player-position read is `(0,0,0)` (e.g. at the
  menu, or a stale held sample), the `0x10621060` element-offset learner mis-learns
  (`playerOff=0x80`, `elMatches=3388`) and `mercer_matte` redirects ALL scene geometry into the
  mask RT -> the main render loses the world and Mercer. Needs a guard: only redirect when the
  player position is valid and the match count is small.
- Crash risk observed while testing: (a) an engine fault in `prototypeenginef.dll` (RVA
  0x717a04, a small attribute/array getter dereferencing null) after ~40k frames; (b) an
  intermittent `VCRUNTIME140.dll` fault (offset 0x161ee) at the MENU on injection, which is
  NOT the matte-at-menu cause (it reproduced with `prototype_diag.txt = off`).
- ROOT FINDING (isolated with the new kill-switch): the **guest-camera override breaks
  Prototype's own view** - it drives the render camera to GTA's viewpoint, which trips the
  engine's world streaming/culling, so buildings/street disappear and Mercer gets holes. This
  is cosmetic for the passthrough (the compositor only uses the Mercer MATTE, not Prototype's
  background, and the reprojected Mercer stayed clean), but it is a real engine-side hazard and
  the likely trigger for the engine crash. The passthrough's clean reprojection *depends* on
  the override (identity warp), so it is a genuine trade-off.

REVERTED: `.fx` occlusion (`ProtoOcclude`/`HostDepthParams`/`HostDepthBias`, mode 6, the mode-4
depth test), the add-on occlusion config/uniforms, and the bridge `gta_hide_player.txt` toggle.
KEPT (verified wins + safety): identity warp, `kMatteDownscale=2`, per-frame transport,
`applyCameraOverride` finite/orthonormal guard, and the new **`prototype_camoverride.txt`
kill-switch** (`0`/`off` disables the override -> guest world renders normally but the
reprojection smears; default = override ON).

Current stable runtime: both games up, bridge live, `prototype_diag.txt = mercer_matte`,
`proto_compositor.txt = guest_reproject`, GTA topmost, override ON -> clean-but-laggy
passthrough. Human confirmed the world is normal with the override OFF and the passthrough is
"a lot better" with it ON.

NEXT (dedicated): (1) make the override not break guest streaming (or scope it to the mask
pass), (2) guard the element-offset learner against invalid positions, (3) reproduce/fix the
two crashes with a dump, (4) then retry occlusion with the host ped hidden.

## GAMEPLAY BOOTSTRAP recon - the menu -> Load Game path (2026-10-04, session 3)

Goal: the Universal Modder "passthrough world" equivalent for Prototype - launch the guest and
land directly in gameplay, no manual menu navigation. Static RE first (no unknown calls yet).
Full detail in `notes/prototype-recon.md` ("Gameplay bootstrap recon").

Recovered (Ghidra, image base 0x10000000):
- `proto::FrontEndState` vtable `0x10E18BE0`; ctor `0x104DDA20`; enter `0x104DD060`;
  exit `0x104DD3C0`.
- `proto::InGameState` vtable `0x10E1A7E8`; ctor `0x104E51E0`; enter `0x104E5250`
  (full world/HUD/startup-art bring-up + InGame tasks); exit `0x104E5E30`.
- `engine::GameState` vtable `0x10E6F1D4` (ctor `0x108366D0`);
  `engine::GameStateRequest` vtable `0x10E6F234`.
- `proto::SaveGameManager` vtable `0x10E099BC`; ctor `0x10487C30` (sets singleton
  `0x1126B474`); getter `0x1047F920`.
- GameFlow state machine: init `0x10837D00` (from EngineInitialize @ `0x1085F158`);
  **request state** `0x10838B40(id,a,b)` -> `0x108389D0` (queues a GameStateRequest);
  **commit** `0x10838340` (sets current state id `0x111C6494`, switches task);
  `0x108373B0(id)` status; `0x10836AE0` flags; `0x10837560` tick.
- SaveGameManager `0x1047FE40` requests state 2; `0x104E2540` requests state 2 when the
  `Level`/`Replay` options are set, else state 3 (payload 2). FrontEnd attract-movie done ->
  state 2. The InGame/FrontEnd state factories are dispatched indirectly (thunks with no
  static xrefs) so the id->state map needs runtime logging.
- Script/reflection names found: `sgm_LoadGame`, `sgm_NewGameFromExistingSlot`,
  `sgm_QuerySaveData`, `sgm_RestartGame`, `sgm_AutoSave`, `sgm_LoadCheckpoint`,
  `sgm_SaveCheckpoint`, `sgm_IsCheckpoint*`, plus `gameflow_*` and `fe_StartGame`/`StartGame`.
- Options used in the boot paths: `NoMovie`, `MissionSelect`, `NoBootup`, `FERenderTest`,
  `Level`, `Replay`, `SimpleShaders` (`0x10848E70` bool / `0x10848EE0` value).

Candidate smallest entry point: `0x10838B40(inGameStateId, payloadA, payloadB)` after
engine/frontend init plus a save-slot load via the SaveGameManager.

Next: implement the `prototype_bootstrap.txt`-gated **logging-only** detours on
`0x10838B40`/`0x10838340`/state enters + SaveGameManager, run a manual `Load Game -> Game
2`, capture the exact state id + payload and the save-load function, then implement the
guarded direct call and validate vs a manual load. No clicks will be simulated.

### Capture DONE - InGameState id confirmed = 2 (2026-10-04, session 3)

Implemented the logging-only detours in `prototype_hook.cpp` (`HookedStateRequest` on
`0x10838B40`, `HookedStateCommit` on `0x10838340` reading `0x111C6494`) and captured a
manual `Load Game -> Game 2`:
- FrontEnd menu = state **4**; intermediate = **5**; **gameplay (InGameState) = 2**
  (`stateRequest id=2 a=0 b=0 caller=+0x47FEBC` -> `stateCommit id=2`, after which the guest
  player read goes valid and Mercer spawns).
- The `id=2` request is raised by the SaveGameManager helpers `0x1047FE94`/`0x1047FE40`
  (`0x10838B80(2)` + `0x10838B40(2,0,0)`), reached indirectly (thunk `0x10040089`) via the
  script/reflection binding (`sgm_LoadGame`).
- BUG fixed: the state-commit detour first used patchLen 6 for
  `push esi; mov esi,[0x1130dfb8]` (which is 7 bytes) -> the trampoline relocated a half
  instruction and the game crashed with a wild jump (`0x24a80001`); patchLen corrected to 7.
  Lesson: always decode the full prologue instructions before choosing patchLen.

Bootstrap candidate: after frontend init, call `0x10838B40(2,0,0)`; open question is whether
`sgm_LoadGame` must also load the save data first (level/spawn). Next: guarded direct-call test.

### Bootstrap attempt + save-load entry located (2026-10-04, session 3)

- Added the guarded bootstrap trigger (GameFlow per-frame `0x108366F0` -> `HookedGameFlowFrame`)
  and a `prototype_bootstrap.txt` gate. The trigger did not fire (the GameFlow frame fn does not
  run while idle at the menu), and the test showed the engine itself requests InGameState(2) on
  boot (`+0x47FEBC`) yet ends at `pos=0` (state 1) - so **requesting state 2 alone does not spawn
  Mercer; the save must be loaded first**.
- Located the SaveGameManager script-binding registration `0x10487380` and mapped handlers:
  **`sgm_LoadGame` (str `0x10E099A8`) -> thunk `0x1001C792` -> `0x1047FD20`**;
  `sgm_RestartGame` -> `0x1047FE40` (the state-2 request helper); `sgm_SaveGame` -> `0x100355E4`;
  `sgm_LoadCheckpoint` -> `0x1003BCAF`. `0x1047FD20` is a small SaveGameManager method that
  kicks off an async load (`this+4`/`this+0x18`/`this+0x1C`), not the whole file read.
NEXT: confirm `0x1047FD20` fires on a manual `Load Game -> Game 2` (log hook), then drive the
save load + state-2 request from `prototype_bootstrap.txt`. See prototype-recon.md.

### sgm_LoadGame confirmed live; recurring VCRUNTIME crash blocks the load test (session 3)

- Hooked `0x1047FD20` (`HookedLoadGame`, patchLen 7). On a manual `Load Game -> Game 2` it
  fires: `[boot] sgm_LoadGame this=0xF159670 caller=+0x4831FA` -> `this` is the SaveGameManager
  singleton, caller `0x104831FA` is the frontend/UI action. The engine then reached state 2.
- The bootstrap trigger was moved to the per-frame resolver `HookedResolveOwner` (main thread)
  with `prototype_bootstrap.txt` (0/1); it calls `sgm_LoadGame(singleton)` then
  `0x10838B40(2,0,0)` once. Not yet validated end-to-end.
- BLOCKER: the recurring `VCRUNTIME140.dll` fault (`0x161ee`) now also fires right after the
  load reaches state 2, so the manual `sgm_LoadGame` capture dies before gameplay. It has hit at
  the menu, during boot and during the load -> an instability in the injected DLL's runtime
  (our DLL links VCRUNTIME140; the engine uses MSVCR80), not a one-off.
NEXT: get a crash dump (WER LocalDumps or a debugger) for the `VCRUNTIME140 0x161ee` fault and
fix it; then finish the `prototype_bootstrap.txt` load+state-2 test (the guarded call is wired).

### Crash instrumentation added (2026-10-04, session 4) - VEH logger

- Added `prototype_headless/src/crash_handler.*` (installed in DllMain): a minimal,
  allocation-free Vectored Exception Handler that appends the faulting CONTEXT (regs) + a
  symbolized stack scan (module+RVA for every code-looking dword) to `prototype_crash.log`,
  then continues normal handling. Prototype target now also builds `/Zi /DEBUG /MAP`
  (`build/prototype_x86/prototype_headless.map`) for symbolization.
- `VCRUNTIME140.dll` fault `0x161ee` = `rep movsb` inside `memcpy` (disassembled; vcruntime
  14.51.36247.0) => a bad-pointer/length `memcpy` from our VS-CRT DLL.
- Reproduced only a BENIGN fault: `readU32At` (SEH memory probe) + `playerElementKind` /
  `noteMesh21060` / `Hooked10621060` reading element fields as pointers (thousands per load
  transition ~1000/s). Those are handled by SEH, not crashes. The handler now ignores code
  ranges registered via `crash::addIgnoredRange` (readU32At/readElements) to keep the log clean.
- The real `VCRUNTIME140 0x161ee` crash did NOT reproduce in 3 menu->load->gameplay runs
  (Event Log shows it ~every 30-90 min, intermittent). One run died with an EMPTY crash log
  (no VEH entry) => likely a `__fastfail`/GS stack-cookie failure (0xC0000409) which bypasses
  VEH, or an engine-corruption crash. Next crash: read `prototype_headless.log`,
  `prototype_crash.log` and the Application event log together.
- Also hardened the camera-push naked wrapper `HookedViewPush` to preserve EAX/EFLAGS around
  `applyCameraOverride` (the original return value was being clobbered).

### DEV MENU / direct-level bootstrap recon (2026-10-04, session 4)

Goal: find a save-free gameplay bootstrap (dev-menu free-roam) to replace the
`Load Game -> SaveGameManager` path. Recon only; nothing patched or invoked beyond enabling
the documented args.txt option.

Enablement (community method, verified against the pinned build):
- Steam guide: hex-edit `prototypeenginef.dll`, replace `RAD_FINAL` with `RAD_RELEASE`. In the
  pinned engine `RAD_FINAL` is the build-type string at VA **0x10E0F3AC**, returned by the
  build-type getter `mov eax,0x10E0F3AC; ret` at **FUN 0x104B0930** (thunk `0x10012EB8`) and
  **0x108E1C90**. `RAD_RELEASE`/`RAD_TUNE`/`RAD_DEBUG` are registered `core::Name`s
  (0x10E2E1E0/EC/F8; registered in FUN 0x10D66400). The patch flips the detected build type to
  enable the dev UI. (Community: after this the main menu has a `DEV MENU` item - mission select
  + free-roam modes - and tilde opens a debug menu while paused.)
- args.txt options (loaded by `0x10848CF0("args.txt")`, tested with `HasOption` `0x10848E70`)
  consumed in `FrontEndState::Enter` **0x104DD060** set FE flags `FE+0x5C/0x5D/0x5E`:
  `DEVMENU`, `MissionSelect`, `NoMovie`, `NoBootup`, `START`, `Demo`, `LEGAL`, `FETransient`,
  `FERenderTest`. Setting `DEVMENU` changed the boot chain (5->4->2->1) but did **not** show a
  main-menu DEV MENU => `DEVMENU` is not the build-type gate the guide uses.

Save-free level launcher (the important find):
- **0x104E2540** (thunk `0x10044B84`; called from the FE start/play handler at `0x104E3A78`)
  reads option `"Level"` (str `0x10E19A6C`) via `0x10848EE0`; if present it sets
  `"DevSelect"` (str `0x10E18F68`) and requests **`0x10838B40(2,0,0)` -> InGame state 2
  directly (NO `sgm_LoadGame`)**. Absent `Level` it falls back to `"Replay"` and state 3.
  => a direct level start exists on the GameFlow path and bypasses SaveGameManager.
- Mission/level table: static array of **128 * 0x60 bytes at 0x1109D158** (end 0x110A0158),
  populated at runtime; **0x104E04C0(index)** sets `"DevSelect"`=1 on entry `index`.
  Live entries (name @ +0x00, world @ +0x20; read from PID via ReadProcessMemory):
  Infected_Test, Millitary_Test, MissionPackage_Test, NIS_Test, PropTest_*, Specialist,
  Test_Props*, empty_e3, manhattanTest(_mini), e01m00..e11m01; worlds `manhattan`,
  `manhattan_mini`, `minimal`, `loco_test_bed`.
- The community "free roam modes (no military / empty map / zombies)" are debug console ops
  (e.g. `ai_SetEnable/DisableMilitaryAmbientsDelay`, `amb_RemoveMilitaryVolume`) applied to a
  free-roam level, not distinct table entries.

Open questions to close before adopting it:
- Does `0x104E2540` / state-2 with a `Level` spawn a valid player + world WITHOUT save data?
  (Earlier finding: bare `0x10838B40(2,0,0)` does NOT spawn Mercer - the save must load.)
- How is the `Level` option populated (config object returned by `0x10848EE0`)?
Next: enable the dev menu via an **in-memory build-type patch from the injected DLL**
(reversible, no game-file change), then capture a dev-menu free-roam launch with the existing
GameFlow/SaveGameManager hooks and compare against manual Game 2. Keep the sgm_LoadGame
bootstrap as the fallback. Details: `notes/prototype-recon.md`.

### SAVE-FREE BOOTSTRAP FOUND: args.txt `Level=<name>` + `NoFELoadingPrompt` (2026-10-04, session 4)

The community DEV MENU is NOT needed. The engine has a built-in direct-level launch driven by
args.txt (verified against the pinned build + live):
- `Level=<mission-name>` (an args.txt option *value*: `0x10848EE0` returns the text after `=`;
  the name must match a mission-table entry) makes the FE start handler `0x104E3840` ->
  `0x104E2540` validate the name (`0x104DF950`) and request **`0x10838B40(2,0,0)`**
  (InGameState 2) directly, with **NO `sgm_LoadGame` / SaveGameManager**.
- `NoFELoadingPrompt` (HasOption-checked in the loading-screen helper at 0x104AA7B0; also
  `Autotester`) suppresses the loading screen's "Continue" button -> level starts with ZERO input.
Result (live): Prototype boots straight into a playable level, Mercer spawns, the bridge/exporter
runs - no menu, no save dependency, no button press.
- `Level=manhattanTest` -> normal Manhattan (NPCs/traffic).
- `Level=empty_e3` -> Manhattan with NO traffic/NPCs (best passthrough canvas).
- `Level=Test_Props1` (world `minimal`) -> not usable (stuck loading).
- CHOSEN bootstrap: args.txt `nofocus` / `NoSleepOnLostFocus` / `Level=empty_e3` /
  `NoFELoadingPrompt`.
This also bypasses the `sgm_LoadGame` step where the VCRUNTIME 0x161ee crash occurred, so it may
sidestep that blocker entirely. Keep the sgm_LoadGame bootstrap as the fallback.
The in-memory build-type DEV MENU patch (`prototype_devmenu.txt`) was tried and is too late
(engine caches the build type at init) - not used; menu/hotkey tests did nothing.

### Silhouette A/B/C retest on the empty_e3 baseline - PASS (2026-10-04, session 4)

Controlled A/B/C on the new save-free bootstrap; only the toggles changed.
- CAPTURE FIX (prerequisite, not a calibration): the mask targets were created from the
  viewport at D3D9-device hook time; with the new bootstrap the device is sometimes hooked
  during the loading screen (1024x1024), leaving a 512x512 mask against the 1920x1200 render
  -> distorted silhouette. Added a per-Present viewport check in `HookedPresent` that calls
  `ensureMatteTargets` when the render size changes. Now 960x600 for the 1920x1200 viewport.
- Test A (`camoverride=0`, `diag=mercer_matte`): matte 960x600, colour/matte bbox
  `(425,187)-(535,487)` (~110x300, ~1:2.7 person aspect), coverage ~16.2k px; depth (R32F
  ~0.916-0.935) bbox aligned to the matte EXACTLY; ~50-54 fps (Present ~100/2s). BMPs written.
- Test B (`camoverride=1`): override active (published `flags=9` = zero-to-one | camera-override);
  ReShade log `reproject guestCamGta=(-832.8,164.3,70.5) gtaCam=(-832.8,164.3,70.5)` and
  `anchorNew==gtaPlayer` -> the guest render camera exactly follows GTA. Visual: the reprojected
  Mercer rotates front/back/side with the GTA camera, correct scale, no split.
- Test C (compositor `guest_reproject`): same run - visually aligned, no split/stretch.
ANSWER: **YES** - `empty_e3` + GTA-driven Prototype render camera produces a clean Mercer image
from the GTA viewpoint. Adopt as the new visual baseline; next workstream is host-depth occlusion.

Also built (pending deploy on the next GTA restart): `gta_bridge.asi` now floats the GTA window
topmost automatically while Mercer mode is active (`FindWindowA("grcWindow")` by class only, no
`GetWindowText`), so the composite stays visible while driving the camera.

### Host-depth occlusion implemented; two blockers (2026-10-04, session 4)

Implemented host-depth occlusion (per the Minecraft reference):
- `ProtoPassthrough.fx`: `HostLinear`/`HostDepth` sample `ReShade::DepthBuffer` with GTA's
  near/far (from the placement block 0.15/10000) + reversed-Z; in guest_reproject a pixel shows
  only if `zm < zh + allow`, where `allow = HostDepthBias + HostSlopeBias*|ddy(zh)|` clamped to
  `HostMaxBias`. Debug mode 5 now also renders GTA depth (near=bright) + green visible + red occluded.
- `addon.cpp` sets `HostPlanes` from the placement block.
- `gta_bridge.asi`: `gta_hide_player.txt` hides PLAYER_PED_ID - applied EVERY frame while Mercer
  mode is active (the game re-asserts the ped each frame).

Findings (live):
- Occlusion WORKS: Mercer hides behind world geometry and shows in the open.
- BLOCKER 1: Michael's host ped STILL writes into the depth buffer even with per-frame
  `SET_ENTITY_VISIBLE(ped,false,0)` - shown as a bright humanoid in the depth debug, wrongly
  occluding chunks of Mercer. Need `SET_ENTITY_LOCALLY_INVISIBLE` / `SET_PLAYER_INVISIBLE_LOCALLY`
  or another removal method.
- BLOCKER 2: the guest-camera OVERRIDE eventually crashes Prototype at `engine+0x717a04` (the
  known override instability, section 16.1) - hit at 14:30 after sustained override+occlusion.
  `prototype_camoverride.txt` set back to 0.
- The in-ASI auto-topmost (FindWindowA + SetWindowPos on the script thread) CRASHES GTA
  (0xc0000005). Do NOT do window management in the ASI; use `scripts\Set-GtaTopmost.ps1`.
- Capture fix kept: mask targets resize to the live viewport (`d3d9: mask resize`).

## SAFETY FIXES: offset-learner guard + same-frame mask camera (2026-10-04, session 5)

Two contained fixes to `prototype_headless/src/prototype_d3d9.cpp`; both target listed
checkpoint items (16.1 #2 and 14.8 NEXT). Neither touches the engine-camera override, so
the current stable baseline (override off, `prototype_camoverride.txt=0`) is unaffected.
Built clean (compile verified); the DLL link was blocked only because the running
Prototype holds `dist\prototype_headless.dll` (close Prototype + rebuild to deploy).

1. ELEMENT-OFFSET LEARNER GUARD (the "whole scene redirected into the mask" failure):
   - `noteMesh21060` only runs position-based learning when the tracked player position is
     a real, non-origin sample (`|x|+|y|+|z| > 0.5`) - a `(0,0,0)` read at load made offset
     matching succeed for almost every element.
   - The learner now counts matches per candidate offset (`+0x30..+0x80`) and accepts only
     the FEWEST-hit offset (the player element), and only when hits <= 8. A direct
     GameObject/handle pointer match still takes precedence.
   - `Hooked10621060` adds a plausibility guard: if a batch classifies more than 32 elements
     (or > 1/8 of a batch) as the player, the learned offset is reset (`g_playerElementOffset=0`)
     and the batch is drawn untouched instead of redirecting the whole scene into the mask RT.
   - `Hooked10621060` now also gates the filter on the same non-origin `playerPosUsable`
     check, not just `havePlayerPos`.

2. SAME-FRAME MASK CAMERA (reprojection view/matte desync, checkpoint 14.8 NEXT):
   - The render-view camera (`view+0x90` world xform + fov/near/far/aspect) is now snapshotted
     at the EXACT mask draw inside `Hooked10621060` (`captureMaskCamera`, seqlock-coherent),
     instead of being read from the live object at Present - which can catch a later pass's
     camera and desync the warp.
   - `publishMatte` prefers the snapshot (`snapshotMaskCamera`) and falls back to the live
     render-view camera when no snapshot exists. Export format unchanged; no descriptor change.
   - This is a prerequisite for making override-OFF reprojection usable (same-frame V_g), and
     is harmless with the override ON (the snapshot equals the override written at the push).

NEXT (unchanged main blocker): scope the guest-camera override to the mask/guest-character
pass only, or eliminate it now that the same-frame camera is exported; then finish the
host-depth occlusion tuning. BLOCKER 1 (host ped still writes depth despite
SET_ENTITY_VISIBLE + SET_ENTITY_LOCALLY_INVISIBLE + SET_PLAYER_INVISIBLE_LOCALLY, already in
`gta_bridge/src/main.cpp`) is still open.

### DEPLOYED + LIVE (2026-10-04, session 5): guard fixed, matte healthy, override-off reprojection

Deployed `dist\prototype_headless.dll` (close Prototype, rebuild, re-inject via
`Start-Bridge.ps1 -SkipGtaLaunch` while GTA stays up). Live on the save-free bootstrap
(Prototype boots straight to gameplay; `source=PROTOTYPE`, no crash, bridge + GTA client
connected).

FIRST DEPLOY caught a bug in the guard itself: the fraction test
(`np*8 > count`) fired on a LEGITIMATE small batch (Mercer has ~4 elements; `np=4 count=23`
=> 32 > 23). Because the guard then reset `g_playerElementOffset` to 0 and the learner's
`scanBatches` cap was already exhausted, learning stopped and the matte died
(`playerOff=0x0`, `matteFrames` frozen). FIX: the guard triggers on an ABSOLUTE count only
(`np > 32`); a legitimate player batch is a handful (~4). It no longer clears the learned
offset - it just skips the redirect for that one batch. Confirmed live: `playerOff=0x5C`
stable, `elMatches=4`, no implausible warnings in the current run, `matteFrames` rising,
matte/depth bboxes identical (`align matteBBox == depthBBox`), `exportFrames` rising.

The same-frame mask camera (`captureMaskCamera` at the mask draw, exported by `publishMatte`)
is live and is what the compositor now uses. Runtime for the test: `prototype_diag.txt=
mercer_matte`, `prototype_camoverride.txt=0` (override OFF), `proto_compositor.txt=
guest_reproject`, `gta_hide_player.txt=1`, GTA topmost via `Set-GtaTopmost.ps1`. Human
observation of the override-off composite pending.

## DEPTH-DEBUG SESSION: occlusion vs capture isolated; override still the blocker (2026-10-04)

Compositor debug modes 6/7/8 were DEAD CODE: their `if (ProtoDebug == 6/7/8)` checks lived
inside `if ((ProtoDebug == 4 || ProtoDebug == 5) && ProtoReproject)`, so `hostdepth`,
`mercerdepth` and `depthdiff` never ran (they fell through to the impostor path). FIXED in
`gta_compositor/shaders/ProtoPassthrough.fx`: the guard is now `ProtoDebug >= 4 && <= 8`.
(ReShade here does NOT auto-reload an edited .fx, but the overlay's **Reload** button DOES
recompile it - confirmed by the debug colors appearing after a manual Reload.)

Findings, all measured live this session:
- **The guest matte is COMPLETE.** Reading `Local\ProtoGtaFrame` directly (`matte_ascii.py`)
  with the override ON shows head + torso + BOTH legs in the 960x600 coverage. So the
  "only head/torso" composite is NOT a capture problem.
- **It is the host-depth (ground) test clipping the lower body.** With occlusion hardcoded
  OFF (shader `kOcclude=false`), the FULL humanoid appears. In `depthdiff`, the lower body
  is GREEN (host nearer) by >=1 m while the head/torso is RED (guest nearer).
- **It is NOT the hidden ped:** in the mode-5 depth debug there is NO bright humanoid in the
  background; the occluder is the ground/street.
- Raising `kMaxBias` (grazing tolerance) to 3.0 did NOT fix it, because
  `allow = min(kDepthBias + kSlopeBias*|ddy(zh)|, kMaxBias)`: where the ground is
  near-perpendicular, `ddy(zh)` is small so only the base `kDepthBias` applies. A >3 m
  mismatch at the legs is a real alignment/scale offset, not grazing.
- The reference `MCPassthrough.fx` only needs `DepthBias=0.04`, so in its case the guest
  surface really sits on the host ground; here it does not, under the override.

Practical notes:
- The ReShade preset PINS the `Host*` uniforms (ReShade rewrites them), so live change must
  be done by HARDCODING the values in the .fx (`kDepthBias/kSlopeBias/kMaxBias/
  kCoincidentTol/kOcclude`) and pressing Reload. A later proper fix is to set these from the
  add-on (file-driven) so they survive the preset.
- The **guest-camera override still eventually crashes** Prototype at `engine+0x717A04`
  (the `0x10717A04` getter re-reads `[obj+0x210]` and the slot now holds a float pattern,
  not a pointer - the known race). It crashed again this session after the user moved.
- With the override OFF, the reprojection **smears**: the warp uses `pl.align_r` verbatim,
  whose rotation is HELD from the first (unreliable heading) sample; the add-on computes a
  motion-Procrustes yaw (`g_motion.delta`) but does not use it in `W`.

Current runtime left in the **working-visual** state: override ON (complete Mercer),
occlusion OFF (`kOcclude=false` in the shader), `prototype_diag.txt=mercer_matte`,
`proto_compositor.txt=guest_reproject`.

NEXT (the real unblocks, in order):
1. **Scope the guest-camera override to the mask/character pass only** (or find a
   crash-free way to render Mercer from GTA's camera) - this removes both the crash and the
   broken guest-world render.
2. OR fix the override-OFF path: drive `W` from a reliable rotation (motion-Procrustes or
   camera-view yaw) and verify against the same-frame camera.
3. Once either is stable, the >3 m lower-body host-depth mismatch needs fixing (vertical
   alignment / guest-vs-host ground) before occlusion can be enabled.

## SCOPED OVERRIDE attempt (world-matrix correction) + depth diagnosis (2026-10-04)

Implemented a **crash-free scoped override**: do NOT touch the engine camera; instead
right-multiply the PLAYER's uploaded world matrices by `C = inv(gtaCamWorld) *
engineCamWorld`, so the character renders from GTA's viewpoint under the unchanged engine
view/projection (row-vector `pos*M*V*P` => `M'=M*C` gives `pos*M*V_gta*P`). Wired:
`prototype_hook.{hpp,cpp}` (`cameraScopedActive`, `cameraOverrideTransform`, skip the +0x90
write in scoped mode), `hooks.cpp` (`prototype_camoverride.txt` 0/1/2 = off/legacy/scoped),
`prototype_d3d9.cpp` (`matMul4r`/`rigidInverse`/`computeScopedCorrection`, applied in
`HookedSetVertexShaderConstantF`; `g_scopedCorrections` in the 2 s stats log).

Result:
- Scoped mode FIRES (`scopedCorr` tracks `mercerMatches`) and does NOT crash Prototype
  (the engine camera is untouched) - the crash-free property is real.
- With occlusion OFF it renders a **complete** humanoid.
- BUT the scoped render is **horizontally offset** from Michael: measured matte bbox
  centre u=0.505 vs the expected ~0.378 (HostTan/GuestTan-corrected) => ~0.12 screen-u
  (~0.3-0.4 m). The legacy override's offset was much smaller (~0.04). Both matrix
  conventions (left/right multiply) were tried; right-multiply is mathematically correct
  for row-vector, so the residual points at the engine's matrix pipeline (the world matrix
  we match is not the full render transform, or the render view != inv(view+0x90)).
- Because of that offset, the host-depth test missamples and clips scattered pieces
  (not just the lower body) when occlusion is ON.

**The vertical `sink` was measured** (legacy and scoped): with `feet_offset_y=0` the matte's
feet sit ~0.15 in v BELOW Michael's feet (~0.6 m) - Prototype's reported player root is
~0.6 m above the model's feet. The ground therefore occludes the lower body. `feet_offset_y`
CANNOT cleanly fix it: it shifts `T_align`'s translation, which moves the character AND the
mapped camera (so it also changes apparent size/position; tried -0.6 -> character moved up
AND got bigger AND left Michael). A clean fix must offset the CHARACTER's render transform
only (e.g. add a GTA-up translation to the scoped correction's `M'`), leaving `T_align` /
the camera mapping alone.

Also fixed this session: compositor `.fx` debug modes 6/7/8 were DEAD (their checks were
inside `if (ProtoDebug==4||5)`); guard widened to `ProtoDebug>=4 && <=8` so `hostdepth` /
`mercerdepth` / `depthdiff` work. ReShade here does not auto-reload, but the overlay's
**Reload** button does recompile the .fx. The ReShade preset PINS the `Host*` uniforms, so
occlusion params are now HARDCODED in the .fx (`kDepthBias/kSlopeBias/kMaxBias/
kCoincidentTol/kOcclude`).

Restored to the checkpoint baseline at handoff: `prototype_camoverride.txt=1` (legacy),
`feet_offset_y=0`, occlusion ON at 0.04/0.5/0.6/0.8, `prototype_diag.txt=mercer_matte`,
`proto_compositor.txt=guest_reproject`.

Follow-up measurements (`align_check.py`: matte bbox vs Michael's projected UV):
- LEGACY (camoverride=1): matte center u=0.4448 vs Michael u=0.4442 -> delta ~0 (correct).
- SCOPED (camoverride=2): u=0.4833 -> +0.035 offset, body ~0.077 higher. So the scoped
  correction is NOT exactly equivalent to the legacy +0x90 write (the camera read at
  `cameraWorldMatrix()` is evidently not the exact render view for the character's pass).
- LEGACY sink: matte feet ~0.17-0.23 in v below Michael's feet (~0.9 m) -> the root is at
  the model's centre, so the lower half renders into the ground.
- A per-character `kSinkUp = +0.9` (add to the matched world matrix's proto +Y before the
  scoped correction) did NOT raise the character in practice - the matched matrix's space/
  axis is not the straightforward proto Y. Needs the actual matched matrix dumped to pick
  the right axis (row vs column translation, and which axis is up).

So the two remaining, well-defined tasks are unchanged: (1) get the scoped render to match
the legacy placement exactly (dump the matched world matrix + the live view/proj constants
to find the discrepancy), and (2) apply the sink offset along the correct axis.

## FINAL-RENDERED CAMERA + FEET OFFSET + scoped placement residual (2026-10-04)

Big fix (per Universal Modder): the GTA camera driving the guest render + host depth must be
the **FINAL RENDERED camera**, not the gameplay camera. `gta_bridge/src/placement.cpp` now
uses the final-rendered natives (in this SDK they are the mislabeled
`CAM::_GET_GAMEPLAY_CAM_COORDS`=0xA200EB1EE790F448 and `CAM::_GET_GAMEPLAY_CAM_ROT`
=0x5B4E4C817FCC2DFB) and `invoke<float>(0x80EC114669DAEFF4)` for FOV, with near/far from
`0xD0082607100D7193`/`0xDFC8CBC606FDB0FC` (live: near=0.10, far=2000, was hardcoded
0.15/10000). This removed most of the vertical sink.

Runtime feet calibration: `prototype_feetoffset.txt` (new; `hooks.cpp`, re-read ~1 Hz, added
to the reported Proto player Y). It offsets the Prototype origin so Mercer's FEET, not his
model origin, coincide with the GTA player anchor. **Calibrated live to +0.05** (visual: feet
stand on the ground; anchor is the ped CENTRE, the matte feet land on the ground contact).
Config: `feet_offset_y` (ini, static) + `prototype_feetoffset.txt` (runtime) both add.

Scoped override status (`prototype_camoverride.txt=2`): Prototype's **world renders normally**
(no road/building corruption, no crash) - the scoped path is the right architecture. With
occlusion OFF it shows a complete Mercer at the calibrated height.

REMAINING blocker: the scoped render is still ~0.3 m (0.04-0.06 screen-u) off the legacy
placement. Measured back-to-back with the final-rendered camera: legacy delta-u ~0; scoped
~+0.06. The [match] dump shows the player world matrix is identity with translation
(0,24.91,0); the engine camera world (m90) is a clean rigid transform; so C=inv(G)*E should be
exact yet is not -> the engine's actual VIEW for the character pass is not exactly
inv(cameraWorld +0x90). Until that is reconciled the depth test missamples and clips
scattered body parts. (The legacy override gets correct placement because it writes the
camera object itself, but it corrupts Prototype's world and eventually crashes.)

Runtime left: `camoverride=2` (scoped), `feet_offset_y=0`, `prototype_feetoffset.txt=+0.05`,
occlusion ON (hardcoded 1.0/1.0/1.5/1.0), `prototype_diag.txt=mercer_matte`,
`proto_compositor.txt=guest_reproject`, final-rendered camera deployed.

### FINDINGS: engine view at +0x50; scoped render differs; host depth still rejects legs

- The render-view object stores the engine's ACTUAL **view matrix at +0x50** (translation
  ~(0,-15.8,7.3), rotation = transpose of the +0x90 world rotation). It is NOT exactly
  inv(+0x90) (x differs ~1.35). Added `hook::engineViewMatrix()` (reads +0x50) and used it
  in `computeScopedCorrection` (C = inv(G)*inv(view)).
- Even so, back-to-back with the legacy override (same frame): LEGACY matte bbox 56x262
  (delta-u ~0) vs SCOPED 92x303 (delta-u ~+0.06) - the scoped character is BIGGER and offset,
  not just shifted. => The engine's character pipeline is NOT `pos*M*V*P` with an independent
  per-object world matrix, so the per-matrix correction cannot reproduce the camera move.
  The legacy +0x90 write IS the correct mechanism (it moves the actual camera), which is why
  it alone places Mercer exactly.
- Host-depth occlusion reliably rejects the LOWER BODY (~>=1 m, `depthdiff` green) even with
  the final-rendered camera, the +0.05 feet offset (feet visually on the ground), and a 1.0 m
  bias. The head is red (guest nearer), legs green (host nearer), rest olive (no guest hit).
  => The HOST depth buffer sampling/planes are suspect, independent of placement.
- Next decisive step: numeric host-vs-guest depth at the character's pixels. Needs a
  ProtoCompositor rebuild (read ReShade's DepthBuffer `depth_stencil` in on_begin_effects,
  copy to a readable resource, log zh vs the exported zm) + a GTA restart.

Runtime left at handoff: `camoverride=1` (legacy, correct placement, world visually broken),
occlusion OFF (full Mercer), `prototype_feetoffset.txt=+0.05`, final-rendered camera deployed.

### ROOT CAUSE of the occlusion failure: guest-vs-GTA projection/scale mismatch

Numeric screen capture of `depthdiff` (host vs guest depth output) + matte analysis:
- HOST depth is fine: a smooth 7.1 m -> 3.6 m gradient down the ground/background.
- GUEST depth from the compositor's ray-march is WRONG on the lower body: 2.7 m at the head,
  saturates >=20 m on the legs. The march samples the mask OFF the character there.
- Cause: the guest-rendered character does NOT match GTA's screen size. Matte character spans
  v 0.50-0.96 (height 0.46); GTA character spans v 0.59-0.96 (height 0.37) -> the guest renders
  Mercer ~24% BIGGER than GTA renders Michael.
- Why: the camera override writes the GTA camera WORLD (+0x90) but keeps the engine's own
  PROJECTION (FOV ~50.5 deg, aspect 1.60, 1920x1200), while GTA renders at 50 deg / 1.778.
  The compositor's linear `HostTan/GuestTan` UV scale cannot reconcile a 24% size mismatch.
- FIX: make the guest render with GTA's exact projection - write the camera object's FOV/aspect
  fields from GTA (render-view +0x14 hfov, +0x18 vfov, +0x1C aspect(+0x28/+0x2C tan halves)),
  or otherwise drive a GTA-matched projection - so the mask is a true 1:1 render of GTA's view.
  Then the compositor can sample the mask at the GTA pixel UV directly and the depth will match.

### SOLVED: full body + correct wall occlusion (2026-10-04)

Applied the fix and it works end-to-end:
1. **Final-rendered camera** on the GTA side (placement.cpp + input_capture.cpp use
   GET_FINAL_RENDERED_CAM_* and the final-rendered FOV; aspect sent in CameraState.aspect).
2. **Projection match**: `hook::setCameraProjection(vfov_rad, aspect)` writes GTA's FOV/aspect
   into the guest render-view camera (+0x14/+0x18/+0x1C/+0x28/+0x2C) whenever the override is
   armed. The guest now renders Mercer with GTA's exact projection. Verified in the exported
   frame: hfov 1.384 rad, aspect 1.7778.
3. **Direct mask sampling**: `ProtoPassthrough.fx` detects the identity warp and, instead of
   the (buggy) ray-march, samples PROTOCOLOR/PROTODEPTH at the GTA pixel UV directly -
   `zm = GuestLinear(maskDepth)`, `cover = maskColor.a`. This fixed the lower-body clipping
   (the ray-march had been sampling off the body and returning garbage depth).
4. **Tight occlusion bias**: `kDepthBias=0.02, kSlopeBias=0.2, kMaxBias=0.15,
   kCoincidentTol=0.12`. The old coincident tol of 0.8 was forgiving walls near Mercer's own
   depth, so he showed through them; tightening it makes walls occlude correctly.

Result (human-verified, legacy override): in the open, Mercer's FULL body shows; behind walls,
he is hidden. NEW BASEPOINT: `prototype_feetoffset.txt = +0.15` puts his feet on the ground
(calibrated live: +0.10 floating, +0.20 sinking). The final rendered camera had already fixed
the earlier ~0.9 m sink.

REMINDER: this uses the legacy camera override (`prototype_camoverride.txt=1`), which visually
corrupts Prototype's own world (roads/buildings) and still eventually crashes at
`engine+0x717a04`. The world corruption is irrelevant (we only use the mask), but the crash
remains the last open issue. The scoped path (camoverride=2, world normal, no crash) does not
render 1:1 yet, so direct sampling does not apply to it - it would need the scoped placement
reconciled (see above) to use the same direct-sampling + projection-match approach.

## SESSION 7 (2026-10-04) - scoped-placement reconcile: draw-time transform dump

Started from the session-6 basepoint. Goal: reconcile the crash-free scoped path
(`prototype_camoverride.txt=2`) to the legacy 1:1 render. Analysis only + one
diagnostic build (no runtime yet).

### Findings from the session-6 logs (the `[vscam]`/`[vsstate]` one-shot dumps)

The `[vscam]`/`[vsstate]` lines at log lines 580426 and 593279 belong to SCOPED runs
(line 593318 shows `scopedCorr=60`). Decoded:
- Matched player world matrix is trivial: identity rotation + translation
  `(0.00, 24.91, 0.00)` (`[match]`). Its rotation is identity, so the character's
  screen orientation comes entirely from the engine camera, not its own matrix.
- Engine camera world `E` (+0x90) is a clean rigid transform, e.g.
  `t=(-0.0189, 25.4391, 3.9675)` - ~4 units behind / 0.5 above the player (third person).
- The render-view projection fields ARE GTA-matched even in scoped mode
  (`[view] ... +1C=3FE38E39` = aspect 1.7778, hfov 1.384 rad) because
  `applyCameraOverride` writes them before the `g_camScoped` early-return.
- The `[vsstate]` dump was taken INSIDE the `SetVertexShaderConstantF` hook, i.e.
  BEFORE forwarding the upload -> `GetVertexShaderConstantF` returned the PREVIOUS
  state, not the constants the character shader uses. None of the logged blocks
  matches `inv(E)`, so this dump cannot identify the character pass's real view.

Hypothesis: in scoped mode the engine does not rebuild view/projection from the
render-view object (writing +0x14/+0x18 does not reach the character pass); the +0x90
write is what forces the rebuild in legacy. The scoped character is therefore sized by
the ENGINE camera distance, not GTA's -> the observed ~24% size / ~0.06 u residual.

### Change (diagnostic only; built, not yet run)

`prototype_headless/src/prototype_d3d9.cpp`:
- New `prototype_xformdump.txt` runtime flag (`g_xformDump`), read at ~1 Hz alongside
  `prototype_diag.txt`. Off by default -> baseline unchanged.
- `g_lastMatchedM` snapshot at the matched upload.
- `dumpDrawState()` called from the Draw* hooks (`maybeDumpDrawState`, 2 s throttle,
  gated on `g_xformDump && g_mercerActive`). At DRAW time it logs:
  player pos, `E`(+0x90), `V`(+0x50), projection params, GTA `G`, `C=invG*invV`,
  matched `M`, viewport, FVF, and every non-zero VS constant `c0..c255`.
- 2 s status line now appends `scoped=%d xdumps=%u`.

`dist/prototype_headless.dll` rebuilt (Release, x86).

### Next (runtime)

In the Prototype game dir: `prototype_camoverride.txt=2`, `prototype_diag.txt=mercer_matte`,
`prototype_xformdump.txt=1`; GTA `proto_compositor.txt=guest_reproject`. Read the `[xform]`
blocks: compare `M`, `C`, and the true VS constants against the legacy run to find the
register holding the character view/projection, then correct C (or override that register
for the player draw only) so the scoped render is 1:1.

### SESSION 7 follow-up - runtime results + correction math

Runtime (GTA already up, fresh DLL injected, scoped=2, xformdump=1):
- Confirmed the scoped world correction is applied and reaches the shader: at the corrected
  (pending) draw, `c4..c7` equals exactly `Mprime`.
- `V(+0x50)` is EXACTLY `inv(E(+0x90))` (verified numerically) - the earlier "+0x50 != inv(+0x90)"
  note was a different frame.
- Numerically, with the old `kSinkUp=0.9` REMOVED, `M' * V` (scoped view space) equals
  `M * inv(G)` (legacy view space) to 4 decimals -> the base correction `C=invG*invV` is exact.
- The engine's character projection in scoped uses GTA's hfov (w=1.20628 -> 79.32 deg) but the
  ENGINE's aspect 1.6 -> hy=1.93005 (vfov 54.78 deg), not GTA's aspect 1.7778 (hy=2.14451).
  Added `S=diag(1, aspect_gta/aspect_engine, 1, 1)` into C (C = invG*S*invV); live dump shows
  aspects gta=1.77778 engine=1.60000 s=1.11111. Code: `computeScopedCorrection`, plus
  `hook::cameraAspect()` and `g_engineAspect` (viewport aspect, read ~1 Hz in Present).
- Removed the obsolete `kSinkUp` (feet are handled by prototype_feetoffset.txt on the GTA side).

Open problem: live A/B (same static camera, night) STILL differs - legacy renders the character
noticeably larger/closer than scoped, despite the math predicting identical UVs. And the engine
constant block `c0..c3` at the draw is NOT `V*P` (rotation matches `V_rot*diag(w,h,fz)` but the
translation row differs: w=4.02 vs 7.35 for V*P), so `c0..c3` is not clearly the character's
view-projection. GetVertexShaderConstantF taken in the Draw hook may be reading a block that
belongs to a different pass/state, so the "which constants does the mask shader actually use"
question is still unanswered.

NEXT: identify the character/mask pass's real transform. Options: (a) log the render target +
shader handle + vertex declaration at the corrected draw to confirm it is the mask draw;
(b) hook the SetVertexShaderConstantF payload sequence for the player batch and correlate with
the mask draw; (c) read the VP from the D3D9 fixed-function state if the mask uses it. Until the
real character view/projection is identified, the world-matrix-only correction cannot be proven
1:1. The sink removal is kept (it is provably correct); the S aspect term is kept (theoretically
required) but unverified against a trusted reference.

Runtime left: scoped=2 (crash-free), prototype_diag=mercer_matte, prototype_xformdump=1,
prototype_feetoffset=0.15, GTA proto_compositor=guest_reproject, gta_hide_player=1. GTA and
Prototype left running.

### SESSION 7 - DECISIVE: the mask ignores the corrected world matrix

Offset probe (new `prototype_scopedoffset.txt` = "x,y,z" world units, added to the corrected
Mprime translation; read ~1 Hz; live, no crash):
- With offset (3,0,0): `[xform] Mprime(corrected)` translation x changed 0.3993 -> 3.3993
  (proves the offset reaches the uploaded matrix).
- `align matteBBox` was IDENTICAL with and without the offset:
  (441,188)-(527,471) vs (449,193)-(527,471)/(441,188)-(527,471) - no movement.

CONCLUSION: the player/mask draw does NOT use the world matrix we correct (c4..c7). The engine
pre-transforms the character's vertices into world space (or otherwise does not apply the
per-object world matrix for the mask position), so the scoped world-matrix correction cannot move
Mercer. `scopedCorr` counts corrections, but they have no visual effect. This also explains why
the "scoped" mask sat at the same spot before and after the sink/S changes: it is just Prototype's
own camera view (E), which only coincidentally sat near GTA's.

Legacy works because it moves the ENGINE CAMERA (+0x90) - i.e. the VIEW - which affects all
world-space geometry. That is the actual lever; it corrupts the world and races -> crash.

Also: a one-off crash (8:59:36) was seen in OUR dll (prototype_headless.dll+0x4DBDD, read of
0x3F800000) on a device-hook path; it did not reproduce across later launches with the same build
(dump on or off), so it is treated as transient for now.

NEXT DIRECTION: affect the VIEW/PROJECTION for the mask pass only, not the per-object matrix:
- At the mask draw (Hooked10621060, after binding g_maskRT and before g_orig21060(playerEls)),
  temporarily override the shader view/projection constants to GTA's (V=inv(G), P_gta), draw the
  player elements, then restore. Requires identifying the actual VP register/s the mask shader
  uses. c0..c3 at the draw had the camera's orientation but did NOT equal V(+0x50)*P (its w was
  4.02 vs 7.35 at the origin), so it is not yet confirmed as the character VP.
- Or temporarily write +0x90=G only during the mask draw and restore immediately after (narrows
  the race window to the draw, away from the engine's camera-update pass).
The world-matrix scoped path is now considered a dead end (keep the code but it cannot work).

Runtime left: scoped=2, prototype_diag=mercer_matte, prototype_xformdump=1 (stable this session),
prototype_feetoffset=0.15, GTA proto_compositor=guest_reproject, gta_hide_player=1.

### SESSION 7 - scoped alternatives all fail; only the VIEW (legacy) works

Tested, live, with runtime toggles (no rebuild between probes):
- OPTION 2 - swap `+0x90` to GTA's camera only around the mask draw, restore after
  (`prototype_scopecamswap.txt = 1`): matteBBox IDENTICAL. The mask's view is baked at frame
  start, so a draw-time `+0x90` write is too late.
- OPTION 1 - override the shader VP constant `c0..c3` with GTA's VP at the mask draw
  (`prototype_scopecamswap.txt = 2`): matteBBox essentially unchanged (left edge 441->450, ~noise).
  `c0..c3` is not the character VP (its rotation matches `V_rot*diag(w,h,fz)` but its translation
  row is a different camera).
- Compositor reprojection path: cleared the identity-warp flag in scoped mode
  (`publish(... cameraOverrideActive() && !cameraScopedActive())`) and published the guest's
  ACTUAL engine projection (`proj[5] = proj[0]*engineAspect`). Result: no Mercer at all - the
  reprojection/ray-march finds nothing.

Combined with the earlier proof that the corrected world matrix `c4..c7` is ignored, the scoped
mask cannot be placed from our side via any per-object/per-draw lever we have found. The
character is pre-transformed by the engine into world space with a view we have not located.

STATE: legacy (`prototype_camoverride.txt=1`) with `mercer_matte` still composites 1:1 (confirmed
with the new DLL); it remains the only working render, and it still eventually crashes at the
camera race (`engine+0x717a04`, getter `0x107179D0` re-reads `[obj+0x210]`).

STRONGEST REMAINING OPTION (to be crash-free AND correct): keep the legacy camera override but
neutralise the engine race - inline-patch the getter at engine RVA `0x7179D0`/`0x717A04`
(prototypeenginef.dll) so it reads `[ecx+0x210]` once and null-checks before `[eax+8]`, or hook
the function to return a safe value when the sub-object is mid-update. This is engine-code
patching (safety: local, reversible, no game-file change) and would let the working override run
without crashing. Otherwise accept the legacy crash.

Runtime left: `prototype_camoverride.txt=1` (working, crash-prone), `mercer_matte`,
`xformdump=0`, `scopecamswap=0`, `scopedoffset` removed, `feetoffset=0.15`,
GTA `proto_compositor=guest_reproject`, `gta_hide_player=1`.

### SESSION 7b - crash fix: guard the camera sub-object getter twins (works)

Root cause pinned by disassembly of prototypeenginef.dll:
- accessor FUN_0x7582A0 = `mov eax,[ecx+0x210]; ret` (returns the camera sub-object ptr).
- TWO wrapper getters read it TWICE and dereference only the SECOND read:
  * FUN_0x717990(obj) -> `fld [eax+0x10]`  (crashed here at +0x7179B6 after we fixed only the other)
  * FUN_0x7179D0(obj,sel) -> `fld [eax+8]` (sel==1) / `[eax+0xc]` (sel==0); crashed at +0x717A04
  Between the null-checked first read and the second read the engine clears/replaces [obj+0x210]
  (under the legacy camera override); the slot then holds a float (0x3F800000 / 0x3F02F27B) -> read
  as a pointer -> access violation. The first fix (guard B only) merely moved the crash to A.
- FIX: inline-hook BOTH entries and reimplement as a single validated read
  (`camSubObject()`: read [obj+0x210] once, reject null and values outside 0x10000..0x7FFF0000,
  SEH-guard the deref) returning the engine's own default (0x10D946E0) on any invalid state.
  Code: prototype_hook.cpp `HookedCamGetterA` / `HookedCamGetter` / `installCameraGetterGuard()`,
  called from installWorldMatrixHook. Log: "camera-getter crash guard installed A=1 B=1".
- VERIFIED: with the legacy camera override active (camoverride=1) the guest ran ~10 min including
  gameplay/camera movement with the crash log growing 0 bytes (previously died ~8.5 min at +0x7179B6,
  and ~1-2 min at +0x717A04 before any guard). Composite still 1:1.
- NOTE: working set grew 280MB -> 763MB over ~10 min; watch for a leak (could just be streaming).

Remaining (if it crashes again): the accessor has 2 more single-read callers (RVA 0x718C4E, 0x76CE73)
that are not yet guarded.

### SESSION 8 - minimap/radar overlaps the composite (known limitation, deferred)

Reported by user: with the legacy override (`prototype_camoverride.txt=1`), a rectangle at the
bottom-left (the GTA minimap/radar) hides the Mercer silhouette when he is moved over it with the
closest third-person camera; the scene shows through (not the radar art). User A/B: turning GTA's
Radar OFF removes the rectangle -> the radar is the cause.

Investigation: the radar is NOT present in our captures - neither `shot_gta.ps1` (GTA window grab)
nor a full VirtualScreen grab - even though the user sees it on screen, so the radar lives on a
layer GDI CopyFromScreen cannot read; we could not image it directly. Depth views (ProtoDebug 5/6/8)
showed no distinct near-depth block for the radar; the bottom-left ground reads ~4-7 m (same as the
near court), so the exact mechanism (host-depth occlusion vs. draw-order over the composite) is not
pinned down.

Decision (user, "skip it"): NOT worth fixing now. This is a GTA-HUD-vs-composite overlap, not a
camera problem - GTA renders only from GTA's own camera, so the final experience will either
hide/replace the GTA HUD (artifact disappears) or composite after the HUD. Deferred; the crash
guard (session 7b) and the 1:1 legacy render are unaffected.

Runtime restored: GTA `proto_compositor=guest_reproject`, radar back ON, `gta_hide_player=1`;
Prototype `prototype_camoverride.txt=1`, `prototype_diag.txt=mercer_matte`.

### SESSION 8b - new fatal crash after 33 min (engine object-list cleanup)

With the getter guard active (`A=1 B=1`), the legacy override ran ~33 min then died on a NEW,
different fault:
- `prototypeenginef.dll+0x663ED0  access=write faultAddr=0x509502FC` (`add byte [ecx+3], -1`,
  ECX=0x509502F9). tid 0x4590, tick 132615015.
- Caller `+0x655EDB`: a cleanup routine iterating a container at `[edi+0x50]` (count `[edi+0x54]`),
  calling the byte-dec helper on each element. One element pointer was garbage -> the decrement
  wrote out of bounds and killed the process.
- Counts in the accumulating `prototype_crash.log`: this site appears exactly ONCE (double-logged);
  the old getter crashes `0x717A04` (x10) / `0x7179B6` (x2) have NOT recurred -> the guard works.

Interpretation: this is engine object-lifecycle/streaming, NOT our code. It is the previously
documented underlying risk ("legacy works because it moves the ENGINE CAMERA - it corrupts the
world and races -> crash"). Guarding the getters removed one race; the override still perturbs the
engine's object/streaming management and a stale pointer eventually surfaces elsewhere. The legacy
override is therefore a 1:1 render but not fully stable (~30-min MTBF).

Decision (user): accept it for now as a known limitation, relaunch, and continue with the
gameplay/input vertical slice on top of the working render. A render-only override (override just
the rendered view/projection, leave the engine camera/streaming untouched) remains the candidate
future fix if stability becomes blocking.

### SESSION 8c - fix: fault-safe recon scanner (our DLL crash, +0x437B9)

The relaunch crashed again after a few minutes, this time in OUR DLL:
`prototype_headless.dll+0x437B9` (read of `0x3A47E000`), a recurring site (6 hits in the accumulated
log). Disassembly + the linker map pinned it to `recon::findInstancesNamed`
(`prototype_recon.cpp`): it walks the whole address space (`0x10000..0x7FFF0000`) reading
`*reinterpret_cast<const std::uint32_t*>(a)` with NO fault guard. Between the `VirtualQuery` that
approved a region and the read, the engine (destabilised by the legacy override) can free the
region -> access violation -> fatal (this read is not under the readU32At SEH probe).

FIX (`prototype_recon.cpp`):
- New SEH-guarded chunk copy `safeCopy()` (no unwinding objects) + `kScanChunk = 64 KiB`.
- `findInstances` and `findInstancesNamed` now copy each region in 64 KiB chunks under SEH and scan
  the local buffer; a chunk that faults is skipped (region freed mid-scan) instead of killing the
  process.
Built (Release x86, `dist/prototype_headless.dll` 710144 bytes). Relaunched + injected
(PID 40680): recon completed (`finished after 1 scan(s)`), process stable, bridge live.

NOTE: the recon full-memory walk pulls the entire address space resident, which explains the earlier
observed working-set jump (~280 MB -> ~760 MB) - it is the scan touching pages, not a leak.

### SESSION 8d - textured Mercer (shaded colour from the main frame)

Goal (user): render Prototype's actual shaded Mercer in GTA instead of the flat white silhouette.
Diagnosis:
- `publishMatte` published `g_maskRT` directly, and the mask RT is a pure WHITE coverage matte
  (parsed `d3d9_mercer.bmp`: every covered pixel RGB = 255,255,255, std 0). The player is drawn
  into the mask with the engine's normal draw, but the output there is flat white - the mask RT is
  a coverage pass.
- `captureFrame` (`prototype_diag=capture`) proved the MAIN frame has fully SHADED Mercer
  (`d3d9_frame.bmp` 1920x1200 -> a normal shaded character). So the colour must come from the main
  frame, not the mask.

Fix (`prototype_d3d9.cpp`):
- New `g_colorRT` (mask-size A8R8G8B8), created/released in `ensureMatteTargets`.
- `Hooked10621060`: `keepPlayerVisible = capture` (matte || depth_diag) so the shaded player is
  ALSO drawn to the MAIN frame (previously the mask modes removed him from the main RT).
- `publishMatte`: colour = mask RT (keeps the coverage alpha) with RGB overwritten by the MAIN
  frame `StretchRect`-downscaled into `g_colorRT` (a full-res backbuffer readback was the earlier
  perf trap, so it is GPU-downscaled to mask size first). Depth still comes from the player-only
  mask resolve, so `hit` (depth < 1) + `visible` gate the composite exactly as before.
Built + deployed + relaunched (PID 16244). VERIFIED in GTA: Mercer now renders SHADED (jacket,
jeans, hood) on the tennis court - the white silhouette is gone.

Remaining polish: silhouette edges show some speckle/holes (coverage-alpha noise) and the mode must
stay `mercer_matte` (not off) so the mask/depth are captured.

### SESSION 8e - camera override rework: feed GTA's xform into the engine's own push

User: Mercer looked "bugged" (ragged edges / holes / flicker); attributed to the engine-breaking
camera override. Disassembly of `0x106DCE40` (engine RVA 0x6DCE40) shows what it really does:
```
view[0x90] = *xform;         // copy the camera world transform
view[0x50] = view[0x90];     // copy world -> view
0x107CF530(view+0x50);     // recompute derived view state
ret 4
```
So it is a FULL, self-consistent camera update FROM the xform. The legacy override called this with
the engine's own xform and then POKED `view[0x90]` = GTA afterwards - leaving `view[0x50]` and the
derived state built from the ENGINE's camera. That internal inconsistency is the ragged/incorrect
render, and the engine's later per-frame recompute of the mismatch is the race that corrupted
`obj+0x210` and crashed.

FIX (`prototype_hook.cpp`):
- New `cameraXformForPush()` (`extern "C"`): snapshots GTA's mapped camera under the seqlock + the
  same finite/orthonormal validation, returns a stable pointer or nullptr.
- `HookedViewPush` (naked) now calls it and, when non-null, passes GTA's transform INTO the engine's
  own push (`g_origViewPush`) in place of the engine's xform. The engine then runs its full update
  from GTA's transform -> the render-view object stays CONSISTENT. No direct `+0x90` poke.
- `applyCameraOverride` still applies the FOV/aspect projection fields (post-push) but SKIPS the
  `+0x90` write when xform-sub is on.
- Runtime toggle `prototype_xformsub.txt` (1=feed xform, default; 0=legacy +0x90 poke) read ~1 Hz in
  `hooks.cpp`; `setCameraXformSub()`/`cameraXformSubActive()` in the hook API.
Built + deployed + relaunched (PID 37788). VERIFIED: shaded Mercer renders with clean (non-ragged)
edges; crash log frozen; matte bbox aligned. The `+0x210` race should no longer occur because the
object is never left inconsistent - expect the ~30-min engine crash to be gone too (to be soaked).

### SESSION 8f - why Mercer looks "hollow": the guest drops his torso mesh
- User reports Mercer is constantly hollow / see-through ("you can see his eyes and mouth"). A screen
  grab of the front-facing pose reproduces it: the chain-link fence shows *through* his torso.
- Instrumented the mask draw (once) in `prototype_d3d9.cpp` (~L758): state = COLORWRITEENABLE=0xF,
  ALPHABLENDENABLE=0, ZENABLE=1/ZWRITE=1/ZFUNC=2, CULLMODE=3(CCW), sRGB=0, ps/vs bound, **tex0=NULL**.
  Only **1 bound render target** (no MRT) -> rules out the earlier "colour lands on a different RT"
  theory. The batch is a colour pass with a per-element texture bound inside `g_orig21060`.
- Coverage analysis of `d3d9_mercer.bmp` (front pose): a ~18 px-wide vertical **gap through the
  torso** is *not* covered (bbox 378..484 x 299..555, 13359 covered). Filling it from the main frame
  did NOT fix it, because the **main frame is also missing the torso** there (host fence shows).
- Root cause: `Hooked10621060` only redirects elements it fingerprints as the player (world-position
  triple match at the learned offset, or direct playerGo/drawable/handle reference -
  `elementPositionMatches` / `playerElementKind`). Mercer's torso mesh is a separate element that
  matches neither -> it stays in `otherEls` and is never drawn into `g_maskRT` (nor into the main
  frame as a redirected draw). The mask DS *is* cleared each frame (`resetMatteTargets`, called at
  end of Present), so this is NOT depth occlusion - it is element classification.
- Confirmed the "let the host character fill it" idea is a dead end: setting `gta_hide_player=0`
  shows the GTA host character *and* the guest character at once, and they are **misaligned in both
  scale and position** (guest head sits at the host's chest) - a double image, not a fill. Restored
  `gta_hide_player=1`.
- NEXT: fix the guest so the whole player mesh is captured - either match sibling meshes that share
  the matched element's owner/parent pointer, or capture the player by clearing depth + redirecting
  the player-owned batch. Then re-check the torso coverage is solid.

### SESSION 8g - CORRECTION: the hollow is INSIDE-OUT rendering, caused by the camera override
- 8f's "torso mesh not classified" conclusion is WRONG for the general case. Re-checked: the mask
  silhouette is a SOLID filled silhouette (see `mask_shape.png` / `mask_now.png`), the guest main-frame
  render shows Mercer fully shaded and solid (`guest_frame2.png`), and the guest depth coverage equals
  the mask coverage. So neither the mask nor the guest colour is missing the torso. The 18 px gap in
  8f was a POSE-specific connected gap, not a classification failure.
- Real cause (matches what the user remembered): **the engine renders the character inside-out when
  the camera override is active.** Evidence: forcing `D3DRS_CULLMODE = D3DCULL_NONE` around the player
  draw turned him into a flat **untextured blue** silhouette - i.e. we were seeing the BACKFACES. With
  normal culling (`CULLMODE=3`, CCW) the engine culls the intended front faces, so we look straight
  *into* Mercer (his face inside the hood, the glowing chest interior, "hollow"). Reverted the cull
  test (it made it worse, flat blue).
- The user independently confirms this is an ENGINE-side effect: they previously saw the same
  see-through on **pedestrians** in Prototype whenever the camera override was running. It is not the
  compositor.
- Mechanism: the override substitutes GTA's camera (mapped into Prototype world, `cameraToProto`) for
  the engine's own render-view transform (`HookedViewPush` -> `cameraXformForPush`). The engine derives
  its view/projection from that, and something in the derived transform flips the triangle facing so
  the winding is inverted -> front-face culling removes the character's outside. D3D9 has no
  front-face-winding state, so this can only be fixed at the transform.
- Candidate fixes (pick one):
  A. Correct the handedness of the fed transform (negate the appropriate axis / ensure the right
     determinant) so the engine's culling picks the shaded front faces. May mirror the scene - would
     need a compensating flip in the compositor.
  B. Feed the engine the inverse convention (camera-to-world vs world-to-view) if that is what its
     push expects, which would un-invert the derived handedness.
  C. Render the character with the engine's original (un-overridden) camera; override only the world.
- NOTE: Windows Defender kept deleting `dist\injector32.exe` (ThreatID 2147738096); several earlier
  test runs never loaded the new DLL. Added a Defender exclusion for the repo (user, elevated).

### SESSION 8h - FIXED: "hollow" Mercer was the camera override rendering him inside-out
- Tried B (feed the engine the INVERSE of `cameraToProto` from `cameraXformForPush`): the character
  vanished entirely (wrong convention) -> reverted. Confirms the current orientation is the one the
  engine's push expects.
- The alignment determinant is `det=1.000` (logged in `gta_bridge.log` `[align]`), so the transform is
  not mirrored - the winding flip is introduced by the engine's derivation, not a reflection in T_align.
- Turning off the FOV/projection override (`prototype_fovoverride.txt=0`) did NOT fix it.
- FIX THAT WORKED (option A): in `cameraXformForPush` (`prototype_hook.cpp`), **mirror the right (X)
  axis** of the transform handed to the engine's own render-view push (`mir[0..2] = -sx[0..2]`). Mirroring
  the view flips the projected triangle winding, so the engine now culls the *interior* and draws the
  shaded exterior. D3D9 has no front-face-winding state, so this is the only lever.
  - VERIFIED: the raw guest render now shows Mercer SOLID and correctly shaded (hood down, face, black
    leather jacket with striped sleeves, white shirt, jeans, boots) - `guest_mir.png`. The GTA composite
    is solid and correctly aligned across frames (`mk_stack.png`).
  - The guest scene is now mirrored left-right; the compositor's guest-depth reprojection follows the
    same (mirrored) guest camera consistently, so the composite is correct and in-place. No compositor
    change was needed.
  - Reversible at runtime: `prototype_mirror.txt` = "0" disables the mirror (default = on).
- Session toggles left in place: `prototype_diag.txt = mercer_matte`, `prototype_camoverride.txt = 1`,
  `prototype_xformsub.txt = 1`, no `prototype_fovoverride.txt` (FOV override on), no `prototype_mirror.txt`
  (mirror on). GTA side: `proto_compositor.txt = guest_reproject`, `gta_hide_player.txt = 1`.
- Reminder: Windows Defender must keep the repo exclusion or `dist\injector32.exe` is deleted and
  Start-Bridge fails (or silently runs a stale/un-injected game).


### SESSION 8i - REVERT to 8e (colour experiments produced no gain)

The colour workstream in this session made no net gain, so the tree was reverted to the last
VERIFIED state (SESSION 8e) per the user's instruction.

What was tried and reverted:
- `publishMatte`: replaced the `g_colorRT` StretchRect-downscale colour path with a direct
  full-res backbuffer read-back (and backbuffer-format surface). No improvement - published colour
  stayed flat white in the diagnostic BMP. Reverted to the 8e StretchRect path.
- Added two one-time debug logs (`colour copy fell back`, `mask bind SetRt/SetDS`). Both removed.
- Several re-orderings of the `keepPlayerVisible` player draw (before/after the mask RT swap, and a
  full-batch variant). All reverted to the 8e form: `g_orig21060(self, playerEls, np)` into the main
  frame, NO cull flip.

Findings retained (still true, useful next time):
- `0x10621060` is the engine's flat-WHITE silhouette/coverage pass (`tex0=NULL`, `cw=0xF`,
  `ps=16769D80`). Feeding it the playerEls subset renders flat white, so it can only be used for
  mask coverage - it cannot supply shaded colour.
- The engine DOES draw a shaded Mercer in its own frame (`prototype_diag=capture` -> `d3d9_frame.bmp`
  shows a fully shaded character). That shaded draw is produced by the engine's own pass, not by our
  injected call.
- Mask redirect to `g_maskRT` SUCCEEDS (`SetRenderTarget hr=0`, maskRT 960x600 A8R8G8B8,
  mainRT 1920x1200 fmt=113 A16B16G16R16F). The main frame at the mask silhouette is not Mercer's
  shaded body, so colour read-back is white/blobby.
- Open bug (user): Mercer vanishes when the upgrade menu (Select) is opened in Prototype.

State after revert: `prototype_diag.txt=mercer_matte`, `prototype_camoverride.txt=1`,
`prototype_xformsub.txt=1`, no mirror/fovoverride; GTA `guest_reproject`, `gta_hide_player=1`.
VERIFIED in GTA: shaded Mercer composited with clean edges (8e behaviour restored). Known leftover:
inside-out ("hollow") from the one-sided engine winding.

### SESSION 8j - FIXED: inside-out guest scene (global cull flip while the override is active)

User clarification: the Prototype streets AND buildings render wrong (inside-out / see-through) too,
and ONLY while the bridge drives the camera. So it is not a Mercer-specific winding quirk - the fed
camera transform flips the handedness of the ENTIRE guest scene, so front faces are culled for the
world, the buildings and Mercer alike.

Fix (`prototype_d3d9.cpp`):
- Added an `IDirect3DDevice9::SetRenderState` vtable hook (`kVtSetRenderState = 57`,
  `HookedSetRenderState`, `g_origSetRenderState`, patched in the device-hook setup). While
  `cameraOverrideActive() || cameraXformSubActive()`, it inverts `D3DRS_CULLMODE`
  (CCW <-> CW; NONE unchanged).
- This restores correct front faces for the WHOLE scene at once and does NOT mirror the world, so it
  avoids the body-rotation drift the earlier per-row mirror experiment caused. (Mirroring negated the
  camera's right vector -> reflection -> correct winding but dragged Mercer's yaw.)

VERIFIED (diag=capture, Prototype frame): world + buildings render solid/correct, "SAVAGE" billboard
legible, Mercer fully shaded - no see-through geometry.
VERIFIED (diag=mercer_matte, GTA composite): Mercer composites fully SHADED and correctly oriented -
hood, face/mask, black jacket with red back design, jeans, white shirt tail, boots - no longer a flat
inside-out blob.

State: `prototype_diag.txt=mercer_matte`, `prototype_camoverride.txt=1`, `prototype_xformsub.txt=1`,
no mirror/fovoverride; GTA `guest_reproject`, `gta_hide_player=1`.
Open: (1) Mercer still vanishes when Prototype's upgrade menu (Select) opens; (2) the ~30-min engine
crash soak; (3) true unfocused-input fix (deferred).

## SESSION 9 (2026-10-06) - universal-modder compliance pass (Claude Code, Opus 5.5)

No game was launched this session; nothing below was tested in-game.
- Vendored universal-modder content moved `.opencode\{skills,knowledge,examples}` -> `.claude\` so
  Claude Code loads the skills. `.opencode\` now holds only the opencode plugin (`node_modules`,
  `package*.json`); delete it if opencode is no longer used.
- `agents.md` rewritten from the upstream toolkit copy (its `bin/um`, `skills/` and `knowledge/`
  paths didn't exist here) into a project guide; `CLAUDE.md` imports it.
- SECURITY FIX `shared/websocket.hpp` `handshakeServer()`: refuse handshakes with an `Origin` header
  (403). Browsers skip CORS for WebSockets, so any web page could connect to the loopback server,
  take its single peer slot from GTA and push inputs into Prototype. The native client sends no
  Origin. Syntax-checked with MSVC x86 (`bridge_server.cpp`) + x64 (`bridge_client.cpp`); NOT
  rebuilt into `dist\` (left the running artifacts alone). Verify on the next build: `gta_bridge.log`
  still connects and there's no `ws: rejected handshake` line in `prototype_headless.log`.
- README brought up to date (forward-only F7, GTA-first launch, compositor, runtime toggles,
  install footprint + undo, credits/AI disclosure). Backups taken (see Safety / hygiene).
- Field note drafted: `.claude/knowledge/games/gta-v/prototype-passthrough.md` (status in-progress).
  Not checked with `um kb check` (`um` isn't installed) and not PR'd.
- Publish blockers (for later): decompiler names (`FUN_...`) and retail addresses are in shipped
  source; `um publish check` will flag them. `notes/` holds a stray 4 MB phone photo.
- Follow-up (same session): installed uv 0.12.23 + `um` 0.2.0. `um kb check` PASS on the new note;
  `um kb index --root .claude\knowledge` regenerated INDEX.md (8 notes). `um publish check . --game
  <Prototype>`: 0 FAIL / 34 WARN (Ghidra auto-names in hook source + ghidra scripts; absolute paths,
  mostly in gitignored build trees). Repo is now git (`main`, initial commit f6baa8b); `.gitignore`
  excludes `.opencode/`, `*.bmp`, `notes/*.jpg`, local Claude settings. Tag future verified baselines.
- Rebuilt both components with the Origin fix (2026-10-06 20:06): `dist\gta_bridge.asi` and
  `dist\prototype_headless.dll` updated; previous dist saved in the session scratchpad
  (`dist-before-session9`). New regression test `tests\ws_origin_test.cpp` (real websocket.hpp, port
  18080, no games): PASS browser handshake -> 403, PASS native client connects + round-trips, PASS
  native peer survives a browser attempt. NOT yet run in the real games: next launch, confirm
  `gta_bridge.log` connects and Mercer still composites.
- IN-GAME VERIFIED (2026-10-06 ~20:10, GTA PID 30208, Prototype PID 29564, Start-Bridge without
  -AutoLoadSave, human picked Story Mode): orchestrator injected the rebuilt DLL and the GTA client
  connected. Human: "I can see mercer". Logs since launch: `accepted peer 127.0.0.1` x1, `rejected
  handshake` x0, 30 `[backend] source=PROTOTYPE` / 29 `[gta] recv source=PROTOTYPE`, 0 `[ERROR]`,
  matte 960x600 alphaPx=17980 with matte bbox == depth bbox; ReShade: ProtoCompositor registered,
  ProtoPassthrough.fx compiled, layers 960x600. Both games responding.
  Pre-existing noise, NOT regressions: (a) `reader: UNAVAILABLE ... using SIMULATED backend` prints at
  every startup (167/167 in the log) from the legacy offset reader (`prototype_reader.cpp:184`); the
  ChaseCamera capture still yields source=PROTOTYPE. Misleading - reword someday. (b) crash log gets
  first-chance AVs from our DLL (now +0x53B9D, faultAddr 0x3F800000 = 1.0f read as a pointer) plus
  VCRUNTIME140+0x161EE; previous run logged 1506 of the same family; the process survives (guarded
  reads). Worth tracking down: something treats a float as a pointer.
  Tagged `baseline-9`.
- CLOSED (human, 2026-10-06): "Mercer vanishes when the upgrade menu (Select) opens" is NOT a bug -
  the menu hides him by design, it isn't needed for the mashup, and it stays disabled
  (`prototype_disable_select.txt = 1`). Open list is now: ~30-min engine crash soak, unfocused input,
  radar overlap, the float-as-pointer first-chance faults.
- FIXED (2026-10-06 ~20:25): crash-log noise from expected SEH probes. Both families were
  deliberate, guarded probes, NOT bugs in the game logic:
  (a) `readU32At` (now dll+0x53Bxx; faultAddr 0x3F800000 = 1.0f): `noteMesh21060`'s learning scan
      dereferences every 4-byte field of each mesh element looking for a GameObject vtable, so float
      fields get probed as pointers. The ignore range was registered in `d3d9hook::poll()`, which
      runs only after the first `refreshPlayers()` (blocked for seconds by the address-space recon
      scan), while the render thread was already probing -> moved registration into
      `d3d9hook::install()` before the draw hooks go in.
  (b) `VCRUNTIME140+0x161EE`: `recon::safeCopy` faulted inside memcpy, which can't be range-ignored
      without hiding real memcpy crashes (the known menu crash is at that same address) -> safeCopy
      now copies through a volatile dword loop (verified in /O2 disassembly: no memcpy call, fault
      PC inside safeCopy+0x51) and registers its own range before the first scan.
  Verified: rebuilt, restarted Prototype only (PID 29564 -> 4424, GTA 30208 kept running and
  reconnected): 0 crash-log entries since relaunch (was 361/run), recon ran, player element offset
  learned (+0x5C), 14/12 PROTOTYPE samples, 0 [ERROR], matte alphaPx=5128. The crash log now only
  records real faults, which makes the ~30-min engine crash easier to catch.
- PERF (2026-10-06 ~20:40): human reported low Prototype fps. A/B via `prototype_diag.txt`:
  capture ON 23.8 fps, OFF 103.9 fps -> the Mercer capture costs ~80 fps (pre-existing: the run
  before today's changes was ~27 fps; regressed vs session 2's ~75 fps when the colour path of
  8d added a 3rd synchronous readback + per-frame hole-fill). Step 1 (no output change): cache
  the three SYSTEMMEM staging surfaces + the hole-fill buffers instead of reallocating per frame,
  and log `d3d9: publish cost avg=X ms` every 2 s. Result: unfocused ~27 -> ~35 fps, focused
  ~36 -> ~38; publish cost still ~21 ms/frame = the 3 synchronous GetRenderTargetData stalls.
  Next candidate: deferred (1-frame-late) readback with the camera snapshot stored per buffered
  frame, so image + camera stay paired; costs one frame of matte latency.
- PERF step 2 (2026-10-06 ~21:00) - capture cost 13-22 ms -> ~3 ms/frame; Prototype 24 -> 64 fps
  (capture-off ceiling 104). Per-stage timers (`publish cost ... | resolve queue readback fill
  publish`) showed two costs, not one:
  (a) hole fill ~8.9 ms CPU: flood-filled the whole 960x600 frame. Now limited to the coverage
      bbox grown by 1 px (the ring is background, so it's the same result) - proven identical to
      the old fill on 2000 random masks (scratch harness, 0 mismatches). -> ~1.1 ms.
  (b) readback ~9-11 ms: GetRenderTargetData waits for ALL queued GPU work on this driver, even
      when its source was copied earlier (a StretchRect+event-query "async" ring gained nothing ->
      removed). What works: universal-modder's 3-slot async readback pattern - queue the
      GetRenderTargetData copies into per-slot SYSTEMMEM surfaces (returns in 0.01 ms) and only
      lock a slot from an EARLIER frame (locking this frame's slot waits ~8.6 ms; the driver
      ignores DONOTWAIT there). -> readback wait 0.00 ms, every frame published, 0 dropped.
  Live A/B (same session): sync 55 fps / async 56 / deferred 64. Default is now deferred;
  `prototype_readback.txt = sync` restores the old path. Each frame still carries its own camera,
  so a pose-lag reprojection (minecraft-passthrough gotcha 8) is possible if the 1-frame lag shows.
  dist\ needs a rebuild next time Prototype is closed (async removal is cleanup only; the running
  DLL runs the same deferred code via the toggle file).
- IN-GAME VERIFIED (2026-10-06 ~21:10): human: "he looks alright" with deferred readback at ~64 fps
  (incl. camera turns). Tagged `baseline-10`. Running DLL = build of 8bc32de+perf work with the async
  experiment still compiled in but unused (toggle file = deferred); HEAD only removes that unused
  path - rebuild dist\ when Prototype is next closed.

## SESSION 10 (2026-10-06 ~21:30) - UNFOCUSED INPUT FIXED + X-button jump unbound

- X-button jump (human request): GTA's INPUT_JUMP (22) is the pad's X; the bridge forwarded it and
  the XInput hook injected Prototype's jump (A), giving Mercer a second jump on X. `hooks.cpp` now
  passes jump=false to `setGamepadInput`; Mercer's own A/Cross jump is untouched (inputs.jump is
  still sent/logged).
- UNFOCUSED INPUT ROOT CAUSE (static, `tools\static_re.py --disasm`, pinned build): the pad
  manager update `0x10649EC0` loops the 4 pads calling `0x10649D90(pad, active)` with
  active = `0x10648790(manager)` = manager `+0x100` byte if `+0x101` set (0 when Prototype is
  not the active window). `0x10649D90` always calls XInputGetState (why every device-level
  probe looked fine), but when the arg's low byte is 0 it jumps to `0x10649C90`, which feeds an
  ALL-ZERO pad to every control element (`0x10649860`) - the earlier "vibration/neutralize"
  reading of section 7 was the gate all along. EngineWindowFocus never touches this byte, which is
  why forcing the focus flags failed.
- FIX (`prototype_hook.cpp`): naked 5-byte detour on `0x10649D90` (prologue `83 EC 24 56 57`,
  verified before patching) that sets the arg's low BYTE to 1 while the bridge drives the pad
  (caller pushes EAX but only AL is set). Enabled from `setGamepadInput`, cleared by
  `clearGamepadInput`; `prototype_bgpad.txt` = "0" disables. `[inject]` log gains `bgpadForced=N`
  (forced calls per second).
- VERIFIED: hook installed; `bgpadForced` ~200-250/s; Prototype `fg=0 changed=yes` with Mercer's
  position moving (x 0 -> -8.8, z 0 -> -15.8) under the forwarded stick; human: "hes moving now".
  Crash log empty, 0 [ERROR]. The Set-GtaTopmost focus workaround (option C) is no longer needed.
- `tools\static_re.py --disasm ADDR [before] [after]` gained an optional length.
- Tagged `baseline-11`.

## SESSION 11 (2026-10-06 ~21:40) - TAKEOVER: Mercer drives the GTA player; camera reversed

- TAKEOVER (gta_bridge; `gta_takeover.txt` "0" = forward-only): `placement` gains an ANCHORED mode -
  T_align (rotation + translation) solved once from where both characters stand and held, plus a
  vertical offset. `MovementController::follow` places the hidden, frozen ped (ragdoll off) at
  T_align(Mercer pos + vel*age) every frame and sets its heading; while Mercer is settled
  (|proto vel.y| < 0.6 m/s for 250 ms - `flags` can't be used: the backend always sets GROUNDED, and
  PAUSED whenever Prototype is unfocused) the offset eases (6/s) toward GTA ground + ped root height
  (measured, ~1.0 m); floor-clamped to GTA ground. Disables GTA's owned controls; input_capture
  now reads GET_DISABLED_CONTROL_NORMAL / IS_DISABLED_CONTROL_PRESSED (raw input either way).
  Pauses in vehicles; re-inits on player-ped change; re-anchors on reconnect.
  VERIFIED: anchored + following; Mercer moved ~49 m in Prototype and Michael ~49.6 m in GTA;
  vOff tracked LS terrain (-8.2 -> -5.7 m uphill).
- SNAP-BACK root cause (human: Mercer "teleporting back" in Prototype; pre-dates today, since the
  GTA positioning work): the CAMERA OVERRIDE. A/B by runtime toggles: takeover off -> still snaps;
  readback sync (39 fps) -> still snaps; `prototype_camoverride.txt` = 0 -> no snapping. Feeding
  GTA's camera into Prototype's engine camera disturbs its gameplay (MODLOG already suspected world
  streaming/object management; also linked to the ~30-min crash).
- FIX (human chose "reverse the camera"): during takeover GTA's camera follows PROTOTYPE'S camera.
  `CameraController` Follow mode drives a scripted cam from the camera of the latest published
  Mercer frame (Local\ProtoGtaFrame, the exact frame the compositor overlays; gta_bridge now builds
  gta_compositor/src/proto_frame.cpp), vertical FOV from proj[5]; `release()` destroys it.
  ClientFrame gains `host_follows_guest_camera`; Prototype then arms no override and marks frames
  "cameras coincide" (flag 8 -> identity warp). `gta_protocam.txt` "0" = old override.
  VERIFIED: compositor guestCamGta == gtaCam, anchor == gtaPlayer; human: "the snapping is gone".
- `slaveGuestHeading()` (prototype_hook.cpp) is dead code - never called.
- MIRROR FIX (human: in GTA Mercer "rotates" when the camera turns in place, and his movement/position
  don't line up; not in Prototype). Root cause: T_align was a PROPER rotation (det +1) but Prototype
  (Direct3D) is LEFT-handed Y-up and GTA RIGHT-handed Z-up, so the axis map must be the reflection
  (x,y,z)->(x,z,y) (det -1). Numeric check (scratch, 1000 random cameras/yaws): old map sends the
  guest camera's screen-right to GTA's screen-LEFT (dot -1), new map to GTA's right (dot +1). This is
  also what made Prototype render inside-out under the camera override - SESSION 8j's cull flip hid
  it. `solveAlign` now builds rows [c,s,0] [0,0,1] [-s,c,0]; positions, Mercer's heading and the
  follow camera all go through it. Cull flip made opt-in (`prototype_cullflip.txt` = 1; source
  only - the running Prototype DLL predates this, and never flips under takeover anyway).
  VERIFIED: log `det=-1.000`; compositor guestCamGta == gtaCam; human: "that is working correctly now".
- Tagged `baseline-12`. dist\prototype_headless.dll needs a rebuild next time Prototype is closed
  (cull-flip opt-in).

## SESSION 12 (2026-10-06 ~22:00) - FEATURE 3 (GTA world solid for Mercer), step 1

- Recon (engine strings): physics is Radical's own `ravenphysics` (no Havok) with runtime collider
  factories (OBB, plane, capsule, sphere, convex hull, mesh, volume). Script API = ~1000 bindings
  (`go_`, `phys_`, `pm_`, `tv_`, `stream_`, ...), registered as {name, cdecl handler} objects
  (ctor 0x1003080A). Relevant: go_EnableBuildingCollision, go_SetMovementCollisionProperties,
  go_FindSupportingSurfacePosition, go_OnSupportingSurface, go_Teleport/go_PlayerTeleport,
  pm_ListCollisionObjects/StaticObjects, tv_CreateTriggerVolumeOBB.
- go_EnableBuildingCollision handler 0x10286C60 (thunk 0x1004D167): cdecl (GOH, int enable);
  validates the handle, then sends a message to the GameObject synchronously (0x107E0810 ->
  handler vtable slot 6). Must run on the engine's object thread.
- Thread survey: world-matrix broadcast, camera view push and pad update all run on the main
  engine thread (EngineService loop); D3D renders on another; a busy AboveNormal thread is likely
  the sim thread (go_SetSimThreadPriority*). Sim jobs now run from HookedWorldMatrix (main thread).
- HANDLE FORMAT GOTCHA: binding GOHs (0x107EF210) are (INDEX << 16) | gen; the tracked follow
  handle is stored the other way round ((gen << 16) | index, as recorded earlier). The first call
  used 0x0000021F -> slot 0 (silently ignored). `bindingHandleForPlayer()` now tries both halves
  and only accepts the one whose handle-table entry ([0x1128348C], 8-byte {GO*, u16 gen}) holds
  Mercer's own GameObject -> 0x021F0000.
- RESULT (`prototype_buildingcollision.txt` = 0): human: "I can jump through it but he still wall
  runs". Physics collision with Prototype's buildings is off; parkour/wall-run detection is a
  separate system that still sees them (candidates: GetCachedWallCollisionMessage,
  AnalyseCollisionParams, ObstacleColliderTypeCondition). Next: find how parkour finds walls.
- Wall-run is DATA-DRIVEN: fight-items motion tracks (WallRunEnterTrack/WallRunTrack/LocoClimbTrack)
  gated by conditions incl. `ObstacleColliderTypeCondition` (property obstacleColliderType). Collider
  types are named via `ravenphysics::ColliderTypeNames` (Building, Ground, PlayerLimbGround, ...).
  So the parkour sensor classifies the obstacle's collider type; the player's own building-collision
  flag doesn't affect it (matches "jump through but still wall-runs").
- Physics manager singleton `0x1128356C` (physicsmanager.cpp). Lists (std::vector<PO*>, begin/end):
  +0x14 = static objects (pm_ListStaticObjects, handler 0x107E5180), +0x1C = physics objects
  (pm_ListCollisionObjects/PhysicsObjects use +0x1C with filters). Printer 0x107E4F40 shows the
  PhysicsObject ("PO") layout: +0x08 name/UID string, +0x22 u16 UID, +0x3C low 2 bits state
  (1 Asleep, 2 Awake, else Static), +0x3E bit 0x08 flag, +0x40 AABB, +0x54 collision-object array
  (count u16 at +0x5C); each collision object: +0x4A u16 UID, +0x54 u16 volume count.
  Format string: "%d) UID: %d, %s (PO), %s, AABB: %s, volume num: %d, col obj num: %d (UIDs: %s)".
- PLAN for feature 3: (1) find the collider-type field on collision objects and disable
  BUILDING-type static colliders world-wide (keep Ground) -> neither physics nor parkour sees
  Manhattan's buildings; (2) create GTA geometry (probed around Mercer) as building-type colliders
  via ravenphysics factories -> native wall-run/climb/stand on Los Santos.
- Static PO dump (prototype_physdump.txt=1 -> prototype_physdump.log): only 144 static physics
  objects, all small props (e.g. AABB 0.7 x 8.8 x 0.5 m = a lamp post). CORRECTION: PO AABB is at
  +0x08..+0x1F (min xyz, max xyz), not +0x40; a collision object starts with its 4x4 local
  transform (64 bytes), then hashes/IDs. => Manhattan's building collision is NOT in the physics
  manager's object lists (+0x14 static props, +0x1C moving objects).
- ravenphysics RTTI: BroadPhaseDetectorSingleAxisSweepAndPrune / BroadPhaseObject /
  BroadPhaseObjectNotifier, CompositeCollisionMesh, CollisionMeshFactory. World geometry is most
  likely composite collision meshes registered directly in the broad phase (the coarse index every
  query - incl. the parkour sensor - goes through). NEXT: locate the broad phase and how a
  broad-phase object records its collider type; disabling building-type entries there is the
  world-wide switch.
- Tooling note: an external read-only ReadProcessMemory probe works for poking live structures
  without a restart. Gotcha: the agent harness treats a two-letter Python helper named like the
  PowerShell remove-dir alias as a delete command; use a longer name (readmem).
- Broad phase: SAP ctor 0x106B8880 (vtable 0x10E52074), built at 0x1089A389 together with a
  0x124-byte physics context (ctor 0x1065A100) stored in 0x11317924; context+0x00 -> broad phase.
  Live: capacity 0x180 (384) at +4/+8; endpoint array at +0x0C of 12-byte records
  {float axis value, u32 (object index | min/max flag << 16), u32}; further arrays at +0x10, +0x18,
  +0x1C; +0x24 = 0x80. 384 entries suggests moving objects/props (maybe per-cell meshes), not
  individual building pieces. Collider-type storage still not found.
- Step back (see summary to human): the world-wide "disable Manhattan buildings" switch is still a
  deep RE target. Alternative for the CONFLICT only: a "treadmill" - keep Mercer inside a large open
  area of Prototype (e.g. Central Park) and, near its edge, teleport him back (go_PlayerTeleport) while
  re-anchoring T_align by the same offset, so GTA never sees a jump. Making LS SOLID still needs
  runtime colliders in ravenphysics either way.
- Building collision re-enabled at the human's request (prototype_buildingcollision.txt = 1; -> ok).
- BARRIER-BLOCK route (universal-modder: host collision -> guest solid blocks via the game's own API):
  go_SpawnVehicle handler 0x1028AE50 = (templateName, x, y, z): name -> 64-bit hash (0x1002355B),
  content lookup (content manager 0x11283818, vtable slot 5 = 0x10602B50, type caster for
  vehicles vtable 0x10D95DB8), spawn at PLAYER position + (x,y,z) oriented by the player matrix via
  0x107F2710(template, name, ...). Also: go_SetVehicleKeyframed 0x10284100, go_SetVisibility
  0x10287EC0, go_Teleport 0x1086A8A0, go_PlayerTeleport 0x10285DD0, go_DestroyObject 0x1027F000.
  Internal handles are (gen << 16) | index (player handle global 0x1126E40C); script GOHs are the
  swapped form - confirms the earlier handle gotcha.
- Content manager layout: cm+0x0C -> open-addressing table {u32 capacity (pow2), ..., +0x1C values
  (ptr per slot; 0 = empty, table+0x24 = deleted), +0x20 keys (u64 name hash per slot)}; step =
  ((hash >> 9) & 0xFE) | 1. Top level = 43 LoadInventory packages, each with an inner table of the
  same shape (found by scanning the inventory's first 0x60 bytes). Live: 9057 templates incl. 824
  engine::GameObject, 244 ravenphysics::PhysicsObjectFactory, 7 VehicleSpawner, 1 ColliderTypeNames,
  1 AnalyseCollisionParams. Template NAMES ARE STRIPPED (hash only; name fields are '?' padding);
  the scripts don't call go_SpawnVehicle and art.rcf is compressed - three name searches failed.
- WALLS (human chose the guaranteed route, WIP - not built/tested): protocol ClientFrame gains
  wall_correction / wall_correction_pos (Prototype world) / wall_correction_seq;
  placement::gtaToProto (inverse = R^T); MovementController::follow(..., walls) casts chest/knee
  rays (flag 1 = map) from the last placed spot toward the new one, stops 0.35 m off the wall,
  slides along it, queues a Prototype-space correction (takeWallCorrection). Call site passes
  walls=false for now. TODO: (1) gta_walls.txt toggle + pass walls=true; (2) main.cpp fills the
  ClientFrame wall_correction fields from takeWallCorrection; (3) Prototype: hooks.cpp stores the
  correction, a sim job calls go_Teleport (handler 0x1086A8A0, cdecl (GOH, x,y,z, dx,dy,dz); needs a
  NON-ZERO direction - pass Mercer's forward from his matrix; check the sign in game) keeping his
  current height; (4) test.

## SESSION 13 (2026-10-07) - fix: Mercer underground + camera broken after launch

- Human: "mercer is now underground in gta and the camera is bugged". Log: the takeover anchor
  solved on Prototype's PLACEHOLDER position `ANCHORED ... at proto=(0.00,16.18,0.00)` (x = z = 0
  before Mercer has spawned/streamed). The real Mercer then mapped ~28 m under the terrain
  (gta z 42.5 vs ground ~70); the ground probe only looks DOWN from just above the mapped point, so
  it found nothing (`ground=?0.0`) and neither the easing nor the floor clamp ran; the follow camera
  maps through the same anchor, so it was underground too.
- FIX (gta_bridge): (1) placement never anchors on x = z = 0 and keeps tracking Michael until a
  real sample arrives; (2) follow() re-anchors when Mercer's Prototype position jumps > 30 m
  between samples (spawn/level load/respawn); (3) if the normal ground probe fails, probe again
  from +100 m; the floor clamp now lifts the ANCHOR (vertical offset), not just the ped, so the
  camera and the composite come up with him. Built; needs an in-game check.
- VERIFIED (human: "ok its fixed now"): anchored at proto=(0.03,24.96,-0.02) - Mercer dropping in at
  empty_e3's spawn near the origin (so near-origin is legit; only exact zero is the placeholder) -
  and the ground easing absorbed the drop (vOff +8.37): ped root 1.0 m above LS ground. Tagged
  `baseline-13`.
- WALLS wired end to end (gta_walls.txt toggle; ClientFrame wall_correction_*; Prototype sim job
  go_Teleport(handle, x, currentY, z, forward) - prototype_teleportdir.txt "-" flips the facing).
  Live: GTA blocked/slid at LS walls (corr 0.09-0.36 m) and Prototype teleported back ("-> ok"),
  height kept (y ~16.0), no crashes.
- Human: "when he walks up to a building he will get teleported on top the roof" + "he seems glued
  to the ground below him". Causes: (1) the ground probe ran on the WANTED (pre-wall) position,
  inside the building footprint, where the downward probe fails -> the new +100 m recovery probe
  found the ROOF and the floor clamp lifted him there; (2) whenever settled, the anchor height
  eased onto LS ground - incl. when Mercer stood on a Manhattan roof/wall in Prototype - pulling
  him to LS street level.
- FIX (gta_bridge, built, not yet tested): wall check now runs BEFORE the ground probe; the +100 m
  recovery probe only within 4 s of (re)anchoring or after 2 s with no ground; ground easing only
  while Mercer is on Prototype's STREET level (lowest settled proto y, +1.5 m band) - above it his
  real height is kept. Follow log shows street/onStreet.
- VERIFIED: roof-teleport and street-level fixes work (human: the "stepping up a building, then
  snapping down" behaviour "is fixed now"; log: street=16.15, climbing proto y 21.8 -> 41.3 shown
  as GTA z 75.3 -> 94.8 with vOff held, onStreet=0).
- Human: "he's bouncing off of the buildings he's walking into instead of ... walk[ing] with his
  face in the wall". Cause: Prototype has no LS wall, so it keeps walking him in; the GTA
  correction arrives 1-2 frames later and teleports him back -> visible forward/back loop.
- FIX (gta_bridge, built, not yet tested): while Mercer is within body radius + 0.3 m of the last
  LS wall plane, the forwarded stick (camera-relative) loses its into-the-wall component (kept
  along the wall -> slide). Contact is by DISTANCE, not time (once filtered he stops hitting the
  wall, so blocks stop firing). Teleport corrections stay as the backstop (momentum/sprint).
  Limit: Prototype's walk-into-wall animation needs a real Prototype wall; he'll stand instead.
- Wall test feedback: still buggy; "he turns around and stops walking"; "some of the buildings
  collisions are too bulky"; and the goal is PROTOTYPE functionality (parkour) on LS buildings.
  Log: wall teleports flip Mercer 180 deg (e.g. heading -87.8 -> 92.2): go_Teleport's look-at
  reverses the passed facing, so each correction alternates his direction (fix would be
  prototype_teleportdir.txt "-", read at Prototype start). "Too bulky": GTA's simplified map
  collision is often larger than the visible building. Fundamental limit: GTA-side blocking can
  only stop/slide him - Prototype parkour on LS needs Prototype to SEE the buildings.
- Decision (human): walls OFF (gta_walls.txt = 0) and research BUILDING-TYPE colliders inside
  Prototype (ravenphysics). Plan: learn how a streamed world cell creates its building collision;
  then the universal-modder "one cube" test - one Building collider next to Mercer; if he can
  wall-run it, scale up from GTA geometry probes.
- WALL-RUN CONDITION FOUND: ObstacleColliderTypeCondition (vtable 0x10DBC354), evaluate = slot 9
  -> 0x100F97B0: context must be type 0x21007 (the wall-sensor result), obstacle HANDLE at
  context+0x0C (internal (gen<<16)|index, must resolve to a live GameObject), obstacle COLLIDER-TYPE
  BITMASK at context+0x88, ANDed with the condition's bitfield (this+0x10; mode any/all at
  this+0x0C). => to be wall-runnable, the sensor must hit a volume owned by a GameObject whose
  collider-type mask has the Building bit.
- ENGINE NAME HASH (0x1063A460, used for content names): 64-bit, seed 0, per char
  h = h * 0x1003F; h ^= sign-extended char. Reimplemented in Python - recovers stripped names.
- COLLIDER TYPE BITS (live ravenphysics::ColliderTypeNames: begin +0x08 / end +0x0C -> 32 x u64
  hashes): 0 StaticObject, 1 SimulatedObject, 2 SupportingSurface, 3 AttachableBehaviour,
  4 HealthBehaviour, 7 CharacterSolverBehaviour, 8 CauseDamage, 9 CauseHitReaction, 10 Volume,
  11 GrabbableBehaviour, 12 NavigationSimulatedObstacle, 13 AmbientLookaheadVolume, 14 PedBehaviour,
  15 VehicleBehaviour, **16 Building (0x10000)**, 17 Dead, 18 Tank, 19 Walker, 20 Flyer, 21 Hunter,
  22 World, 23 CharacterShield, 24 Water, 25 Zone, 26 Player, 27 CameraPop, 28 Shoveable,
  29 Pole, 30 NISExclusionVolume (5, 6, 31 unresolved).
- Wall-sensor chain: context type 0x21007 is built by ctor 0x100F85B0 (vtable 0x10DA49EC; thunk
  0x10012E9F), called only from the obstacle sensor at 0x100FE18D: args include the obstacle handle
  ([esi+0x38]) and the collider mask (a local filled by the obstacle query thunk 0x10001CB7 at
  0x100FE0BD, passed via [esp+0x74]). The ctor copies hit points/normals into +0x18..+0x84 and
  the mask arg into +0x88. 12 conditions (wall-run, climb, ...) test the same context type.
- NEXT: trace 0x10001CB7 (the physics obstacle query) to see where it reads the collider mask
  from the hit volume/object -> that is the field a created collider must carry (bit 16 Building).
  Cheaper parallel idea: Manhattan's buildings must be GameObjects (the condition requires a live
  GameObject handle) - find live GOs whose colliders carry bit 16 and try go_Teleport-ing one next
  to Mercer as the "one cube" test, before attempting collider creation.
- OBSTACLE SURVEY (hooks on the 0x21007 context ctor 0x100F85B0 + ObstacleColliderTypeCondition
  evaluate; both fire ~300x in a short run): context +0x0C is the SENSING CHARACTER (Mercer's own
  handle 0x21F), not the obstacle. +0x88 masks seen, decoded with the recovered bit names:
  0x08400005 = StaticObject|SupportingSurface|World|CameraPop (ground, hit y=16, normal up);
  0x2000087F / 0x0000087E / 0x20000075 / 0x0000087D / 0x00000076 = Static|Health|Grabbable|Pole...
  (lamp posts / street props). NO Building bit, although Mercer wall-ran several buildings => the
  0x21007 context is the OBSTACLE/VAULT sensor (the "auto jump off stuff" the human described), not
  wall-run. The decoded names fit what was hit, which validates the bit table. NEXT: wall-run goes
  through the cached wall collision path (GetCachedWallCollisionMessage / AnalyseCollisionParams);
  survey THAT for the Building bit and the owning object.
- WALL-CACHE SURVEY: hooked GetCachedWallCollisionMessage's vector getter 0x100A5D00 (message
  type 0x1D, vtable 0x10D9D190; fields +0x0C u32, +0x10 byte, +0x18 vec3, +0x30 vec3; getters
  0x100A5CE0/+0x30, 0x100A5D00/+0x18, 0x100A5D20/+0x0C, 0x100A5D30/+0x10, called via thunks
  0x10009BE2 / 0x1000E372 / 0x1004CA14). Result during several wall-runs: wallcache=0 calls
  (obstacle sensor fired 49x) => the player's wall-run does NOT use this query (likely AI).
- CIRCUIT BREAKER: three surveys (obstacle condition, obstacle context, wall cache) have not reached
  the wall-run's Building check. Stop adding hooks on guesses. Candidate next approach: hook the
  ravenphysics ray/shape query itself and log the collider masks of what it hits during a wall-run
  (the Building bit must appear on Manhattan walls somewhere along that path), or trace
  WallRunEnterTrack's own conditions statically. Survey hooks stay in the DLL (read-only, logged
  once per distinct value).
- BROAD-PHASE CENSUS (vtable copy on the live SAP object, slots 4..22 counted; RTTI slot -1 kept):
  at rest and during several wall-runs the ONLY activity was s10 (~50/s, per-frame update) and a few
  s4/s5 (object add/remove while streaming). The query slots (9, 11, 14-22) were NEVER called =>
  the player's movement/wall-run does not query ravenphysics' broad phase; Manhattan's building
  collision is a separate world-collision system (most likely per streamed world cell), with its
  own query path. This is the 4th miss on locating the wall-run's building check (circuit breaker
  already tripped) - stop and re-plan with the human.

## SESSION 14 (2026-10-07) - feature 2 (attacks hit GTA), slice 1 + camera guard

- "GTA camera bugged, I'm in the air": GTA's follow camera was at (-740.8,-545.9,52) while Mercer /
  Michael were at (-457.3,-96.5,39.4) - Prototype's own camera ~530 m from Mercer (Mercer frozen,
  frames publishing normally) - i.e. Prototype's camera was somewhere else (intro/death cam/menu).
  FIX (gta_bridge): Follow mode falls back to GTA's own camera while Prototype's camera is > 60 m
  from Mercer.
- FEATURE 2, slice 1: Prototype XInput hook turns rising edges of X (light) / Y (heavy) on pad 0
  into MELEE GameEvents (hooks::pushGameEvent -> ServerFrame.events). GTA no longer drops events:
  onServerFrame queues them; tick() runs them through the existing CombatController (reach / cone /
  per-target cooldown -> damage, ragdoll, force; vehicles pushed) around the hidden ped, which stands
  where Mercer is and faces his heading. Slice 2: drive from Prototype's real fight system (hit timing,
  blade / hammerfist / tendrils / AOE) instead of buttons.

## SESSION 14b (2026-10-07) - Mercer keeps hitting Prototype's world; preset surveys; void-world start

- prototype_buildingcollision.txt = 0 (applied -> ok): Mercer passes buildings but still "hits a wall
  then lags through" (parkour sensor still sees them) and collides with park props (trees, lamps).
- Retail Prototype has NO dev room / test level: one streamed Manhattan (cells.rcf + 00-03woi.rcf),
  no level-switch bindings (only world_ haze/propaganda settings).
- Ambient controls found (not wired yet): amb_SetPedsGlobalDensityScale -> float [amb+0x280],
  amb_SetVehiclesGlobalDensityScale -> [amb+0x284], amb_SetMaxPedestrians (thiscall, +0x220 list).
  The ambient manager (0x618 bytes, ctor 0x1041FA40) lives at [owner+0xE4]; owner set up via a
  virtual init (vtable slot at 0x10E1A7E8) - static pointer not found yet.
- go_SetMovementCollisionProperties(GOH, name) = 0x10287D70: hashes name (0x1063A460) and
  sends proto::SetIntersectionPropertiesMovementMessage (vtable 0x10DCD918, type 0x26). Presets are
  ravenphysics::IntersectionPropertiesLoader content templates (names only as hashes).
  SURVEYS: hook on the binding + tap on send-to-GameObject (0x107E0810) filtered on that message
  vtable -> 0 calls across sprint / jump / wall-run / glide / drop / attacks. Presets are fixed
  character properties (idle/combat/grabbable/overrideIntersectionProperties). DEAD END for a
  runtime "ghost" switch (2 misses).
- Universal-modder check: the reference runs the guest in a VOID world; the only collision is the
  host's, fed back. Human: "if this fails ... begin to investigate creating one". VOID WORLD START:
  stream_ bindings: BeginWorldStreaming 0x1027EF00, FlushPlayerStreamDriver 0x102871C0 (player
  handle -> stream-driver index -> message 0x18), UnloadAllDynamicCharacters 0x10287140,
  SetCellTriggerBoundingBox 0x1048AD40 (sets a named cell-trigger template's box at +0x44/+0x50),
  AreWorldCellsLoadedForPlayer 0x1028DA20. Plan: (1) unload dynamic characters; (2) decouple the
  player stream driver from Mercer (drive it to an empty, off-map point so Manhattan cells unload);
  (3) give Mercer our own floor (ravenphysics plane/OBB static collider), later GTA's colliders.
- GTA freeze 19:44 (AppHangTransient) coincided with a whole-DLL capstone scan that hit CS_ERR_MEM -
  don't run big scans while the games are up.

## SESSION 15 (2026-10-07 ~20:34-20:46) - void world, first attempts (written up in SESSION 16)

Reconstructed in SESSION 16 from commits 1b5463e / 7de8062 / 2fb6830 and `prototype_headless.log`;
the session itself left no MODLOG entry.
- 1b5463e: `prototype_voidworld.txt` (`x y z` = on) calls Prototype's `psm_SetStreamerPOI` /
  `psm_RestoreStreamerPOI` handlers on the engine thread with a stand-in StreamManager (they only use
  the POI id at +0xC). Log: `[void] psm_SetStreamerPOI(3000.0, 16.0, 3000.0) -> poi id 2 ok`, then a
  crash: the handler activates player slot 1's proxy GameObject, and single player has none (null write
  in the GameObject update loop). DEAD END.
- 7de8062: startup crash fix. A thread entering a freshly patched function could jump through a still-null
  trampoline pointer (EIP=0 inside 0x107E0810, the send-message tap). Survey hooks now publish their
  trampoline before writing the jump; the hot send-message tap is opt-in
  (`prototype_intersect_survey.txt` = 1).
- 2fb6830: push/pop the POI on player 0's own stream stack (0x10825C90 / 0x10825DD0); nothing is
  (de)activated. Real run, log only: `[void] push (3000.0, 16.0, 3000.0) on player-0 POI stack 0x0AFD6284:
  depth 1 -> 2, id 2 ok`, later `restore ... depth 2 -> 1`. No fault. But Mercer kept running and climbing
  near the origin (e.g. pos (-35.1, 24.5, 15.8) about a minute later), so Manhattan around him did NOT
  unload: pushing a POI alone doesn't move the stream focus. No human visual report was recorded.
- Toggles left: `prototype_voidworld.txt` = 0, `prototype_buildingcollision.txt` = 0 (baseline 1),
  `prototype_physdump.txt` = 0.

## SESSION 16 (2026-10-09) - universal-modder structure check against upstream; link watchdogs

No game was launched this session. Games were closed during both builds.
- UPSTREAM SYNC: the vendored copy predated upstream's mashup work. Synced `.claude/skills`,
  `.claude/knowledge` and `.claude/examples/minecraft-gta5-passthrough` to universal-modder `main` @
  8370faa (2026-10-08). New: skill `game-research-websearch`, `mashup-mods/references/mashup-cases.md`,
  the mashup-mods "Before picking a pattern" steps (contract, evidence levels, first-slice oracles) and
  about 120 field notes, including `techniques/collision-and-combat-bridging.md` and
  `bridge-contracts-ownership-units-and-lifecycle.md`. `um kb index --root .claude\knowledge` -> 129
  notes; `um kb check` PASS on our note.
- What was already right: MODLOG journal + route; GTA story mode with `-nobattleye`, never online; no game
  files or decomp in the repo (decomp kept outside); backups with restore paths; loopback-only bridge
  refusing `Origin`; kill by PID; git with tagged baselines; circuit breaker used (SESSION 13);
  oracles = logs + human look + BMP dumps; credits and AI disclosure in the README; field note drafted.
- What was wrong or missing, now fixed:
  1. No bridge contract: upstream requires `docs/CONTRACT.md` -> written from source (ownership,
     units/axes, channels, protocol identity, lifecycle, not covered), each claim labelled.
  2. Lifecycle hole, GTA side: if Prototype closed, crashed or stalled during takeover, the hidden,
     frozen Michael kept following stale state with GTA's controls disabled until a reconnect or F7.
     `MercerController::tick` now drops remote state when the link is down or silent for 2 s, which
     releases takeover (`mercer: link lost - takeover released ...`). Built; NOT run in game.
  3. Lifecycle hole, Prototype side: if GTA went away mid-run, the XInput override kept applying the
     last forwarded stick (Mercer keeps running). `BridgeServer::run` re-applies the last ClientFrame as
     inactive after 1 s of silence from an active host (`bridge_server: host silent ...`). Built; NOT
     run in game.
  4. Frame reader (`gta_compositor/src/proto_frame.cpp`) checked the magic only: it now rejects another
     layout version, and slot counts or frame sizes outside the header's limits (a stale DLL can't make
     the compositor read past a slot). Header comment fixed: descriptors are 256 bytes, flag 8,
     aspect/view/proj offsets. Built; NOT run in game.
  5. Stale docs: README (baseline pointer, toggle table missing 6 toggles, takeover/combat note,
     contract pointer), agents.md (baseline = newest `baseline-*` tag, contract, sync procedure,
     journal rule), MODLOG (current status, dead ends since SESSION 10, the missing SESSION 15).
  6. The field note stopped at SESSION 11 -> extended with SESSIONS 12-15.
- dist\ now holds builds of HEAD + these fixes. The Prototype DLL also contains the uncommitted
  void-world WIP below; it only runs when `prototype_voidworld.txt` changes.
- UNCOMMITTED WIP (`prototype_hook.cpp`, from SESSION 15, never run): after a push/pop, call psm resync
  0x1056F810 with a stand-in `this` ([+0xC] = -1), then log the POI stack (0x18-byte entries at
  slot+0x14). Static check this session (`static_re.py --disasm 0x1056F810`): it reads only [this+0xC];
  if that is < 0 it takes the current player index (0x1004D081) -> that player's stream-driver GameObject
  (0x1082D480) -> sends message 0x18 (StreamDriverReSync, the same message stream_FlushPlayerStreamDriver
  sends). The call is inside the job's __try.
- NEXT (needs the human to launch both games):
  1. Watchdog check: in takeover, close Prototype by PID -> `gta_bridge.log` shows `link lost` and Michael
     is controllable; relaunch + inject -> takeover resumes. Then hold the stick and close GTA by PID ->
     `prototype_headless.log` shows `host silent` and Mercer stops.
  2. Void-world attempt 3 (circuit breaker: the third miss means change approach): `prototype_voidworld.txt`
     = `3000 16 3000`. Oracle: the `[void] poi[i]` dump shows the pushed point; a Prototype screenshot shows
     whether the city around Mercer unloads (he may fall: expected, note what the engine does).
  3. If streaming moves: universal-modder "one cube" test, one static ravenphysics collider (OBB/plane)
     with Building|World|SupportingSurface bits next to Mercer -> can he stand on it, wall-run it?
  4. If it doesn't move: stop the void world. Next options, cheapest first: another `Level=` that is a
     small enclosed space; the Central Park "treadmill" (SESSION 12); then the world-cell collision
     query itself (static trace of WallRunEnterTrack's conditions, no more survey hooks on guesses).

## SESSION 17 (2026-10-09 ~18:43-19:30) - in-game run: watchdogs verified, VOID WORLD WORKS

Launched by the agent with `Start-Bridge.ps1` (human picked Story Mode). GTA PID 41860, Prototype PID
29332, then 19268 after the relaunch. Deployed `dist\ProtoCompositor.asi` to the GTA folder (old copy and
the old `gta_bridge.asi` backed up to `%LOCALAPPDATA%\Temp\umcmp\backup-session16\`).
- BASELINE (real run): takeover anchored, compositor (with the new version check) reads every frame,
  `guestCamGta == gtaCam`; screenshots show Mercer composited on a Los Santos sidewalk.
- WATCHDOG A (real run): killed Prototype by PID during takeover -> `mercer: link lost - takeover released`
  + `[follow] released ped` within ~1 s, GTA camera back to native. Relaunched + injected
  (`Start-Bridge -SkipGtaLaunch -NoDeploy -NoStoryModeWait`) -> `link (re)connected`, re-ANCHORED.
  Side finding: the GTA watchdog also fires once per Prototype start (`link silent for 2 s`) because the
  startup recon scan blocks the server thread for ~2 s; it recovers by itself. Acceptable.
- GAP FOUND + FIXED (built, not yet run): after the release Michael was controllable but INVISIBLE
  (`gta_hide_player` applied whenever passthrough was enabled). main.cpp now hides him only while
  `MercerController::guestLive()` (live PROTOTYPE state).
- WATCHDOG B (real run): killed GTA by PID -> `bridge_server: host silent for 1016 ms - released Mercer's
  controls`.
- VOID WORLD (real run, screenshots):
  1. `3000 16 3000` + resync: stack dump `poi[0]` = {handle 0x21F = Mercer, type 1 (follow object), id 1},
     `poi[1]` = {0xFFFF, (3000,16,3000), type 2 (fixed point), id 2}. City unchanged after 30 s.
  2. Static RE (pinned build): per-player stream records = 0xE0 bytes at [0x1130D31C] (count [0x1130D318]
     = 2); +0x00..0x0C stream-driver handle stack (count +0x10, max 4), +0x14 POI stack (0x18-byte
     entries {u16 index, u16 gen, xyz, type, id}, depth +0xD4, max 8), +0xD8 player handle, +0xDC flag.
     Getter 0x100B7690 (thunk 0x100408FE). POI-change callbacks [0x1130D310]/[0x1130D314] are NULL live
     (nobody is notified); [0x1130D324] = 0x100202AC (driver stack). The consumer is a behaviour on the
     STREAM-DRIVER GameObject (vtable 0x10E77B80, handler slot 4 = 0x10898300, [this+0xC] = player
     index, [this+4] = owner GO): on the resync message it copies the TOP POI's position (object position
     for type 1, the stored point for type 2; 0x10826180) into its owner's matrix (0x107CF1D0, +0x30).
     Drivers: handle table[ [[0x1130D350]+0xC0][player] ].
  3. Live probe (read-only RPM, `%LOCALAPPDATA%\Temp\umcmp\tools\stream_probe.py`): driver[0] sits on
     Mercer; after the push it is at (3000,16,3000) and stays there. So the mechanism works, but an
     OFF-MAP point evicts nothing: the streamer only drops resident cells when it needs room for new ones.
  4. `0 16 1200` (on the map, 1.2 km away): within 20 s Manhattan around Mercer UNLOADED - he falls
     through empty fog (screenshot void4). (The ~250 m sideways travel and the climb back up while the
     city was gone were the human's input, not the engine.) Restore -> driver back on Mercer, city streams back, he lands
     standing (screenshot restored). 0 errors, 0 new crash-log entries.
  => VOID WORLD = push an on-map point far from Mercer + resync. Mercer keeps simulating with no
     Manhattan collision, but also NO FLOOR.
- Toggles at the end: `prototype_voidworld.txt` = 0, `prototype_buildingcollision.txt` = 0 (baseline 1).
- Prototype still running alone (PID 19268); GTA closed.
- NEXT: (1) floor first: the "one cube" test - create one static ravenphysics collider (plane/OBB) under
  Mercer with SupportingSurface|World (+ Building for walls), find the factory/creation path statically
  (collider factories from SESSION 12: OBB, plane, ...); without it the void world drops him forever.
  (2) Then void + floor together: Mercer stands on our floor in an empty Prototype, GTA ground height
  feeds the floor. (3) Then LS walls as Building colliders from GTA ray probes -> native wall-run on LS.
  (4) Run the hide-player fix in game.

## SESSION 18 (2026-10-09 ~19:00-19:20) - OUR OWN FLOOR: created a ravenphysics collider; void + floor

Prototype only (GTA closed); PIDs 19268 (closed by the human), 252, 12052. Ghidra 12.1.4 + JDK 21
re-extracted from the zips in `%LOCALAPPDATA%\Temp\opencode\ghidra-tools\` (queries 94-96 archived
in `tools\ghidra_scripts\`).
- Human report: in the void Mercer "can jump up high enough that he clips through the floor and lands on
  Manhattan's street". Explained below: that was the city streaming back ABOVE him after the restore
  (street meshes are one-sided). In the void itself there is no Manhattan collision near him.
- HOW RAVENPHYSICS CREATES AN OBJECT (static RE, pinned build):
  - `SimplePhysicsObjectFactory` (vtable 0x10E4AC14, ctor 0x1066DF60, 0x20 bytes): +0x10 = a collision
    volume factory, +0x18 byte = "has mass". Create = vtable slot 7 = 0x1066D240(out handle): volume =
    volumeFactory->vt[1](); 0x10655F60(volume, hasMass, 1.0) -> collision object (0x80 bytes, volumes
    array +0x50, count +0x54, mask +0x58 with bit 31 = enabled, mass props +0x64); 0x10661040(co) ->
    PhysicsObject (0x68 bytes, vtable 0x10E493E8): AABB +0x08..+0x1C, handle +0x20, context +0x34, index
    +0x38, state low 2 bits of +0x3C (0 = static), flags +0x3E (bit 0 = in context), CO array +0x54,
    count +0x5C. The factories are normally filled from content data by the reflection loader.
  - `CollisionPlaneFactory` (vtable 0x10E4BF10, ctor 0x1067AC70): normal +0x10 = (0,1,0), d +0x1C; the
    solid side is y <= -d. Plane volume = type 5 (0x5C bytes); its AABB is the fixed box +-1000.
  - Context = 0x1128356C. 0x10657A50(handle) ADDS an object (handle resolved through
    [[0x1127CAC0]+0xC] + index*8), 0x10657B60(PO*) REMOVES it. `gLock.IsLocked()` = byte 0x1127D3D8
    (sampled live: locked ~3% of the time).
  - Volume: type byte [0] (5 plane, 6 mesh, 0/1/2/4 primitives), material byte [2], collider-type mask
    +0x1C, second mask +0x20.
- LIVE PROBE (read-only RPM, `%LOCALAPPDATA%\Temp\umcmp\tools\phys_probe.py` / `world_probe.py`):
  the static list (context +0x14/+0x18) holds Manhattan's WORLD CELLS: objects ~200 x 100 x 300 m with
  18-50 mesh volumes each. Masks: ground 0x08400005 (StaticObject|SupportingSurface|World|CameraPop),
  building walls 0x08410005 (+ Building, bit 16) and 0x08010005; second mask 2; materials 6 / 25 / 27.
  Props: 0x00000075 / 0x20000075 (Pole) / 0x80000075, second mask 0x302.
- FLOOR (`prototype_floor.txt` = height; `runFloorJob` in prototype_hook.cpp): builds a plane factory +
  a simple factory with the engine allocator, Create, writes the ground masks (0x08400005 / 2, material
  6) on the volume, adds the handle to the context. REAL RUN: `[floor] plane y=10.00: handle 0x00030243
  ... inContext=1 ... ADDED`; the probe shows it in the static list as type 5 with CO mask 0x80000001.
- ONE-CUBE TEST PASSED (real run): plane at y=10, then void (`0 16 1200`): Mercer fell from 16.2 and
  stopped at y=11.1 with zero velocity (origin is 1.1 above his feet), screenshot floor1. With the void
  on, the context holds 6 far cells (z 846..1532) + our plane and 0 other static objects.
- CLEAN CONFIGURATION (real run): floor at 15.1 (= street height), then void: Mercer stayed at
  (-0.0, 16.2, -0.0) for 8 consecutive samples while Manhattan unloaded (screenshot floor2).
  HUMAN CHECK (same run): "I was moving around with him, he isn't colliding on anything" - Mercer
  walks on our floor through where Manhattan's buildings are drawn.
- Lessons from the same run:
  1. Raising the plane 0.5 m under him: he stays (slightly sunk). Raising it 2 m: he is below it and
     drops; the plane blocks from both sides. Move a floor in small steps, or re-place him.
  2. Below everything is the sea at y ~ 0: Mercer cannot swim, so he leaps out again and again
     (bounces y -1..11 in a straight line). That is Prototype's water behaviour, not our collider.
  3. JOB PUMP BUG: sim jobs ran only from HookedWorldMatrix, which stops firing in the void, so the
     next floor/void request waited ~1 min. FIX: `HookedXInputGetState` (pad 0, same main thread, every
     frame) also calls `runSimJobs()`. After the fix the void job ran within a second of the request.
- Toggles at the end: `prototype_floor.txt` = 15.1, `prototype_voidworld.txt` = `0 16 1200` (left ON
  for the human to try), `prototype_buildingcollision.txt` = 0 (baseline 1). Baseline: floor = `off`,
  voidworld = `0`.
- NEXT:
  1. Wall-run test: one OBB or plane with 0x08410005 next to Mercer (find the OBB factory's fields and
     how a volume/PO gets a position; planes need none).
  2. Stay inside the plane's +-1000 box and away from the stream point: "treadmill" (teleport Mercer back
     toward the origin and let GTA re-anchor, which it already does on > 30 m jumps).
  3. Floor height from GTA's ground under Mercer (ClientFrame field; contract update), moved in small
     steps. Later: LS walls from GTA ray probes as Building colliders.
  4. Run the whole thing with GTA attached (takeover + void + floor), and the hide-player fix.

## SESSION 19 (2026-10-09 ~19:25-23:59) - wall plane test, CRASH from an ownerless collider, box collider

Prototype only (GTA closed). PID 33080 (crashed 19:28:33), then 21796.
- CODE: the floor job became a generic collider slot (`ColliderSpec` / `ColliderSlot` / `runColliderJob`
  in prototype_hook.cpp). New toggles: `prototype_wall.txt` (`x|z <coord> [-]` = an infinite wall
  plane with the Building mask 0x08410005, material 25) and `prototype_box.txt`
  (`cx cy cz hx hy hz` = an axis-aligned building box).
- WALL TEST 1 (real run, PID 33080; floor 15.1 + void `0 16 1200` + wall `z -8`): log `[wall] plane
  n=(0,0,1) d=8.00 mask 0x08410005: handle 0x00020190 ... inContext=1 ADDED`. The human ran Mercer at
  it: 1 Hz samples (-4.7, 25.9, 12.8) -> (-10.3, 25.4, -7.9) with z speed 16 -> 5 -> (-11.5, 16.3,
  -18.7): he slowed at the wall, then went THROUGH and walked on to z = -134.
  NOT A VALID TEST: `prototype_buildingcollision.txt` was still 0 from session 14b (log:
  `go_EnableBuildingCollision(0x021F0000, 0) ... -> ok` in this run), i.e. Mercer was told to ignore
  Building colliders. What he did matches session 14b on Manhattan's own buildings ("hits a wall then
  lags through"), so the plane was at least treated like a building. Lesson: restore toggles to
  baseline BEFORE an experiment as well as after it.
- CRASH (real run, 19:28:33, ~1 min after the wall went in): `prototype_crash.log` -> 0xC0000005
  reading 0x40 at prototypeenginef.dll+0x7E0867 (0x107E0850, message dispatch, `this` = null). The
  stack holds our FLOOR's physics handle 0x00130202. Chain (static RE, Ghidra query 97):
  0x1011B300 (a fight/animation condition fed by message 0x21006 "about to hit something": time to
  impact = distance / closing speed) resolves the other object's PhysicsObject, calls its vtable
  slot 5 (0x1065FF70 = `return [PO+0x48]`, the OWNER GameObject) and passes the result unchecked
  to 0x107F19D0(owner, 1, &v), which sends `engine::PhysicsGetLinearVelocityMessage`. The PO
  constructor (0x10661040) sets +0x48 = 0; content-loaded objects get an owner later, ours never
  did. Mercer was 12 m above the floor (y 28.2), so this fires on a high fall / glide onto our collider,
  not on walking. This is OUR bug, not the old ~30-min engine crash.
  FIX: every collider we create now gets `[PO+0x48]` = player 0's stream-driver GameObject
  (`[[0x1130D350]+0xC0][0]` -> handle table 0x1128348C), which lives as long as the player; the job
  waits (`[floor] waiting for a stream-driver GameObject to own it`) instead of adding an ownerless
  collider.
- OBB FACTORY (static RE, queries 97-98): `ravenphysics::CollisionOBBFactory` vtable 0x10E4BEF8, default
  ctor 0x1067B300 (thiscall, 0x4C bytes): +0x10 three floats = 0, +0x1C a 3x3 = identity, +0x40
  three floats = 1 -> read as centre, axes, half-extents (to be confirmed by the AABB in the log).
  Create (slot 1, 0x1067A120) allocates an 0x84-byte volume of type 1. A volume factory can also
  carry a material object (+4, id byte at +0x28) and a collider-type object (+8, masks at +0x3C /
  +0x40) that 0x10679EE0 copies onto the volume; ours are null, so we write the volume fields.
- WALL TEST 2 = WALL-RUN WORKS ON OUR OWN COLLIDER (real run, PID 21796, human driving; building
  collision back to 1: `go_EnableBuildingCollision(0x021F0000, 1) ... -> ok`). Log: `[floor] plane
  (0.00 1.00 0.00 -15.10) mask 0x08400005: handle 0x000102DC ... owner 0x1AA3A280 ... ADDED` and
  `[wall] plane (0.00 0.00 1.00 8.00) mask 0x08410005: handle 0x000102DE ... owner 0x1AA3A280 ...
  ADDED`. 10 Hz read-only position watcher (`%LOCALAPPDATA%\Temp\umcmp\tools\wall_watch.py`):
  Mercer reached z = -7.0 (his origin stops 1.0 m from the plane) and ran UP it: y 16.1 -> 52.5 in
  3.2 s (~12 m/s) with z held at -6.9..-7.0, came off at the top of the run, fell 36 m back onto our
  floor and did it again. Verdict line: `CLIMB: ... climbing samples=30, highest y near wall=52.5`.
  So the Building bit on a volume we created is enough for the parkour system; no extra data needed.
- CRASH FIX VERIFIED in the same run: the 36 m fall onto the floor (the case that crashed PID 33080)
  did not fault; `prototype_crash.log` has no new record. Owner probe (`owner_probe.py`, read-only):
  each of Manhattan's world cells has its OWN plain `engine::GameObject` owner (message mask
  0x0680010E, position 0,0,0); our stream-driver owner has mask 0x01800000 (no physics category, bit
  3), so the velocity query is dropped and the velocity stays zero.
- BOX (real run, same PID): `prototype_box.txt` = `-15 25.1 100 6 10 6` -> `[box] box ... mask
  0x08410005: handle 0x000402A8 ... owner 0x1AA3A280 aabb x=[-21.0, -9.0] y=[15.1, 35.1] z=[94.0,
  106.0] inContext=1 ADDED`: the factory block IS centre / axes / half-extents. The OBB volume
  (type 1, 0x84 bytes) keeps that block at +0x48 (0x10665060) and derives the third axis itself.
- BOX = A WHOLE BUILDING (real run, same PID, human driving; watchers `box_watch.py` / `box_watch2.py`):
  1. Roof: Mercer came down from y 67 and landed at y 36.1 (feet 35.1 = the box top), then walked on
     it: `ON ROOF: roof samples=20`.
  2. Sides: he sprinted at the z = 106 face, ran up it with z held at 107.0 (y 16.1 -> 35.6 in 1.8 s),
     vaulted the edge and ran across the roof at y 36.1; four times. `RAN UP A FACE AND STOOD ON THE
     ROOF: roof samples=20, on-a-face samples=101, at-a-face-on-the-ground samples=50, inside
     samples=0`. Never inside the box. No fault (`prototype_crash.log` unchanged since 19:28).
  So one OBB with mask 0x08410005 gives Mercer everything a Manhattan building does: blocked at the
  wall, wall-run, ledge vault, standing on top. Commit 71964bb (collider slots, owner fix, docs).
- Tooling: Ghidra and the JDK in `%LOCALAPPDATA%\Temp\opencode\ghidra-tools\` had lost files again
  (Temp cleanup); re-extracted `ghidra.zip` / `jdk21.zip` in place. Queries 97-98 archived in
  `tools\ghidra_scripts\`.
- WORLD FEED (code; both sides). Protocol: ClientFrame `world_rev` + `world_boxes` (centimetre boxes
  in Prototype space, sent until the guest reports the revision in ServerFrame `world_rev_seen`);
  ServerFrame `guest_void` / `guest_floor_y`. GTA (`gta_bridge/src/controller/world_feed.*`): 2 m grid in
  Prototype space, per cell the highest GTA surface (`GET_GROUND_Z_FOR_3D_COORD` from z = 1000), cells
  more than 0.6 m above the guest's plane become boxes; an edge cell gets a horizontal ray from its
  lower neighbour (hit = column from the ground, miss = 1 m slab, so bridges stay open underneath).
  Prototype (`runWorldFeedJob`): a pool of building boxes; a box that leaves the set is removed from
  the context and its PhysicsObject reused (volume rewritten at +0x48, bounds via 0x106642D0).
  `movement.cpp`: with the feed on, only the guest's plane counts as "the street" (band 1.45 m), and
  GTA's ground lifts the anchor only there - on a box the boxes ARE GTA's ground, and they move with
  the anchor, so lifting there would feed back.
- FIRST COMBINED RUN = HANG (real run; GTA PID 17240, Prototype PID 24984). GTA anchored at Michael's
  house, `[feed] rev=570250399 boxes=256 cells=1089 known=1089 wall=156 open=156`; Prototype applied a
  few sets (`pool 427`), then stopped answering: main thread 0x7EE0 at 100% CPU. Read-only EIP sampler
  (`eip_probe.py`): stuck at prototypeenginef.dll+0x682310 (0x106822D0, unlink an object index from
  a hash chain) <- 0x10684840 <- ContextRemove <- our `feedRemove`; the chain alternated between two
  garbage indices. CAUSE: the context keeps its objects in tables sized once at start-up (store at
  [context+0xC4], 0x170 bytes, init 0x10683DC0; first table at +0x0C as {begin, end}); ContextAdd /
  0x10684740 never checks for room. That version added the new set before removing the old one, so
  up to 512 of our boxes sat next to whatever was still loaded. Not a re-add problem (see self-test).
- POOL REWORK + SELF-TEST (real run, Prototype PID 13504): removes before adds; a box that keeps its
  footprint is retuned in one step (remove, rewrite, add); no add unless 96 table entries stay free
  (`contextRoom`); pool 320. `prototype_feedtest.txt` = N cycles sets of N far-away boxes once a second
  (full, taller, every other one, all shifted). About 200 cycles at N = 16 and N = 200:
  `[feed] rev 1073741897 applied: 200 boxes (retuned 200, -0, +0; 0 failed, 0 no room), live 200 of
  pool 200, context room 554, physics busy on 0 of 279 calls`. With the pool empty the room is 754, so
  the tables hold about 768 objects. "physics busy on 0 of N calls" over 1800+ calls: our pad-hook
  jobs never run while ravenphysics steps (same thread, in sequence).
- GTA SIDE REWORKED: cells are grouped into 8 x 8 tiles and boxes never cross a tile, so a far cell
  cannot reshape the box under Mercer; whole tiles only, nearest first, at most 200 boxes.
- SECOND COMBINED RUN = IT WORKS (real run; GTA PID 18268, Prototype PID 13504, human driving).
  GTA: `[feed] rev=571013075 boxes=200 cells=1920 known=1920 wall=274 open=188 ... shift=-53.95`.
  Prototype: `[feed] rev 571013075 applied: 200 boxes (retuned 65, -93, +104; 0 failed, 0 no room),
  live 200 of pool 200, context room 554`. 243 sets applied in the first minutes, 0 failed, no fault,
  both games still running.
  MERCER ON A LOS SANTOS ROOF: `[follow] proto=(-6.4,27.4,-11.4) -> gta=(-811.0,177.5,83.3)
  ground=82.3 ... settled=1 ... onStreet=0`: he stands 11 m above the plane and GTA's own ground probe
  under him says 82.3 = his root minus 1.0, i.e. Michael's roof. Screenshot
  `%LOCALAPPDATA%\Temp\umcmp\shots\feed2.png` (Mercer running on the roof tiles, feed boxes
  outlined). Later he was 170 m away at `proto=(59.5,31.4,-156.2) -> gta=(-670.1,251.7,81.5)
  ground=80.5`, still matching GTA's ground within 0.1 m.
  Seen, not yet judged by the human: on the hillside the anchor's height offset moves about 1 m while
  he walks (`vOff` -0.87 .. +0.37, later -5.82), so most boxes are re-cut several times a second.
- Toggles at the end: `prototype_floor.txt` = 15.1, `prototype_voidworld.txt` = `0 16 1200`,
  `prototype_buildingcollision.txt` = 1 (baseline again), `prototype_wall.txt` / `prototype_box.txt` /
  `prototype_feedtest.txt` = off, `gta_worldfeed.txt` = 2 (baseline: absent). Backup of the previous
  `gta_bridge.asi`: `%LOCALAPPDATA%\Temp\umcmp\backup-session19\`.
- Commits: 71964bb (colliders, owner fix), then the world feed (this entry). Tag `baseline-19`.

## SESSION 20 (2026-10-10 ~00:15-06:35) - feel fixes after the human's first verdict; the feed owns the ground

Human verdict on SESSION 19's slice: "it actually feels pretty accurate", but (1) "on some buildings he
clips through and you have to get him unstuck", (2) "sometimes he snaps down or on top of stuff when
walking towards or down something", (3) "some spots like Michael's garage floor Mercer just falls
through". GTA PIDs 1792, 20740, 20140, 32756; Prototype PIDs 11824, 23280, 41192.
- (1) CAUSE (source reading): a tall cell was only ray-tested from a LOWER neighbour. Under an eave the
  first cell is rightly open, but the next one in (the real wall) had no lower neighbour and was left
  as a hollow "inside" slab. FIX: a tall cell is tested from every neighbour one can stand in (lower,
  or already found open), with two rays (0.6 m and 1.6 m); only misses mean open; anything never shown
  open is a solid column. Real run: `open=` fell from 188-230 cells to 39-88, `wall=` rose to 405-618.
- (2) CAUSES: (a) GTA lifted the anchor INSTANTLY onto whatever its ground probe found under Mercer,
  including low walls too thin to be boxes (345 jumps > 0.6 m between 1 s samples in SESSION 19's
  log); (b) on slopes the hillside itself was boxes (terraces). FIXES: the anchor is eased (12/s) and
  speed-limited (5 m/s); gentle ground within 6 cells of where he walks on the ground is not boxed
  (`findWalkable`). Real run: 0 jumps > 0.6 m in 69 samples while walking.
- MISTAKE: raised the box limit to 400 in the same build. Prototype hung again (main thread spinning at
  prototypeenginef.dll+0x689FED, inside 0x10689EE0, walking a cyclic chain of the same hash at
  [tables+0x34]) with 355-398 boxes live and 356+ table entries FREE. So the limit is not the table
  size. Both hangs had more than ~255 objects in the context; 200 boxes (214 objects) ran 30 minutes.
  Limits now: 199 boxes + the ground, and no add once the context holds 236 objects (seen once: other
  objects jumped to ~88 for a moment and 50 boxes were refused). The real cause is NOT understood.
- VOID RACE (real run): `[void] push ... depth 0 -> 1, id 1 FAULTED (caught)` - the toggle was applied at
  the main menu, before the player's own stream entry existed; the driver stayed on Mercer, Manhattan
  stayed loaded (world probe: 101 other static objects) and 120+ boxes were refused. FIX: the job waits
  for a follow-type entry on the stack and only ever pops a fixed-point entry on top. Verified next
  launch: `depth 1 -> 2, id 2 ok`.
- RUNAWAY (found in the log after the human had stopped): `vOff` went -2.61 -> -30.95 in the last 30 s
  of the 00:36 run. CAUSE: (3)'s first fix made GTA's probe start only 0.6 m above the ped root; once
  Mercer was below the real surface the probe found deeper ground every frame.
- THE FEED OWNS THE GROUND (redesign; protocol: boxes are now 7 ints, kind 1 = ground): one huge box
  with the ground mask replaces `prototype_floor.txt`'s plane while the feed runs (the plane is taken
  out of the context and put back when the feed stops). GTA moves it (`moveGround`): up to Mercer's
  feet when he is at rest on top of something; down to the cell's ground when he walks off an edge
  (he really falls); down to the lowest ground around while he is in the air. The anchor follows only
  slopes: GTA's probe when it finds ground within 1 m of his feet, else the feed's grid; under a roof
  it holds. Real run (GTA 20140): 19 moves, e.g. `ground 8.07 -> -8.10 (down for a jump; feet 10.39)`
  then `ground -8.10 -> 9.65 (up to his feet; feet 9.65)`; `vOff` stayed within -1.85 .. 4.68 over 247
  samples; Prototype applied every set (`live 198 of pool 201`), no hang.
  Seen and fixed after that run (ledge check: no drop when GTA has a floor at his feet; the cascade
  `15.10 -> 13.79 -> 12.47 -> 10.39 -> 8.07` at the start was the grid's cell centres lying lower
  than a terrace he stood on). Built and running in GTA 32756, not yet judged.
  Seen in GTA 32756, fixed in source and built, NOT deployed: the ground dropped only once per jump, so
  after a long glide it was 21 m above the terrain he came down on (`boxes=1`, `ground=-9.95`, grid
  ground 38.3 = Prototype -31).
- Agent mistake: closed GTA to deploy a build while the human was mid-run (one position sample looked
  idle). Check for several seconds, or wait for the human.
- Toggles at the end: as SESSION 19 (`gta_worldfeed.txt` = 2, void and floor on, building collision 1).
- NEXT: the human's verdict on the ground handling; deploy the glide fix at the next GTA start; then
  the object limit.
- Commit: cdea06b (walls behind overhangs, ground box, anchor rules, limits, void wait). Not tagged: the
  ground handling still needs the human's verdict.
- SEA (human, GTA 32756): "he's going through the floor and just bouncing in prototype again". Log:
  `ground 7.90 -> -37.01 (down for a jump)`, later -12.29, -9.95, -3.24, and Mercer at y 0.8 .. 11
  drifting in a straight line. CAUSE: "down for a jump" put the ground box below Prototype's sea
  (y ~ 0); wherever a box was missing he hit the water. FIXES: `prototype_floor.txt` = 150 (the save
  loads Mercer straight onto the high plane: first sample `pos=(0.0,139.2,0.0)`; `runLiftJob` is the
  safety net that puts him back on the ground if he is ever 3 m under it - it has not fired yet);
  the ground never goes below 20; a new anchor (placement::anchorGeneration) makes the feed start
  over from the guest's ground; the ground keeps dropping during a glide. Real run (GTA 25212,
  Prototype 23576): 74 ground moves, lowest ground 99.57, lowest Mercer y 101.6, no bounce.
- THE OBJECT LIMIT IS 512 (live probe `tables_probe.py`, Prototype 23576): `moving 7 static 309 total
  316 capacity 768` and the game ran on, so "about 255" was wrong. Beside the tables sit three
  `{pointer, 0x200}` pairs ([tables+0x34], +0x44, +0x54), 0x410 bytes apart: link arrays for 512
  object indices. Both hangs fit: 512 boxes in the first; 398 boxes + ~14 + the ~150 props and ~20
  cells that load around the far stream point within minutes in the second. In that same run the old
  236 cap refused boxes in 122 of 235 sets (`93 no room`), i.e. missing walls. Now: no add past 430
  objects, our boxes are shed past 470, the log prints `context objects N of 512`. Real run
  (Prototype 18232): 33 sets, 0 refusals, `context objects 189 of 512`.
- Toggles at the end: `prototype_floor.txt` = 150 (new baseline for the feed), `prototype_voidworld.txt`
  = `0 16 1200`, `prototype_buildingcollision.txt` = 1, `gta_worldfeed.txt` = 2 (baseline: absent).
- Commit: 53a92b7 (sea, lift, anchor generation, 512 limit). Real run after it (Prototype 18232): 66 sets,
  0 refusals, 35..361 objects in the context, lowest Mercer y 151.1.

## SESSION 21 (2026-10-10 ~07:00-07:30) - above Manhattan, interiors open, one ground source

Human (after SESSION 20's build): "movement in gta v is buggy right now for some reason"; "I like that
you have mercer in the air it keeps the ground textures from showing on him now if we can either get
the buildings remaining textures not to render at all or just put mercer above all buildings we should
be able to avoid dealing with them"; "in gta the collisions seem to glitch at certain places like
interiors". GTA PIDs 25212, 12788; Prototype PIDs 18232, 14760.
- ABOVE MANHATTAN: `prototype_floor.txt` = 600 (Manhattan's cells reach y ~ 300 in the probes). Real run:
  the save loads Mercer at `pos=(0.0,548.6,0.0)` and he is on the plane at 601.2 a moment later; `[feed] on
  (guest floor y=600.00)`; lowest Mercer y in the run 583.3. Whether the composite is clean now is for
  the human to say.
- INTERIORS: a top-down grid cannot see rooms. Cells GTA reports as interior are left open at ground
  level (slab under the roof only). First version used GET_INTERIOR_AT_COORDS: about 500 cells around
  Michael's house came back as interior (it answers for the whole bounding box). Source now uses
  GET_INTERIOR_FROM_COLLISION; built, NOT deployed (needs a GTA restart).
- "BUGGY MOVEMENT": not pinned down. Seen in the log of the previous run: Mercer popping 13 m up and
  down repeatedly where the grid had no ground for him (under roofs / interiors). Changed anyway
  (source reading): the anchor followed GTA's probe OR the grid depending on a 1 m band and could flip
  between two heights from frame to frame; now the probe does all fine following and the grid only
  says "buried". Real run: 37 m downhill on the ground box, `vOff` 2.69 -> -34.50 at ~3.3 m/s with
  the ped root 1.0-1.2 above GTA's ground the whole way. Asked the human what "buggy" looks like.
- LAUNCH FAILURE: after `taskkill` on GTA5.exe, Steam still showed the game as running and the next
  `steam://run` did nothing (`GTA V process 'GTA5' did not appear within 120 s`; the human noticed).
  A second launch a few minutes later worked. After killing GTA, wait until Steam has let go (or check
  PlayGTAV.exe / Launcher.exe are gone) before launching.
- Pool health (Prototype 14760): 92 sets, 0 refusals, at most 363 objects of 512, lift 0, shed 0.
- Toggles at the end: `prototype_floor.txt` = 600, void on, building collision 1, `gta_worldfeed.txt` = 2.
- NEXT: the human's verdict (composite at 600, interiors, movement); deploy the stricter interior test.

## SESSION 22 (2026-10-10 ~07:30-08:00) - the ground follows Mercer; lift loop at the edge

Human: "the buggy movement its not happening now whatever it was go ahead and continue". GTA PIDs
12788, 16044; Prototype PIDs 14760, 11272.
- LIFT LOOP (real run, found in the logs while the human played): 94 `[lift] Mercer at y=... was under
  the ground at ...: put back on it -> ok` lines, ground 575.39 -> 644.64 -> 722 -> 869 -> 943.65, GTA
  re-anchoring each time (`Prototype position jumped 63 m - re-anchoring`, 37 times) with the ped's z
  going to -184. Every one happened at Prototype z >= 1006: Mercer had run off the ground box, which
  ended 1000 m from the origin. The lift then put him "back" where there was no ground.
- FIX 1: the ground box follows Mercer (re-centred on him, snapped to 100 m, when he is 300 m from its
  centre). The guest treats the ground as one footprint wherever it is, so it is moved in one step.
- FIX 2: the lift acts only inside the ground's footprint and pauses for 30 s after three lifts in 5 s.
- INTERIORS: with GET_INTERIOR_AT_COORDS one area had `open=1182` of 2112 cells and `boxes=17` (walls
  gone). With GET_INTERIOR_FROM_COLLISION at Michael's house: `interior=146`, `open=140`, `boxes=181`.
- Real run after the fixes (GTA 16044, Prototype 11272): `[feed] on (guest floor y=600.00)`, 24 sets,
  0 refusals, 1 lift (at load: the save puts Mercer under the plane first). The re-centre has not
  been exercised yet (needs the human to go 300 m out).
- Toggles: `prototype_floor.txt` = 600, void on, building collision 1, `gta_worldfeed.txt` = 2.
- NEXT: watch the first `[feed] ground box re-centred` in a real run; then tag a baseline.
- Commit: 714acf7. RE-CENTRE VERIFIED (real run, same PIDs, human roaming): `[feed] ground box re-centred on
  (-300, 100)`; afterwards 98 sets, 0 refusals, still 1 lift, 0 re-anchors, Mercer y 571.8 .. 668.0, up to
  546 m from the origin, at most 363 objects of 512. Tag `baseline-22` = 714acf7.

## SESSION 23 (2026-10-10 ~07:55-) - more of Los Santos inside the box budget

Human: "ok continue however you see fit". GTA PID 16044, Prototype PID 11272 (still running).
- WHY: in the current run the feed sat at or near its cap in about a third of its samples (116 of 381 in
  SESSION 21's log), so tiles beyond the nearest ones had no boxes when Mercer arrived fast.
- CHANGE (source, built, NOT deployed - waiting for the human to stand still before restarting GTA):
  tiles that do not touch Mercer's tile round their tops UP to 1 m (kFarStep) so neighbours merge;
  the cap is 239 boxes + ground (the guest stops adding at 430 objects, sheds past 470); a tile that
  does not fit is skipped instead of ending the walk. To verify: `boxes=` against `known=` cells and
  how often the cap is reached, before and after.
- BEYOND THE OLD EDGE (real run, before the restart): Mercer at `(-1018.2, 583.9, 744.4)`, 1260 m from the
  origin, standing on the ground box; no lift, no re-anchor.
- STREAM POINT EXPERIMENT (real run, live toggle, no gain): `prototype_voidworld.txt` = `-480 16 1200` (off
  the west coast). Engine objects before 7 moving + ~0 static; after 20 s 127 props, 40 s 4, 60 s 15, 90 s
  145. They swing between ~0 and ~150 whatever the stream point is, so the point is not what decides
  them (untested guess: props under Mercer's own x/z over Manhattan). Put back to `0 16 1200`.
- COVERAGE DEPLOYED (human: "you can restart"; GTA PID 5008, Prototype 11272 unchanged). Before: 127 feed
  samples, mean 169 boxes, 47 at/near the 199 cap. After: 128 samples, mean 227, max 240, 0 of 88 sets
  refused, `context objects 250 .. 403 of 512`. The budget is now used fully (a tile that does not fit
  is skipped, the next smaller one goes in), so "at the cap" no longer means near tiles are missing;
  a tiles-included counter is still to add. When GTA went away the guest dropped the feed's ground and
  put Mercer back on the file plane (`[lift] Mercer at y=581.15 was under the ground at 600.00`), as
  designed. Not yet judged by the human.

## SESSION 24 (2026-10-10 ~11:35-12:00) - fall-through after a wall-run, vehicles, the glide question

Human: "its getting much better but I cant test gliding or air dashing it seems disabled right now or
something, I fell through the floor at one spot close to a building I was trying to walk up but for the
most part it is getting really solid getting the accuracy down some more and adding detecting cars and
stuff like how he runs off the npcs cars in prototype would be good". GTA PIDs 32220, 40496; Prototype
PIDs 32740, 17228. Previous session ended cleanly (human closed both): 582 sets, 0 refusals, Mercer
last at (-1679.6, 566.0, 228.1), 1.7 km from the origin.
- FALL-THROUGH NEXT TO A BUILDING (source reading; fix deployed, not yet confirmed by the human): leaving
  the ground (a wall-run start is enough) lowers the ground box after 300 ms, but the gentle ground
  near where he last stood stayed unboxed for its 2 s grace period, so coming off the wall he fell
  through the street. Lowering the ground now ends that exemption at once. Edge drops also need GTA's
  own probe to find ground at least 1.2 m below his feet, and go to that height.
- GLIDE / AIR-DASH: NOT CAUSED BY THE BRIDGE'S INPUT PATH AND NOT BY TODAY'S CHANGES.
  [run] `[pad] last second: buttons 0x1000 lt 0 rt 255`: A and the right trigger reach Prototype.
  [run] With the feed switched off live (`gta_worldfeed.txt` = 0; plain plane at 600) the human kept
  jumping; no glide-like flight in the velocity samples.
  [run, log analysis] Across every run in prototype_headless.log (runs 57-87: full Manhattan at street
  height, void at 15 / 150 / 600) the longest "fast and shallow descent" streak is 1-5 s and never
  more than 2 s in the city runs: no session has ever shown a glide.
  [guess] The save does not own the Glide / Airdash upgrades, and the bridge has swallowed Back/Select
  (the upgrade menu) since SESSION 9, so they could not be bought through it. For this run
  `prototype_disable_select.txt` = 0 so the human can look. Baseline is 1.
- VEHICLES (protocol: world_boxes entries are now 10 ints: + own axis (ax, az) x 10000 and an id; kind
  2 = vehicle). GTA: `gatherVehicles` every 100 ms, nearest 24 within 35 m, model dimensions, centre
  and forward vector mapped into Prototype space, upright; left out while Mercer is inside one's
  outline below its roof. Guest: boxes are OBBs with our axis, up, and their cross product (the
  volume's triplets ARE the box axes: 0x107D4450 scales each triplet by its own half-extent); a
  vehicle is matched by id and retuned in place. Real run: `vehicles=2`, `240 boxes (retuned 1, -0,
  +0; 0 failed, 0 no room)`, `context objects 253 of 512`, no malformed frames, no fault. Whether
  Mercer runs over them properly is for the human to say.
- New log fields: GTA `tiles=N waiting=M` (measured tiles in the set / left out for lack of box budget:
  `tiles=15 waiting=10` around Michael's house, `tiles=25 waiting=0` on flatter ground);
  Prototype `[pad] last second: buttons ... lt ... rt ...`.
- Screenshot `veh1.png` in the scratch `shots` folder (under LOCALAPPDATA, Temp, umcmp): Mercer inside Michael's living room (an
  interior, walk-through), clean composite, no Manhattan textures on him at height 600.
- Toggles now: `prototype_floor.txt` = 600, void on, building collision 1, `gta_worldfeed.txt` = 2,
  `prototype_disable_select.txt` = 0 (baseline 1 - put it back once the upgrade question is settled).
- GLIDE, CORRECTION: the human then reported "oh yes the glide does work" (run with Back/Select allowed).
  Whether it needed the upgrade menu or had worked all along is NOT known: my "no glide in any run" came
  from a velocity filter (horizontal > 14 m/s, descent 0.5-9 m/s) that still showed nothing in the run
  where the human says it works, so that filter does not detect Prototype's glide and the log analysis
  above proves nothing. What stands: the pad's buttons reach Prototype, and the feed does not block it.
- Vehicles in a real run with traffic: up to 12 at once, 131 sets, 0 refused, at most 403 objects of 512.
  On average 18 of 25 tiles are in the set and 7 wait for box budget.
- ACCURACY (source, built, NOT deployed): a wall ray's hit distance says where the wall stands inside the
  2 m cell; in Mercer's tile and the eight around it a box's outer face is put there (+-0.9 m from the
  grid line, in 0.1 m steps) instead of on the grid line. Runs and rectangles only merge across faces
  that sit on the grid line. Far tiles now round tops up to 3 m (was 1 m) to free box budget for that.
- ACCURACY DEPLOYED (GTA PID 16512 after the human had stood still 30 s; Prototype 17228 unchanged). Before
  (previous GTA run): 210 feed samples, mean 182 boxes, 20.2 of 25 tiles in the set, 4.6 waiting. After: 128
  samples, mean 213 boxes, 16.6 tiles in, 8.1 waiting; 102 sets applied, 0 refused or failed, 0 lifts. So
  exact wall faces near Mercer cost about 3.5 far tiles of coverage. Whether walls feel closer to the
  real ones is for the human to say.
- ENGINE'S OWN OBJECTS, MEASURED (same Prototype run, 655 s): 13 most of the time, with bursts above 60
  lasting 1-22 s (up to 163). Over the earlier long run they were 13 for every sample west of x = -1250
  and bursting everywhere between x = -1250 and 750. A 75 s watch (`driver_watch.py`, 5 Hz) saw no burst
  and the stream driver never left (0, 16, 1200), so what triggers them is still unknown.

## SESSION 25 (2026-10-10 ~12:05-) - wall-run through buildings, cars like Prototype's

Human (accuracy build running): "some walls are accurate some arent im not falling through mutch though I
do go through buildings sometimes when wall running though and for tewh cars try to make sure it works
like it does in prototype". GTA PID 16512, Prototype PID 17228 (still running the previous build).
- THROUGH BUILDINGS WHILE WALL-RUNNING, causes found by source reading (fixes built, NOT deployed):
  1. Every column's bottom was `ground - 1`. "Down for a jump" lowers the ground 300 ms into any
     wall-run, so every column changed and was retuned (taken out of the physics context and put back)
     while he was on one. Column bottoms are now a constant (kLowestGround - 5 = 15).
  2. SESSION 24's wall faces can stand up to 0.9 m INSIDE their cell. "Never build a box around
     Mercer" still tested the grid cell (minus 0.2 m): running on such a wall he is inside the cell's
     outline, so the wall's own box was dropped. The test now uses the box's real faces, 0.4 m in.
  3. Guest: a re-cut box was removed before its replacement was added (removes ran first to keep the
     object count down). New boxes now take free pool slots and go in first; removes follow; only what
     found no slot or no table room waits. Pool 320, guards at 430 / 470 objects unchanged.
- CARS: the engine's collider-type names, by bit (from the string table next to "CameraPop"; checked
  against live masks: Pole = bit 29, CameraPop 27, World 22, Building 16): Prop = 6, HitReaction = 5,
  Attachable = 4, StaticObject = 2. Manhattan's static props are 0x00000075 / second mask 0x302.
  Vehicle boxes now carry that instead of the Building mask, so Mercer's obstacle logic sees a prop
  (to be seen in game whether that gives Prototype's car vault). GTA side: a vehicle Mercer comes down
  on gets SET_VEHICLE_DAMAGE at his spot scaled by his fall speed, a downward impulse, and above
  12 m/s broken windows and (parked cars) the alarm; while he runs on it, a small dent and impulse
  every 300 ms. Log: `[feed] Mercer on vehicle N (came down at X m/s)`.
- WALLS STILL OFF (not started): what is left is mostly diagonal walls on a square grid and far tiles.
  Plan: near Mercer, thin boxes aligned to the ray's hit normal ("wall panels"), with the column
  behind pulled back; they need box budget, which is the binding limit (17 of 25 tiles fit now).
- DEPLOYED (commit bd0128c; both games restarted after the human had been still for minutes; GTA PID 27544,
  Prototype PID 19744). First 150 s of play: 158 feed samples, mean 216 boxes, 18.2 of 25 tiles in, 6.5
  waiting, 3.4 vehicles; guest: 132 sets, 0 refused or failed, 0 lifts, at most 403 objects of 512, pool
  grown to 320 (new boxes going in before old ones come out), no fault. Eight `[feed] Mercer on vehicle N
  (came down at 0.0 .. 2.1 m/s)` events: he does get on top of cars and the dent / impulse calls ran.
  Whether wall-running still goes through buildings and whether cars feel like Prototype's: the human's call.

## SESSION 26 (2026-10-10 ~12:25-) - slopes, fences, what a car is to Mercer

Human (build bd0128c running): "the wall running doesnt seem to go through the buildings still theres just
some objects that arent detected sometimes like fences I noticed he also seems to vault a lot running up
sloped roads and its kind of glitchy. The cars he kind of treats like moving buildings more than he does
the car in prototype I feel like he doesnt vault the same general way". So SESSION 25's wall-run fixes
are confirmed by the human. GTA PID 27544, Prototype PID 19744.
- CARS, evidence from our own log: the obstacle survey (`[obstacle] handle=... mask=...`, on since SESSION
  13) recorded what Mercer's parkour sensor saw in every run. In the Manhattan runs Prototype's own
  movable props reported 0x0000087D / 0x0000087E (also 0x2000087F, 0x2840087F): the static-prop bits plus
  bit 3 and Grabbable (bit 11). Our vehicle boxes reported 0x00000075 in this run, the mask of a fixed
  lamp post. CHANGE (built, not deployed): `prototype_vehiclemask.txt` = hex mask for the host's
  vehicles, read once a second and applied live (live vehicle boxes are taken out and put back with
  it). Default 0x7D (bit 3, not Grabbable: a grab would act on our colliders' owner, the stream
  driver). To try next with the human: 0x7D, then 0x87D.
- SLOPED ROADS (source reading; built, not deployed): after a jump the ground is low and the road is boxes;
  the ground came back up to his feet only once he was "settled" (vertical speed under 0.6 m/s for
  250 ms), which sprinting uphill never is, so he vaulted from terrace to terrace; worse, "down for a
  jump" could fire again while he ran on them. Now: feet within 0.6 m of his cell's top for 300 ms
  brings the ground up even while he runs, and the ground is not dropped while he is on his cell's top.
  Gentle-ground reach 6 -> 8 cells.
- FENCES (built, not deployed): in Mercer's tile and the eight around it, a ray from each ground cell's
  centre to its +x and +z neighbour (same ground level only) at 0.5 / 1.3 / 2.1 m; where the lowest
  hits, a panel: a thin box (2.3 m long, 0.24 m thick, as tall as the highest ray that hit + 0.4 m)
  at the hit point, turned to the hit normal (the first rotated building boxes). Nearest 60 are sent,
  before the tiles. Log: `fences=N of M`. A pole or tree is only found if it stands on a cell-centre line.
- DEPLOYED (commit 97734d3; both restarted after 30 s idle; GTA PID 37304, Prototype PID 14672). First 150 s:
  156 feed samples, mean 215 boxes of which ~40 fence panels (up to 80 found), 15.5 of 25 tiles in (9.2
  waiting: the panels take budget), 3 vehicles; 45 ground moves, 15 of them `up to his feet, running`;
  guest: 135 sets, 0 refused or failed, 0 lifts, at most 403 objects, no fault. `[feed] vehicle collider
  type 0x0000007D`, and the obstacle survey now reports 0x0840007D for a car (was 0x00000075).
  Screenshot fence1.png (scratch shots folder): Mercer sprinting on Portola Dr, road clear, panels
  around a church's railings and steps, boxes on the facades. Human verdict on slopes, fences and the
  car vault: pending. Next for cars if 0x7D is not it: `prototype_vehiclemask.txt` = 87D (live).
- Human on 97734d3: "slopes are fixed , cars still arent like prototypes vault , and fences still arent being
  detected im trying the ones at the golf course right now and I run through them".
  SLOPES: confirmed fixed by the human.
  CARS: `prototype_vehiclemask.txt` = 87D set live -> `[feed] vehicle collider type 0x0000087D (1 live vehicle
  boxes redone)`; Prototype kept running (435 sets, 0 failed). Verdict pending; the human was asked not to
  grab near cars.
  FENCES, cause (source reading): the fence rays used shape-test flag 1 (map only); GTA's fences, railings
  and lamp posts are mostly placed objects. Now flags 1 | 16, and the cells around Mercer are walked
  nearest-first every tick (24 rays/tick, 12 cells out) instead of a sweep over nine tiles.
  Deployed (GTA PID 4512 after 30 s idle; Prototype 14672 unchanged): 158 feed samples, up to 99 panels
  found (was 80), ~32 sent, 17.3 of 25 tiles in; 143 sets, 0 refused or failed. Screenshot fence2.png
  (golf club car park): vehicle boxes sit on the parked cars; panels on the hedge line. Whether the golf
  course fences stop him now: pending.

## SESSION 27 (2026-10-10 ~12:45-12:55, ~16:30-) - fences that rays pass through, what a car is to the sensor

Human on 1c05ccb: "the fences still dont stop him and car parkour still isnt right". Both games were closed by
the human at 12:54 (`prototype_headless: detaching`, no crash log) and started again in this session.
- FENCES, cause (source reading of the native's arguments): `_CAST_RAY_POINT_TO_POINT`'s last argument is
  an option mask (1 = ignore glass, 2 = ignore see-through collision, 4 = ignore no-collision). Every ray
  we cast used 7, so chain-link, railings and gates - which are see-through collision - were skipped by
  design. CHANGE: `castRay(..., options)`; fence rays and wall-classification rays use 4 (stop on glass
  and see-through). Fence rays at 0.35 / 0.7 / 1.1 m look for a fence (a rail fence has gaps), 1.6 / 2.2 m
  only measure its top; 40 rays a tick; panels 0.5 m thick (were 0.24: a sprint is ~0.3 m a frame).
- CARS, shape (a guess, labelled as one): a vehicle up to 2.2 m tall is now two boxes, its body to 55 % of
  its height and a cabin over the middle 48 % of its length (ids entity*2 and entity*2+1); nearest 16
  vehicles. Mask from `prototype_vehiclemask.txt` (87D since SESSION 26; human verdict on 87D: no change).
- CARS, how Prototype decides (source reading, Ghidra Query99-102; games closed):
  the parkour sensor is `ObstacleTestAction` (0x100FDD70). It builds a query box ahead of Mercer from
  the `ObstacleTestTrack` settings (0x100F7F60), collects every collision volume in it as points in the
  sensor's frame (0x100FB740 -> 0x100FB3D0: volume type 0 / 1 box / 3 / 4 / 6 mesh; each point carries
  the volume's collider mask from volume+0x1C and its object's velocity), sorts them by distance and
  boxes them (0x100FD8A0): min / max of the points up to `obstacleLengthMax` behind the nearest one, the
  masks OR-ed together, the face = highest point within 1 cm of the nearest distance. The result is an
  `ObstacleHitParams` context (type 0x21007, ctor 0x100F85B0): +0x18 Mercer's position, +0x24 his up
  plane, +0x34 obstacle origin, +0x40 axes, +0x64 / +0x68 / +0x6C half width / top / half length, +0x70
  velocity, +0x7C / +0x80 rise / run of the face, +0x84 face top, +0x88 the OR-ed mask, +0x8C closing speed,
  +0x90..+0xAC the track settings. So the "collider type" of an obstacle is the OR of EVERYTHING in the
  box: a car on our ground box reads 0x0840087D (car | ground), as the survey showed in SESSION 26.
  Ten conditions test the context (evaluators 0x100F8D30 distance, 8EB0 velocity, 8F50 time to obstacle,
  9140 height, 9280 length, 9320 width, 93C0 face height, 9500 slope, 95A0 face height + slope, 97B0
  collider type); value at condition+0x0C, comparison at +0x10 (0x1009E120: 0 <, 1 <=, 2 ==, 3 !=, 4 >=,
  5 >); type: +0x0C 0 = any of / 1 = none of the mask at +0x10. Height = obstacle top above Mercer's
  origin along his up + half the track's +0x94; length and width = 2 x the half extents.
  A volume with the Pole bit (29) gets extra points (0x100FB000). Nothing in the sensor reads the
  obstacle's GameObject: what decides a vault is measured size, face, slope, speed and the OR-ed mask,
  against thresholds that live in the packed motion tree (not readable statically).
- CHANGE (guest, read-only survey; built with Prototype closed): the nine other evaluators are hooked like
  the collider-type one. Each distinct condition is logged once with its threshold
  (`[obstacle] condition #N height < 1.500`); with `prototype_obstacle_survey.txt` = 1 each change of a
  condition's verdict is logged with what the sensor measured (`[obstacle] #N height -> PASS | mask ...
  height ... face ... length ... width ... slope ... closing ...`), capped at 60 lines a second. This is
  to read off which test a host car fails instead of guessing masks and shapes a third time.
- Docs: CONTRACT (vehicle boxes and ids, fence panels, 239 boxes), README toggles
  (`prototype_vehiclemask.txt`, `prototype_obstacle_survey.txt`). Ghidra queries 99-102 in
  `tools/ghidra_scripts/`.
- Commit 53d3eb2 (all of the above; built, deployed at the next start, not yet judged in game).
- DEPLOYED 53d3eb2 (both games started ~17:12; GTA PID 13396, Prototype PID 38412): `[obstacle] condition survey: 9 of 9
  evaluators hooked`, `verdict log on`; feed applying, 0 failed, at most 403 objects of 512.
- CARS, FOUND IN THE REAL GAME (first minute of the human sprinting at cars, 46 verdict lines). The conditions
  the motion tree evaluated: #0 faceHeightSlope (faceHeightMin 0.5, heightMax 2.1, slopeMax 60 deg), #5 the
  same with 0.25, #7 with 30 deg, #3 height >= 1.25, #6 height > 0.5, #8 height > 2.4, #2 timeToObstacle <
  0.333, #9 timeToObstacle <= 0, #4 distance <= 0, #1 / #10 velocity, and ONE collider-type test:
  **#11 colliderType any of 0x00000002** (bit 1, SimulatedObject). It ran right after #0 PASS and #3 height
  >= 1.25 PASS on a car (mask 0x0840087D, top 1.86 m, face 1.09 m) and FAILED: our car boxes were 0x87D
  (static). Prototype's own movable objects report 0x87E. So above 1.25 m Mercer asks "is this a simulated
  object?"; a no sends him down the wall / climb branch - the human's "moving buildings".
  CHANGE (live, no rebuild): `prototype_vehiclemask.txt` = 87E -> `[feed] vehicle collider type 0x0000087E`;
  next car: `#11 colliderType -> PASS | mask 0x0840087F`. Prototype kept running through 90 `Mercer on
  vehicle` events. Whether the vault now looks like Prototype's: the human's call. Open risk: nothing
  simulates our boxes, and what else the engine does with bit 1 on a fixed object is not known.
- Human on 53d3eb2 + mask 87E: "yea the car vault is working but the fence at the golf course doesnt seem to be
  working". CAR VAULT: CONFIRMED BY THE HUMAN (real game). What did it: collider type 0x87E on the vehicle
  boxes (bit 1, SimulatedObject), found by the condition survey; the two-box shape was in the same run, so
  its share is not separated. 0x87E is now the built-in default (source only; the running DLL still takes
  it from `prototype_vehiclemask.txt`).
- FENCE AT THE GOLF COURSE: screenshot fence3.png (scratch shots folder) shows Mercer in the air passing
  through the driving range's net, which is some 15 m tall. Our panels stopped at the highest of five rays
  (2.2 m + 0.35): to Mercer a 2.5 m kerb he runs up and over, into a net that has no collider above it.
  Whether the rays hit the net at all is NOT known yet (22 panels were live there, positions not logged).
  CHANGE (built, not deployed - the human is mid-run): fence rays go on up to 28 m (14 heights, stopping
  at the first miss above the three search rays); edges with no panel are looked at again every 8 s;
  each new panel is logged (`[feed] fence panel at gta (x, y, z) height h entity e`), the 1 Hz line gains
  `tallest=` and `wideOnly=` (edges that only a ray with flags 1|16|64|256 and no material left out
  hits: if the net shows up there and not as panels, the ray options are still wrong); panels are drawn in
  cyan with `gta_worldfeed.txt` = 2.
- Commit 6f3f98d (tall fence panels, retest, panel log, mask 87E default). DEPLOYED: GTA only, after Mercer
  had stood still for 35 s (GTA PID 13396 -> 34320; Prototype 38412 untouched, still on the 53d3eb2 DLL).
  Real run, golf course: `[feed] fence panel at gta (-938.0, -59.2, 39.1) height 14.4 entity 293909`, six
  more along the same line up to (-960.7, -29.4) at 14.4 - 18.6 m, `tallest=18.6 wideOnly=6`. So the rays
  DO hit the net (with see-through collision counted) and the old panels were simply 2.5 m tall. Guest:
  sets applied, 0 failed, 296 objects of 512. Whether the net now stops Mercer: the human's call.
  Side effect seen at Michael's house: a tree or post between two ground cells becomes a panel 2.3 m wide
  and as tall as it is (8.5 m there) - wider than the thing itself. Not yet narrowed.
- Human on 6f3f98d: "ok theres collisons on the fence now its not very smooth though for instance I couldnt
  side run it smoothly". FENCE COLLISION: CONFIRMED BY THE HUMAN (real game).
- FENCE NOT SMOOTH, cause (source reading): one fence was one slab per ray hit, 2.3 m long, each turned to
  its own hit normal and rounded to 0.01 in direction, tops at different heights: a row of slightly turned
  slabs with seams. CHANGE (built, not deployed): in `rebuild`, hits are grouped into straight lines (within
  15 degrees and 0.4 m of the line); a line of 6 m or more is fixed (`lines_`, direction from its two end
  hits) and takes every later hit on it; each run of hits (gaps over 3.2 m are openings) becomes boxes cut
  at fixed 8 m marks of world x or z, so the box Mercer is on does not change while more of the fence is
  found ahead; axis sent at full precision (1/10000). Lone hits stay short (1.5 m). Fence rays: edges never
  looked at come before re-tests, so the 8 s re-test cannot delay what he is running towards. Log line:
  `fences=N boxes from H hits on L lines`.
- Commit 7fca360 (fence lines). DEPLOYED: GTA only, after Mercer had stood still for 35 s (GTA PID 34320 ->
  9124; Prototype 38412 untouched). Real run: at the golf net `fences=20 boxes from 48 hits on 2 lines
  tallest=18.6`; elsewhere up to `60 boxes from 134 hits on 4 lines`; at Michael's house `44 boxes from 54
  hits on 0 lines` (posts, trees and short railings stay single). Guest: sets applied, 0 failed, 253 objects
  of 512. Whether the net can now be run along smoothly: the human's call.
- Human on 7fca360: "some of the fences with the bushes close to them arent being detected other than that id
  guess you can just immprove further if you feel the need and then move on to whatever is next". So the
  smoother fence is accepted (no further complaint about side-running the net), and what is left is fences
  next to bushes.
- FENCES NEXT TO BUSHES, causes (source reading, not yet seen in a log):
  1. a fence ray reports only the first thing in its way, and the rays only ran one way along each edge:
     a bush on the near side hid the fence behind it (and the bush then got the fence's height);
  2. an edge between two cells whose tops differ by more than 0.6 m was skipped ("a step is the wall
     logic's business"): a cell whose top-down probe lands on a hedge is such a step, and the wall logic
     only builds it as tall as the hedge.
  CHANGE (built, not deployed): the rays run from both ends of an edge and keep up to four separate things
  (hits more than 0.4 m apart), each as tall as the rays that stop on it; edges up to 2.5 m apart in height
  are tested, above the higher cell (bigger steps stay with the wall logic: a panel on every parapet would
  put a lip on top of the facades Mercer wall-runs); a hit must be upright (horizontal normal >= 0.7, was
  0.3). 60 fence rays a tick (was 40).
- POSTS: for every hit two more rays run beside it (0.6 m to each side, 1.5 m longer at each end). Both
  clear = a post, a trunk or a bollard: sent as a 0.5 m square box behind the hit instead of a 1.5 m wide
  panel, and kept out of the fence lines. Log: `[feed] fence post at ...`.
- Commit 6525185 (fences behind bushes, posts). Commit 4a2ecb6 (status block).
- NEXT WORKSTREAM STARTED (6: Mercer's actions as GTA effects), two things Prototype does without a button
  (built, GTA side only, not yet seen in game): `CombatController::presence`, every tick while Mercer drives
  the ped. (a) At 8 m/s or more over the ground, peds within 1.1 m are ragdolled and pushed the way he is
  going (1.2 s cooldown per ped; nobody in a vehicle); log `[combat] ran through N ped(s) at V m/s`.
  (b) A landing - he was falling faster than 15 m/s and within 0.4 s is not falling - throws peds and
  rocks vehicles within 3-9 m (by fall speed), with the existing impact effect; log `[combat] landing at
  V m/s: radius R m, N peds thrown`. No protocol change.
- DEPLOYED both (GTA only, after 35 s + 25 s of Mercer standing still; GTA PID 9124 -> next; Prototype 38412
  untouched).
- Commit 1ccb987 (presence). Real run after the restart (GTA PID 20524, Prototype 38412): bridge live, guest
  sets applied with 0 failed, 337 objects of 512. Fences: around Michael's house 174-292 hits (were 54:
  both ray directions and up to four things an edge) capped at 60 boxes, up to 8 lines; of the last 400
  logged, 378 panels and 22 posts. Up to 5113 rays in one second while he moves (60 fence rays a tick).
  `[combat] landing at 25.6 m/s: radius 5.6 m, 0 peds thrown` (the landing is detected; nobody was near).
  Human verdict on fences behind bushes, posts, the shove and the landing: pending.
- Human on 1ccb987: "I think you should try to make the fences not so many pieces and instead extended long
  boxes when possible and peds are being pushed over and there is a shockwave when dropping from far heights
  its not all like prototype yet though, also the only thing I can see is mercers character can we bring
  everything else in except the world and map". So: the shove and the landing WORK (seen by the human),
  fences should be fewer and longer, and the picture should carry more than Mercer.
- FENCES, FEWER AND LONGER (built): a line is cut every 32 m (was 8) and kept once found over 4 m (was
  6); a new line takes its direction from the nearest other hit that lies along it (within 30 degrees)
  instead of from one ray's normal, and a hit joins a line within 30 degrees (was 15) - a net's normals
  are rough; a thing only the lowest ray (0.35 m) stopped on is a kerb or a step and is dropped.
- LANDING, MORE LIKE PROTOTYPE'S (built): `EffectsController::landing` - GTA's own "core" particle effects
  `exp_grd_grenade_smoke` and `ent_dst_concrete_large` at the ground under him, scaled by the fall (a name
  this GTA build lacks returns false; logged once as `[fx] landing dust: smoke=.. debris=..`); the shake
  also goes through SHAKE_SCRIPT_GLOBAL, because in takeover the view is a script camera that
  SHAKE_GAMEPLAY_CAM does not reach (source reading: so no shake was visible before); cars within the
  radius of a fall of 22 m/s or more are dented on his side, lose their glass and (parked) sound the alarm.
- "EVERYTHING ELSE EXCEPT THE WORLD AND MAP" (built, Prototype side, compile-checked only: the DLL cannot
  link while the game runs). What Prototype's frame is in the void world, from screenshot void4.png: Mercer
  and the HUD (health bar top left, radar bottom left) over ONE flat fog colour. So the frame is keyed
  against that colour in `composeAndPublish`: the background is the most common colour of a 12 px sample
  grid (it must fill a quarter of the frame, else the world is in view and nothing is added); a pixel
  that is not Mercer and differs by more than 10 steps gets the smallest alpha that explains it as
  "something over the background" and that something's colour (colour-to-alpha), so glows keep soft
  edges; the radar's corner (x 3-25 %, y 64-99 %) is left out - it is a map of Manhattan. These pixels
  have no depth: the HUD's corner (x 2-48 %, y 3-20 %) gets 0 (always in front), the rest Mercer's
  nearest mask depth, so an effect is hidden by whatever hides him. The GTA compositor already blends
  by alpha and tests by depth, so it is unchanged. Toggle `prototype_matte_extras.txt` = 0; log
  `d3d9: matte extras: N px over background 0xRRGGBB` every 5 s. Limits known before the first run:
  dark smoke over a mid-grey background keys weakly; HUD pop-ups outside the top-left corner sit at
  Mercer's depth; if the camera ever sees the city or a sky gradient the extras switch off for those
  frames. CONTRACT and README updated.
- Commit 912b91f. DEPLOYED on the human's "restart": both games stopped by PID (GTA 20524, Prototype 38412),
  `prototype_headless.dll` linked (838144 bytes), both started (GTA PID 9944, Prototype PID 28232);
  `prototype_obstacle_survey.txt` back to 0. Bridge live, guest sets applied with 0 failed, 251 objects.
- REAL RUN, first minute:
  FENCES: mean 48.6 boxes from 82 hits on 5.2 lines over 60 samples (the build before: 60 boxes from 174-292
  hits around the same house). Human verdict pending.
  LANDING: nine `[combat] landing at 26-46 m/s` events, one with a ped thrown; `[fx] landing dust: smoke=0
  debris=1` - `ent_dst_concrete_large` exists in this GTA build, `exp_grd_grenade_smoke` does NOT (wrong
  name; to be replaced). Shake and car damage: not confirmed by eye yet.
  EXTRAS: **DO NOT WORK. The premise was wrong.** `d3d9: matte extras: 0 px over background 0x000000` on
  every line: no colour fills a quarter of the frame. Screenshot proto_extras1.png (Prototype's own window,
  scratch shots folder) shows why: at y ~ 600 the frame is a sky with clouds over the fogged LOD city and
  the sea, not the flat colour of void4.png (taken lower, earlier). The keying is correct to switch itself
  off, and nothing is added to the picture. The feature is inert, not harmful (fill cost 1.9 -> 2.0 ms).
  DEAD END for the list: "key Prototype's frame against a flat void background" - there is no flat
  background at the height we run at.
  What a working version needs instead (not built): know which draw calls are the world. Ideas, in order
  of cost: (a) count draws by API and render state per frame and skip classes live while watching
  Prototype's window, to learn how sky / LOD city / sea / particles / HUD are drawn; then either skip the
  world's draws (flat background -> the keying works as built) or redirect the effects' and HUD's draws
  into a second target the way the player's elements are redirected now.
  Before investing: the human's sentence may mean Prototype's HUD and effects, or Prototype's NPCs and
  vehicles (which do not exist in the void world at all). Asked.

## SESSION 28 (2026-10-10 ~22:00-) - which of Prototype's draws are the world: the draw lab

Human (answer to the question that closed SESSION 27): "the hud and mercers effects not ant people or
vehicles". So: Prototype's HUD and Mercer's own effects go into the GTA picture; no world, no map.

- Both games were found closed at the start (Prototype's log ends `prototype_headless: detaching`).
- SOURCE READING (old logs + RTTI, no game running). Every device draw the engine issues comes from five
  return addresses: 0x106213C6 (inside the mesh batch 0x10621060), 0x10623573 (0x106234C0), and
  0x1061FCA9 / 0x1061FCFE (inside pure3d drawPrimStream 0x1061FB40); one more per run from other
  modules. drawPrimStream has four callers: 0x106F3690 (the generic submit 0x106F3630), 0x106ED8C2
  (0x106ED640), and 0x1095FEC1 / 0x1095FA65, which are vtable slots 26 and 18 of
  **`scaleformp3d::FlashRenderer` - the HUD is Scaleform**, so every HUD draw is identifiable by its caller.
  0x106F3630 has nine callers over all runs so far: 0x10B89733 = `pure3d::BillboardGroup` slot 3 (also
  BillboardCutOffGroup), 0x108BED1F = `engine::MotionTrail` slot 3, 0x1076EDFD = reached from
  `pure3d::ProtoZPass` slot 4, and 0x107ACC90 (0x107AC550, 35 callers), 0x105A0700, 0x108FD68F,
  0x108FD5A8, 0x102D1464, 0x102D840F (not named yet). Method: scratch `site_names.py` (function start
  by padding, vtable slot by RTTI walk-back); addresses only, nothing copied.
  Last run's rates, for scale: ~1,400 indexed draws, ~11 non-indexed, ~3.6 mesh batches per frame.
- BUILT (`prototype_d3d9.cpp`, linked 843264 bytes, NOT YET RUN): the **draw lab**, toggle
  `prototype_drawlab.txt`. Every device draw gets a class = engine site (1 mesh batch, 2 0x106234C0,
  3 0x106ED640, 4/5 FlashRenderer, 8.. the submit callers above, new ones numbered as met) x two render
  states (depth test, alpha blend; shadowed in the SetRenderState hook). Per class: draws, primitives,
  position in the frame's draw order and the size of the render target, logged every 5 s as `[lab] ...`.
  Words in the file leave classes out live (`s10`, `c10.3`), thin the mesh batch by distance from Mercer
  (`mesh40`, `mesh0`), or make depth clears also clear the colour (`clear202020`). New vtable hooks:
  SetRenderTarget (37) and Clear (43). Off = one atomic read per draw. README toggle row added.
  Purpose: with Mercer standing still, leave classes out one at a time and look at Prototype's own window;
  whatever turns the sky / LOD city / sea off is the world. Then the choice between "hide the world so the
  colour keying of 912b91f works" and "redirect the HUD's and the effects' draws into their own target".
- Housekeeping: `prototype_headless.log` (194 MB, appended over many runs) renamed to
  `prototype_headless.prev.log` in the Prototype folder so the new run starts a small log.
- Commit a0db00c (the draw lab). Launched by the agent with `Start-Bridge.ps1`; the human picked Story Mode and
  loaded the save. GTA PID 21260, Prototype PID 28364.
- REAL RUN, the lab's table (Mercer in the void world, per frame, 1920x1200):
    mesh batch (site 1), depth on, no blend     398 draws   93,000 prims   + 8 draws into a 2048x2048 target
    0x106234C0 (site 2), depth on, no blend   626 draws  155,000 prims   + 31 blended
    FlashRenderer slot 18 (site 5), no depth, blended   55 draws   638 prims      <- the HUD
    MotionTrail (11) 2-3 draws 600-900 prims; 0x106ED640 (3) 2-3 draws 100-300 prims; BillboardGroup (10)
    0-0.3; 0x107AC550 (8) 4 + 2 quads without depth (2 of them into 480x300: post-processing);
    ProtoZPass (9) 1 quad. Clears: the scene clear is flags 7 colour 0x115B7789 (the fog colour, the alpha
    byte wanders 0x10-0x12); a stencil-only clear once a frame; a 480x300 target cleared to 0xFF808000 (looks
    like a distortion buffer); the 2048x2048 one 4x a frame.
- REAL RUN, leaving classes out and looking at Prototype's window (scratch shots lab0..lab16):
    `mesh0` / `mesh30` (mesh-batch elements other than Mercer / further than 30 m): the SKY and its clouds go;
        Mercer stays; a slab of the far city, tree blobs and specks stay.
    `c2.1` (0x106234C0, opaque): sky, city AND Mercer's body go -> his body is drawn by 0x106234C0 too,
        called for his mesh-batch elements (the mask redirect catches it there), while the far city is
        0x106234C0 called from somewhere else. The lab could not tell the two apart (same return address).
    `s2 mesh0`: nothing left but the flat fog colour, the HUD and four pale glints on the ground.
    `mesh0 clear000000`: the background is black - the scene clear colour is what shows where nothing is
        drawn, and post-processing leaves black black.
    What stays over the empty background in those shots is exactly what was asked for: the HUD (health bar,
    radar, the targeting arcs), red motion trails on hands and feet, black tendrils around the legs in a
    glide, a dust cloud with debris on landing, pale puffs along his path.
- **DEFECT FOUND with the lab (real run, numbers): Mercer is not in the mask on every frame when he moves
  fast.** Mask batches per presented frame, 2 s windows: 1.00 standing or walking; 0.45-0.90 at 12-22 m/s.
  Cause (source reading): the player's elements are recognised by position, within a fixed 1 m (sum of
  axes) of the tracked position, and the element's position is a frame or two older. On a missed frame
  nothing is published, so GTA shows the previous frame of him. FIX BUILT: the reach grows with his speed
  (1 m + 0.15 s x speed, at most 8 m).
- BUILT (compile-checked; the DLL links only with Prototype closed), **extras for real** - design:
  1. WORLD LEFT OUT of Prototype's own frame while Mercer is being drawn in matte mode: mesh-batch elements
     further than 40 m from him (sky), 0x106234C0 draws outside a mesh batch (far city; the hook now
     marks what each batch submission holds, so the two callers are told apart: sites 2 and 17), and the
     scene clear is black. Prototype's window then shows Mercer, effects and HUD on black; GTA never showed
     that world anyway.
  2. EXACT ALPHA: every effect or HUD draw is issued a second time into the mask target with the blend
     "destination x (what this draw lets through)" - effects into the blue channel, HUD into the green one,
     both cleared to 255. An opaque draw lets nothing through, an alpha-blended one (1 - alpha), an additive
     one everything (it is skipped; the colour key finds it). No new surface, no extra readback: the mask's
     colour channels were unused (its alpha is Mercer's coverage). Effects are depth-tested against
     Mercer's own depth in the mask's depth buffer; the HUD's stencil masks and stencil clears are mirrored.
     Effect sites: 3, 10-16, 18+ (`x<n>` in the lab file takes one out); HUD: 4, 5; plus whatever else is
     in the mesh batch within 40 m of him.
  3. COMPOSE: alpha = max(1 - blue x green, what the colour needs over the background); colour un-blended
     from the background; depth 0 where the HUD drew, Mercer's nearest depth elsewhere; radar corner out.
  Guard kept: nothing is mirrored or left out unless Mercer went into the mask within the last second
  (menus and loading screens are untouched, the Present-side publish still needs a mask draw).
  CONTRACT (frame alpha) and README (two toggle rows) updated. Not yet run.
- Commit eab26d5 (extras, first cut). DEPLOYED on the human's "restart": Prototype stopped by PID 28364 (GTA
  PID 21260 left running), DLL linked, `Start-Bridge.ps1 -SkipGtaLaunch`, Prototype PID 22508, save loaded
  by the human. Bridge live.
- REAL RUN of eab26d5 - what worked, what did not (shots x1_proto / x1_gta, t1..t4 in the scratch folder):
  WORKED: the speed-following match. Mask batches per presented frame 1.00 (one 2 s window at 0.95) while
    he moved at up to 28 m/s; with the fixed 1 m it was 0.45-0.90. The defect is fixed.
  WORKED: extras reach GTA. `d3d9: matte extras: 13523-20787 px over background 0x000000 | in 5 s: 191885
    world draws and 107280 far mesh elements left out, 14982 effect/HUD draws mirrored`; the health bar is
    in the GTA picture, and Prototype's window shows the landing dust cloud and the HUD over black.
  **BROKEN: Mercer is black** (a black silhouette in GTA, nothing in Prototype's window). Cause found by
    switching the pieces separately with the lab, extras off: `mesh40 clear000000` -> Mercer fully shaded
    over black (so neither the black clear nor dropping the sky's elements hurts him); `s17` alone -> Mercer
    and the sky gone. My reading of the lab was wrong: "0x106234C0 outside a mesh batch" is not the far
    city, it is EVERY shaded mesh. Source reading then: the function is the dxContext virtual 0x10623420
    (thiscall, 3 stack args, `ret 0xC`; vtable slot at 0x10E3418C), the generic single-mesh draw; the mesh
    batch 0x10621060 is only the depth/shadow passes plus the pass the mask is taken from (which is why
    the mask comes out flat white, and why dropping an element there removes it from the shaded pass too:
    that pass tests against the depth laid down here). Mercer's shaded body, the sky and the city all go
    through 0x10623420 and it gets no element to measure a distance from.
  **BROKEN: black bars around the health bar in GTA.** The pattern is the bar's striped glow, which in
    Prototype shows only inside a shape. Reading: the glow is clipped by a Scaleform mask; 13 of the 55 HUD
    draws per frame were not replayed into the mask target because their blend records nothing - mask
    shapes drawn with a colour-preserving blend rather than with colour writes off - so their stencil
    writes were missing and the glow was recorded unclipped. Not yet proven (the dump below will say).
  COST: compose `fill` went from 1.9 to 5.4-6.1 ms a frame (every pixel is now looked at).
  For the human meanwhile: `prototype_matte_extras.txt` = 0 in the running game, so the picture is the old
  one (Mercer only) plus the better match.
- BUILT (compile-checked; needs Prototype closed to link):
  * the world test for single-mesh draws is the world matrix uploaded for them: the last rigid 4x4 written
    to c0 or c4 (the two registers Mercer's matrix has been logged in, row-major), far = more than 40 m
    (sum of axes) from Mercer. Lab: `w0` none, `w1` this (default), `w2` also after a non-rigid c0 upload.
  * a HUD draw that records nothing is still replayed with colour writes off, for its stencil writes.
  * compose takes two untouched black background pixels per test.
  * lab `dump<n>`: one frame's single-mesh draws (prims, batch kind, world register, translation, near) and
    HUD draws (write mask, blend, stencil, alpha test, scissor). Site 17 renamed "single mesh".
- Commit af08022. DEPLOYED on the human's second "restart": Prototype stopped by PID 22508, DLL linked,
  `Start-Bridge.ps1 -SkipGtaLaunch`, Prototype PID 27208, save loaded by the human.
- REAL RUN of af08022 (shots x2_proto / x2_gta, scratch):
  FIXED: Mercer is lit normally over the hidden world, in Prototype's window and in GTA. The world test by
    uploaded matrix works: the dump shows the single-mesh draws that are left out with `world c0
    t=(0.4, -0.3, 0.5) near 0` (the city's matrix sits at the origin, 600 m under him).
  STILL THERE: the black bars around the health bar.
  The HUD dump (one frame, 55 draws) settles how the HUD is drawn: mask shapes with colour writes off and
    stencil ALWAYS / REPLACE with a rising reference (1..12), contents with stencil EQUAL to that reference,
    blend SRCALPHA / INVSRCALPHA, and 13 additive draws (SRCALPHA / ONE: the red scan lines). So the mask
    shapes WERE being replayed from the first cut; my "missing stencil" reading was wrong.
  The real cause, found by dumping both ends: the mask target's green channel (`d3d9_mercer.bmp`, decoded
    by hand) is right - icon and bar opaque, the empty part of the bar about 30 %, a soft halo around - but
    the published frame (read from `Local\ProtoGtaFrame`) has alpha 255 and colour black over the whole
    halo. In compose, a covered pixel skips the dead-zone test and goes to the colour key, where a channel
    a fraction darker than the (near-black) background has no room to be explained and "needs" alpha 1.
    FIX: a channel within the dead zone no longer raises the alpha.
  COST with the two-pixel fast path: fill 4.3 ms (was 5.4-6.1; 1.9 without extras). Still to bring down.
- **Human: "the movement is bugged for some reason".** Cause (real run + source): NOT the rendering. After
  a Prototype-only restart GTA logged `camera: Prototype's camera is 706 m from Mercer - using GTA's
  camera` every 2 s (first seen right after the eab26d5 restart; none in the run where both games were
  started together). GTA's camera reader takes the camera from the published frame and holds its view of
  the frame memory; the handle is closed after mapping, so when Prototype exits the NAME goes away, the
  new Prototype creates a new section, and GTA goes on reading the old one: a frozen camera from the
  previous process (the live section, read with a script at the same moment, had the right camera 4 m from
  him). The guard then hands the view to GTA's own camera, while Prototype still steers relative to its
  own: `[align] inst_delta=128.2`, the stick is 128 degrees off. The compositor already drops a stale view
  after 2 s; the camera reader never did. FIX (`camera_controller.cpp`): when the publish counter stands
  still for 2 s the view and the held camera are dropped and the mapping is opened again; no mapping = no
  held camera. This was latent since the frame camera was introduced; every Prototype-only restart had it.
- GTA stopped by PID 21260 (Mercer idle for minutes, the human waiting on the fix), PlayGTAV gone, 20 s,
  `Start-Bridge.ps1 -SkipPrototypeLaunch` (GTA PID 23836); Prototype stopped by PID 27208 in the same pause
  to load the compose fix, `Start-Bridge.ps1 -SkipGtaLaunch`.
- Commit 334e1d3. Both games back up (GTA PID 23836, Prototype PID 21188); the human picked Story Mode and
  loaded the save.
- REAL RUN of 334e1d3:
  CAMERA: after the reconnect `camera: GTA follows Prototype's camera (scripted cam 258)` and no
    `camera is N m from Mercer` line since (0 in the run). This run started both ends fresh as far as GTA is
    concerned, so the reopen-on-stale path itself has NOT been exercised yet - it will be on the next
    Prototype-only restart. The human's verdict on the movement: pending.
  EXTRAS (published frame read from shared memory over a green card, scratch f4 / f6; GTA shot x3_gta):
    the health bar is clean, with its red glow lines and no black bars; the targeting arcs and the power
    wheel are translucent as in Prototype; a landing dust cloud is a soft grey cloud with Mercer in front
    of it; Mercer is lit as before. In GTA the bar sits top left over Los Santos and Mercer wall-runs a
    roof with it. `d3d9: matte extras: 6374 px over background 0x000000 | in 5 s: 84804 world draws and
    59940 far mesh elements left out, 24984 effect/HUD draws mirrored`.
  COST: publish 4.7-4.9 ms a frame, of which fill 3.3-3.4 (1.9 before the extras).
  LEFT: (1) the cloud ends at a faint line (alpha below 0.10 was dropped) and is cut along the radar corner's
  edges; (2) GTA's own landing debris now doubles Prototype's dust; (3) the fill cost.
- BUILT for (1), compile-checked only: a measured coverage is kept down to 0.02 (a keyed-only pixel still
  needs 0.10); in the radar corner an effect pixel is kept unless the radar itself was drawn over it, and
  takes its alpha from the effect's coverage alone.
- Baseline restored: `prototype_drawlab.txt` removed (lab off), `prototype_matte_extras.txt` absent (on).
- Human on 569ca8a: "you can remove the added landing debris from gta and continue implementing combat"; and
  "I did notice though I see some random smoke coming from the ground in prototype aswell". The movement:
  no further complaint (not an explicit OK).
- DONE (built): GTA's landing particles are gone (`EffectsController::landing` is the shake only); the
  landing's dust is Prototype's own, in the frame.
- STRAY SMOKE: not identified yet. The published frames were watched for 45 s and for 4 min (scratch
  `frame_strip.py`): no extras at all - Mercer stood still the whole time. Candidates from the lab shots:
  the pale puffs his sprint leaves along the ground (Mercer's own effect), or ambient particles of
  Prototype's world, which the particle site (0x106ED640) carries together with his. Needs a frame with
  it on screen; asked the human where and when it shows.
- COMBAT, slice 2 - attacks from Prototype's fight system instead of the buttons.
  SOURCE READING (RTTI + disassembly of the pinned build, addresses only; scratch `fn_dis.py`):
  the damage-dealing motion-tree actions are `proto::fightitems::motion::CollisionHitAction` (limb hits),
  `HitWeaponAction` (same start / update code, for a held object), `WorldDamageAction`,
  `WorldConeDamageAction`, `FlyingAttackAction`, `FlyingGroundAttackAction`, `FootstepDamageAction`,
  `DevastatorTargetHitAction` and `proto::CauseDamageAction`. Action vtables have nine base slots; 5, 6, 7
  are start(this, a, b) -> bool, end(this), update(this, a, b) -> bool (thiscall; start / update `ret 8`).
  CollisionHitAction (vtable 0x10D9D5EC; slot 5 0x100A4980, 6 0x100AA700, 7 0x100A4BE0): start
  allocates a collision sphere of radius [this+0x98] on a joint and stores its world centre at
  [this+0x8C]; update sweeps from that centre to the joint's new place and writes the new centre back
  (0x100A5684); owner handle at this+0x1C. WorldDamageAction overrides only slot 7 (0x10502860): it
  returns at once unless its first argument is 0, then builds a point from the owner's transform and the
  track at [this+0x1C] (count at +0x60, offsets / distances around +0x28..+0x54) and calls the damage
  query; which track float is the radius is not known yet.
  BUILT (GTA linked; Prototype compile-checked):
  * Prototype: the two hit actions' vtable slots 5 / 6 / 7 are replaced (only if they hold the functions
    this build has there). After every start and update the sphere is read and sent as a `MELEE_VOLUME`
    event (centre in Prototype's world, radius, swing number, light / heavy from the last attack button);
    at most one per 20 ms per swing, only spheres within 30 m of Mercer. Log `[fight] swing #n: sphere
    radius r, d m from Mercer ..., owner h (player h)` and `[fight] swing #n over: t ms, k spheres sent`.
    With the hooks in, the attack buttons no longer send `MELEE` themselves.
  * Prototype: the other seven actions are logged when they fire (`[fight] WorldDamage this=... +1C: ...`
    and, for the first three tracks of each kind, 24 floats of the track) - a survey, so the next step is
    made from what the game says. `prototype_fight.txt` = `world=<hex> cone=<hex>` makes world / cone
    damage send `AOE_DAMAGE` with the radius read at that track offset, live, once the survey shows it.
  * GTA: `CombatController::meleeVolume` - the centre goes through `placement::protoToGta` (the mapping the
    picture uses), then: a ped whose body (an upright segment around its origin, 0.4 m thick) the sphere
    touches is hurt, ragdolled and thrown away from Mercer; a vehicle whose model box the sphere touches is
    dented at the nearest point of its body (`SET_VEHICLE_DAMAGE`) and shoved. Once per swing per entity.
    Log `[combat] swing #n (light, r=..) at gta (...), d m from the ped: P ped(s), V vehicle(s)`, or once
    per swing where the sphere is when nothing was hit. `AOE_DAMAGE` now also hurts and ragdolls.
  CONTRACT (attack channel, event fields) and README (`prototype_fight.txt`) updated.
- Commit 1d2882e deployed: both games restarted (GTA PID 32460, Prototype PID 16536); the human picked
  Story Mode, loaded the save and fought.
- REAL RUN of 1d2882e (combat slice 2):
  HOOKS: `[fight] hit-sphere hooks: 6 of 6 vtable slots (swings go to GTA as MELEE_VOLUME); damage action
    survey: 7 of 7`.
  SWINGS: 133 swings in the first minutes (`[fight] swing #n: sphere radius r, d m from Mercer`, radii 0.15
    to 5 m, 2 to 36 spheres per swing over 30 to 1250 ms; several swings run at once, e.g. three 0.4 m
    spheres). GTA: 26 `[combat] swing #n ... P ped(s), V vehicle(s)` lines - 23 on a vehicle, 3 on peds -
    (by the end of the run: 669 swings, 167 such lines, 157 on a vehicle, 10 with peds) with the sphere 0.4 to 2 m from the hidden ped, at his height. The mapping holds.
  CAMERA: `camera: GTA follows Prototype's camera`, no `camera is N m from Mercer` line in the run.
  FOUND: (1) the miss line was meant once per swing and came 1542 times (swings overlap, one remembered
    number is not enough); (2) every swing was "light" - the button label says nothing useful; (3) spheres
    of volumes that are not blows were sent like blows.
  SURVEY: WorldDamage 43, FootstepDamage 28, WorldConeDamage 12, FlyingAttack 5 calls logged, with tracks.
- SOURCE READING + LIVE MEMORY (read-only, scratch `fn_dis.py`, `hit_tracks.py`, `rtti_name.py`):
  * The hit action keeps its data at this+0x9C: a `CollisionHitTrack` (vtable 0x10DADF94) or
    `HitWeaponTrack` (0x10DB7CC4). Its getters (vtable slots 9..22) read the radius at track+0xE4; the
    hit code (0x100A96D0) computes damage as track[+0xBC] + (track[+0xB8] - track[+0xBC]) * t, t a 0..1
    value it asks the owner for, plus terms at +0xD4 / +0xD8 that are 0 in 325 of 356 tracks.
  * All 356 tracks loaded in the running game, found by vtable: radius 0.15 to 30 m; damage 0 in 43 (the
    volumes that only feel: grabs), otherwise 1 to 200 for most, a few 250 to 1000, one 10000.
  * `WorldDamageAction` (0x10502860): a sweep from the owner (offset track+0x34) along a direction
    (angles track+0x28) for track+0x40 metres, handed to 0x100242D0 with the owner and two scale
    numbers (+0x50, +0x54: 0.4 to 1.3 in the tracks seen). Read as damage to the surroundings (props,
    ground); the big attacks already come as hit spheres of 3 to 5 m, so it stays a log line.
- BUILT (GTA linked; Prototype compile-checked, linked at the next restart):
  * `GameEvent.damage` (shared protocol). Prototype sends each sphere with the mean of the track's two
    damage numbers, only Mercer's own swings (owner handle), radius up to 40 m; a volume without damage
    is logged `feels only, not sent`. `attack` = `limb` / `weapon`. The buttons no longer label anything
    (they remain the `MELEE` fallback for a build the hooks do not match).
  * GTA: ped damage = 2 x Prototype's number (a GTA person has about 100), throw, lift and ragdoll time
    grow with it; a vehicle also loses 4 x the number of body and engine health (a few hard blows and it
    burns) and at 75 and up its windows go and its alarm starts; reach up to 30 m. The miss line is now
    once per swing (kept in the per-swing table).
  CONTRACT (attack channel, event fields) updated.
- STRAY SMOKE, found. A published frame with Mercer standing still showed two small pale wisps low in the
  picture (scratch s2_over_green.png). Live draw lab: gone with `s3` (the particle pass, 0x106ED640)
  and with nothing else. The particle pool read from the running game (scratch `particles2.py`; pool at
  [0x1127EDE0], records of 0xD4 bytes, quad centre at +0xC0, draw order = the word list at pool+0xD2E60,
  144 live): four rising columns around (-688..-655, 71..115, 110..150) with quads up to 17 m - the smoke
  columns of Prototype's Manhattan, 900 m from Mercer at (45, 601, 5) and 500 m below the void floor.
  The world rule so far only knew meshes.
  BUILT (compile-checked): the particle pass draws in chunks; right before a chunk is copied to the vertex
  streams it calls 0x10611F30 with the count in ESI and the first list place in EBP (0x106ED645). That
  call now passes through the DLL, which looks the chunk's records up in the pool: no record within 60 m
  of Mercer = the chunk's draw (site 3) is skipped and not mirrored. Log: `d3d9: particle chunk hook
  installed=1` and `... N far particle chunks left out` in the extras line. Known limit: a chunk that
  mixes his dust with far smoke is kept whole.
- EXTRAS IN A FIGHT (published frames watched for 40 s, scratch p1_sheet.png): attack smoke with debris
  fragments, tendril trails, landing dust - soft edges, no line where the cloud ends (the 0.02 floor
  works). The radar corner cuts a round hole into a cloud that covers it.
- Commit b3fc2c1. Human: "restart also not all of the effects are visible ex on the whip fist the whip
  line isnt showing and theres still like some steam or smoke in prototype showing in gta" (said of the
  build before this one). Both games stopped by PID (GTA 32460, Prototype 16536), DLL linked 08:16, both
  started again (GTA PID 16012, Prototype PID 13028); the human picked Story Mode and loaded the save.
- REAL RUN of b3fc2c1:
  PARTICLES: `d3d9: particle chunk hook installed=1`; `... 104859 world draws, 74115 far mesh elements
    and 612 far particle chunks left out` per 5 s. Published frames watched in bursts (scratch b1_*.png,
    80 frames) and next to Prototype's own window (m2_*, m3_*): no far wisps any more; attack debris,
    smoke and dust carry over. The human's verdict on the smoke: pending.
  COMBAT: Prototype `[fight] swing #49: sphere radius 0.75 m, ... damage 50 (track 0x1B88B500: 25 to 75)`,
    `... damage 0 (track ...: 0 to 0) - feels only, not sent`. GTA: 71 hit lines in the first minutes, e.g.
    `[combat] swing #n (limb, r=0.50, damage 162) ... 0 ped(s), 1 vehicle(s)`, damage 5 to 162; 325 miss
    lines for as many swings (once each now); no camera warning. How it feels (ped damage x2, car
    health x4): the human's call, pending.
- WHIPFIST'S WHIP not in GTA (the human, above). Not found yet. What is known: with the draw lab counting
  (no change to the picture), near non-player mesh elements are almost never there (0.0 to 0.2 kept per
  frame), four to five single-mesh draws a frame are kept (Mercer's body), nothing else near. Class names
  in the engine: `WhipFistSegment...` tracks (a chain of segments), `TendrilPatch` render events.
  TOOL (scratch `missing.py`, `wingrab.py`): Prototype's own window (PrintWindow, 75 ms) and the
  published frame taken right after each other; cells lit in the window with no alpha near them in the
  frame are marked and the worst pairs kept. With the window's real pixel size (the script made
  DPI-aware; before that it compared a cropped view) it marks only a few cells of timing difference in
  a claw fight. Running over a whipfist session next.
- Human, on b3fc2c1: "and now running at cars is pushing them".
  FOUND (log, scratch `swing_speed.py`: each attack track against Mercer's speed when it fired): track
  with radius 1.00 m and damage 100 fired 110 times at a median 10.4 m/s, 1.4 m ahead of him - the volume
  a sprint carries (Prototype knocks things out of a sprinting Mercer's way with it). b3fc2c1 sent it as a
  blow: every car he ran at was shoved, lost 400 health and its windows. Also at speed: a 0.15 m, damage 5
  volume at his feet (37 times) and a 0.5 m volume without damage (93 times).
  Its track data does not single it out (live memory, scratch `trk.py`: +0x100 is a type, 1 for it and
  for 101 other tracks, punches among them; +0x118 / +0x11C flag words differ by bits whose meaning is
  not read). What does: nobody pressed an attack button for it.
  BUILT (GTA linked; Prototype compile-checked): a volume that starts with no X / Y / B down on pad 0 in
  the 2.5 s before is sent with `attack` = `body` (log `..., no attack button: his body`); GTA applies a
  body volume to people only. Without any pad button ever seen, everything stays a blow. The whipfist
  hits 20 to 30 m out (seen: `r=0.75 dmg=75 ... 24.38 m from Mercer`), so a sphere is his up to 60 m now
  (was 30) and GTA's vehicle search widens with the radius.
- WHIPFIST'S WHIP, found. Prototype's window next to the published frame for 4 minutes (scratch m4_*):
  the whip's head shows in both, the cord in neither - so it is left out of Prototype's own frame. Live
  draw lab `on w0` (single meshes are never "world") for 16 s, window grabbed (scratch wb0_1.png): the
  cord is there, a dark chain from his arm, over the far city that comes back with it. So the cord is a
  single-mesh draw (0x10623420) that the world-matrix rule takes for the far city.
  SOURCE READING: 0x10623420(this, a, mesh, c) calls 0x106229B0(this, [mesh+0x80], [mesh+0x28]) when
  [mesh+0x80] is set: for every index in the list it takes the 4x4 at [mesh+0x80] + index * 0x40,
  transposes it (0x107CF480) and uploads three vectors to c105 + 3 * i. That is the skinning palette;
  the translation ends up in the fourth components.
  BUILT (compile-checked): the DLL notes bone uploads (three vectors at c105 + 3k); a single-mesh draw
  that the matrix rule calls far is kept when one of its bones is within 60 m of Mercer, and is mirrored
  into the effect channel so it has coverage (a dark cord over black cannot be keyed). Log: `... N meshes
  kept for their bones` in the extras line. Not known: whether the cord's bones are in world space (then
  this works) or under a matrix in another register (then it does not); the lab dump now prints, for
  every near or skinned single mesh, `bones N first t=(...) near b`, and skips the far unskinned city so
  its 90 lines reach.
- Draw lab off again (`prototype_drawlab.txt` removed): baseline.
- Commit cfc5ad2. Both games stopped by PID after 40 s of Mercer standing still (GTA 16012, Prototype
  13028), DLL linked 08:36, both started (GTA PID 23212, Prototype PID 19084); the human picked Story
  Mode and loaded the save.
- REAL RUN of cfc5ad2:
  SPRINT: of 631 volumes 551 were logged `no attack button: his body` (184 of them the 1 m / damage 100
    one); the blows left are the attacks (damage 75 to 162). The human: "cars are being vaulted now".
  WHIP: the human: "still dont see the cord on the whipfist". `0 meshes kept for their bones` in all 76
    extras lines although the whip was used (blows 16.5 m out). WHY, from two probes (scratch
    `whipprobe.py`: a mesh dump every 0.3 s for 90 s, 260 dumps, 8 whip blows inside; and the engine's
    constant cache read from the live process, scratch `vscache.py` / `vscache2.py`):
    * no three-vector upload at c105 or above ever reaches the device, and the engine's constant cache
      ([0x11276D70] + 0x334C, 16 bytes a register, dirty range at +0x4750 / +0x4754, sent in one call:
      source reading of 0x106289E0) holds nothing above c54 - not even after Mercer's own body is drawn.
      So neither his body nor the cord is skinned through 0x106229B0; the bone rule has nothing to see.
    * every dumped mesh was one of Mercer's five (world matrix at c0 or c4, near): the cord is among the
      far single meshes the dump did not print.
  So the cord is a single mesh with a world matrix that is not near him and no GPU bones - vertices
  already in world space, most likely. What tells it from a city block is not known.
- BUILT (compile-checked), to find that out in one more run instead of one per guess:
  * bones are read out of whatever upload covers c105 and up (the cache sends ranges), and count only
    for draws whose vertex format has blend indices / weights;
  * lab dump: the far single meshes of the frame, grouped by vertex-format signature (a hash of the
    declaration, the same in every run), stride, dynamic or static vertices and world register, with
    draw and primitive counts - `[lab] dump far: signature ... | N draws, a to b prims`;
  * lab tokens `keep<signature>` (up to four), `keepdyn`, `keepmax<n>`: far single meshes of that kind
    are kept and mirrored for coverage, live. Whatever rule turns out to hold becomes the default after.
  README (draw lab row) and CONTRACT updated.
- Commit ab2283f. Prototype alone restarted after 40 s of Mercer standing still (PID 19084 stopped, DLL
  linked 09:02, new PID 38832; GTA PID 23212 kept running); the human loaded the save.
- REAL RUN of ab2283f:
  CAMERA after a Prototype-only restart (the path 334e1d3 built and no run had exercised): `camera:
    Prototype's frames stopped - reopening the frame memory`, one `camera is 1196 m from Mercer - using
    GTA's camera` while the save loaded, then `camera: GTA follows Prototype's camera`. It recovers by
    itself now.
  WHIP CORD, the lab's far-mesh dump and keep rule in use (scratch `whipprobe2.py`, `keeprounds.py`,
    `whipshot.py`; Prototype's window grabbed while the human whipped):
    * the far single meshes fall into 16 vertex formats, none skinned, none with dynamic vertices;
    * kept four formats at a time: the cord (a dark chain from his arm to the whip's head) shows in the
      round with 646D3011, 055D526A, F61859F7 and 3441D748 - together with the whole city;
    * 646D3011 alone, 055D526A alone, and the two together: no cord (the human, with 055D526A live:
      "still dont see it"). So the cord is in F61859F7 (stride 36, 100 to 240 draws a frame) or
      3441D748 (stride 28) - the formats most of the city has. The format cannot tell it apart.
  So: static vertices, the city's format, and a world matrix that the c0 / c4 test does not see. What
  places the cord's segments must be a transform uploaded somewhere else or in the other layout.
  Fourth approach to the cord (bones at c105 as three-vector uploads; bones out of ranged uploads plus
  a skinned format; the vertex format; now this) - each ruled out by what the game showed, not retried.
- BUILT (compile-checked): with the lab on, every constant upload is searched for a transform that puts
  something within 60 m of Mercer - a row-major 4x4 at any register (`R<reg>`) or the three rows of a
  3x4 with the translation in the fourth components (`C<reg>`). The far-mesh dump groups by it (`| near
  transform C12`), and `keepxfC<reg>` / `keepxfR<reg>` keep the far single meshes that come with one,
  live. The lab is off again (`prototype_drawlab.txt` removed).
- REAL RUN of 610b158 (Prototype PID 11700): every far group came without a near transform except one
  (`R4`, one draw of 916 prims, in 1 of 33 dumps); `on keepxfR4` kept nothing (`0 meshes kept`), the
  human: "using whip not cord still not showing". Fifth approach ruled out the same way. Lab file removed.
- READ FROM THE ENGINE (games closed): 0x10623420(dxContext, a, mesh, c), the function site 17 draws
  from, first calls 0x10615770(this, mesh + 0x2C) - the mesh's own 4x4, row-major - which copies it
  into the context (this + 0x1A4) only when it differs, then lets the material upload what its shader
  wants. Mesh: +0x04 vertex data, +0x24 index buffer, +0x28 bone count, +0x2C matrix, +0x6C material,
  +0x70 primitive kind, +0x74 base vertex, +0x78 first index, +0x80 skin palette. The engine has
  `WhipFistPower` with segment messages (GetWhipFistSegmentCount, FreezeSegments, SegmentFixToJoint).
- BUILT, then RUN (both games started fresh, GTA PID 26452; the human picked Story Mode and loaded):
  * the call at 0x1062342E goes through a hook that notes the mesh being drawn (`d3d9: single mesh
    matrix hook installed=1` [run]); world rule 3 (now the default) judges a single mesh by that matrix;
  * lab `dumpfar<n>`: every far single mesh of one frame - matrix, format, vertex buffer, and the
    bounds of its vertices read from the buffer (managed pool, write-only: the read works);
  * lab `keepbox<reach>`: keep far single meshes whose vertices lie within reach of Mercer.
  First run (Prototype PID 35648): the baseline dumps show ~145 far meshes a frame, all with the
  identity matrix and vertices already in the world, 430 m and more from Mercer. About two minutes in,
  Mercer stopped being drawn (`0 world draws`, `mesh elements per frame: 0.1 kept`), then `stateCommit
  -> current state id=1`; the human: "im bugged out in prototype restart". Cause not found in the log;
  not seen again in the second run. Prototype alone restarted on the human's word (new PID 23800).
  Second run, scratch `whipprobe3.py` (3 dumps before, 12 after a whip blow in the log):
  * while he whips, 27 to 56 more single meshes a frame, all one mesh: 583 vertices, 916 triangles,
    format F61859F7, bounds 0.5 m, no palette - and each with its OWN MATRIX on the cord, the nearest
    1.3 m from Mercer (`matrix t=(22.3, 589.1, 143.1) near 1, uploads near 0`);
  * nothing else differs: the other "only while he whips" meshes are city pieces 600 to 5000 m away.
  So the cord was never far. No world matrix is uploaded for its segments, and the upload test judged
  them by whatever was drawn before.
  With `on w1 keepbox60` live (old test, plus keep-by-bounds, which also gives coverage): the cord is in
  the published frame (scratch `whipshot.py`, `shots/s47_keepbox_1.png`: a segmented dark chain from
  his arm to the bladed head) and the human: "whip cord is now visible". `N meshes kept` 1800 to 3500
  per 5 s.
- BUILT (compile-checked; Prototype was running, so not linked yet): the rule as the default, without
  the lab - a single mesh whose own matrix puts it within 60 m of Mercer (straight distance; the whip
  reaches 30 m) is kept and mirrored for coverage; anything else drawn by that function is world.
  Removed what the cord work had piled up and the game ruled out: the bone rule (c105), the
  vertex-format keep (`keep<signature>`, `keepdyn`, `keepmax`), the near-transform detector (`keepxf`),
  the far-group dump. Lab keeps `dumpfar`, `keepbox`, `w0`..`w3`. Log line now says `N single meshes
  of his kept`. CONTRACT (frame extras) and README (draw lab row) updated. Dead end noted above.
  Until the next Prototype restart the running build shows the cord through the lab file
  (`prototype_drawlab.txt` = `on w1 keepbox60`); remove it when the new DLL is in.
- Commit 53f3d24 (the cord rule as the default; compile-checked, to be linked and run at the next
  Prototype restart).
- REAL RUN of 53f3d24: Prototype alone restarted on the human's word ("restart"; PID 23800 stopped, lab
  file removed, DLL linked 16:53, new PID 40732; GTA PID 26452 kept running), save loaded by the human.
  `d3d9: single mesh matrix hook installed=1`; with NO lab file the cord is in Prototype's window and in
  the published frame (scratch `whipshot.py`, `shots/s48_default_0.png`, third row: the chain from his
  arm up and to the left in both); log `3124` to `6944 single meshes of his kept` per 5 s while he
  whips. The default rule holds. The human's verdict in GTA on this build: not given yet (on the lab
  rule before the restart: "whip cord is now visible").
- The human: "i sometimes see that stray vent steam or whatever it is only when swinging its a very
  minor annoyance". PLANNED, not checked: particles are kept or left out a whole chunk at a time
  (`particleChunkNear`: any record within 60 m keeps the chunk), so a chunk that mixes his attack
  particles with Manhattan's smoke shows both. The fix would be per record inside 0x106ED640's copy
  loop (count in ESI, first list place in EBP). Low priority by the human's word.
- The human on hit strength (peds x2, cars x4): "feels pretty good for now". Next: "the remaining combat
  pieces".
- COMBAT, slice 3 - what he stands on, and what Los Santos does to him.
  SOURCE READING (disassembly of the pinned build, addresses only; scratch `fn_dis.py`, `callers.py`,
  `msg_sites.py`):
  * World damage is a RAY, not an area. WorldDamageAction::update (0x10502860): start = owner
    transform * track+0x34, direction from the angles at track+0x28 or the owner's own (byte track+0x6C),
    length track+0x40, then 0x104F4AD0(start, end, x, count, 0, 0, track[+0x5C], track+0x18,
    track+0x10, owner handle, strength, force, params, 0, 0) through the thunk 0x100242D0. That function
    casts the ray through the physics world (ignoring the owner) and, where it lands, queues a 0xB0-byte
    damage record (0x104F4380). params[0] = track+0x44; the strengths are track+0x50 / +0x54 times two
    numbers of the owner. In the tracks logged in the real game: straight down, from 2 m above him for 5
    to 8 m (wide 1 to 2, strengths 0.8 to 1.3, one 4 / 4) and from his feet 1 m ahead for 4 m (0.4 / 0.5:
    the sprint). So it is what crushes the car he runs over or lands on.
  * The thunk has five callers: WorldDamage, WorldConeDamage (0x10502EE0: a random handful of rays in a
    cone), FootstepDamage (0x100C0421) and two more (0x104FB435, 0x10503B7B).
  * Health: engine::HealthBehaviour (vtable 0x10E706CC; ctor 0x10847F30; the four proto health classes
    keep its query slot): +0x0C health, +0x10 initial, +0x14 max, +0x18 min, +0x1C damage scale, +0x20
    invulnerable count, +0x24 dead. Messages to a GameObject are {descriptor, id, word sub, word 0,
    payload}; id 0x14 is health. Queries go through 0x107E0850 (behaviour slot 5), commands through
    0x107E0810 (slot 6); both first test the object's message mask at +0x40. Sub 1 = GetHealth (out
    health, out max; descriptor 0x10D9D810), sub 0 = SetHealth, 2 / 3 = max / min, 5 = scale, 7 =
    invulnerable up / down, 0xB = ApplyDamage (built by 0x1007E520: descriptor 0x10D97C18, in amount,
    out applied). The ApplyDamage handler (0x108481C0) applies amount x scale unless invulnerable,
    stops at the minimum, broadcasts DamageApplied (sub 0xC) and calls the class's own "damaged" slot.
  BUILT (GTA linked 17:13; Prototype compile-checked, it was running):
  * Prototype: the ray thunk's jump goes through a hook; each ray of Mercer's (owner handle, or starting
    within 6 m of him) is sent as `WORLD_DAMAGE` (ray, width, the two strengths), at most 30 a second
    with bursts of 12. Log `[fight] world ray: ...` every 2 s. `prototype_fight.txt` and its `AOE_DAMAGE`
    stopgap are gone.
  * GTA `CombatController::worldDamage`: the ray against each nearby vehicle's model box in the car's own
    axes; the car it enters is dented there (80 + 260 x strength, radius from the width), loses 30 /
    15 x strength of body / engine health, loses its windows from strength 0.8, and is pressed down at
    that point - at most once per 180 ms per car. Log `[combat] world damage ...`.
  * GTA `guardHealth` / `releaseHealth`: while the takeover follows, the ped is held at 3000 health,
    armour set aside; what is missing each tick is added to `ClientFrame.damage_taken` and topped up.
    Its own health, maximum and armour come back when the takeover ends or F7 turns the mode off.
    Until now GTA could kill the hidden Michael.
  * Prototype `runDamageJob` (engine thread, with the other jobs): the difference in `damage_taken` comes
    out of Mercer's health by GetHealth + ApplyDamage on his GameObject: 100 GTA points = 4% of his full
    health (`prototype_damage.txt`, `0` = off), never below 10% of it (dying reloads a checkpoint, and
    the void world does not survive that); a backlog is capped at 1000 points; a faulted call turns it
    off for the session. Log `[hurt] ...`.
  Protocol: `GameEvent.to`, `ClientFrame.damage_taken`. CONTRACT (attack row, GTA damage row, event
  fields, ClientFrame, not-covered list) and README (`prototype_damage.txt` replaces `prototype_fight.txt`)
  updated. Nothing of this has run in the games yet.
- Commit 641f6ce (combat slice 3 as built above; to be linked and run at the next restart of both games).
- REAL RUN of 641f6ce: both games restarted after 40 s of Mercer standing still (Prototype PID 40732 and
  GTA PID 26452 stopped; both sides linked, GTA 17:13, Prototype 17:15; new PIDs GTA 34960, Prototype
  28712); the human picked Story Mode and loaded the save.
  HOOKS: `[fight] hit-sphere hooks: 6 of 6 ...; damage action survey: 7 of 7; world-damage ray hook: 1`.
  WORLD DAMAGE: `[fight] world ray: from (0.06, -2.23, 0.96) of Mercer, (0.00, -5.00, 0.00) long, 1.0 m
    wide, strength 0.80 / 0.85, owner Mercer` - the owner handle matches, the rays point down; strengths
    seen 0.4 / 0.5 (39 lines), 0.5 / 0.5, 0.8 / 0.85, 1 / 1, 1.5 / 1.5 and one 5 / 5 over 16.5 m. GTA: 17
    `[combat] world damage (strength 0.40 / 0.50, 1.0 m wide) from gta (...) down to z ...: 1 dent(s) in
    the last second` lines in the first minutes, 15 of them sprint steps, one the 5 / 5 slam. How the
    dents look: the human's verdict, pending.
  HEALTH: GTA `[hurt] the ped is guarded: health 200 of 200 and armour 0 set aside, held at 3000`; it
    was given back and guarded again across a link pause while the save loaded. Then `[hurt] Los Santos
    took 39 points off the ped (39 since the takeover began)` and in Prototype `[hurt] GTA took 39 points
    off the ped: 42.1 off Mercer's health (asked 42.1 this time), he had 1890 of 2700` - GetHealth
    answers (1890 of 2700), ApplyDamage applies what was asked (scale 1), 39 points x 4% x 2700 = 42.1.
    Over the next hits his health went 1890 -> 1676 while GTA's total reached 237. No fault, no death in
    GTA. How it feels (4% per 100 points, the 10% floor): the human's verdict, pending.
- Commits 92e57ed (this run journaled) and 58e4f2b (CONTRACT: the two rows marked as run).
- The human on the run of 641f6ce: "carr dents arent working and the damage is more like just really hard
  pushes, the whip still shows and his health was going down when shot". So: the cord holds in GTA on
  the default rule, GTA -> Mercer damage is seen by the human, and cars take every blow as a shove with
  nothing to show for it.
  CAUSE (web: the RAGE MP wiki page for the native gives radius 25 to 200 for damage 50 to 200; the
  VehicleDeformation resource by Kiminaze passes ONE number, 50 rising to 300, as both damage and radius
  at points on the model's box, and repeats the call to go deeper): `SET_VEHICLE_DAMAGE`'s radius is not
  metres. This code passed 0.4 to 2.5 everywhere (hit spheres since 1d2882e, the landing, the new rays).
  BUILT (GTA linked 17:32): one `dentVehicle(v, point on the box, amount)` = damage and radius the same
  number - hit spheres 60 + 1.6 x Prototype's damage (60 to 400), rays 60 + 60 x strength (a sprint
  step 85, a slam up to 400), the landing 100 to 350; the push on a car from a hit sphere is a third of
  what it was (force x 0.5, up x 0.25) and the landing's push x 0.4. `gta_carhits.txt` = `<dent> <push>`
  scales both live (README).
- The human, same run: "there seems to sometimes be this like cartoony run off the side of something and
  take a couple of seconds to realise hes not standing on something behavior sometimes and right now Im
  noticing his feet arent on the ground".
  READ FROM OUR OWN CODE + THE RUN'S LOG: the ground Mercer walks on is one huge box whose top goes up to
  his feet when he runs or rests on top of something (`[feed] ground 538.81 -> 560.39 (up to his feet,
  running)`), and has to come down again when he leaves the roof: by "down for a jump" (in the air 300
  ms and 2 m up; 1923 times in this run) or "down past an edge" (at rest vertically, on the box, his
  cell's centre 1.2 m lower and GTA's own ground well below his feet; 224 times). The edge case needs
  his cell to be MEASURED; a cell nobody has probed yet (he outruns the probes at a sprint) never drops
  the ground. The guest is not the delay: it retunes the ground first, 48 operations per call.
  The floating feet: on the ground box the anchor follows GTA's ground (exact); on any other box his
  height is the box's top - the highest GTA surface at the 2 m cell's centre - and shifting the anchor
  cannot change that (the box moves with it). At rest on a box the ground comes "up to his feet" only
  if his feet are within 0.4 m of his own cell's top.
  `[follow]` lines of this run, at rest: 17970 within 0.15 m of GTA's ground, 1189 at 0.15 to 0.4 m
  above it, 116 at 0.4 to 1 m. `gta_worldfeed.txt` is 2 (box outlines drawn in GTA) and has been since
  SESSION 22; the README's default is absent.
  BUILT (same GTA build): (1) on an unmeasured cell for 250 ms while on the ground box, GTA's own ground
  probe decides, and a drop of 1.2 m or more under his feet lowers the ground (`down past an edge, cell
  not measured`); (2) every ground move says how long he had been over lower ground; (3) `[feed] on the
  ground box over lower ground for N ms, not dropped: ...` twice a second with what is in the way;
  (4) `[feed] at rest X m above GTA's ground, on a box: ...` once a second with what the grid has
  there. (1) is a guess at the cause; (3) and (4) are there to name it.
- Commit 744686d (the car dents and the edge fallback as built above).
- REAL RUN of 744686d (GTA alone restarted after 40 s of Mercer standing still: PID 34960 stopped, new PID
  18804; Prototype PID 28712 kept running; the human picked Story Mode):
  DENTS: the human: "it shatters the windows but the cars dont physically dent like in prototype, not sure
    its possible to make them". So the call lands (glass) and 60 to 400 as damage = radius deforms
    nothing visible in one call. `gta_carhits.txt` set to `10 1` live; verdict pending.
  EDGE, from the new lines (3 minutes): 13 x `down past an edge`, on average 305 ms and up to 672 ms
    after he was over lower ground; 6 x `[feed] on the ground box over lower ground for 406 ms, not
    dropped: settled 0 (vy -0.50), cell lower (top 556.02, ground box 557.89), GTA ground 67.91 under
    feet at 69.94 -> a drop`. Every one of them: cell measured and lower, GTA says a drop, and the only
    thing in the way is "settled" (vertical speed under 0.6 m/s for 250 ms). The unmeasured-cell guess
    of 744686d was not the cause (0 x `cell not measured`).
  The human: "it mainly happens running down sloped roads hell keep running straight for a moment then
    fall repeatedly". Same root, in movement.cpp: on the ground plane the anchor follows GTA's ground,
    but downwards only while "settled" (so a jump is not pulled down). `[follow]` lines of this run, on
    the plane: settled - 168 on the ground, 15 above it; not settled - 12 on the ground, 26 above it (7
    of them more than 1.2 m). At a sprint he is "not settled" most of the time, so downhill the road
    falls away under a level run until the gap is 1.2 m, the feed drops the ground, he falls, and it
    starts again. That is also the floating feet.
  FLOAT lines: 24 x `at rest 2.32 m above GTA's ground, on a box: feet 541.16, his cell known, top
    538.82`, all one spot - standing on something 2.3 m high, not the small float.
- BUILT (GTA linked 17:46):
  * movement: on the plane the anchor follows the ground downwards whenever his feet are on the plane
    (origin within 1.25 m of its top), whatever his vertical speed; ease 12 -> 20 per second (at a
    2.6 m/s descent the lag goes from 0.22 to 0.13 m).
  * feed: `down past an edge` no longer waits for "settled" - on the ground box, cell lower, vertical
    speed under 4 m/s, GTA's ground 1.2 m or more below his feet.
  * dents: `gta_carhits.txt` = `<dent> <push> <radius> <repeats>` - the radius as a multiple of the
    damage and repeated calls (one per tick), to find out live what makes GTA deform a body.
- Commit 22d7fda (downhill follow, edge drop, dent tuning as built above).
- The human: "my dash seems to be disabled", then, with `prototype_damage.txt` = 0 set live as a test: "I
  still cant dash or glide because of the missing dash", then "my momentum in the air also seems to just
  die off, I can sprint i can dodge just standing but i cant do the air dash". Not the ongoing damage
  path (off during the test). My first explanation - Prototype's Armor power, from a GTA screenshot - was
  WRONG: a grab of Prototype's own window (scratch `shots/s55_proto_1.png`) shows him in his hoodie with
  the whipfist, Armor not selected. `prototype_damage.txt` removed again (default 4). The session ran out
  of budget here; both games were closed at about 17:56.

## SESSION 29 (2026-10-11 ~21:25-) - the air dash that went away

- Read from the last run's `prototype_headless.log` (scratch `airspeed.py`, `airspeed2.py`; the 1 Hz
  `[backend]` samples, sideways speed while |vy| > 1.5 m/s):
  * every earlier run of the day has air samples over 26 m/s (up to 42); in the last run (Prototype
    started 17:15) they stop at log line 275613 of 308489 and never come back - the best after that is
    23.8 m/s, with jumps as high as before (climb up to 45 m/s) and sprints as fast (22 m/s on the ground).
  * that is BEFORE GTA was restarted with build 744686d (line 283879), so it is not the GTA side; and
    Prototype has no log line of its own anywhere near it.
  * the one thing that had changed in Prototype by then: the `[hurt]` series (lines 269768 to 271120) took
    him from 1890 to 793 of 2700 (29%). Five fast air samples follow the last of it, so "low health takes
    the dash away" is a GUESS, not shown; nothing found on the web for or against it.
  * LB is the button (54 one-second windows with it in the tail of the log, standing and in the air); the
    forwarded stick is held during the jumps. RB (the power wheel) once.
- Read from the pinned build (addresses only; scratch `xref.py`, `vt_of.py`, `strs.py`):
  * the name table at 0x112637A0 (17 names: Slide, Falling, Running, Jumping, Climbing, WallRun, Float,
    QuickTurn, HopJump, Parkour, Grapple, RollLeft, RollRight, AutoTarget, Glide, AirDash, LockControls) is
    the enum of a "hint" property of an animation track (timeBegin, timeEnd, hint) registered at
    0x1035B950 - not a switch for the moves themselves. Left there.
  * message structs carry their vtable as the "descriptor": engine::SetHealthMessage = 0x10DE7F0C (id
    0x14 sub 0, in: health; handler 0x10848270 stops at the maximum and goes through 0x108480D0).
    Also there, not used yet: proto::GetMaxRegenHealthMessage 0x10DE20C4, proto::RegenerationMessage
    0x10DF700C, proto::TemporaryRegenerationDamageMessage 0x10DA19CC, proto::GetCriticalMassHealthMessage
    0x10E161B4, engine::AnimationQueryLocomotionStateMessage 0x10D94690.
  * the command dispatcher 0x107E0810 hands a message to every behaviour of the object; ApplyDamage's
    handler then calls the health class's own slot 8 with OUR message, whose fields past the two floats
    are zeros. A suspect for a lasting side effect, not followed further.
- BUILT, Prototype only (linked 21:33), diagnostics so the next run answers it instead of the log's 1 Hz
  speeds:
  * `[hurt] Mercer's health: H of M (P%)` whenever it moves by 2% of the bar (GetHealth twice a second).
  * `[dash] LB #n: ...` for every press of LB: how far his origin is above the ground box, his vertical
    speed, the stick, RT, the buttons, and his sideways speed before, at its peak in the 700 ms after and
    at their end, with his health.
  * `prototype_heal.txt` = `<percent>`, written while the game runs: his health is set to that share of
    the bar, once per write (README row added). To test "does the dash come back with his health".
  Nothing crosses the bridge differently: CONTRACT unchanged.
- Both games started 21:35 with this DLL and GTA build 22d7fda (downhill follow, edge drop without
  "settled", dent radius / repeats), which had not run yet.
- Commit c85022b (the diagnostics above, as built).
- RUN in the real games (both started 21:35; Prototype's log, this run from its `single mesh matrix hook`
  line on):
  * the human: "ok it works now and cops were shooting him he isnt healing though". The log agrees on the
    dash: 6 of 60 air samples over 26 m/s, the best 36.8, with his health as low as 1197 of 2700 (44%).
    So the air dash came back with a fresh Prototype process. What took it away in the 17:15 run is NOT
    FOUND; "low health" is not supported (he dashed at 44%, and Prototype's own regeneration lifts him
    back to half within seconds).
  * the air dash is NOT on LB: this whole run has four one-second windows with LB in it (three `[dash]`
    lines, all standing on the ground, no burst). The 54 LB windows of the broken run were something else
    (the power wheel in the window grab fits). Which button it is: not read yet.
  * health: the save loads at 1890 of 2700 (70%). Under fire 1890 -> 1197; after it 1197 -> 1292 -> 1350
    and it stays at exactly half. `prototype_heal.txt` = 20 worked (540, then 595 / 651 / 705 on its way
    back up, about 110 a second). So Prototype regenerates him to half his bar by its own rule.
  * GTA build 22d7fda: `[feed] ground 574.64 -> 568.34 (down past an edge; ... over lower ground for 0 ms)`
    - the edge drop no longer waits; no "not dropped" line at all. One `at rest 0.86 m above GTA's ground,
    on a box` line (feet on a coarse cell top; open). `[combat] car hits: dents x 10.00, pushes x 1.00,
    radius = damage x 1.000, each dent 1 time(s)` read from the file. Downhill and dents: no verdict yet.
- A bridge-side regeneration past half (3% of the bar per second after 5 s without a hit) was WRITTEN and
  DROPPED before it was built: the human, "wait no we want it to behave like prototype if he was healing
  normally dont change it". Prototype's rule stays. `prototype_heal.txt` removed from the game folder
  (baseline: absent).
- Source only (compiles; not linked, Prototype was running): the press log now covers A / B / X / Y / RB
  pressed while he is off the ground as well as LB anywhere (`[dash] press #n of 0x.... ...`), so a dash
  that fails shows up with its button and his health.
- Commit 8797761 (press log for the air buttons, source only; this journal).
- The human, same run: "downhill roads seems fixed" (GTA build 22d7fda: the anchor follows the ground down
  whenever his feet are on the plane - SEEN in the real game), and on the cars, with `gta_carhits.txt` =
  `10 1`: "cars still dent but not all of them can dent on the roofs". So ten times the damage is what
  makes GTA bend a body; the roofs are the gap.
- BUILT, GTA only (linked ~21:55; not run yet):
  * dents x 10 is the default now (`gta_carhits.txt` absent = `10 1 1 4`).
  * `bodyPoint`: the dent of a world-damage ray, and of a landing on the car under him, goes where GTA's
    own ray (flag 2, vehicles) meets that car's body, not on the top of the model's box - a box is as tall
    as the cabin, so over a bonnet or a boot the point hung in the air. READ FROM SOURCE that this was so;
    whether it is why those roofs did not dent is not shown yet.
  * a dent GTA does not show is struck again: `GET_VEHICLE_DEFORMATION_AT_POS` before, and two ticks
    after; less than the depth wanted (2 cm for a tap to 12 cm for a slam - my numbers, the native's unit
    is not checked) = another pass at 1.6 times the damage, up to `<tries>` (4) more. Log `[combat] dents:
    N done in the last second, M of them struck more than once; the last, on a <model> ...: passes, depth`.
    The fourth number of `gta_carhits.txt` now means those tries (it was "repeats", never run).
  README row updated. Nothing new crosses the bridge.
- Commit eb5fe1d (roof dents as built above; downhill verdict).
- The human: "remember to ensure the project lines up with universal modder". Checked against the
  `mod-any-game` loop:
  * journal / evidence levels / contract-in-the-same-commit: kept up through this session (above).
  * `um kb check --root .claude\knowledge`: PASS, 129 notes. `um publish check . --game <Prototype>`:
    722 files, 0 failures, 36 warnings (unchanged: decompiler names, absolute paths).
  * step 10, field note `.claude/knowledge/games/gta-v/prototype-passthrough.md`: brought up to
    2026-10-11 - verification (combat both ways, ground following), gotchas 31 to 37 (the cord's single
    meshes, world damage is a ray, SET_VEHICLE_DAMAGE's scale, host damage to the guest, "settled" is the
    wrong gate, leave the guest's own rules alone, log presses before theorising), open questions. Index
    rebuilt. Local only: a PR to upstream still needs the human's OK.
  * verified baseline: tag `baseline-29` = commit c85022b, the state that ran in both games tonight (the
    human: whip cord visible, health goes down when shot, cars dent at x 10, downhill fixed, dash works).
    The roof-dent build (eb5fe1d) and the press log (8797761) are after it and have not run.
  * still owed to the loop: step 8, a showcase clip; toggles back to baseline - `gta_carhits.txt` = `10 1`
    (now equal to the default, to be removed at the next GTA restart) and `gta_worldfeed.txt` = 2 (debug
    outlines; README baseline is absent - asked the human, no answer yet).
  * memory note `keep-prototype-rules-as-they-are` written (the human's word on the regeneration).
- Commit 3d65eaa (field note, this journal). Tag baseline-29 at c85022b.
- THE AIR DASH, FOUND (seen in the real games, 21:35 run): it follows his health.
  * the human, later in the same run: "airdash is now off again somehow", "and jumping forward my momentum
    just dies for some reason". Log: every air sample over 29 m/s of the run (7, up to 36.8) lies in the
    first minutes at 1890 of 2700 (the save's 70%); after the police took him down and Prototype's own
    regeneration had put him back at 1339 to 1350 (half), an hour of play has nothing over 28.6, and
    samples like "falling at 23 m/s, 5 m/s sideways" with the stick held full forward.
  * `prototype_heal.txt` = 100 (SetHealth to 2700): within a minute air samples of 39.0, 29.9 and 26.2
    m/s; the human: "yea the dash came back".
  * `prototype_heal.txt` = 50 (SetHealth to 1350, no GTA damage involved): 43 air samples in 77 s, none
    over 20.1 m/s; the human: "and its gone now that hes low on health".
  So: at half his bar or below Prototype takes the air dash and most of his air speed away, and above it
  they are back at once. It is a rule on the health VALUE (the engine's own SetHealth switches it both
  ways), not a state left by our ApplyDamage - that suspicion from earlier today is cleared. The exact
  threshold (somewhere above 50% and at or below 70%) and the code or data that applies it are NOT read:
  `engine::HealthCondition` exists for the move tree (RTTI), `lowHealthThreshold` is a property next to
  the adrenaline-surge ones (string at 0x10DE8DE8, one user at 0x102C43A0), `regenMaxHealthPercentage`
  next to `regenRate` (0x10DB724C).
  * what this means for the mashup (OPEN, the human's call): Prototype regenerates him to half and the
    rest comes from consuming people. Los Santos can shoot him under half, and the void has nobody to
    consume, so one firefight leaves him without the dash until the save is loaded again. Last session's
    "dash disabled" was this (793, then back to half, never above it).
- Both games stopped by PID (Prototype 5416, GTA 18056) on the human's "you can restart"; Prototype DLL
  linked 21:53 (press log for the air buttons); `gta_carhits.txt` and `prototype_heal.txt` removed (both
  back to baseline: absent). Started again with GTA build eb5fe1d (roof dents).
- Commit 70e2c06 (this journal).
- RUN (both games up again ~21:57, GTA build eb5fe1d, Prototype DLL of 21:53; health back at the save's
  1890): the first eight `[combat] dents:` lines, all from blows (wanted 0.067):
  FUGITIVE z 0.31: 3 passes, depth 0.116 | MESA z 1.31 (roof): 2, 0.318 | BJXL z 0.07: 5 (damage 8000),
  0.611 | JACKAL z 0.76: 3, 0.136 | RAPIDGT z 0.76: 2, 0.142 | BJXL z 0.05: 2, 0.262 | BJXL z 0.72: 3,
  0.174 | HUNTLEY z 1.32 (roof): 3, 0.139.
  Read from that: `GET_VEHICLE_DEFORMATION_AT_POS` does answer, in something like metres; no dent reached
  its depth on the first pass (2200) and every one overshot it afterwards (2 to 9 times) - so either the
  deformation shows later than two ticks, or it comes in steps. Roof points (MESA, HUNTLEY) do deform by
  GTA's own measure. What it LOOKS like: the human's verdict is not in yet. If cars crumple too far:
  `gta_carhits.txt` = `10 1 1 0` turns the extra passes off live; the wait before judging (2 ticks) is
  in the source.
- The human on the roof build (eb5fe1d): "cars are being pushed now though", and on the low-health
  question: "well do consuming gta people heals him".
  * the push: the extra passes (damage up to 8000) knock the car - the damage call carries an impulse.
    Live at once: `gta_carhits.txt` = `10 1 1 0` (no extra passes). In the source: every damage call gives
    the car back the velocity it had (`strikeVehicle`; whether GTA applies the impulse at the call or at
    the next physics step is NOT known - if the latter, this does nothing), extra passes off by default
    (`10 1 1 0`), the depth read six ticks later instead of two and still logged, a pass 1.3 times the
    last instead of 1.6.
  * COMBAT, slice 4 - consuming (BUILT: GTA linked ~22:15; Prototype compiles, it was running; nothing of
    it has run):
    Prototype: a press of B on pad 0 is sent as `GRAB` (new event type, no fields).
    GTA `CombatController::grab`: the nearest living person on foot within 2.8 m, in front rather than
    behind, becomes a mission entity, loses its tasks and is attached to the hidden ped (0.55 m ahead,
    facing him); `consumeTick` 0.9 s later puts the blood impact there, deletes the ped and adds one to
    `ClientFrame.consumed` (new field; a count that only grows). When the takeover ends, whoever is held
    is absorbed at once.
    Prototype `runHealthJob`: each person adds 10% of his bar by SetHealth, never past the maximum
    (`prototype_consume.txt`, live; log `[consume] N consumed in Los Santos: his health a -> b of M`).
    MY NUMBERS, not Prototype's: 10% a person, the reach, the 0.9 s. What Prototype itself does on B
    with nobody there (his animation) has not been looked at; grab-and-hold, throwing and the consume
    animation are not in this slice - B takes and absorbs in one go.
    CONTRACT (new row "Consuming -> Mercer's health", ClientFrame `consumed`, `GRAB` in the event fields)
    and README (`prototype_consume.txt`, `gta_carhits.txt` default) updated in the same commit.
- Commit c63197c (consuming, dents without the shove; as built above).
- RUN, the last minutes of the eb5fe1d GTA with `gta_carhits.txt` = `10 1 1 0` (one pass per dent, the
  depth read two ticks later): 24 dent reports, every one "depth 0.000" - while the "was there before"
  of points hit again grows from blow to blow (BIFF 0.114 -> 0.241, SERRANO 0.600 -> 0.648, BJXL up to
  0.846). So one pass does bend the body, and GTA reports it LATER than two ticks. The extra passes of
  the first minutes were answering that delay, not stiff roofs: they overshot (0.61) and shoved the
  cars. The build now starting reads the depth after six ticks.
- "restart" from the human: both games stopped by PID (Prototype 33720, GTA 30136), Prototype DLL linked
  22:03 (consuming, press log), `gta_carhits.txt` removed (baseline: absent = `10 1 1 0`), both started
  with GTA build c63197c.
- RUN in the real games (both up ~22:06, GTA c63197c, Prototype DLL 22:03) - consuming works end to end,
  from the two logs:
  GTA: `[consume] grab: ped 347146 seized` / `absorbed at gta (-841.6, 69.0, 51.9): 1 consumed so far`,
  twice more, then two `grab: nobody on foot within 2.8 m in front of him`.
  Prototype: `[consume] 1 consumed in Los Santos: his health 1890 -> 2160 of 2700 (ok)`, `2160 -> 2430`,
  `2430 -> 2700`.
  The new press log's first line: `[dash] press #1 of 0x1000 ...: his origin 21.2 m above the ground box
  ..., RT 255 ...; sideways 23.6 m/s before, peak 27.7 in the 700 ms after` - A in the air with RT held.
  What it LOOKS like in GTA (the hold, the burst) and whether the dash comes back from half this way: the
  human's verdict is not in yet. CONTRACT's consuming row marked as run.
- The human on the first consume slice: "grabbing just makes the npcs disappear cant consume them, ensure
  you add all the grabbing mechanics aswell", then "consuming does not work it needs to be 1 to 1 with
  prototypes mechanics in protope he grabs the person and can run with them before consuming it also
  allows him to transform into the last consumed person with disguise". (The log does show three
  absorbed and his health at 2700 - what was wrong is the design: B took and absorbed in one go.)
- BUILT (GTA linked ~22:35; Prototype compiles, it was running; NOT RUN): the grip, host side.
  * Prototype sends B / Y / X presses as `GRAB` with `attack` = `grab` / `consume` / `strike`.
  * GTA `CombatController`: `seize` - a person on foot within 2.8 m (in front rather than behind), else
    the nearest car (not over 9 x 3.6 m) or loose object (0.3 to 4 m, has physics) whose box is within
    1.8 m; attached to the hidden ped (a person 0.55 m ahead, 0.28 right, 0.30 up, facing him; a car with
    its underside 1.05 m above his hips; an object at his chest) so it is carried wherever he runs.
    `grab` again = `throwHeld` (28 / 30 / 34 m/s the way he faces plus 7 / 9 / 6 up, given again for three
    ticks; a thrown person is dead 0.6 s later). `strike` = knocked down dead. `consume` = absorbed 1.2 s
    later, `ClientFrame.consumed` + 1. No takeover = let go. What he holds is skipped by his own swings,
    shoves, landings and world-damage rays, and the world feed leaves out a vehicle attached to the ped
    (it would have walled him in on Prototype's side).
  * MY NUMBERS AND MY BUTTONS: reach, offsets, speeds, the 1.2 s; and "B throws, Y consumes, X strikes
    while holding" is from memory of the game, not read from it.
  CONTRACT row rewritten ("Grabbing and consuming", GTA owns the grip), event fields, protocol comment.
- WHAT THIS IS NOT, and the route to 1 to 1 (READ FROM THE PINNED BUILD, nothing built):
  on Prototype's side Mercer still has nothing in his hands, so his own grab / carry / consume
  animations, the health he gets natively and the disguise do not take part. For those Prototype needs a
  real victim next to him. The engine's script API has the pieces (strings and registration sites):
  `ai_Spawn` (handler thunk 0x1004823E -> 0x10368F40, a script-state function wanting 4 arguments:
  a name, a template (string or hash), a position and an orientation vector), `ai_SpawnAtLocator`
  (0x10009944), `ai_SetGrabTarget` / `ai_GetGrabTarget`, `go_IsGrabbed`, `go_GetGrabbedObject`,
  `go_GrabbedDetach`, `go_AttachObjectToGrabSlot`, `go_Consume`, `go_PutDescriptionInDisguiseSlot` /
  `...AndTransform`, `go_MatchConsumeTransformationDescription`, `go_SetGrabbingAllowed`. Plan: a
  Prototype person spawned beside Mercer as the stand-in for the GTA person in reach, Prototype's own
  grab / carry / throw / consume / disguise run on it, and the bridge only mirrors (GTA's person follows
  the stand-in, is thrown or deleted with it). OPEN before any of it: template names are stripped in
  the content tables (SESSION 12: hashes only, three name searches failed) - a pedestrian template's
  hash has to be found another way; whether pedestrian assets are loaded at all in the void; how to
  call a script-state handler from the hook (or its inner functions); and the disguise would show
  Prototype's person, not Los Santos' - showing the GTA person would be a separate piece on GTA's side.
- Commit 84889e0 (the grip, host side, as built above).
- "restart" from the human (and Mercer had stood still for 35 s): both games stopped by PID (Prototype
  11188, GTA 33728), Prototype DLL linked 22:16 (B / Y / X as GRAB), both started with GTA build 84889e0.
- The human: "also implement the targeting prototype has for the combat aswell". Same root as the grab:
  Prototype's lock-on (hold LT; the camera, his lunges and his throws go to the target) needs something
  of Prototype's to lock onto, and his world is empty. So grab / carry / consume animations, native
  consume health, disguise AND targeting all hang on one piece that does not exist yet: STAND-INS -
  Prototype objects next to Mercer for the Los Santos people and cars around him. That is the next
  feature to build, before more host-side imitation (the human wants "1 to 1 with prototypes
  mechanics"; the host-side grip is the mirror half it will need anyway).
  READ FROM THE PINNED BUILD for it (nothing built):
  * `ai_Spawn` = 0x10368F40(script state): exactly 4 arguments or it logs an error (format string at
    0x10DF716C) and returns an empty handle. Argument 1 a string, hashed by 0x1002355B (the 64-bit name
    hash known since SESSION 12); argument 2 a string (hashed the same way) or a ready hash object;
    arguments 3 and 4 vectors (position; second vector, defaults from 0x11283234.. and (0, 0, 1.0)).
    Then ONE inner call, thunk 0x1003F157(out, &hashA, &hashB, &vecA, &vecB) -> a handle, which the
    handler pushes back to the script. That inner function is the thing to call from a sim job; which
    hash is the template and which the instance name, and the order of the two vectors, are NOT worked
    out yet (argument order on the stack: [esp+0x1C], [esp+0x28], [esp+0x1C]', [esp+0x34], [esp+0x24]).
  * what is still missing: a pedestrian template's hash (names are stripped from the content tables;
    candidates could be tested by hashing guessed names against the live table, or by reading what each
    GameObject template is made of), whether such templates are loaded in the void at all, how to keep
    a stand-in's AI quiet, and the mirroring both ways (GTA entity <-> stand-in).
- RUN (both up ~22:20, GTA 84889e0, Prototype DLL 22:16): the grip takes and throws - GTA's log has
  `[grab] took ped 319529 (person)` / `[grab] threw ped 319529 at 28 m/s` four times over and a fifth
  person taken. No `consuming` line, no car or object yet. How it looks: no verdict yet.
- RUN, same session: cars too - `[grab] took vehicle 717884 (INFERNUS)` / `threw vehicle 717884 at 30
  m/s`, and NINEF2, FELON, MULE, CAVCADE; six people taken and thrown, one "nothing in reach". Y was
  down in only two one-second windows of the run and no `consuming` line followed: the consume press
  while holding has NOT been exercised (or did not arrive - not told apart yet).
- The human on the grip: "hes not really holding anything the peds and cars just disappear and the cars
  just get flung out hitting the grab button again". Cause (my reading, consistent with what he saw; not
  proven by a test): what he held was ATTACHED to the player ped, the player ped is hidden
  (SET_ENTITY_VISIBLE off, locally invisible), and GTA hides what is attached to a hidden entity.
- BUILT, GTA only (linked ~22:40, not run): nothing is attached any more. What he holds is frozen, has
  its collision off and is put at the ped's offset (a person 0.28 right / 0.55 ahead / 0.30 up turned to
  face him, a car with its underside 1.05 m above his hips) every tick; a throw or letting go unfreezes
  it and turns collision back on. The world feed is told which vehicle to leave out
  (`WorldFeed::ignoreVehicle`, what he holds or threw within the last 1.5 s) instead of asking GTA what
  is attached. CONTRACT's wording follows. Only the GTA side changed: a GTA-only restart loads it.
- Commit 2a65c63 (the visible grip, as built above).
- "restart" from the human: GTA only, stopped by PID (18356); Prototype (9792) stays up. GTA started
  again with build 2a65c63 (the visible grip).
- RUN (GTA 2a65c63 up ~22:45, Prototype of 22:16 still running): the whole sequence in the two logs -
  `[grab] took vehicle 770 (PREMIER)` / `threw vehicle 770 at 30 m/s`, ALPHA the same;
  `[grab] took ped 138760 (person)` / `consuming ped 138760` / `absorbed at gta (-845.9, 63.6, 51.9): 1
  consumed so far`, twice more, one person thrown in between; Prototype: `[consume] 1 consumed in Los
  Santos: his health 2362 -> 2632 of 2700 (ok)`, `2632 -> 2700`, `2700 -> 2700`. So Y while holding
  arrives and consumes. Whether what he holds is VISIBLE now, and how it sits: the human's verdict is not
  in. CONTRACT's row marked as run with that caveat.
- The human, again: "to be clear though we need it workin just like how it does in prototype 1 to 1".
  So the host-side grip stays a stepping stone and the stand-ins are the work. Memory note
  `keep-prototype-rules-as-they-are` widened to say so.
- STAND-INS, recon 1 (READ FROM THE PINNED BUILD and SEEN IN THE LIVE GAME by read-only memory reads;
  nothing built; scratch `content_probe.py <pid> [dump n | kinds [word] | class <name> [n] | find <addr>]`):
  * the inner spawn of `ai_Spawn`: 0x103C2F80(out, a1, a2, a3, a4) = content manager [0x11283818]
    vtable slot 5 with a `LoadInventory::DynamicCaster<content::MetaObjectTemplate>` (vtable 0x10D95DB8)
    and the hash a2 -> the template; then thunk 0x10020310(out, a1, template, a3, a4) makes the object.
    So what is spawned by name is a `content::MetaObjectTemplate`.
  * IN THE VOID the content manager is full: 43 inventories; 839 engine::GameObject, 336
    content::MetaObjectTemplate, 37 engine::GameObjectTemplateBuilder, 12 proto::PedestrianSpawner, 12
    proto::NPCType, 26 proto::NPCDrawable, 46 proto::NPCAnimation, 28 proto::TransformationDescription
    (the disguise forms), 161 proto::CloudSpawner, 9 proto::AutoTargetPriorityList, 21
    proto::TargetSelectionWeights. So pedestrians' content is loaded with nobody on the streets - the
    question "can they exist in the void at all" is answered as far as content goes.
  * a PedestrianSpawner template: +0x08 -> a MetaObjectTemplate (0x209F0720 for 11 of the 12, 0x209F1830
    for one), +0x18 -> its NPCType. An NPCType: +0x08 / +0x0C NPCDrawable, +0x10 ShaderPalette, +0x14
    DrawableArchetype, +0x20 -> MetaObjectTemplate 0x209F0C50, +0x24 -> NPCInstancePool 0x209F08E0.
    Keys (the 64-bit name hashes spawn-by-name takes; names themselves are stripped):
    the twelve PedestrianSpawners E3AA1FC06F614607 C2A83C5BF56AD916 C6BFECB4BA88B22D A45D048439A9333E
    A9FDB6B7306D2544 D4BFDA961ABD205B B2F947E6A910B606 AE7BF6909F03F780 A6C0ECD58C934088 C46978859B621788
    CD1F8D9C067D9699 DAB027BC777D14C7 (each is also the key of its own inventory);
    the MetaObjectTemplate every NPCType points to: 64A1F50C0C0A1743 (inventory 092A9E59DA1BB714);
    the NPCInstancePool: 0ACB3090519B9718. (Heap addresses are this run's.)
  * the "GameObject" entries in the tables are live objects with attribute lists, not the spawnable
    templates (keys like 000000003C000000); one of them, F512EDBEC520667E, carries Puppet, Pose, Faction,
    Drawable and PhysicsObjectHandle attributes - a character, probably Mercer.
  NEXT (a lab toggle in the Prototype DLL, Prototype closed to build): call the inner spawn on the
  engine thread with template 64A1F50C0C0A1743 at Mercer's position plus 2 m and see what appears -
  whether it gets a body without its PedestrianSpawner / NPCType, whether it stands on our ground box,
  whether B grabs it; if it needs its type, go through a PedestrianSpawner instead (its spawn method
  is not read yet). Then: who he holds (`go_GetGrabbedObject`), `go_Consume`, the disguise slot, and the
  lock-on's target lists.
- STAND-INS, step 1 written (Prototype source; compiles, not linked - Prototype was running; NOT RUN):
  `prototype_standin.txt`, a one-shot lab toggle. A sim job asks the content manager for the
  MetaObjectTemplate of the key in the file (default 64A1F50C0C0A1743, the one the NPCTypes point to),
  and if it is there calls the object maker 0x10020310 with a name of our own, Mercer's position + 2 m
  on x and direction (0, 0, 1). Both calls are guarded; the log line `[standin] template ...: made /
  no such template / FAULTED; template object, handle -> object` says what came of it. README row
  added. Reading of ai_Spawn's argument order behind it: script argument 1 = the new object's name,
  argument 2 = the template, 3 = position, 4 = direction (default (0, 0, 1)).
  It can crash Prototype; it is a lab step for the next Prototype restart, with the human's word.
- Commit 398f951 (the stand-in lab toggle, source only).
- "restart" from the human for the stand-in experiment: both games stopped by PID (Prototype 9792, GTA
  6312), Prototype DLL linked 22:34 (the lab toggle), both started with GTA 2a65c63.
- STAND-INS, step 1 RUN in the real game (Prototype PID 36892 in the void, 22:38): `prototype_standin.txt`
  = 64A1F50C0C0A1743 ->
  `[standin] template 64A1F50C0C0A1743 at (26.6, 598.2, -1.3): made; template object 0x209AFC50, handle
  0x00000C8A -> object 0x0F1E9570`. Prototype kept running.
  Read from the live process afterwards (scratch `peek.py`, `peekf.py`): the object is an
  engine::GameObject (vtable 0x10E686C0) with 72 attributes, its handle 0xC8A at +0x58, and the words
  BEFAD6BB 006D506B of one of the twelve NPCTypes in it - so it was given a pedestrian's type. Its matrix
  attribute (+0x1C -> 0x0F1E9700, translation at +0x34) read (25.9, 599.52, -1.08) a minute later: it had
  come up from 598.2 to 599.52, the height of Mercer's own origin on the ground box - it STANDS on our
  ground, and it had moved 0.7 m. A window grab of Prototype at that moment (scratch
  `shots/s68_standin_1.png`) shows only sky and the far city - Mercer was 150 m away by then, so NOT
  SEEN with eyes yet. Not known: whether it is drawn, what its AI does, whether B takes it.
- The human, right after the stand-in was made: "prototype glitched out". Prototype's log from the
  `[standin]` line on has three rounds of `bridge_server: host silent for 1016 ms - released Mercer's
  controls` / `hook: host camera no longer follows` / `[boot] stateRequest id=1 ... stateCommit id=1`,
  and nothing else out of the ordinary; Mercer moves normally between them and after, and both windows
  look normal in grabs taken later. Three rounds = the three times I ran `um win shot` on a game window
  in those minutes (once on Prototype, then GTA and Prototype). MY READING, not proven: `um win shot`
  on Prototype's window takes the focus from GTA, GTA stops ticking for a second, the link watchdog
  lets go of Mercer and Prototype goes through its pause state. So the glitch was the screenshot, not
  the stand-in. DO NOT use `um win shot --exe prototypef.exe` while the human plays; the scratch
  `wingrab.py` (PrintWindow, no focus change) is the tool for Prototype's window.
- STAND-INS, step 2 RUN (the human said "ready"; a second one made, handle 0xC9B -> object 0x0F1EDF50
  at (99.1, 600.4, -256.3), Mercer at (100.7, 600.5, -255.7)): scratch `standin_watch.py` read its matrix
  twice a second for 75 s. It came to rest at (98.7, 599.7, -255.0) and DID NOT MOVE again - no walking
  off, no falling, no vanishing. Mercer was 14 m away 5 s after it was made and 52 m away from then on,
  where B was pressed in 84 one-second windows: the grab was never tried within reach, because the
  human cannot see where the stand-in is (it is not in GTA's picture) and it was made 2 m along
  Prototype's x, not in front of him. So "does B take it" is still OPEN.
- Source (compiles, not linked - Prototype running): the stand-in is made 1.3 m in FRONT of him, from
  his heading (forward = (sin h, 0, -cos h), checked against a logged walk: heading 39.1, velocity
  (0.55, 0, -0.67)).
- "restart" from the human: Prototype only, stopped by PID (36892); GTA (41924) stays up. Prototype DLL
  linked 22:42 (stand-in made in front of him), Prototype started again.

## SESSION 30 (2026-10-12 ~06:45-) - Prototype's own grab, carry, consume, lock-on and blows on a stand-in

Both games were closed when the session began (the human had left Prototype through its pause menu at
22:44; the in-front stand-in test of SESSION 29 was never run). The human: "resume from where we left
off then categorize the all features from prototype into different groups, movement, combat, etc ensure
all mechanics are smoothly bridged 1 to 1 in gta check the work done all ready then focus on each
category one by one until each is implemented".

- Static reading, games closed (scratch `inventory.py`, `api_index.py`, `msg_catalog.py`; output outside
  the repo): 4172 plain RTTI class names; the script API's 884 name -> handler pairs (found as
  `push handler; push name; call register`); and the engine's 964 message structs with the id / sub the
  engine's own code stamps on 786 of them. READ FROM THE PINNED BUILD: id 0x1F = the grabber's side
  (GetGrabbedObject sub 0, SetGrabbedObject 1, ReleaseGrabbedObject 2, GetGrabSlots 3,
  GetSlotNameForGrabbedObject 5, SetGrabTarget 8, GetGrabTarget 9, IsGrabbing 0xA, GrabStateChanged
  0xE); 0x3C = the grabbable's side (GetGrabbableClass 1, SetAllowGrabbing 2, GetAllowGrabbing 3,
  AttemptGrab, QueryConsumeAnimationFinished 9); 0x20 = targeting (GetTarget 0, SetTarget 2,
  GetAutoTarget 3, SetAutoTarget 4, OverrideAutoTargetPriorityList 0xA, SetFixedTarget 0xB,
  SetTemporaryTarget 0x13); 0x3B = the targetable's side; 0x1E = transformation / disguise
  (GetTransformationSlot 2, SetDesiredTransformation 3, StartTransformation 4, CompleteTransformation 5,
  GetConsumeTransformationDescription 0xB, TransformationAllowed 0xF); 0x2A = the disguise / alert
  variables. go_IsGrabbed is engine::AttachmentGetAttachmentStateMessage (0x10D9CF34, id 0xF sub 6, a
  query, out: pointer to the parent's handle); go_DestroyObject ends in the object manager
  ([0x1126B8A8], thunk 0x1002B08A, thiscall(manager, handle)); go_Teleport takes any handle.
- Source, built and linked 06:57 (Prototype closed): (1) the stand-ins are kept in a list and watched
  four times a second with those messages - one `[standin]` line whenever one moves 0.5 m, changes
  what it is attached to or its health, and whenever Mercer's grab target / target / auto target
  change; `prototype_standin.txt` also takes `front` (the newest one put in front of him with
  go_Teleport) and `remove` (all destroyed). (2) LAB PAD: `prototype_labpad.txt` is a script for pad 0
  (`<start ms> <length ms> <buttons> [<stick x> <stick y>]` per line); while it runs the real pad is
  ignored and the pad counts as driven, so Prototype reads it unfocused, with or without GTA. That
  makes Prototype's side of a mechanic testable with nobody at the controller.
- RUN, Prototype alone (PID 19084, started 06:57 with `Start-Bridge.ps1 -SkipGtaLaunch
  -NoStoryModeWait`; no GTA, nobody at the pad): it reached gameplay BY ITSELF - `Level=empty_e3` in
  args.txt, void pushed, floor plane at 600, `[hurt] Mercer's health: 1890 of 2700`, Mercer at
  (0.0, 601.2, -0.1). So a Prototype-only test needs no human.
  - Stand-in #1 made 1.3 m in front: `grabbable class 00539AF300000000 (a behaviour answered)`,
    `attached to nothing; health 1`.
  - Script `0 150 B`: `Mercer: ... auto target stand-in #1`, then `#1 at (-0.2, 601.3, -1.5), 0.9 m
    from Mercer ...; attached to Mercer`, rising to y 601.9. A window grab (scratch
    `shots/s71_held.png`) shows Mercer in the hold pose, arm up. PROTOTYPE'S OWN GRAB TOOK IT.
  - Script `0 2000 - 0 1` (stick forward): Mercer walked from z -1.0 to -10.9 and the stand-in stayed
    0.8 to 1.1 m from him, attached, all the way. CARRIED.
  - Script `0 150 Y`: `#1 ... 0.3 m from Mercer; attached to Mercer; health 1` -> `health 0`, then
    `[hurt] Mercer's health: 2475 of 2700 (92%)` - 585 points from Prototype's own rule, no bridge
    arithmetic. Frames (scratch `shots/s71_consume_0.png`): the consume animation, blood, the biomass
    over his body, the health bar filling. PROTOTYPE'S OWN CONSUME RAN.
  - The stand-in is NOT in the picture Prototype publishes (matte mode): only Mercer, his effects and
    the HUD. Whether it is drawn at all (with the world shown) was not looked at.
  - D-pad after the consume, one press each: LEFT showed the disguise wedge with Mercer's own head and
    he stayed Mercer; RIGHT = thermal vision (the whole frame turns dark blue, Mercer orange - NOT
    black, so the matte's "over black" rule breaks while it is on); UP = claws; DOWN = armour. All
    three were pressed again afterwards and a grab shows him back to normal (`shots/s71_restore.png`).
    So the consumed stand-in left NO DISGUISE - my reading: it was made from the bare template, never
    given a pedestrian type by a spawner, so it has no description to transform into. OPEN.
  - Stand-in #2, script `0 2000 LT`: `Mercer: ... target stand-in #2` while held, `target nothing`
    after; the grab (`shots/s71_lock_attack.png`) shows Prototype's green lock-on brackets. LOCK-ON
    TAKES A STAND-IN, and its reticle is HUD, so it rides to GTA with the extras.
  - Script of three X presses: `auto target stand-in #2`, `[fight] swing #1 ... damage 38`, and the
    stand-in went `health 0` on the first blow and was knocked from z -11.9 to -15.2. HIS BLOWS LAND ON
    STAND-INS with Prototype's own hit reaction.
- What this decides (my reading): the 1:1 route for grab / carry / consume / targeting / melee on
  people is a MIRROR - a Prototype stand-in for each person of Los Santos near Mercer, moved to where
  GTA has them, with what Prototype does to it (held, thrown, hit, dead, consumed) carried back to the
  GTA person. The GTA-side grip of SESSION 29 is then removed, not kept beside it.
- Commit edf4a33: the lab build and the run above.
- `docs/FEATURES.md` written: Prototype's mechanics in eleven categories (movement, blows and powers,
  targeting, grab / carry / throw / consume, disguise, health, senses, vehicles and weapons, the
  world's reaction, progression, picture and sound), each line with the engine's own system, its
  status (done / Prototype alone / imitation / open) and how that is known, and the order of work.
- RUN, Prototype alone, second and third lab builds (PIDs 4908, 5616; lab commands `msg`, `msgm`,
  `follow`, `frontoff` added to `prototype_standin.txt`):
  - `front` (go_Teleport on a stand-in) had moved NOTHING in the first build. Read from the pinned
    build: the script handlers convert their handle with 0x107EF210, which takes the INDEX FROM THE
    HIGH WORD - the other way round from the handle the object itself carries (+0x58) and from what
    resolveHandle reads. With the words swapped: `#1 put 1.3 m in front of Mercer (ok)` and
    `#1 at (-2.3, 601.0, 7.1), 1.3 m from Mercer (-2.9, 601.0, 6.0)` - it MOVES and stays. (go_Teleport
    is GameObject::SetTransform, 0x107E0890: the matrix attribute at +0x1C is overwritten and
    engine::TransformAttributeUpdatedMessage, id 0x1A sub 0, goes to its behaviours.) Switching its
    physics off around the move (engine::PhysicsSetEnabledMessage, id 3 sub 0x11) is not needed.
  - A stand-in put somewhere by teleport is still taken by B (`attached to Mercer` right after
    `front`).
  - B held 1.3 s with the stick forward while holding it: released 0.2 m from him, `health 0`, on the
    ground (its origin sinks from 601.0 to 600.2: the origin is at the hips). No long throw seen.
  - engine::PhysicsGetLinearVelocityMessage (id 3 sub 6, a query) on a stand-in answers with a vector
    in payload words 1 to 3: (-0.39, -1.68, -0.57) while it fell.
  - `follow` did not move it: the watch stores "attached to nothing" as the invalid handle the engine
    hands back (index 0xFFFF), not as 0xFFFFFFFF, and the follow waits for the latter. MY BUG, fixed in
    the mirror code that replaces it.
  - One stand-in costs ONE object in the physics context (166 -> 171 for five more); six made on the
    same spot pushed each other 0.5 to 1 m apart and then stood still for 20 s. `remove` destroyed all
    eight (`removed (ok)`), no fault.
  - The disguise: proto::GetConsumeTransformationDescriptionMessage (id 0x1E sub 0xB) on Mercer answers
    with the same object before and after a consume, 0x21DF68E0 = the TransformationDescription with
    the key D81B160BA2BE177D, whose own name field is 64A1F50C0C0A1743 (the bare pedestrian template)
    and whose next two words are 0, where 18 of the 28 loaded descriptions hold a pointer. MY READING:
    that is "a pedestrian, no look" - why D-pad left changes nothing. A real disguise needs one of the
    descriptions with a look in his slot (go_PutDescriptionInDisguiseSlotAndTransform, 0x1028BE80,
    looks one up by name with the caster 0x10D97800).
  - Mercer's health was 1890 again at each start: the lab's consumes are NOT written to the save.
  - Prototype closed by PID (5616) at the end.
- Commit 7cf619f: docs/FEATURES.md and the second lab round.
- THE PEOPLE MIRROR, built (source on both sides, both components build):
  - Wire (`shared/protocol.hpp`, docs/CONTRACT.md in the same commit): `ClientFrame.people` = who is on
    foot near Mercer, rows `[id, x, y, z, fx, fz, flags]` in Prototype's world (cm; facing * 1000);
    `ServerFrame.people` = one row per stand-in, `[id, state, x, y, z, fx, fz, vx, vy, vz, health]`,
    state 0 free / 1 held / 2 flung / 3 consumed, 0x100 = dead. `ClientFrame.consumed` is GONE, with the
    +10% arithmetic and `prototype_consume.txt`: Prototype's own consume gives the health.
  - Prototype (`prototype_hook.cpp`, "The people mirror"): a stand-in per listed person, made from the
    pedestrian template; free ones are put where the host has them every tick (go_Teleport, never
    lower than 1 m above our ground); attached to Mercer = held; out of his grip or hurt = flung until
    it rests (0.9 to 5 s); health 0 while still attached for 350 ms = consumed (kept 9 s for the
    animation); removed 1 s after the host stops listing it. `prototype_peopletest.txt` = N made-up
    people with no host.
  - GTA (`people_mirror.cpp`, new): lists the nearest 12 people on foot within 25 m; held = the ped
    is frozen, without collision and put where the stand-in is every tick; flung = ragdoll whose
    velocity is set every tick to the stand-in's plus a pull towards it; consumed = deleted; dead =
    killed. `combat.cpp`: the GTA-side grip for PEOPLE is removed (cars and loose objects keep it, as
    an imitation, and only when no mirrored person is within 3 m), and the hit tests (swing spheres,
    sprint shove, landing, button fallback) leave mirrored people alone.
- RUN, Prototype alone (PIDs 2360, 7816, 22628; nobody at the pad):
  - Self-test `3`: three stand-ins made; `the physics context holds 15 ... 17 objects`. Script
    `0 150 B / 3000 150 B`: `person 1000: free -> held`, `held -> flung ... going (-2.2, 0.7, -12.9)`,
    `dead (flung)`, `flung -> free (dead)`, `stand-in removed (dead, no longer listed)`; the next one in
    its place, `B` then `Y`: `free -> held`, `dead (held)`, `held -> consumed (dead)`,
    `[hurt] Mercer's health: 2475 of 2700 (92%)`, `stand-in removed (consumed)`; the next one, two X:
    `dead (free)`, `free -> flung (dead) ... going (-1.3, 0.0, -4.6)`, at rest 1.5 m on.
  - First try of the flung phase handed a thrown stand-in back after 0.4 s, in mid-throw (the engine's
    own velocity message, id 3 sub 6, says 0 while the person is still being thrown): it was put back
    on the host's spot and died THERE. Fixed: velocity from the stand-in's own motion, flung lasts at
    least 0.9 s and until it has been slower than 0.5 m/s for 0.45 s.
  - THE WIRE, with a script in GTA's place (scratch `host_sim.py`: a WebSocket client that sends
    ClientFrames listing two people and prints the rows that come back): `person 1 is free`, 6.1 s
    `held`, 9.2 s `flung ... going (-1.5, 0.7, -13.1)`, 9.8 s `flung (dead) ... health 0/1000`, 11.3 s
    `free (dead)`, 2744 rows read back; when the script stopped: `host silent for 1015 ms`,
    `the mirror is off: 1 stand-ins removed`. So both directions of the JSON work against the real DLL.
  - With Prototype's world shown (`prototype_matte_extras.txt` = 0 for one look, removed again): Mercer
    in the hold pose and NOTHING in his hand (scratch `shots/s72_world.png`). A stand-in from the bare
    template is not drawn at all - nothing of it can leak into GTA's picture, and it is why it carries
    no disguise.
  - A throw with no target leaves the body 0.5 m from where it left his hand. Whether that is all
    Prototype does with an untargeted throw, or the ragdoll is missing something in the void: NOT
    KNOWN (nothing to look at - it is not drawn).
- NOT RUN: GTA's half (it needs the human at GTA's landing page). The first GTA session has to show:
  people near him get `[people] ... the guest has stand-ins for N`; B takes one (the GTA person in
  his raised hand); B throws, Y consumes, a punch kills; lock-on brackets sit on GTA people.
- Toggles at the end: the lab files `prototype_standin.txt`, `prototype_labpad.txt`,
  `prototype_peopletest.txt` and `prototype_matte_extras.txt` removed from the Prototype folder;
  `gta_worldfeed.txt` (was `2`, red debug outlines, left on since SESSION 29) removed = baseline.
  Prototype closed by PID (22628). GTA was never started this session.
- COMMIT ac80be7: the people mirror (both halves, CONTRACT, FEATURES) - what the entries above describe:
  Prototype's half and the wire run (Prototype alone), GTA's half source only.

### SESSION 30, later (2026-10-12 ~14:00-): the disguise

- READ FROM SOURCE (pinned build), how a consume becomes a disguise:
  - The consume is 0x100ABEC0(consumer, victim, ..). It asks the VICTIM for its
    proto::GetTransformationDescriptionMessage (0x10D9D87C, id 0x1E sub 0: out the description and the
    health the consume gives), copies that description, and where it lacks them fills in: the NAME
    (+0x18) from the victim's model (message 0x10D946D8, id 7 sub 2 -> a handle -> a resource's 64-bit
    name), the LOOK (+0x10, a counted pointer to an engine::StreamPackage) from the victim's pedestrian
    type (the object attribute 0x11256298 -> the type's 64-bit name at +0x28, hashed on with
    "_Disguise" by 0x1063A460, looked up in the content manager with the StreamPackage caster
    0x10D97DB8). Then proto::SetConsumeTransformationDescriptionMessage (0x10D9D888, id 0x1E sub 7) to
    the consumer.
  - proto::TransformationBehaviour (vtable 0x10D9809C, message handler 0x10086EE0): slots of 0x28
    bytes at +0x10..+0x14 (name hash +0, current description +8, wanted +0xC, flag bytes +0x18..+0x1C;
    +0x19 = takes the consume description, +0x1A = enabled), his own description +0x30 ("Alex"), the
    consume description +0x34. Sub 3 (SetDesiredTransformation: slot name +0x10, state name +0x18,
    flag +0x20) ends in 0x10082460, which refuses a description whose name is empty and is the place
    that asks for the look's package to be loaded (0x107FB450). Sub 0xD = GetTransformationFaction.
  - Script calls: go_PutDescriptionInDisguiseSlot(AndTransform) = SetConsume.. (+ SetDesired..
    ("Disguise", "on")); go_LoadTransformationDescription = 0x10DE219C id 0x1E sub 8;
    go_EnableTransformationForSlot = 0x10DE21A8 id 0x1E sub 0xE; amb_EnableManager =
    0x10418680(manager, bool).
  - The pedestrian manager ([0x11267760]): its spawn (0x1041E310, what ai_SpawnInfectedPedestrian
    calls) needs the manager switched on (+0x40), room in its list of 100, AND a walkable surface near
    the spot (0x1056D2C0 over the world's pedestrian areas). Its types: a vector at +0x170+0x30 of
    0x48-byte entries (name +0, kind bits +0x44).
- SEEN, Prototype alone (PIDs 16936, 29652, 17072; nobody at the pad; lab commands + the scripted pad;
  frames by PrintWindow, scratch `shots/s73_*.png`, `s74_*.png`):
  - `ped 1`: `the pedestrian manager ... (enabled 0, 100 pools ...) ... handle 0x0000FFFF (nobody
    made)`. In the void the manager is off and there is no pavement: stand-ins cannot come from it.
    Not pursued (a real pedestrian also brings its own AI and is drawn).
  - `disguise C216D7372BF5D0CF 1` (the description of his armour): both messages `taken`, and HE
    TRANSFORMED - the armour model, a second wedge on the HUD. So the transformation system runs in the
    void and the matte keeps whatever model he wears.
  - 28 TransformationDescriptions are loaded; the bare pedestrian template's is 13B40B7B242EAD9E (no
    look, no name) and it is ONE object shared by every stand-in. The manager has 12 pedestrian types
    in the void (11 civilians, 1 infected) and every `<type>_Disguise` package is known to the content
    manager (not loaded until asked for).
  - Look set on 13B40B7B.. (`look`), stand-in consumed (B, Y): his consume description had the look,
    a dim second wedge appeared, d-pad left did NOTHING, the package was never asked for (+0x24 = 0).
    Cause read from 0x10082460: the name was empty. With a name written too (the type's name) and
    `disguise 13B40B7B242EAD9E 1`: the package loaded and he became a Prototype civilian. D-pad left
    (the scripted pad, Prototype's own input): civilian -> Mercer -> civilian, each time with the
    tendril effect.
  - Survey (scratch `look_survey.py`, `shots/s73_kinds.png`): all 11 civilian looks load and are drawn
    on him. Women: C2A83C5BF56AD916, C46978859B621788, DAB027BC777D14C7; the other 8 are men.
  - GetTransformationFaction on him: 006147828BC584E0 as himself, 8BA528A9AE0DB067 as a civilian.
  - THROUGH THE MIRROR (self-test `1`, script `B`, `Y`, then d-pad left twice):
    `person 1000: free -> held`, `looks a consume can leave: 11 civilian pedestrian types (3 women)`,
    `person 1000 (a man) in his hand: a consume would leave the look of the pedestrian type
    B2F947E6A910B606: set`, `held -> consumed (dead)`, `[hurt] Mercer's health: 2475 of 2700`; d-pad
    left = the transformation, he stands there as that man; d-pad left = Mercer again.
- CHANGED: the people mirror gives the stand-ins' description a look and a name when he takes a person
  in his hand (`dressForConsume`); `ClientFrame.people` flags bit 0 = a woman (GTA: `IS_PED_MALE`;
  SOURCE ONLY, builds); lab commands `ped`, `look`, `disguise`, `slot`; CONTRACT (the disguise row,
  the flags), FEATURES section 5, README.
- LIMITS, said plainly: he becomes a New Yorker of the same sex, not the GTA person consumed; the name
  given is the type's, not a model's (the lit wedge shows a plain head); nothing in GTA reacts to the
  disguise; police and soldier looks are not offered.
- Toggles at the end: the lab files removed from the Prototype folder again.
- COMMIT f27be92: the disguise (what the entries above describe; run on Prototype alone, GTA's flag
  source only).

### SESSION 30, later still (2026-10-12 ~14:45-): cars

- READ FROM SOURCE: go_SpawnVehicle (0x1028AE50) makes its car from a MetaObjectTemplate by name, the
  same call our stand-ins are made with. go_SetVisibility (0x10287EC0 -> 0x103C10C0) = the message
  0x10DA6ED8, id 8 sub 2, {bool}, to the object and to whatever sits in its grab slots.
- SEEN, Prototype alone (PIDs 17072, 40300, 19528; nobody at the pad; frames `shots/s75_*.png`,
  `s76_*.png`):
  - Loaded in the void: 7 proto::VehicleSpawner contents, each pointing at a MetaObjectTemplate.
    Made with the lab's key command: 07CDCD15E7637E71 a blue SUV, F0430C27766BF56E and
    6B507EC4949C395E taxis, ACE7CFC2D49AB7C9 a white box truck, 4A82804AB3595BFE an ambulance,
    7D550D9E39282E68 something big enough to stand inside (a bus?), BF80C3F80B343AD1 and
    CD7AD9B2785D79E4 draw nothing. Each real one: drawn, a driver at the wheel, lights on, ONE more
    object in the physics context, `grabbable class 027C4FA800000000`, health reads 2.
  - HIS OWN GRAB ON A CAR: B = the SUV over his head (it turns half transparent, as in Prototype), B
    again = thrown: 21 m away in the air, then sliding to 80 m, `health 0`.
  - The visibility message with 0: the car and its driver are gone from the picture, and B still lifts
    it - he stands in the car-carrying pose with nothing over him.
  - With its physics switched off (0x10D94E68 id 3 sub 0x11, 0): `auto target stand-in #1` on B and
    then NOTHING - not grabbed. So a car stand-in must keep its body.
  - The lab's own list of 8 stand-ins fills up and does not reuse places (a ninth is made but not
    watched): restart Prototype when it is full.
- BUILT: cars in the people mirror. Wire: `flags` bit 1 = a car, bits 4-5 its size, 4 cars at most
  among the 12 rows. Prototype: a hidden car of that size per listed car, put where GTA has it; free
  -> held -> flung by his own grab; no `flung` from blows (those stay GTA's); a stand-in that dies
  free is replaced, one he threw is reported dead for 0.6 s and removed. GTA [SOURCE ONLY, builds]:
  lists cars within 10 m; held = frozen at the stand-in's place; flung = the stand-in's velocity for
  350 ms; wrecked = blows up when it comes down; mirrored cars get no feed box and are left alone by
  the old GTA-side grip; `gta_carmirror.txt` = 0 turns it off.
- RUN, Prototype alone:
  - Self-test `0 1`: `car 2000: stand-in made`, B: `free -> held`, B: `held -> flung ... going (-0.4,
    -2.2, -12.5)`, `dead (flung)`, `flung -> free (dead) ... 87.8 m from Mercer`, `stand-in removed (a
    wreck he threw)`. Frames: nothing of the car in his picture, free or held.
  - The wire (scratch `host_sim_car.py`: a script lists one car over the real socket): rows `free`,
    `held`, `flung`, `flung (dead)`, `free (dead)`. The speed in the rows after the release: 14.5 m/s
    in the first row, then 20 to 32 m/s, jumping from row to row (it is measured between ticks); down
    after 1.2 s and about 38 m, dead there. Hence GTA uses the fastest value so far.
  - Self-test `1 1`: the person consumed (`2475 of 2700`), then the car lifted and thrown - and the
    next made-up person, standing in its way, `dead (free)`, `free -> flung (dead)`, 8 m off: Prototype's
    own car hit them.
- NOT RUN: all of GTA's half - people, disguise flag, cars. Open for the first GTA session, cars: does
  the box -> body swap at 10 m change how he stands on and bumps into cars; the height of the car in
  his hands (the 0.3 m origin difference is one taxi's measure); the throw's speed and range in GTA;
  where the wreck blows up.
- Toggles at the end: lab and self-test files removed from the Prototype folder; Prototype closed by
  PID (19528).
- COMMIT 0419ffa: cars in the mirror (the entries above; Prototype's half and the wire run, GTA's half
  source only).
- Field note `.claude/knowledge/games/gta-v/prototype-passthrough.md`: gotchas 38-43 (mirror the
  host's entities, the host-less test rig, script handles, what a stand-in lacks, the pedestrian
  manager in an empty world, cars need their physics), open questions updated; `um kb index` rerun.
- COMMIT 8f8118a: MODLOG line for the cars commit, field note gotchas 38-43, KB index.

### SESSION 30, evening (2026-10-12 ~15:00-): GTA starts the rest; the mirror seen in the real games

- ASKED BY THE HUMAN: "start it for me for now, can you also make it so gta starts prototype and the
  bridge and stuff when it starts".
- BUILT: `gta_bridge/src/controller/guest_launcher.*`. Once story mode gameplay is detected and the
  link has been down 5 s, the plugin runs `scripts\Start-Bridge.ps1 -SkipGtaLaunch -NoStoryModeWait
  -NoDeploy` hidden (output -> `gta_autostart.log` in the GTA folder). It finds the script through
  `gta_autostart.txt` (GTA folder; written by Start-Bridge.ps1 the first time it runs; `0` = off and
  left alone). Never in a network session (NETWORK_IS_SESSION_STARTED / NETWORK_IS_IN_SESSION),
  never while a start script runs (named mutex `Local\ProtoGtaBridgeStart`, held by the script) or a
  `prototypef.exe` exists, at most 3 starts a GTA session and 2 minutes apart. Start-Bridge.ps1:
  the mutex, the file, and `-GtaOnly` (deploy, start GTA, stop). Nothing touches GTA's landing page.
- RUN, both real games (GTA PID 2696, started by me with `-GtaOnly`; the human picked Story Mode and
  played):
  - `[autostart] story mode is up and no guest is running: started Prototype and the bridge (start 1
    of 3, script PID 6820)`; `gta_autostart.log`: `Found prototypef (PID 41056)`, `Bridge is live`.
  - The human: "prototype crashed". That first Prototype died about 100 log lines in (still loading;
    nothing of ours in its last lines; cause NOT known). 2 minutes later, by itself: `[autostart] ...
    (start 2 of 3, script PID 30656)`, Prototype PID 14228, link up, takeover on. So the restart rule
    was seen working on a real crash.
  - THE MIRROR IN GTA, first sighting (log lines of both sides; the human's verdict on how it looks
    is still to come):
    - cars: GTA `car 514: free -> held`, `held -> flung`, `wrecked by Mercer's throw in Prototype`,
      `blew up where it came down (29 m/s)`, `flung -> free (dead)` - and the same for cars 549126
      (6 m/s) and 616459 (40 m/s). Prototype's side: `car 514: free -> held ... 2.1 m from Mercer`,
      `held -> flung`, `dead (flung)`, `stand-in removed (a wreck he threw)`.
    - people: Prototype `person 385810: free -> held`, `(a woman) in his hand: a consume would leave
      the look of the pedestrian type C46978859B621788: set`, `dead (held)`, `held -> consumed`.
  - Seen in the logs and to look at: `no stand-in for car 242460: the content manager has no such
    template` (one of the four car templates is not always loaded - a missing size should fall back
    to another); the physics context peaks near 400 of 512 while a car is in his hands; the old grip
    logs `[grab] no car or object within 1.8 m` on every B (harmless).
- Toggles: `gta_autostart.txt` is new and stays (the human asked for it); nothing else changed.
- COMMIT b33395b: the auto-start (guest_launcher, Start-Bridge.ps1 -GtaOnly, gta_autostart.txt), README,
  this section. Seen in the real games.

### SESSION 30, later (2026-10-12 ~15:30-20:30): what the human saw of the mirror, and the answers

- THE HUMAN, playing both games: "the car grabs and throws look and feel right and grabbing people and
  consuming people works but throwing them doesnt feel right , also when mercer uses disguise he doesnt
  change into the gta ped"; "sometimes npcs leave behind corpses from prototype and cars sometimes leave
  behind the destroyed car from prototype"; "the gta peds arent held the same way as the prototype
  npcs"; and Prototype crashed three times in that session (the auto-start brought it back twice).
- SEEN IN THE LOGS of that session: 41 car stand-ins died where they stood (each death = Prototype
  swaps in its own wreck object, the bridge makes a new stand-in); thrown people ended 0.3 m from his
  hand (a stand-in has no body that flies).
- THE CRASH: `prototype_crash.log`, twice the same: read of [0+0x68] at engine+0x6DF620 (0x106DF620 =
  `mov eax,[ecx+0x68]; ret`), called by 0x107E8740 from 0x102DAF80 - a drawable whose content is
  null. ANSWER: `installNullModelGuard()` patches the getter in place to answer 0 for a null object
  (16 bytes verified first). Seen: `hook: null-model guard installed` (Prototype alone). Whether the
  callers live with a 0 is NOT yet seen in a long session. The third crash (a VCRUNTIME140 memcpy
  read fault while loading) is not explained.
- BUILT (guest): car stand-ins get engine::SetUndamageableMessage (0x10DA950C, id 0x14 sub 7) when
  made; a size with no loaded template falls back to the next; every stand-in gets the visibility-off
  message again when it dies; graves: where a stand-in died, a NEW object of Mercer's class within 5 m
  and 6 s that answers GetGrabbableClass and is not in his hand is hidden and put 900 m down;
  `ServerFrame.disguise` (the id of the person whose consume filled the slot, while the faction query
  says he passes for someone else); `ClientFrame.hide_body` -> his elements are left out of the frame.
- BUILT (GTA): held = a ragdoll hung by the neck from an unseen frozen object at his hand
  (`gta_holdpose.txt` = 0: the old stiff hold); thrown (held -> flung) = GTA launches its ragdoll the
  way the stand-in left his hand, 28 m/s + 4 m/s lift for 250 ms (a bridge number); struck = as before;
  consumed = the ped is KEPT (alive, unseen, frozen) as the body of his disguise; while the guest
  reports that disguise the ped is shown where he is and plays GTA's walk / run / sprint / fall clips
  by his speed, and the guest leaves his own body out. A thrown car is a wreck at the throw (GTA's
  own decision now); 5 s without a new stand-in after a throw or a blow.
- RUN, Prototype alone (PIDs 22964, 32464), a script in GTA's place: the guard installed; a thrown car
  stand-in comes back `flung -> free`, not dead; a punched person dies and no leftover object was
  found (the void makes none - so the sweep itself has NOT been seen catching one); consume + d-pad
  left -> `he wears a disguise: the person consumed last was 1100`, again -> `he is himself again`;
  `hide_body` over the socket -> `d3d9: his body is left out of the picture`.
- BUG FOUND AND FIXED before it reached GTA: with his body left out, Prototype's whole city and sky
  came back into the frame (shots/s78_strip.png, mean colour 150,201,230) - the world is only left out
  while "Mercer was drawn in the last second", and a hidden body is never drawn. Now a hidden body
  counts as seen and the frame is still published. Seen: hidden = black frame with the HUD only,
  shown = Mercer (s78_strip2.png), 128 frames published in 2 s while hidden.
- NOT SEEN YET, all of GTA's half: the hanging hold (a physical attachment to a teleported frozen
  object - the least certain part), the launched throw, the disguise body and its clips, the wreck
  rule. Next: deploy, the human plays, their verdict.
- STEPPING STONES, labelled as such in CONTRACT / FEATURES: the throw speed (28 m/s) and the disguise
  body's movement (GTA's clips, not Prototype's animation).
- Toggles: `gta_holdpose.txt` is new (absent = on). `prototype_peopletest.txt`, `prototype_labpad.txt`
  and `prototype_standin.txt` commands removed after the lab runs. GTA (PID 2696) was closed by me
  after the third Prototype crash to deploy the new plugin.
- COMMIT f4e6322: the batch above (hold by the neck, launched throw, disguise body, leftovers, crash guard).

### SESSION 30, night (2026-10-12 ~20:00-20:40): the batch played in the real games; three regressions of mine

- RUN, both real games (GTA PID 30348, Prototype PID 17460, auto-started), the human playing. From
  the logs: `ped 118792 hangs from his hand by the neck`, `held -> consumed`, `[disguise] ped 118792 (a
  woman) kept as the body of his disguise`, `he wears it: the consumed person is drawn in his place`,
  `off: his own picture again` (twice); one person thrown (`held -> flung`, `killed by Mercer`); three
  cars thrown and blown up. No crash. The human has not yet said how the hold and the disguise look.
- THE HUMAN: "prototype is getting slow and bugging out right now especially when throwing and the car
  throws dont feel as good as they did before it wasnt the speed that was the issue before it was the
  fact the npcs werent getting thrown"; "seeing renders og prototypes cars occasionally when running
  across the cars now"; "when he switches weapons he switches to the disguised ped too".
- SLOW - mine. Measured from the logs: Prototype's ticks 50 a second in the afternoon session, 40 in
  this one with dips under 30; published frames 111 per 2 s -> about 80. Cause: the leftover sweep read
  16384 handle slots through safeRead (a VirtualQuery per address), once a second and 8 times a second
  for 6 s after any death. First fix (guarded plain reads) was WORSE and is a DEAD END: this process'
  crash handler writes a full record for every access violation, caught or not - 4300 records and 33 MB
  of `prototype_crash.log` from a few sweeps, 103 ms a sweep. Second fix: ask the OS once per memory
  region and sweep (about 50 to 70 regions). Seen, Prototype alone: `the sweep ...: 450 live objects in
  62 regions of memory, 5.57 ms at worst`, the crash log no longer grows, ticks 50 to 58.
- CAR THROWS - mine. GTA deciding the wreck itself (700 ms after the throw) is gone; Prototype says
  `dead` again, as in the afternoon (read in that session's log: `dead (flung)` on the line after
  `held -> flung` for most throws). For that the stand-in can be hurt from the moment it leaves his
  hands, and not before. Seen, Prototype alone: `held -> flung`, `dead (flung)`, `flung -> free (dead)`
  50 m on, `a wreck he threw, put far below`; no car in 16 frames. How much of "dont feel as good"
  was the slowness and how much the rule is NOT known - both are back to the afternoon's state.
- PROTOTYPE'S CARS DRAWN - reproduced on Prototype alone: sprinting across two hidden stand-ins, 1 frame
  of 26 showed the car (shots/s79_run_0.png: he lands on it, the windows break, it is drawn). In the
  afternoon they never lived that long (37 died under his feet). Fix: the visibility message every
  tick, and the picture leaves out every mesh within 4 m of a car stand-in (`hook::hiddenPlaces`).
  Seen: 53 frames of the same run, no car; the log: `49 at his car stand-ins ... left out`.
- DISGUISE AT A CHANGE OF POWER - mine. "Not Alex" was taken for a disguise; with a power on he passes
  for F03AD623A4E257AC (seen, Prototype alone, d-pad up). Now only the civilian faction counts, and
  every change is logged (`he passes for ...`).
- NOT SEEN YET in the real games: all four fixes. Still open: the human's word on the hold, the throw
  of a person and the disguise's look; the sweep has still never caught a leftover.
- Toggles: lab files removed from the Prototype folder. GTA restarted by me with the new plugin after
  the human said "restart".
- COMMIT d5337f0: the four fixes above, CONTRACT, FEATURES, this section.
- THE CRASH WHILE LOADING, explained (the human: "I think prototype crashed"; GTA PID 36376, the
  auto-started Prototype died 51 log lines in, right after `websocket server accepted peer`).
  `prototype_crash.log`: read fault in VCRUNTIME140 memcpy on the BRIDGE thread, called from
  `dumpGameCamerasOnce+0x219` (prototype_hook.cpp:634; names from the PDB with scratch `symat.py`) <-
  `refreshPlayers` <- `readMercerState`. An old one-shot diagnostic that copies every committed
  private region of the process, from our thread, while the game is loading and freeing memory. The
  same signature as the unexplained crash of the afternoon (tick 798076312). `scanForChaseCamera`
  (needed: it finds the camera, once a second until it has one) and `dumpPure3DCameraOnce` copy the
  same way. FIX (source, compiled; NOT linked or run yet - the auto-start had already brought
  Prototype back with the previous DLL, PID 37848, and the human is playing): the three copies go
  through ReadProcessMemory on our own process, which fails instead of faulting, and the two
  diagnostics are no longer run. It is linked as soon as that Prototype exits (scratch
  `build_on_exit.sh`), so the next start has it.
- SEEN after that restart (start 2 of 3): linked, takeover on, Prototype's ticks 46 to 52 a second in
  play (40 in the slow session).
- THE LOADING FIX, linked and run once: the human's Mercer stood still 40 s, Prototype (PID 37848)
  closed by PID with the start mutex held, DLL linked, auto-start 3 of 3 brought PID 2608: it loaded,
  `ChaseCamera located`, no `[camdump2]`. One start of an intermittent crash: not proof.

### SESSION 30, late (2026-10-12 ~20:35-): the human's second verdict; frames from GTA

- THE HUMAN: "the neck hold still isnt quite on point and the disguise just lets you control the gta ped
  im guessing we'll have to rig theyre skeleton to mercers or something ... inspect the games and
  implement the bridge however you see fit but make sure its going by universal modder, also destroyed
  ghost cars show up sometimes id want to remove those and the smoke and explosion effects from
  prototype along with the glass you mentioned".
- FRAMES FROM GTA while the human played (scratch `gta_watch.py`: PrintWindow of GTA's window when the
  log says hold / throw / disguise; nothing is sent to the game):
  - `shots/s80_hold_2.png`: the hold. Frame 2: his arm is up and the held body is ABOVE his head,
    feet at his shoulders - the ragdoll hung from a teleported anchor is whipped up by his lift.
    That is what is "not on point".
  - `shots/s80_throw_1.png`: a thrown person, 25 m off and tumbling within a tenth of a second. The
    launched throw works.
- THE LOG of that session: `car 75288: dead (flung)` then `stand-in removed (the engine removed its
  stand-in)` - a dead car IS replaced by a new wreck object; `left behind` 0 times: the sweep has
  never caught one.
- BUILT, both halves compile and the plugin links; the DLL links when Prototype is closed. NOT RUN:
  - guest: car stand-ins are never hurt; a thrown one is `dead` by the bridge's word at the throw and
    removed by the guest when it has come down (no wreck, no smoke, no explosion of Prototype's);
    particle chunks whose emitters all lie at a car stand-in are left out (the glass).
  - GTA: the hold is the stand-in's place and facing every tick, frozen, with `move_fall`/`fall_high`
    looping; the ragdoll, the anchor object and its attachment are gone.
- NEXT, the skeleton bridge (the human's own guess, and the mashup cases' "bones retargeted onto the
  host's skeleton"): recon first - (1) Prototype: where Mercer's joint matrices are each frame (his
  skin palette at draw time, or the pose buffer behind his drawable), names and parents of the
  joints; (2) GTA: writing a ped's bone matrices from the plugin so they hold until the frame is
  drawn; (3) the map between the two rigs. It serves the disguise and the held victim's pose both.
- RUN, Prototype alone (PID 28800, after the human's "restart"; both games closed by PID): a car
  thrown - `thrown, so a wreck (said by the bridge; Prototype's own car is not hurt)`, `flung -> free
  (dead)` 81 m on, `stand-in removed (thrown: a wreck on the host's side)`, no wreck, no smoke in 16
  frames; sprinted across two stand-ins four times - no car and no glass in 53 frames, his own
  landing dust still there (`833 meshes and particle chunks at his car stand-ins ... left out`).
  GTA's half (the placed hold with `fall_high`) NOT seen yet: GTA restarted (PID 21580) for the human.
- COMMIT 9d6aab1: the loading crash, no wrecks / smoke / glass of Prototype's cars, the placed hold.
- RUN, both real games (GTA PID 21580, Prototype PID 9744 auto-started: a second clean start with the
  loading fix, no crash in the session). Frames by `gta_watch.py`:
  - `shots/s80_hold_2.png`: the placed hold. No more whipping, the person follows his hand and
    flails - but his hand is at their belt: a head too high. The stand-in's place is his HAND.
    FIX (built, deployed after the human's "restart", not seen): the person's origin 0.58 m lower.
  - `shots/s80_hold_1.png`: a car held over his head (right), thrown - and blown up a car's length
    from him in the next frames. FIX (same build): a thrown car blows up no nearer than 8 m to where
    it left his hands, or after 1.5 s.
- Still not judged by the human: ghost wrecks / smoke / glass (gone on Prototype alone), the disguise
  at a change of power. NEXT: the skeleton bridge recon.
- COMMIT 4fddb3f: the held person 0.58 m lower; a thrown car not blown up within 8 m of his hands.
- RUN, both real games (GTA PID 13552). The human: "theyre more lined up during the grab but now theyre
  off during the executions when he consumes them" (before the restart: "mercer is holding the npcs by
  the crotch almost instead of the neck is the only issue now"). Frames, `shots/s80_hold_3.png`: in the
  carry his hand is at the person's neck (seen: the fix holds); in the execution he forces his hand
  down to half a metre over the pavement and the hanging body is waist-deep in it.
- WHY: the stand-in has no body, so Prototype's own victim animation - which is what lays the victim
  down under his hand - does not exist anywhere. GTA can only guess the pose from where his hand is.
- BUILT (plugin, not deployed: GTA is running; not seen): his hand 1.45 m or more over GTA's ground
  = the body hangs (`fall_high`); lower = on the ground under his hand, kneeling; below 0.6 m lying.
  Clip names from memory, NOT checked in the game: a clip that does not load leaves the last one
  playing. All three are stand-ins for Prototype's victim poses (FEATURES: the skeleton bridge, and
  for the victim it also needs a stand-in WITH a body, so Prototype animates it).
- COMMIT 947d3c3: the held person kneels or lies under his hand when it is low (deployed with the
  restart that followed; the human's word on it still to come).

### SESSION 30, the skeleton bridge: recon, Prototype's side (2026-10-12 ~21:15-)

- THE HUMAN: "match them exactly then do the skeleton work".
- METHOD: read-only, from outside the running Prototype (ReadProcessMemory; scratch `pose_probe.py`,
  `who_points.py`, `skel_dump.py`), while the human played. RTTI names by a string search of the DLL.
- FOUND, all seen in the running game (pinned build, ghidra addresses):
  - Classes: pure3d::Pose vtable 0x10E54FB4, pure3d::Skeleton 0x10E550CC, pure3d::Skin 0x10E5BE50,
    engine::PoseAnimationBehaviour 0x10E8875C; engine::Attribute<pure3d::Pose*> vtable 0x10E80688.
  - **A game object's pose: [GameObject + 0xB4]** (the Attribute<Pose*> sits in the object at +0xB0,
    its value at +4). Seen on Mercer's object (found in the handle table by his position).
  - pure3d::Pose: +0x0C Skeleton*, +0x14 joint count, +0x18 local rotations (quaternion, 16 bytes a
    joint), +0x1C local translations (16 a joint), +0x28 scales, **+0x30 local matrices, +0x34
    model-space matrices** (relative to the object's origin, which is at his hips: feet at y -0.9,
    head +0.63), +0x38 the skinning palette (model x inverse bind, y shifted by -1); 0x40 bytes a
    joint, translation in the fourth row. World = model-space matrix x the object's matrix
    ([object + 0x1C] + 4). A second Pose per character is the drawn copy (pure3d::Drawable +0x68,
    SkinState +0x70).
  - pure3d::Skeleton: +0x08 joint count, +0x10 / +0x14 rest rotations / translations, +0x34..+0x3C
    matrix arrays, +0x40 parent index per joint (u16), +0x4C name hash per joint (u64).
  - **Mercer has 67 joints, and so have Prototype's pedestrians** (three 67-joint skeleton objects:
    his own, and two shared by 43 pedestrian pose pairs - held by proto::NPCAnimation, +0xC). The
    60-joint skeleton belongs to other NPCs.
  - The 67 joints, by parent and where they lie: 0 root, 1, 2 hips, 3 pelvis; 4-7 and 8-11 the legs
    (thigh, calf, foot, toe); 12-14 spine; 15 clavicle, 16 upper arm, 17 forearm, 18 twist, 19 hand,
    20-34 five fingers of three, 35 twist; 36 neck, 37 head, 38-42 face; 43-63 the other arm the
    same way; 64-66 attachment points. A bone runs along its local x (+x on one side, -x on the
    other). Which side is left: NOT yet settled.
- WHAT THIS MEANS: Prototype has, every frame, a ready matrix for every joint of Mercer - and, it
  seems, of every pedestrian object, drawn or not. So the victim's own animation (the hanging, the
  execution) may exist on the stand-in already. NOT yet seen: whether a stand-in's [object + 0xB4] is
  set and animated while he holds it.
- PLAN (slices, each to be seen before the next): (1) guest: the main ~21 joints of Mercer and of
  the stand-in in his hand, world rotation + root position, in GTA's axes, in every ServerFrame;
  checked on Prototype alone. (2) GTA: find a ped's skeleton in memory with a search that checks
  itself against GTA's own bone-position native, then a write test: does a matrix written in the
  script tick reach the picture. (3) the map between the rigs and the rest-pose calibration.
  The unknown that decides the design is (2).
- STAND-INS HAVE NO POSE (seen, read-only, same session): of 449 live objects only Mercer's carries an
  Attribute<Pose*> at +0xB0; the 43 pedestrian pose pairs belong to the crowd's proto::NPCAnimation
  slots, not to our stand-ins. So Mercer's pose can cross the bridge as it is (the disguise); the
  VICTIM's pose does not exist until a stand-in is a real, typed pedestrian (open: how the
  pedestrian manager gives an object its type, model and pose - 0x1041E310's inside).
- BUILT (plugin, not deployed, not run): `skeleton_lab.*` + `gta_skel.txt` - slice 2 of the plan. On
  the person in his hand only: `probe` searches the pointers behind the ped (3 steps deep) for
  {.., .., locals, objects, bone count} whose head, left hand and right foot object matrices agree
  with GET_PED_BONE_COORDS to 6 cm, and logs the chain of offsets; `turn o|l|b <tag> <deg>` turns one
  bone every tick. Every address is checked with VirtualQuery (once per region) before it is read
  or written. README has the toggle.
- COMMITS 3f34c6d (the lab), 0a2fb74 (its probe's check; the hold's hang / kneel switch).
- THE GTA LAB, RUN in the real games (GTA PIDs 37620 then 18504; the human held people for it):
  - First probe: nothing found on 13 peds. Its check used the ped's right and forward vectors from
    GET_ENTITY_MATRIX in the order I assumed. Second probe: heights over the origin and distances
    between three bones instead (no assumption) - found at once:
    `[skel] probe: FOUND ... skeleton ...: 98 bones`, **the chain is entity +0x50, +0x30, +0x20**
    (three pointer steps from getScriptHandleBaseAddress(ped); GTA V Legacy, this build), and at the
    skeleton: +0x00 data, +0x08 parent matrix, **+0x10 local matrices, +0x18 object matrices, +0x20
    bone count**; a matrix is 0x40 bytes: three axis rows and the position in the fourth (in the
    ped's own space). The bone's index is GET_PED_BONE_INDEX(ped, tag).
  - `turn o 796E 90` (the head's OBJECT matrix turned every script tick): **it reaches the
    picture** - frames `shots/s83_turn_0.png`, enlarged in `s83_heads.png`: the head is a smeared
    dark blob in his hand. The smear is most likely GTA's motion blur taking the jump between its
    own last matrix and ours for movement (NOT checked) - something the real thing must deal with.
  - `turn l 796E 90` (the LOCAL matrix): no change in the picture (`s83_turn_1.png`: head sharp,
    facing as before). The animation writes the locals after the script tick, or nothing reads
    them after it.
  - So: **object matrices, written every script tick, is the way in.** Unmapped bones (fingers,
    face) keep GTA's own object matrices, so they must be carried along by hand: new object =
    their local x their parent's new object (needs the parents: in the skeleton data, +0x00).
- ALSO SEEN there: the placed hold with the neck at his hand lines up in the carry (same frames).
  `hangs` / `kneels` flickered at the 1.45 m switch while he ran; now 1.0 m with 0.25 m of give.
- Toggle: `gta_skel.txt` removed after the lab.
- NEXT: slice 1 (guest: Mercer's main joints in every ServerFrame) and slice 3 (the map between
  the two rigs, the rest-pose calibration, carrying the unmapped bones) - then the victim's body
  in Prototype.
- THE REST POSE of Prototype's biped, read from the running game (scratch `rest_pose.py`, kept as
  `rest_pose.txt` in the scratch folder): pure3d::Skeleton +0x34 = rest LOCAL matrices, +0x38 =
  rest matrices in model space - y up, feet at 0, hips 1.07, head 1.68; forward is -z (the toes);
  **side A (joints 4-7, 15-19) is at +x = his right**, side B his left; the arms hang about 60
  degrees below level; a bone runs along its own +x on both sides in model space.
- COMMIT bb2b248 (code) and the commit after it (CONTRACT, this entry - a doc script of mine failed
  on an escape and the code went in alone first): slice 1 - `ServerFrame.skeleton`, 23 joints x 9
  numbers while he wears a disguise; the plugin logs where hips, head, a hand and a foot come out in
  Los Santos next to where his ped is. The lab's `probe` now also dumps the skeleton's fixed data
  (every pointer of its first 0xA0 bytes as numbers and as a matrix) and the object matrix of the 24
  bones the bridge will pose - for the parents and the bind pose, which the map between the rigs
  needs. Built; not run.
- RUN, both real games (GTA PID 5052; the human held one person and wore a disguise for it):
  - slice 1 SEEN: `[skel] his joints from the guest, in Los Santos: hips (-915.67, 178.96, 69.04)
    head (.., 69.56) hand A (..) foot A (.., 68.17); his ped here is at (-915.64, 178.95, 69.19)` -
    the joints come out on his ped.
  - GTA's skeleton data, read off the lab's dump: +0x20 the bones (0x50 each: rest rotation as a
    quaternion, translation, scale), +0x28 and +0x30 two matrix arrays (bind pose, one of them
    inverted), **+0x38 the parent of every bone (16 bit: -1 0 1 2 3 4 4 4 2 2 1 10 ...)**, the bone
    count at +0x5E (118 on that ped; peds differ: 98, 118). And how GTA's bones lie on an upright
    ped: a bone's own x runs along it (spine and head: up; limbs: to the child), its y to the front
    (feet: up, toes: down), z = x cross y; the pelvis' x points down. Checked on the dump: object =
    local x the parent's object (head from neck, to 1 cm).
- BUILT (plugin, deployed with the next restart, NOT seen): slice 3, `skeleton_pose.cpp`. For each
  of 23 GTA bones: the frame it would have with the body in Prototype's rest pose (x along the
  joint's rest direction, y leaning front / up / down) is written in the joint's rest axes and
  rebuilt from the joint's axes of this frame; written to the ped's object matrices every tick, the
  unposed bones carried by their parents, GTA's bone lengths kept, the hips at his hips. Which of
  Prototype's sides is his left is taken from where the shoulders lie each frame (the placement
  mirrors: det -1), not assumed. `gta_skelpose.txt` = 0 turns it off. What can be wrong and will
  show: a limb rolled by a quarter or half turn (my reading of GTA's y), the smear seen in the lab
  (motion blur), feet a few cm off the ground (leg lengths differ).
- Toggle: `gta_skel.txt` removed again.

## Session 31 - 2026-10-16: the posed disguise glitches; the side of his body

- SEEN by the human (GTA PID 33576, Prototype PID 3524): "the character is rigged but it does
  glitch". Read from the log of that run: `[skel] ped 446297 posed by his joints ... side A is his
  right` mostly, `... his left` now and then (7 of 23 lines). The side was taken from his shoulders
  against the ped's heading, so it flipped whenever the ped did not face as he does, and then every
  limb went to the other side's bones with mirrored turns.
- READ FROM SOURCE: the side is no choice. The placement maps Prototype's world with det -1
  (`placement.cpp` solveAlign: Prototype is Direct3D, left-handed), and his rest pose has side A at
  +x, y up, the toes at -z. In GTA's right-handed world that puts side A on his LEFT, every frame:
  det[x, y, z] of his hips' axes as they come out in Los Santos is the determinant of the
  placement. The entry above that says "side A (joints 4-7, 15-19) is at +x = his right" assumed a
  right-handed model space and was wrong. The rest-frame map in `skeleton_pose.cpp` (side = -1)
  has the same handedness as his joints only with side A as his left, so the frames mostly used
  (side A his right) turned every bone through a reflection as well.
- BUILT (plugin, NOT seen): `skeleton_pose.cpp` takes the side from his hips' axes
  (dot(x, y cross z) > 0 = his right); logs once (and every 30 s) which side, and how far the ped's
  heading is from his own front (his toes) - the old test said "his right" most of the time, which
  means the ped faces well away from him; worth knowing for the walk clips and the hold. And how
  often GTA's own animation wrote over the pose between two ticks (the pelvis' matrix compared with
  what was written).
- BLOCKED: Steam was logged off (connection_log: `[Logged Off]` since 14:28), so
  `Start-Bridge.ps1 -GtaOnly` timed out waiting for GTA5. Nothing was run.
- RUN, both real games (GTA PID 24256; Prototype PID 22080 stayed grey, never drew a frame -
  `d3d9: Present=0` for 60+ s after the device was made, killed by PID on the human's word;
  PID 3968 drew at once): the new side test SEEN steady, `[skel] side A is his left (from his
  hips' axes); the ped faces -90 deg from his front` - so the GTA ped's heading (Prototype's
  heading = row 0 of his object matrix) is a quarter turn from his toes (-z of his skeleton).
  `GTA wrote over the pose between ticks 318 of 318 times`: GTA's own animation rewrites the
  object matrices every frame; frames still show his pose (sheets `s80_disguise_2/3.png`, a burst
  of 24 frames at about 13 a second `s31_burst_0.png`: the body runs and swings like him, no frame
  of GTA's own walk seen in it). Whether the human still sees a glitch: asked.
- SEEN by the human after the side fix: "now only the legs are bugged out and the camera isnt
  following the ped". Seen in my frames: in his own form GTA's camera follows him (sheet
  `s31_slow_0.png`); in a disguise it stood still while the body ran out of the picture
  (`s31_burst_0.png`).
- READ FROM SOURCE, the camera: GTA's camera follows the camera in Prototype's exported frame,
  which is the snapshot taken when his body is drawn into the mask (`captureMaskCamera`). In a
  disguise his body is left out of the draw, so the snapshot stayed the one of his last drawn
  frame. FIX (DLL): the hidden branch takes the snapshot too, on the main colour pass only (not a
  shadow pass, as at the mask draw). Built after Prototype closes; not seen.
- READ FROM THE DUMP, the legs: GTA's root (index 0) lies at the hips with the pelvis, and the
  spine root hangs from the root, not from the pelvis. The pose left the root to GTA's own
  animation: the torso stayed at GTA's run height and turn while the legs hung from his hips, which
  are 0.1 - 0.5 m lower ("hips -0.52 m over the ped's origin"). FIX (plugin): the root is posed
  too - at his hips, turned with his hips (x right, y front). And GTA's IK is off on the posed ped
  (SET_PED_CAN_LEG_IK / LEG_IK_MODE 0 / ARM / HEAD / TORSO), which works on the skeleton after the
  scripts. A log line every 5 s says how far his knees, ankles and toes came out from his own.
  Built; not seen.
- RUN, both real games (GTA PID 2548, Prototype PID 14952 - drew at once this time): both fixes
  SEEN. The camera follows the disguised body as it runs, jumps and lands (`s31_burst_2.png`);
  the legs stay on him and stand and run as he does (`s31_burst_1.png`: his fighting stance).
  `[skel] legs against his joints: knee A 0.06 m (z +0.05) ankle A 0.05 m (z +0.05) toe A 0.04 m
  ... knee B 0.05 m ... toe B 0.04 m` - every leg joint within 4 - 7 cm of his, all of it a few cm
  high: GTA's legs are a little shorter than his and the hips are put at his.
- SEEN by the human: "the animations look right now".
- BUILT (plugin, NOT seen): the feet on the ground - after the pose is written, the body is lowered
  by the mean height of its two ankles over his (the hips a few cm under his instead of the feet
  over the ground). The legs line in the log should read about 0 for z at the ankles.
- READ FROM SOURCE (disassembly, `tools/static_re.py --disasm`; pinned build), the victim pose, how
  the pedestrian manager makes a pedestrian - 0x1041E310(manager, out, spot, type, ..):
  refuses unless the manager is on (+0x40) and its list (+0x224 / +0x228) has room; 0x1056D2C0
  (through +0x20C, the pedestrian areas) must find a walkable spot near the asked one - the check
  that fails in the void; 0x10422800(+0x170, type) gives the type's entry; then 0x10417D40 and
  the creator 0x10412530(manager, ...): 0x1003C844 on the type list (+0x170) hands out a
  pedestrian from the type's pool (a wrapper with a vtable, its game object at +4), which goes
  into the manager's list, gets its place (0x1001E597 / 0x1001F9E7) and its start messages
  (0x107E0810, 0x107E0C60). Planned, not tried: call the creator at a stand-in's place (no
  pavement check) so the person in his hand is a real, typed Prototype pedestrian - Prototype's own
  grab, struggle, throw and execution then act on it, and its pose can cross like his.
- RUN, both real games (GTA PID 20512): the feet fix SEEN - `[skel] legs against his joints:
  knee A 0.05 m (z -0.05) ankle A 0.01 m (z +0.00) toe A 0.01 m (z +0.01) knee B 0.05 m (z -0.04)
  ankle B 0.04 m (z -0.00) toe B 0.03 m (z +0.01)`; three lines, ankles within 3 cm of his in
  height. Frames `s31_burst_3.png`: the disguise runs on the pavement, the camera with it.
- SEEN by the human: "with the disguise now the ped is stuck looking left basically even when
  moving forward". Frames `s31_head_0.png`: the body sprints in profile while the camera looks
  down the road.
- MEASURED from the log (9267 `[gta] recv` lines faster than 3 m/s): where he goes is Prototype's
  heading - 90 deg in 7613 of them (the rest within 30 deg). The heading Prototype sends
  (atan2(m[2], m[0]), row 0 of his object matrix) is a quarter turn from his moves; his skeleton's
  toes (-z of his hips = -row 2) are where he goes. So the GTA ped moved for him has always faced a
  quarter turn to his left (invisible until now: his picture is Prototype's).
- BUILT (plugin, NOT seen): the disguise body is turned to his toes every tick (its heading, and the
  ped space the pose is written in), not to the ped's heading. And a log line every 2 s while he
  runs: his toes, the ped, the root as written and the body as GTA puts it (from its two thighs),
  each in degrees against where he goes. NOT changed: the heading that turns his own GTA ped (the
  hold, throws and the walk clips use it) - next, once the log shows the size of it.
- RUN, both real games (GTA PID 10392): the facing fix SEEN. `[skel] facing against where he
  goes (deg, + = to his left): his toes -1, the ped 90, the root as written -1, the body as GTA
  puts it (thighs) -3` (five lines: toes and root within 9 deg, the body within 5 deg once he runs
  straight; the ped 89 - 93 deg to his left every time). Frames `s31_facing_0.png`: running away
  from the camera, the disguise shows its back.
- SEEN by the human: "its working pretty good right now just flickering".
- COMMIT (flicker): GTA's animation update of the body forced each tick just before the pose is
  written (native 0x2208438012482A1A FORCE_PED_AI_AND_ANIMATION_UPDATE; `gta_skelforce.txt` = 0 =
  off), his last joints kept 0.3 s through a frame without them, ticks without his pose counted.
  RUN (GTA PID 15116): no `went without his pose` line at all (every tick posed); GTA still writes
  over the pose by the next tick (226 of 226 ...), as expected. Whether the flicker is gone: asked.
- READ FROM SOURCE, the pedestrian pools: 0x104261A0 (what the creator calls on the type list)
  walks the types (+0x30, 0x48 bytes each: in use +0x34, kind bits +0x44, a pool of ready
  pedestrians at +0x28) and pops a ready one from the pool, or makes one (0x10020DBF).
- SEEN by the human with the forced update on: "mercers animations dont work anymore and the npc is
  still flickering when moving fast", then "its just moving weird not sure if flickering is the
  right thing to call it". The forced update switched off live (`gta_skelforce.txt` = 0): his moves
  back on the body (frames `s31_flicker_0.png`). Now off by default (`1` turns it on); toggle file
  removed. DEAD END: FORCE_PED_AI_AND_ANIMATION_UPDATE before the pose.
- READ FROM SOURCE, why fast moves look wrong: GTA's camera comes from Prototype's exported frame,
  published a frame or two after it was drawn (deferred readback); his joints come by the
  ServerFrame, sent at the tick. So the body led the camera by his speed times that, unevenly.
- BUILT (DLL + plugin, NOT seen): the frame export carries his joints with each slot's camera
  (header +1024 + 1024 i: count, then the numbers; taken at the mask camera snapshot) and the
  plugin poses the body from the joints of the frame its camera comes from. CONTRACT updated.
- RUN, both real games (GTA PID 11280): `[skel] his joints for the body come from the frame GTA's
  camera comes from` SEEN (after one tick from the ServerFrame), no tick without his pose; the
  facing still within 5 deg on straight runs. Frames `s31_instep_0.png`: a jump and a glide, the
  body held steady in the picture through the whole flight. The human's verdict: asked.
- SEEN by the human: "its like the ped is running forward and having to be pulled back to the same
  position over and over they also seem kind of wobbly when walking and gliding".
- RUN (GTA PID 9488), the new logs: Prototype side `[skel] at the draws: 178 draws, his hips moved
  0.373 m a draw, the camera 0.381 m; 0 draws with the camera moving and his hips not; the tick's
  hips 0.021 m from the draw's` (the tick's joints were 2 - 5 cm from the draw's: not the cause);
  GTA side `[skel] frames: 152 new in 169 ticks; his hips moved 0.342 m a frame, against the
  frame's camera 0.062 m`. READ FROM SOURCE then: the plugin read the newest frame twice a tick,
  for the camera and again for the body, so a frame published in between put the camera one frame
  (about 0.35 m at a sprint) ahead of the body.
- BUILT (plugin, NOT seen): the body is posed from the joints of the very frame the camera was set
  from this tick (`cameraFrame()`); the per-frame log measures that same frame.
- RUN (GTA PID 24712): `[camera] the rendered camera against the one set 1 / 2 / 3 / 4 ticks
  before: 0.000 / 0.352 / 0.706 / 1.060 m` - GTA renders the camera the script set that very tick;
  no camera lag (gta_skeldelay.txt stays absent = 0). `[skel] frames: 161 new in 184 ticks; his
  hips moved 0.411 m a frame, against the frame's camera 0.020 m`. The human: "its still the same".
- BUILT (plugin, NOT seen): the disguise body's origin put at his hips of the same frame every tick
  (GTA's own animation, still drawn now and then, is drawn around the origin, which was the ped
  moved for him and trailed his hips at speed); and the local matrices written to agree with the
  pose (each bone in its parent's space), for any rebuild of the object matrices after the script.
- RUN (GTA PID 23056): `hips 0.00 m over the ped's origin`, legs within 1 - 5 cm, every tick
  posed; frames `s31_anchor_0.png` (a glide from a roof, steady). SEEN by the human: "pulling is
  gone its working correctly now". So the "pulled back" frames were GTA's own animation drawn
  around a ped origin that trailed his hips. Tagged `baseline-31a`.
- TOOLING: Ghidra and the JDK in `%LOCALAPPDATA%\Temp\opencode\ghidra-tools\` were gone again, this
  time with the zips and the project's index (the analysed program was dropped from it). Downloaded
  again (Ghidra 12.1.4 from the NSA GitHub release, Temurin 21.0.12.1+1) into
  `%LOCALAPPDATA%\ghidra-tools\` (out of Temp), engine re-imported and auto-analysed as project
  `ProtoEngine` from a local copy of prototypeenginef.dll (sha256 d331be20.., the pinned build; the
  "(x86)" in the install path breaks analyzeHeadless.bat). Runner `run_query.cmd QueryNNN`.
  Queries 103 - 104 archived in `tools\ghidra_scripts\`. Both games were closed for it.
- READ FROM SOURCE (Query103/104), how Prototype makes a pedestrian, for a victim with its own pose:
  - 0x1041E310 (spawn): needs the manager on (+0x40) and room in its list, then 0x1056D2C0 - it
    searches the pedestrian AREAS (navigation polygons, through +0x20C / +0x48) for one under the
    spot and projects the spot onto it; then 0x10417D40 (a visibility client around the spot) and
    the creator 0x10412530.
  - 0x10412530 (creator): 0x104261A0 gets a pedestrian of the type, it joins the manager's list,
    is placed (0x10433980: +0x44..+0x4C), and gets proto::SetAreaMessage (0x10409500: the area
    from the search, the spot, the visibility client, flags) - if that message is refused the
    pedestrian goes back (0x10411AD0) and nothing is made; then Reset/ConfigureSensesInfoMessage.
  - 0x104261A0 -> 0x10425260 -> 0x10424240 (pick a type by its kind bits and budget) and
    0x10424530: it POPS a ready pedestrian from the type's pool (+0x28) - nothing is built here.
  - SEEN, Prototype alone (PID 27224, read-only scratch `ped_pools.py`): in the void the manager is
    off and all 12 types' pools are EMPTY (ready 0). So in the void there is no pedestrian object to
    hand out and no area to give it: making a real pedestrian means filling a pool (building one
    from its type the way streaming does) and giving it an area - not found yet.
  - proto::NPCAnimation is a content asset (MetaObjectFactory<NPCAnimation>, NPCAnimationList), not
    a per-pedestrian instance.
- Prototype closed by PID (27224).
- The human chose "dig deeper" for the victim pose (asked: dig / a quick partial step / park it).
- READ FROM SOURCE (Query105 - 109) and SEEN read-only (Prototype alone, PID 23348; scratch
  `obj_scan.py`, the lab stand-in `prototype_standin.txt` and the scripted pad `0 300 B`):
  - Prototype's pedestrians are game objects drawn by a crowd renderer: proto::NPCRenderBehaviour
    (vftable 0x10E08808) wraps a proto::NPCInstance (0x24 bytes, vftable 0x10E083A0); the instances
    are made by the content object proto::NPCInstancePool (vftable 0x10E08680; its slot 3,
    0x1047A600, makes [+8] of them when the pool's content loads); NPCType, NPCAnimation,
    NPCAnimationList, NPCDrawable, NPCRender are content; PedestrianSpawner, AmbientNavMesh,
    AmbientManager too. proto::LODRenderBehaviour (0x10DEA9F4) only fades between a low and a
    high model (its 0x3D sub 0 handler); it plays no animation.
  - The lab stand-in (template 64A1F50C0C0A1743, object 0x0F582570) DOES carry pose slots: a
    pointer at +0x160 to an Attribute<Pose*> (0x0F582EF0) with an Attribute<choreo::Puppet*> before
    it (0x0F582EE0) - both EMPTY, while free and while Mercer holds it ("attached to Mercer"). The
    earlier "stand-ins have no pose" looked at +0xB0 only (Mercer's place); the slots are there,
    nothing fills them. Behaviours on it: CharacterPedBehaviour, PhysicsBehaviour,
    CharacterIntentionBehaviour (and PedBehaviour, Path, Faction attributes).
  - So the victim's own animation comes from whatever fills that Puppet / Pose - for a real
    pedestrian, its type's animation through the NPC system - and our stand-ins never get it.
    NEXT (planned): find the writer of Attribute<choreo::Puppet*> / of a pedestrian's Pose (the
    NPCType -> NPCAnimation path), then give one lab stand-in its type's animation.
- Toggles restored (`prototype_standin.txt`, `prototype_labpad.txt` removed); Prototype closed by PID.
- READ FROM SOURCE (Query110 - 112), how a body gets its own animated pose in Prototype:
  1. A skinned model gives the object its pose: 0x107E88A0 builds a pure3d::Pose (0x50 bytes,
     0x106DD670) for the skeleton of the object's drawable (0x10818920); a drawable behaviour
     (0x109249C0) makes the object's Attribute<Pose*> (name 0x112834C8) when its drawable's
     skeleton has more than one joint.
  2. engine::animation::PuppetBehaviour (vftable 0x10E879EC; made by 0x1091C400) builds the
     choreo::Puppet (0x460 bytes, 0x10948400) ON THAT POSE (0x1091BC50) when the pose
     attribute is set (its message 1) or when it is switched on, and stores it in
     Attribute<choreo::Puppet*> (name 0x112834F0); then RenderEvaluatePoseMessage.
  3. engine::PoseAnimationBehaviour (0x10E8875C; 0x10921260) adds Attribute<Pose*> and
     Attribute<PoseAnimationController*> (0x112834C0).
  So a stand-in made from the bare pedestrian template has empty Pose / Puppet slots because it
  has NO MODEL (it is not drawn): no drawable, no pose, nothing to build a puppet on. A real
  pedestrian gets its model from its NPCType (the crowd's NPCDrawable / LOD models).
- NEXT (planned, not tried): (a) a read-only survey of the object templates the content manager
  holds in the void that come with a skinned model of their own (soldiers, Blackwatch, the
  infected, story people are full bodies in Prototype, not crowd); (b) a lab stand-in made from one:
  does its pose fill, and animate while he holds it; (c) if so: kept out of Prototype's picture,
  the mirror's people made from it, its joints exported like his, the person in his hand in GTA
  posed by them as the disguise body is.
- READ FROM SOURCE (Query113) + SEEN read-only: content::MetaObjectTemplate (vftable 0x10E334B0):
  +8 its type (MetaObjectFactory<engine::GameObject> for game objects), +0xC the serialized data,
  +0x10 the 64-bit key. 407 templates loaded in the void, 367 of them game objects.
- LAB, Prototype alone (PIDs 8044, 26940, 12208; scratch `lab_templates.py`, `sweep.sh`,
  `body_check.py`; lab files removed after): every game-object template made once through the
  stand-in lab and read for a filled pose. 8 of them crashed Prototype on the making (#26, 56, 74,
  86, 98, 116, 168, 209 - null reads in the engine; skipped and restarted). Five give a 67-joint
  pose: C9C3B566BBAFC904 and 4BAC52BFA176C2D0 with a puppet, 3510A1E05952C246, 4A0EC7423D47DD1D,
  F0E711DFAD7FD232 without. C9C3.. animates on its own (its joints move while it stands: an idle)
  and is drawn as a copy of Mercer (`shots/s31_body_c9_*.png`); the scripted B did not take it (no
  "attached" line). 4BAC.. holds the rest pose, has no health behaviour (not a character). 3510..
  crashed Prototype when made a second time. No civilian with a body of its own is loaded in the
  void: the civilians there are crowd only (and the 11 civilian LOOKS, which do fit the 67-joint
  rig - they are drawn on Mercer as disguises).
- NEXT (planned): a stand-in that is a full body - e.g. the bare pedestrian template given a look
  and a pose the way the disguise gives Mercer one, or C9C3.. (a body that animates) given a
  civilian look - then: does Prototype's grab take it, and does it play its victim animations.
- LAB, Prototype alone (PID 24092, read-only scans; scratch `npc_anims.py`):
  - C9C3B566BBAFC904 is a whole second Alex (PowerWheel, Tendril, Transformation, GrabSelection,
    MotionTree with his fight data, PuppetBehaviour, RenderBehaviour, pose at +0xB0) - not a victim.
  - The crowd's animations, all on the SAME 67-joint skeleton as Mercer (pure3d::Skeleton, 67):
    46 proto::NPCAnimation (0x40 bytes: +8 pure3d::Animation - its 64-bit name +8, frames +0x10,
    fps +0x14; +0xC a pure3d::Pose; +0x10 a matrix palette; +0x14 its slot; +0x1C a
    choreo::AnimationDriver; +0x20 the skeleton; +0x28 a speed - 1.4 walk, 3.5 - 6 run, 0 in
    place), in 8 NPCAnimationLists; 150 NPCInstances made by the pools; 12 NPCTypes (+0x24 the
    instance pool, +0x40 PedestrianSpawner, +0x48 a second template).
  - Every civilian NPCType's +0x20 is the bare template 64A1F50C0C0A1743 and its +0x48 is
    2C1B0873A9B33EF1 (the infected type: a GameObjectTemplateBuilder and E49707986F39078E). Made
    alone through the lab, 2C1B.. is a body WITHOUT physics: TransformationBehaviour,
    PuppetBehaviour, TargetableBehaviour, PrototypeHealthBehaviour, PedBehaviour, SensesInfo - and
    Prototype crashes in its first update (engine +0x660AE2 reading null +0x5C: 0x1043C800, the
    ped update, asks 0x106560A0 for the physics object - none - and 0x10660A90 reads it; the
    sweep's crash #26 is the same). So a Prototype pedestrian looks like TWO templates put together:
    64A1.. (physics, CharacterPed, intention) and 2C1B.. (animation, transformation, health,
    targeting) - a full body with a puppet, which takes a look like Mercer's disguise.
- NEXT (planned): find how the two are put together (engine::GameObjectTemplateBuilder, and what the
  pedestrian manager does with an NPCType's two templates), make one such pedestrian in the lab, give
  it a civilian look, and see whether Mercer's grab takes it and plays its victim animations.
- Prototype crashed on that lab body (PID 24092); lab files removed.
- READ FROM SOURCE (Query115): engine::GameObjectTemplateBuilder (vftable 0x10E861D0) is a template
  made of other templates: its load (slot 5, 0x1090D0B0) reads two lists of 8-byte entries
  (+0x2C, +0x30) and its build (slot 9, 0x1090C460) applies each entry onto the object being
  made (0x10609510). So Prototype puts a body together from templates layered onto one object;
  a civilian's NPCType names the base 64A1F50C0C0A1743 (+0x20) and the body part 2C1B0873A9B33EF1
  (+0x48). Not found yet: the call that layers a template onto an existing object (to put
  2C1B.. onto a stand-in made from 64A1..), and where the pedestrian manager does it.
- READ FROM SOURCE (Query116 - 119): making a game object from a template = 0x103BB4B0 ->
  0x103B9110 -> 0x107F2710 -> 0x107F25C0, which calls the template's build (vtable +0x24);
  a GameObjectTemplateBuilder's build lays each of its listed templates' data onto the one new
  object. The infected NPCType's +0x20 is such a builder WITH A KEY: C9B0D3B7EB8568DA (7 + 30
  entries) - the sweep skipped builders (their +8 is 0).
- LAB, Prototype alone (PID 1656): `C9B0D3B7EB8568DA` made through the stand-in lab = a COMPLETE
  Prototype character: PhysicsBehaviour, MotionTreeBehaviour (fight tree), CharacterMotion,
  PuppetBehaviour, RagdollBehaviour, MotionState, CharacterSolver, HealthBehaviour,
  GrabbableBehaviour, ConsumableBehaviour, RenderBehaviour with an Attribute<render::Drawable>,
  HitReaction, Targetable, FightVariables, Grab, Perception, TargetSelection, AiTree, Walking.
  The scripted B took it: `[standin] #1 ... attached to Mercer; health 20`; no crash. Its pose and
  puppet are empty: its Drawable is empty (no model; a real infected gets its look from its type -
  the NPCType holds a render::DrawableArchetype at +0x14).
- NEXT (planned): give it the type's drawable (find how a Drawable is made from a DrawableArchetype
  and set), then see its pose fill, its puppet built, and what it plays while he holds it.
- READ FROM SOURCE (Query121 - 122): a RenderBehaviour (vftable 0x10E730C8) builds its drawable on
  engine::RenderCreateDrawableMessage (0x10D95CD8, id 7 sub 9; handler 0x10863060): from the
  source model at +0x2C (a render::DrawableArchetype, counted) through 0x107ED5F0 (handle at
  +0x14), with a pose when +0x0C (its Attribute<pure3d::Pose*>) is set; engine::SetCurrentDrawable
  (id 7 sub 3) is the crowd's LOD switch doing the same with a ready handle. DrawableArchetype: +4
  refcount, +8 the pure3d::Drawable, then its box. 0x102EA390 = the engine's counted-pointer
  assignment (cdecl(field*, object): new->slot 0, old->slot 1).
- BUILT: lab command `assign <field> <object>` (prototype_standin.txt) = 0x102EA390 on the game
  thread.
- LAB, Prototype alone (PIDs 12976, 25736; scratch `model_lab.py`, `held_check.py`,
  `grab_then_model.py`): the infected builder body's RenderBehaviour had no model (+0x2C, +0x30 = 0).
  `assign <its +0x2C> <the infected NPCType's +0x14>` + `msg c 10D95CD8 7 9` -> SEEN: handle set,
  pose 67 joints, puppet built, the joints move; an infected man stands by Mercer (picture). The
  scripted B took it: SEEN Prototype's own victim animation - held by the throat, its hands on his
  arm, legs kicking (hips +0.4 m in model space; pictures). A civilian type's model (NPCType 1, a man
  in a grey suit) on the same body: the same. Given the model only once in his grip: rest pose,
  held by the feet - DEAD END, the model goes on at the making.
- SEEN: that body's infected AI attacks Mercer (crouched, closing in; his health 70% -> 50%).
  ai_SetCharacterAIEnabled (handler 0x10371D50, Query127 - 128) sends only
  proto::NoAIStateChangeMessage (vftable 0x10DF6FB8, id 0x2F sub 2, byte +0xC = no AI); sent with
  `msg`: no more `[hurt]` lines, it stayed away, and in his grip it still plays the victim animation
  (picture: the civilian kicking, hands on his arm). go_SetFaction = 0x1028CFF0 (not used).
- SEEN: both bodies answer the same grabbable class (00539AF3...). The infected body's
  ConsumableBehaviour (0x10D97994) has no TransformationDescription at +0x0C and gives 350 at +0x18;
  the bare pedestrian's has its description (counted, refcount +4) and 450.
- READ FROM SOURCE (Query123 - 126): 0x1041E310 spawns from a pool entry; with its flag the
  pedestrian's vtable +0x40 makes the full body (+0x18) - not followed further (the whole-body route
  above needs none of it). The pedestrian manager ([0x11267760]) holds std::vector<proto::NPCType*> at
  +0x5A8 / +0x5AC (12: the infected one and 11 civilians); an NPCType: +0x14 DrawableArchetype, +0x20
  base template, +0x28 its type name (the name in the manager's +0x170 list), +0x40 its spawner.
- MISTAKE: put 2C1B0873A9B33EF1 in a lab list again - Prototype crashed (PID 12976 gone); known
  dead end, not to be made alone.
- BUILT: the people mirror makes WHOLE BODIES (prototype_fullbody.txt, default on): C9B0.. + the
  model of the person's civilian type (the same type whose look a consume leaves; by sex and id) +
  RenderCreateDrawable + no AI + the pedestrian description and 450 in its consume; hidden as
  before. While held, its joints go to GTA as `ServerFrame.posed` ({id, 23 x 9}); GTA poses the held
  ped by them with poseFromGuest (the disguise body's code), GTA's clips stay the fallback. CONTRACT
  and README updated; queries 121 - 128 archived.
- RUN, Prototype alone (PID 26996, the mirror's self-test, scripted B): `person 1000: a whole body,
  the pedestrian type B2F947E6A910B606's model ...: made (... 67 joints)`; hidden in his picture (only
  his hand gripping the air, picture); `free -> held`; `its joints go to the host (23 of them)`;
  read from outside while held: hips 1.5 m over the floor, head 2.1 m, feet 0.6 - 0.9 m up and
  moving. GTA's half: built, NOT RUN.
- NEXT: both games - is the held GTA ped posed by the victim animation (and the consume, the throw
  and the disguise still as before)?
- RUN, both real games (GTA PID 26000; Prototype 4476 -> 8528 -> 4640): (1) the first read of the
  pedestrian types came before Prototype had them (`0 civilian pedestrian types`) and stayed:
  every stand-in bare. FIXED: read again while empty. (2) 12 of 30 `NOT made - no RenderBehaviour`:
  a behaviour does not always lie after its object (seen: before it, or 0x75000 after). The object
  holds std::vector<Behaviour*> at +0x30 / +0x34 (seen: Mercer's 38, a stand-in's 11) - FIXED:
  findBehaviour walks that list (the scan stays as fallback); then 12 of 12 made. The two the human
  held and consumed had been bare-made infected bodies: GTA's clips, and no disguise (no
  description in their consume) - both from (2).
- SEEN, both games: free whole bodies die to Mercer's long attacks (a 16.8 m world ray, strength 5,
  then CauseDamage, then `dead (free)`) - Prototype's own rule for its pedestrians; left as it is.
- SEEN by the human, both games, after the fixes: "its working they seem like they were being
  rigged right when he holds them but his hand was on the chest instead of neck".
- BUILT, not run: a held ped is put where its neck is (GTA's neck bone on Prototype's neck, all three
  ways) instead of hips + feet; `[skel] ped N by its neck: GTA's neck was X m from Prototype's`.
- SEEN by the human, both games, with the neck anchor: "his hand still isnt quite on their neck"
  (it changed little: the log had GTA's neck 0.01 - 0.06 m from Prototype's with the hips matched).
  Captures side by side (GTA `gta_now.png`, Prototype `noaiheld_10.png`): in Prototype his hand
  is at the victim's throat and its hands hold his forearm; in GTA his hand is at the collarbone
  and its hands are up by its head.
- BUILT (GTA, 2026-10-17 12:11), not run yet: `[skel] ped N against his joints: head / shoulder A /
  hand A / hand B ...; GTA's drawn head ...` beside the neck line, to tell GTA's proportions from
  its arm and head posing; scratch `grip_check.py` measures his hand against the victim's neck,
  head and hands inside Prototype at the same moments and grabs the GTA window.
- RUN, both real games (GTA PID 14544, Prototype 14512), steady holds:
  - SEEN (GTA log): the held ped as written against the victim's joints - head 0.04 m, shoulder
    0.04 - 0.05 m, hands 0.06 - 0.09 m; GTA's drawn head 0.04 m. GTA does its part.
  - SEEN (read from Prototype, `grip_frame.py`): the victim's pose is in its own space (+0x1C):
    its neck joint 0.11 - 0.21 m from his wrist through its own matrix, 0.36 - 0.58 m through his;
    its hips 0.40 - 0.45 m over its origin while held.
  - SEEN (`grip_screen.py`, Prototype's published view/proj marked on a GTA grab): every mark
    lands on the GTA ped's matching part (hips, both hands), so camera and picture agree; but
    Prototype's neck joint (36) lands on GTA's collar and its head joint (37) on GTA's chin; his
    wrist on its sternum. Prototype's neck joint is the TOP of the neck (rest: clavicles 1.55,
    neck 1.62, head 1.68), GTA's neck bone (0x9995) its base.
  - MISTAKE (scratch): a script variable `h` overwrote npc_anims' process handle; every read
    failed (one grab lost).
- BUILT (GTA, 13:05), not yet seen: the held ped is put with GTA's HEAD bone (0x796E) on
  Prototype's neck joint, about a neck-length lower than before.
- RUN, both real games (GTA PID 24808 with the 13:05 build, Prototype 14512):
  - SEEN (GTA log): `GTA's head bone was 0.10 m from Prototype's neck (... up -0.08 / -0.10) with
    the hips matched` - the body now goes about a neck-length lower than before.
  - SEEN (`grip_screen.py` with his finger joints, 20 - 34 and 48 - 62, 66, marked): the gripping
    hand's finger joints sit 0.06 - 0.08 m from the victim's neck joint, 0.02 - 0.03 m under it,
    and land on the GTA ped's throat under the jaw; the free hand's finger joints land on his
    drawn hand to the pixel (picture and camera agree).
  - SEEN by the human: "its almost on the neck I think". What is left is GTA's mesh around its
    bones, not the placement.
- NEXT: the throw and the consume from a held whole body with the lower anchor; the 90 deg
  facing of his own ped for non-disguise moves (older).
- SEEN by the human with the head-bone anchor: "it still looks off right now like his hand just isnt
  reaching the neck" (a GTA grab from the side: his hand ends at her shoulder, short of her neck).
- BUILT (both sides, 13:22), not yet seen: the posed row carries **his grip** - the middle of the
  15 finger joints of his hand nearer the victim's neck (20 - 34 / 48 - 62), guest world, cm - as
  3 trailing numbers (rows of 208 or 211). GTA places the held ped so its throat (the middle of its
  neck and head bones, `gta_throatcm.txt` cm to the neck's front, default 7) is on those fingers;
  without a grip, as before. Logs: `[skel] person N ...; his grip goes too (X m from its neck)`
  (Prototype), `[skel] ped N by its neck (its throat on his fingers): moved ...; with the head bone
  on his neck joint its throat would be X m from his fingers` (GTA). CONTRACT and README updated.
- RUN, both real games (GTA 16312 -> 27536, Prototype 23808 -> 27136), the grip build:
  - SEEN (GTA picture): his hand still at her neckline; the log moved the body 0.08 - 0.13 m down
    from the hips matched.
  - SEEN (Prototype's own frame, `frame_pair.py`): his gripping hand is DRAWN curled, about at his
    wrist joint - not where his finger joints are (those lie 0.10 - 0.15 m higher). The grip point
    was taken from joints the picture does not follow.
  - LAB, new `prototype_showheld.txt` = 1 (Prototype draws the held whole body; GTA then shows
    Prototype's victim beside its own ped). SEEN: Prototype draws the victim at its own joints
    (marked through the published camera); no other transform found (`render_xform.py`: only the
    object matrix +0x1C is a matrix; the candidates behind +0x8 / +0xC were not).
  - LAB, new `gta_heldanchor.txt` = c (GTA cycles the held anchors, 1.5 s each), one 12 s hold,
    GTA picture with both victims: hips matched and neck-on-neck draw GTA's body 25 - 40 px higher
    than Prototype's; **GTA's head bone on Prototype's neck joint lies on Prototype's own drawing**;
    the throat on his finger joints came out higher too.
  - MISTAKE (scratch, again): `h` reused in a script (`render_cand.py`) - the process handle; one
    grab lost. Scratch scripts now name it `hd`.
- CHANGED: the grip dropped again (bridge row back to 208 numbers; CONTRACT unchanged from
  72b966a); the held anchor stays GTA's head bone on Prototype's neck joint (default of the lab
  toggle `gta_heldanchor.txt`, 0 / 1 / 2 / c). Both lab toggles in the README. Baseline restored:
  `prototype_showheld.txt` removed; `gta_heldanchor.txt` = 2 for now (to be removed once the
  rebuilt GTA side, whose default is 2, is running).
- RUN, both real games after the rebuild of both sides (GTA PID 27052, Prototype 9744; no lab
  toggles): `ped 532485 in his hand: posed by its own joints from Prototype`, `by its neck (its
  head bone on his neck joint): moved 0.10 - 0.15 m from the hips matched`. Baseline toggles:
  `gta_heldanchor.txt` and `prototype_showheld.txt` absent.
- SEEN by the human: "running while holding someone causes fps drop".
  - READ from the GTA log (the [camera] tick count, 3 s): 63 - 70 fps standing, 41 - 44 running
    empty-handed, 33 - 45 running while holding, 52 - 56 holding while standing.
  - BUILT + RUN: `[perf]` lines in GTA (every 3 s: ms per part of the script tick, avg / max) and
    `[perf] pose` (ms per part of poseFromGuest). SEEN: with someone held the people part took
    9 - 14 ms a tick, 0.3 ms without; the world feed 0.5 - 1.5 ms either way; inside the pose,
    "skeleton" (finding the skeleton, every memory region asked of Windows anew each tick, since
    `regions_` was emptied per call) 5.7 - 6.6 ms, all the rest < 0.1 ms. (Running empty-handed was
    ~60 fps in that run too.)
  - FIXED: regionAt keeps what VirtualQuery said of a region for 1 - 2 s, each region its own time
    (one refresh of all at once gave a 10 - 12 ms tick every second). SEEN after: holding and running
    at 13 - 16 m/s, 11.7 - 14.1 ms a tick (70 - 85 fps), the people part 0.33 - 0.44 ms (max 4 - 5),
    "skeleton" 0.04 - 0.09 ms.
- SEEN by the human: "my dash and air dash arent working", then "the dodge works but air dash and
  glide doesnt" (Prototype 9744, health 3900 of 2700 - overfilled by whole-body consumes).
  - READ from the Prototype log (`[dash] press #N`): from about press #72 on (around a GTA
    restart, Prototype kept running) every air dash peaked at ~5 m/s sideways and gliding capped
    there too; ground dodges unchanged. Not the known low-health rule (health was over full).
  - A fresh Prototype (9744 -> 8296) brought them back. Cause NOT found; second time this has
    happened mid-session. Next time: dump his move/ability state before restarting.
  - SEEN after (log, the next run): air dashes peaking at 14.1 m/s, 13 m above the ground box.
- SEEN by the human: "movement down slopes is bugged again".
  - READ from the GTA log: in that stretch 332 of 404 `[follow]` lines had `ground=?`, the feed's
    open cells 1300 - 2100 of 2240 (avg 1535), the interior count climbing - GTA (-300, -250) to
    (-200, -480), downtown over the metro. GET_INTERIOR_FROM_COLLISION at road cells finds the
    tunnel below, so the cells were left open, his run had no ground to follow and went level.
  - FIXED (world_feed.cpp): a cell is only taken for an interior when its top is >= 2.2 m over
    where one would stand (`kInteriorMinHeight`); less is a step, a kerb or the next stretch of a
    sloped road.
  - RUN, real games (GTA restarted with it, Prototype 8296): 124 of 1280 `[follow]` lines
    `ground=?` (most in the air or on roofs), open cells avg 208. He was not run down that same
    downtown slope again, so that spot is NOT re-seen; the human's verdict is still to come.
- RUN, both real games (GTA 16068, Prototype 16284, the slope build): SEEN by the human: "running
  on slopes works again now and so does dashes and gliding". Log: 5 of 293 `[follow]` lines
  `ground=?`; air dashes peaking 14.3 and 30.7 m/s at 1890 of 2700 health. Settled, his root stood
  1.0 m over GTA's ground in 244 of 275 lines (0.8 - 1.2 for the rest): feet on the ground.
- The human: "go through prototypes implemented features one by one ensure smooth merging. then
  decide whats next". Plan: a pass category by category in the real games (the human plays a short
  list, the logs are read for each), fixes as found, then FEATURES.md brought up to date.
- SEEN by the human (part 1, movement): "the parkour system could still use work its inaccurate on
  some buildings and on some things like bridges it can make him run in mid air. Sprinting into
  civilians isnt working right either".
  - READ from the GTA log of that run: no `[feed] ... over lower ground ..., not dropped` lines (the
    ground box always came down at edges), so running on air is more likely Prototype standing on a
    feed box GTA has nothing at (a 2 m cell's top is the highest thing at its centre: a bridge's arch
    or truss becomes a whole slab, a deck edge reaches up to 1 m out) - not yet seen which.
  - READ from the Prototype log: of 11 stand-ins that went free -> flung, 10 died 7 - 26 m from
    Mercer (not his sprint); no living one near him ever lost health or was flung. A free stand-in
    is teleported every frame to where GTA has its person (prototype_hook.cpp), so anything Prototype
    does to it short of hurting it is undone at once, and GTA's own shove skips mirrored people
    (combat.cpp). The sprint's own volume (CollisionHitAction ahead of him, 1 m, damage 100) reaches
    GTA as `body` 270 times in that run.
  - BUILT, not seen (diagnostics only): GTA `[air] standing on nothing of GTA's ...` (on a box, not
    moving vertically, and 5 rays down find nothing within 0.6 m of his feet: his cell, its top and
    kind) and `[wall] going up at N m/s ...: GTA's nearest wall X m away` (8 rays at chest height
    while he goes up like a wall run). Prototype `[people] person N: Prototype moved it X m off where
    it was put` (a free one, Mercer within 6 m) and `Mercer X m from it; it is Y m off ...`.
- SEEN in the GTA log (`[air]` lines, run GTA 7000 / Prototype 19772): on a curved bridge the
  human walked, his Prototype height stayed 588.3 (level, on the ground box raised to the deck)
  while GTA's deck sloped away under him: his feet 1.4 - 1.7 m over it, `[follow] ground=?`. The
  deck cells are slabs (open underneath: the cell rays pass under the bridge) and `groundAt`
  answered Covered for every slab ("under a roof he stays level"). FIXED (world_feed.cpp): a slab
  is his ground when his feet are no lower than 1 m under its top (`kSlabStandBand`); the `[air]`
  line also says what the grid gives the follow. Built, run (GTA 22652): no `[air]` line, 5 of
  154 `[follow]` ground unknown - but the human did not cross that bridge again; NOT re-seen there.
- SEEN in the GTA log (`[wall]`): of the climbs checked, some 0.03 - 0.5 m from GTA's wall, others
  1.4 - 2.1 m away the whole way up (gta (-742, -376), (-905, -423)). The grid's wall faces come from
  two rays 0.6 and 1.6 m over the street and stand for the whole column. BUILT, not seen: the
  `[wall]` line also gives the distance the same way at street level (set-back facade or not).
- SEEN in the Prototype log (`[people] person N: ...` lines): a stand-in has 20 health; with
  Mercer sprinting 1.1 - 1.5 m from one it lost none and was not moved (the only offsets, 0.3 -
  1.1 m, are vertical and with him 4 - 6 m off). His sprint's volume (damage 100) does not reach
  the stand-ins at all.
- READ (Ghidra, Query129/130, games closed for memory): CollisionHitAction's update (0x100A4BE0)
  sweeps colliders (ravenphysics query 0x10656D90) with a type mask from its track (+0x118, slot
  11) and a global (slot 10, 0x10FF0EC4); a candidate is skipped if collider byte +0x3E has bit 3,
  if it is the owner or the handle at action+0xAC (slot 25), outside the cone (track +0xB4, slot 13),
  or past the most hits (track +0x104, slot 14); slot 24 (0x100A96D0) applies the hit. Track
  +0x11C holds flags (bit 0 target-only, bit 1 -> slot 22, bit 4 damage originator, bit 5).
  BUILT, not seen: the `[fight] swing` line logs the two words (`asks 0x... / 0x...`), to compare
  a fist (hits stand-ins) with the sprint (does not).
- SEEN by the human (GTA 1828 / Prototype 17204): "the npcs dont budge when I run into them but
  mercer acts like he's shoving them". The `[fight] swing` masks: the sprint's damage-100 volume asks
  0x20000000 (bit 29, Pole: lamp posts only); a damage-0 "feels only" volume asks 0x00004080 (bit 7
  CharacterSolverBehaviour, bit 14 PedBehaviour) - the one that finds people and starts his shove;
  footsteps 0x31. And the stand-ins: moved 0.3 - 0.45 m sideways in one tick by Prototype with him
  1 - 1.9 m off, health untouched - then put back on GTA's spot by the next tick.
- FIXED (prototype_hook.cpp): a free, living stand-in Prototype moves 0.25 m or more sideways in a
  tick, away from him, with him within 2.5 m, is `shoved` -> flung: no longer put back until it
  rests, and GTA's person follows it (people_mirror.cpp, as for a blow); a living one not thrown is
  ragdolled 1.2 - 2.5 s instead of 6 s, then gets up as GTA's. CONTRACT (people row, `flung`)
  updated. Built, not seen.
- RUN (GTA 23544 / Prototype 24800, the shove build): `shoved - Prototype moved it 0.26 - 0.55 m
  away from Mercer` -> flung -> free, GTA's person ragdolled and up again. SEEN by the human: "npcs
  are floaty when they are knocked over ... both when punching them and when running into them"
  ("they dont float they are just floaty how they fall"), "jumping under the bridge and landing on
  the street below it makes him go through the ground", "lingering ghost cars in prototype".
  - READ from the GTA log, the curved bridge crossed back and forth: Prototype's height went 578.8
    -> 592 -> 598 -> 603 -> 609 -> 614 while the anchor's vertical offset went -10 -> -40. Downhill
    the follow moves the anchor; uphill he climbed the deck's slab boxes (always built, rounded to
    0.25 m) and the ground box came up to his feet - a ratchet, and the hurdling the human saw.
  - READ from the Prototype log: stand-ins dying 17 - 33 m from Mercer, right after a CauseDamage
    action of their own, launched straight up at up to 80 m/s - pushed out of the feed's solid (far
    tiles' tops are rounded up to 3 m; the ground box is at Mercer's level).
- CHANGED (built, not seen):
  - world_feed.cpp: a slab whose top is nearer the guest's ground plane than the ground under it is
    a deck (`isDeck`); the walkable flood goes by its top, and walkable decks are left to the plane
    like gentle ground, not boxed.
  - prototype_hook.cpp: a free stand-in is never put inside a live feed box (`feedLiftOut`: onto
    its top, logged `put N m higher`).
  - people_mirror.cpp: knocked away (a blow or a shove) the person gets the stand-in's push for
    200 ms (at most 20 m/s, only ever faster), then GTA's ragdoll falls by itself; the every-tick
    velocity and pull towards the stand-in are gone.
  - world_feed.cpp: a vehicle's box is put 0.2 s ahead along its velocity (a bridge number).
  - GTA `[air] in GTA's ground: a surface X m over his feet ...` for the fall-through.
- RUN (GTA 25328 / Prototype 18804): SEEN by the human: "npcs in the distance are still dying too,
  no ghost cars shoves also still dont work I want them to work like in prototype", "jumping on the
  streeet under the bnridge still makes him fall through the street".
  - READ: 168 `put N m higher` lines (the lift works), yet stand-ins still die 11 - 24 m off, two at
    one spot at once, going (0, -5.5, 0); four died free 1.0 - 1.7 m from him without a shove line.
    A new stand-in was made at GTA's spot unlifted. Under the bridge he was on the ground box at
    GTA z 35.5 - 35.8 (feet ~1 - 2 m under the street), the cell a slab, ground "covered": the
    ground under a slab is left to the plane, and the plane was lower (after a jump: the lowest
    ground around).
  - READ (static, the pinned DLL): engine::PhysicsSetLinearVelocityMessage vtable 0x10DA64FC, id 3
    sub 5, word 0 = -1, the vector in words 1 - 3 (its senders at 0x101099B0, 0x1028B41A);
    PhysicsGetLinearVelocityMessage vtable 0x10D957A8 (id 3 sub 6).
- CHANGED (built, not seen):
  - prototype_hook.cpp: the lift out of feed boxes is in settleHostPlace (at the making too); a
    free stand-in put back each tick has its physics velocity read (logged above 3 m/s: `put back
    with its physics going ...`) and set to nothing.
  - world_feed.cpp: the ground under a slab that is not a deck is a column of its own when it is
    0.6 m or more over the plane.
  - prototype_hook.cpp: a knocked-away (flung, alive) whole body's joints go out in `posed` too,
    with `[skel] person N knocked away, T ms on: its head X m over its hips` - does Prototype play a
    fall on it? CONTRACT (posed field) updated. GTA does not pose them by it yet.
- RUN (GTA 17192 / Prototype 4848): SEEN by the human: "shoves and punches now correctly work and he
  can jump under the bridge but sometimes he jumps through it and lands on top", "I suspect the
  shockwave might be killing the npcs", "prototype cars flicker on the gta cars when running across
  them".
  - READ (Prototype log): 152 `put back with its physics going 3 - 6 m/s - stopped` (the build-up
    was real). Stand-ins still died 20 - 27 m off, three at once right after his landing's
    WorldDamage / WorldConeDamage actions, two right after two CauseDamage actions of other owners.
    Knocked away, a whole body's head goes from 0.35 to 0.06 m over its hips in 250 ms and back to
    0.5 m by 1 s: Prototype plays a fall and a getting-up on it. GTA's own landing threw 0 peds.
  - READ (GTA `[wall]`): climbs 1.2 - 2.5 m from GTA's wall, two of over a second with none within
    2.5 m; the street-level ray of the last build measured from the ground box, which drops in a
    wall run: always -1 (useless).
- CHANGED (built, not seen): a slab reaches down to its underside as GTA has it (one ray up from the
  ground under it per open cell; `undersideZ`), not a 1 m guess; Prototype logs `[people] ... hurt,
  ... in the last 0.5 s: <surveyed actions, ms ago, +1C>` for every hurt free stand-in; d3d9 logs
  what is drawn just outside a car stand-in's hidden reach; `[wall]` gives, for every column beside
  him, its box face and GTA's wall that way at his height.
- RUN (GTA 27436 / Prototype 20044): SEEN by the human: "I still sometimes see a yellow car from
  prototype flash in when vaulting across the cars", "some of these buildings still arent perfect
  he sometimes runs facing sideways up certain spots".
  - READ (Prototype `hurt` lines): every far death is the stand-in's OWN CauseDamage (its +1C = its
    own handle), 18 - 32 m from Mercer, none of his actions near; each had been falling between
    ticks (`put back with its physics going 3 m/s`, twice 50 m/s): nothing of the guest's under it
    (far tiles are cut only once measured; GTA's person above the ground box) - Prototype's own
    fall rule killed it. Not his shockwave (GTA's own landing threw 0; his WorldDamage was 141 -
    438 ms before or absent).
  - READ (d3d9 log): drawn 4.2 - 7.9 m from a car stand-in's kept place, at Mercer's own spot.
  - READ (`[wall]` with the box faces): most climbs within 0.1 - 0.3 m of GTA's wall; the bad ones
    are diagonal walls (GTA's wall 0.67 m off at 135 deg while no axis box face is near: he climbs
    the staircase's corners - the sideways run) and faces 0.5 m off where GTA has no wall that way.
  - MISTAKE (mine, harmless here): the velocity messages were sent with the descriptor rebased
    twice (sendRaw rebases itself); worked only because the engine DLL sits at its preferred base.
- CHANGED (built, not seen):
  - prototype_hook.cpp: a free stand-in with no feed box within 0.5 m under its feet is set
    undamageable (engine::SetUndamageableMessage) until it stands on one again; held / flung / dead
    are damageable (Prototype's rules). Logged `nothing of ours under it - cannot be hurt`.
  - prototype_hook.cpp: the car hiding at the draw reads each car stand-in's matrix there (where
    his vault knocked it), not the place of the last people tick.
  - world_feed.cpp: facades - a wall whose normal is over 20 deg off the grid ray is kept (point,
    normal, foot, top), the column's side behind it pulled back 0.8 m, and hits on one plane (20
    deg, 0.5 m) in runs (gaps <= 3.2 m, tops within 1.5 m) sent as one turned 1 m thick box lying
    behind GTA's wall (at most 40, nearest; `facades=N boxes from M hits` in the feed line).
- SEEN by the human: "the grab also grabs random world objects like vases", "he glitches through some
  of the big ones downtown".
  - READ (GTA feed lines): downtown, tiles were waiting in 1,427 lines (up to 17 of the 25, only 8 -
    10 in): fences (60) and facades (24 - 40) went in before the tiles and the 239 boxes ran out.
  - READ (Prototype feed lines, 38k): engine's own objects 0 - 194, 150 - 199 in a quarter of them;
    the total reached the 430 add cap. GTA sorted the set by x before sending and the guest added in
    footprint order, so when the cap hit, which box was left out was arbitrary.
- CHANGED (built, not seen):
  - combat.cpp/hpp: the imitation grab of loose GTA objects is off (`kGrabLooseObjects = false`).
  - world_feed.cpp: up to 320 boxes (was 239), fences 40 (was 60), facades 30 (was 40); the set is
    sent nearest first (ground, cars, then distance from Mercer to each box's footprint); a new rev
    only when the set itself changes.
  - prototype_hook.cpp: pool 420 (was 320); boxes go in in the host's order and are shed from its far
    end, so a short context leaves out the far tiles, not his wall. The cap (430 objects, shed at 470)
    is unchanged. `no room` no longer forces a log line per rev.
  - CONTRACT: the box limit, the order, and facades as turned buildings.
- LAB (new, built): the agent can play-test with nobody at the keys. `gta_goto.txt` = `x y z` puts
  Mercer at a GTA spot (ped moved, anchor re-solved; log `[goto]`); `prototype_labpad.txt` takes the
  right stick too (`... <lx> <ly> <rx> <ry>`; ry +1 = look up); `tools/labtest.py goto|pad|shot|logs`
  (screenshots go to %TEMP%\umlab, never the repo). The human asked for it ("if its easier set it up
  so you can test yourself"); nothing drives the mouse or keyboard, GTA's Story Mode click stays human.
- RUN (GTA 2648 -> restarted / Prototype 12424), driven by the agent with the lab pad, SEEN in screenshots and logs:
  - Feed with 320: 25 of 25 tiles in at Legion Square (was 8 - 10 downtown), 321 boxes placed, 0 no room
    at first; later Prototype's own objects reached 168 and 58 boxes were left out (`no room`), live 262.
  - Sprint across Legion Square into Vespucci Blvd: no `[air]` lines. Wall run at (76, -1021): box face
    within 0.1 - 0.2 m of GTA's wall all the way, over the top at 79.7.
  - Wall run at a scaffolded front (178, -1046): rose to z 67.9 but his wall run ended about z 54 (then
    ballistic, 17.4 -> 6.5 m/s over 13 m) and he fell back to the street; box face 1.0 -> 1.6 m from him. Not explained yet.
  - GLITCH SEEN (the human's "glitches through the big ones downtown"): at (46, -956) he stood half
    inside a stone pilaster of a shop front: `[wall]` box face 1.89 m from him, GTA's wall 0.51 m. The
    feed's wall rays run through the cell's centre line only and found the window between pilasters.
  - Grab with nothing near: `[grab] no car within 1.8 m` (objects no longer looked at). No stand-in
    died; 21 `cannot be hurt` (nothing of ours under it).
- CHANGED (built, not seen):
  - world_feed.cpp: where the centre rays find a wall, two more rays 0.6 m to either side along the
    cell's edge at 1.1 m; the face goes to the outermost hit (they never decide wall or open).
  - prototype_hook.cpp: short of room, a box takes the place of the farthest live box (by the host's
    order), so the far boxes already in cannot keep the tiles he runs into out.
- RUN (GTA 24224 / Prototype 7468, the agent driving; `tools/labtest.py run X Y` steers him at a GTA spot
  from the `[align]` line once a second):
  - SEEN (log): the side rays work: at the pilastered front by (50, -958) the box face is now 1.05 m from
    him with GTA's window 2.41 m - the face stands on the pilasters' line, in front of the glass, where
    before it was 1.4 m behind GTA's wall. He ran up it to z 72.
  - Last session's climbs, for comparison: of 96 sides, 43 within 0.5 m of GTA's wall, 31 more than 0.5 m
    behind it (up to 1.5 m: inside the building), 22 in front.
  - Still behind: a climb at (111, -1087) with GTA's wall 0.1 - 0.3 m from him and the box 1.0 m: something
    juts out higher up; walls are measured at 0.6 - 1.6 m over the ground only. Not chased.
  - READ: Prototype's own objects go between ~15 and ~165 with no people around (its streaming, not the
    stand-ins); at ~165 about 265 boxes fit and ~55 of the 320 are left out (`no room`), the far ones by
    the new order. Max seen 463 (under the shed at 470).
  - A `goto` to street height can drop him into a structure (seen: inside a glass entrance canopy at
    (-120, -880)); pick open ground.
  - Not explained yet: the scaffold wall run that ended about z 54 (see above).
  - labtest `run`: the stick's x is flipped (T_align mirrors: det -1). Steering by the camera's place still
    wanders (Prototype's camera swings while he runs and vaults); a clean repeat of the scaffold run failed.
  - SEEN (log, once): `[air] standing on nothing of GTA's` at (176.5, -1041.6), feet 35.5 over a 28.3 street,
    nothing of GTA's within 3 m under him: a box where GTA has nothing (by the scaffolded front). Next: find
    which box (the slab, a panel or a facade reaching past its cell).
  - Toggles at the end: `gta_goto.txt` and `prototype_labpad.txt` removed; `gta_worldfeed.txt` absent (= on).
- The human: "check all features so far are smoothly implemented then continue on" - "all mechanics from
  prototype that weve implemented so far". A pass by the agent alone, the lab driving (both real games).
- LAB (built, run): `prototype_labgo.txt` (`at X Z MS` / `person MS` / `car MS`) steers in the DLL every pad
  read from his place and Prototype's own camera (the once-a-second steering from outside wandered);
  `labtest.py go at|person|car`, GTA spots converted by a fit to `[follow]` pairs (the turn from the newest
  stretch he moved, the offset from now: a re-anchor only moves it). `[dash]` now measures lab presses too.
  New logs: `[people] his target: ...` (lock-on / auto target as a mirrored id), `[feed] he rests on a box
  ...` (the box under him when it is not the ground).
- RUN, Prototype 18392 / 17040 / 13360 with GTA 24224, SEEN in logs and screenshots:
  - Grab (B): `free -> held`, GTA posed the person by Prototype's victim animation; carried at 7.6 m/s;
    thrown (B): flew ~26 m, dead, and knocked another pedestrian dead on the way.
  - Consume (Y): `held -> consumed`, the GTA person kept as the disguise body. Disguise (d-pad left): the
    consumed man drawn in his place, posed by his joints, walking; d-pad left again: Mercer.
  - Blows (X): a punch killed a civilian, knocked 6 m (Prototype's rule), GTA's ped went down dead.
  - Lock-on (LT): `his target: person 513878` - the one he walked to.
  - Wall run up the scaffolded front (178, -1046) to the roof at 73.5 this time (not repeated: the stop
    at ~54). Jump, air dash (A in the air with RT: 16.6 -> 18.1 m/s sideways, 13.6 m up), glide (-3 m/s
    down, 10 - 14 m/s along), landing 31.8 - 36.5 m/s with GTA's shockwave.
  - Claws (d-pad up) and armour (d-pad down) on, drawn in GTA; claw swings sent (damage 52/32/38).
  - First grab of a GTA session: one 73 ms tick (the skeleton chain is found once). Not fixed: once.
  - A 22 m "ledge" at Legion Square was a palm crown (GTA has it there); no phantom box in a 7-run sweep.
- FOUND and fixed (built): a walk-up nudge (0.3 m) counted as a shove and GTA's person went down - the
  shove now also needs him at 6 m/s or more (prototype_hook.cpp, `kShoveSpeed`).
- FOUND and fixed (built, GTA not restarted yet): standing 1.14 m inside a raised lawn at (-50, -900) for
  good - GTA's probe is trusted within 1.0 m and the grid's "buried" only began past 1.2 m; it begins at
  1.0 m now (movement.cpp).
- LAB (built, GTA not restarted yet): `goto` uses GTA's ground there; `gta_spawn.txt` (`car [model]` /
  `ped`) puts a parked car or a pedestrian 6 m in front of him (night streets had nobody to test on).
- Not done this pass: car grab / throw / vault (no car came within reach; the human saw them work before),
  GTA damage to him, thermal vision (known to break the picture).
- RUN (GTA 16172 / Prototype, the new GTA build; the agent driving):
  - SEEN (log + frame): the buried fix - put 11.5 m low on the raised lawn at (-50, -900), he came up to
    root 41.9 over ground 40.9 (feet on the grass; before: stuck 1.14 m in it).
  - SEEN: `gta_spawn.txt` car -> a parked Blista; grabbed (`free -> held`, overhead in the frame), thrown,
    `blew up where it came down`. Vault: from a 15 m run-up he went over the car and on onto a wall (4
    frames, no Prototype car drawn); from 4 m he stopped against its side.
  - SEEN: the shove at 6.8 m/s: `shoved` -> flung -> free (alive). Walking up no longer shoves.
  - FEATURES.md brought up to date with this pass (grab, carry, throw, consume, disguise, blows,
    lock-on, cars, vault: done [run]; loose objects: open, the imitation is off).
  - Toggles at the end: lab files removed (`prototype_labgo.txt`, `prototype_labpad.txt`, `gta_spawn.txt`,
    `gta_goto.txt`); `gta_autostart.txt` back to the script's path.

## Session 2026-10-18b - Prototype's own throw, the powers (Prototype alone; GTA was closed)
- Both games had closed on their own before this part (`prototype_headless: detaching`). GTA's Story Mode
  is the human's to pick, so everything here ran with Prototype alone (`Start-Bridge.ps1 -SkipGtaLaunch
  -NoStoryModeWait`, PIDs 26224, 19020, 6700, each closed by PID) and the people self-test.
- READ (strings): the throw speed is move data (ThrowTrack properties; RunningThrow, ThrowCharged,
  ThrowLongRange, MuscleMassThrowIncrease), not a number in the code - so it was measured instead.
- SEEN (log, Prototype alone, a whole-body made-up person): a throw went from z -3.0 at 31 ms to -25.8
  at 781 ms - ~30 m/s along the ground, 3 m/s up slowing ~3.6 m/s^2, landed 92 m off; charged (B held 2 s)
  ~35 m/s, 154 m. The guest's 40 ms samples ran 23 to 38 m/s around that (`[people] person N thrown, M ms
  on: ...`, new).
- BUILT, NOT RUN IN GTA: GTA's thrown ragdoll takes the stand-in's velocity, measured as distance over
  time (60 ms, then every 150 ms), every tick until GTA's body loses half the speed it was given (hit
  something) or the stand-in drops under 6 m/s (came down), at most 4 s; the 28 m/s launch is only the
  fallback for a stand-in that does not fly (people_mirror.cpp). Log: `[people] ped N thrown, M ms on:
  at the stand-in's own speed`, `... hit something of Los Santos`, `... the stand-in came down`.
  CONTRACT and FEATURES say so.
- SEEN (Prototype's own menus, screenshots in %TEMP%\umlab): Y = special, X = attack; Groundspike = Y with
  claws; Tendril Barrage Devastator = in critical mass hold Y + B; every power is acquired on this save.
- FIX (guest, built and run): the self-test's made-up people were "cannot be hurt" (no feed under them in
  the void); with `prototype_peopletest.txt` on they always can be.
- SEEN (log + frame): a Devastator (Y + B with claws, health 3234 of 2700) killed 5 made-up people within
  8.6 m by Prototype's own WorldDamage / WorldConeDamage on their handles; health 3234 -> 2834. Bodies cut
  in half stay in Prototype's picture; no `left behind` line - whether they reach GTA's frame is NOT seen.
- SEEN: Groundspike does nothing to a stand-in, locked on or not: the move plays, no spike is drawn, its only
  damage is rays straight down 1 m at his feet. NOT the cause (new diagnostic, `[people]   ...'s collision
  state`): the target answers engine::CharacterQueryCollisionStateMessage (0x10D946B4, id 0x10 sub 2) like
  he does - byte 1, contact on the floor at 600. READ (Ghidra Query131-133): GroundSpikeSpawnClusterAction
  -> 0x100CFF30 scatters spikes at random angles / radii from its track around a master spike
  (GroundSpikeMasterBehaviour, made by a factory, 0x10294D20); the Devastator's spike goes to the
  target's contact point (0x100B5800). NEXT: where the plain Groundspike puts the master (a guess: it
  looks for world-static ground, and our floor plane / boxes are not that).
- Toggles at the end: `prototype_peopletest.txt`, `prototype_heal.txt`, `prototype_labpad.txt`,
  `prototype_labgo.txt` removed; GTA folder untouched except the new gta_bridge.asi.
- NEXT: the human starts GTA (Story Mode) - check a throw's flight in Los Santos and whether claw kills leave
  halves in his picture; then the Groundspike master.

## Session 2026-10-18c - Groundspike on our ground (Prototype alone; GTA closed)
- READ (Ghidra Query134-137, games closed): susceptibleTo* is a per-character table (+0x3C GroundSpike);
  `groundSpikeCollisionName` is a property name only read through the data system; the master spike is a
  factory-made GameObject, its update makes it Mercer's auto target (SetAutoTargetMessage).
- BUILT (guest): GroundSpikeSpawnClusterAction slot 5 (vt 0x10DA1604, 0x1002F3B5) joins the fight survey:
  `[fight] GroundSpikeSpawnCluster ... +28 <master> (pos); +2C <target> (pos)`.
- SEEN (Prototype alone, PIDs 16584, 24164, 16348, 18888, 19016, 23956, each closed by PID):
  - Manhattan's street (void and floor off for the test): `+2C` = the stand-in, master 4.5 m under the
    street (contact 15.0, master 10.5); two made-up people killed by WorldConeDamage, thrown 80 m/s up.
  - The void: `+2C` none, master at the person's height, no spike, nobody hurt. Collision state of the
    target: word 10 is the surface material (Manhattan 4, our floor 6); floor material 4 (new lab form
    `prototype_floor.txt` = `600 4`) and a ground box (`prototype_box.txt` ... `g`) both still give no
    target - Prototype's probe does not see our colliders at all.
  - The master's cones: 17 m long, ~20 deg, vertical - from 4.5 m down they cover a person above; from the
    person's own height they miss one 0.8 m aside.
- BUILT AND SEEN (void): a cluster with no target gets the free stand-in within 2 m of its master, and the
  master is put 4.5 m under that stand-in's ground (its own collision-state contact). Spikes rose, the
  stand-in was lifted 2.7 m, killed by Prototype's WorldConeDamage, 15 EP (frame %TEMP%\umlab\void_gs4.png).
  One press of three started no cluster at all (a master appeared, no cluster) - not explained.
  `prototype_spiketarget.txt` = 0 turns the adapter off.
- Toggles at the end: `prototype_floor.txt` 600, `prototype_voidworld.txt` `0 16 1200` (baseline);
  `prototype_box.txt`, `prototype_peopletest.txt` and the lab files removed.
- NEXT: GTA (the human picks Story Mode) - throw flight, Groundspike and the Devastator on GTA's people,
  and whether impaled / cut bodies show in GTA's frame.
- COMMIT: README line endings put back (the Groundspike commit had rewritten them); net change vs before: the three toggle rows.

## Session 2026-10-19 - the throw, the Devastator and Groundspike in Los Santos
- SEEN (GTA PID 8464 story mode, Prototype PID 7604; both since closed): a thrown person flies at the
  stand-in's own speed - `ped 649044 thrown, 63 ms on: at the stand-in's own speed, (-0.8, 34.4, 3.3) m/s`,
  then `hit something of Los Santos 641 ms on (0.0 of 25.1 m/s); GTA's from here`; the person died.
- SEEN: consuming GTA's people filled critical mass (health 2700 -> 3022 -> 3344); Y + B (Tendril Barrage
  Devastator) then killed 3 of GTA's people up to 16.5 m away, tendrils in the frame (%TEMP%\umlab\dev2.png),
  66 EP, critical mass spent.
- SEEN, FAILS: Groundspike on GTA's people. Locked on to one, the master spike appears ~3 m ahead of him
  (new log: `his auto target 000C0779 is at (-1.9, 601.0, 1.7), 3.0 m from him`) and no
  GroundSpikeSpawnCluster line at all - Prototype's no-target way, before the adapter can act. READ
  (disassembly): 0x1005E9B0 after the collision-state query is only a physics-handle check, not the cause.
- BUILT AND RUN, NOT SEEN FIRING: a stand-in put back while its physics goes over 8 m/s (thrown out of one of
  our boxes) cannot be hurt for 1 s; a put over 1 m restarts its velocity sample. And the auto-target log above.
- Toggles at the end: gta_spawn.txt, gta_goto.txt, prototype_labgo/labpad/heal.txt removed; floor 600,
  voidworld `0 16 1200`, gta_autostart = the script path (baseline).
- NEXT: Ghidra (games closed) on who decides the Groundspike master's spot and target; then GTA again.
- READ (Ghidra Query138-142, games closed): the master spike runs moves of its own - GroundSpikeSpawnCluster /
  AnimateClusterRadii / ClusterDescend tracks, gated by GroundSpikeTestStateCondition (slot 9, 0x100CF4A0:
  asks the spike for shard list / shard movement / descending, state at +0xC) and
  GroundSpikeParentConditionGroupCondition (slot 9, 0x100CF6D0: asks the spike for its parent, tests child
  conditions on it); both thiscall, ret 0x10. The master's handler (0x1006F770) takes message group 0x30;
  its update (0x1006F300) makes it the parent's auto target. No Groundspike fight data in plain text in
  the archives. The cluster hook logs on entry, so in GTA the cluster action was never entered.
- BUILT (guest, log only): `[fight] Spawn` (fight::SpawnAction slot 5, 0x10E2E0B0 -> 0x105B1BC0) and the two
  conditions' answers when they change (`[fight] GroundSpikeTestState ... yes/NO`,
  `[fight] GroundSpikeParentConditionGroup ...`).
- SEEN, FIXED: with no controller on, Prototype never read pad 0 (`xinput calls=0` all session): its poll
  (0x10649D90) asks XInputGetCapabilities first and skips XInputGetState when that fails, so neither GTA's
  forwarded input nor a lab script reached him. BUILT AND SEEN: the capabilities import (IAT 0x1133237C) is
  hooked too; with no pad 0 the guest reports a plugged-in gamepad once the host or a lab script wants the pad,
  for the rest of the session, and a neutral state under the host's / script's input
  (`[pad] no pad 0 plugged in: the bridge's own pad 0 stands in ...`; xinput calls then rise, scripts run).
- SEEN (GTA PID 23004 then 23424, Story Mode clicked by the agent with the human's leave; Prototype PIDs 19588,
  24384, 24232, 12744, 21344, each closed by PID): Groundspike's master spike runs its own fight graph. The
  cluster is the `Bank` entered when group "Mercer's class name 8BC584E0" OR group "his variable 568ECFCB = 3
  and class 3EFE744A / 9FD6414D" holds (`[fight] near the groups ...` dump; RTTI names). In the void (a
  Prototype never linked to GTA) that bank's group answers yes and the cluster starts, 3 of 3 (2 with the
  adapter killing the made-up person). In GTA its groups are never asked: the master stays ~1-3 m ahead,
  the other variant groups say NO (normal), no cluster. A Prototype that had been linked to GTA failed the
  same way in the void after GTA closed (4 of 4); feed off (`gta_worldfeed.txt` 0, 0 boxes) still failed -
  so not the boxes alone. The master's own check (variable A288D093 vs 2) runs the same in both.
- BUILT (log only): Groundspike condition answers, the conditions inside the groups (hooked by their vtables
  as they are found), and a one-time RTTI dump of the Groundspike graph near the first group.
- NEXT: log every condition list of the Groundspike graph (0x105A7BF0, filtered to that graph's memory)
  with its answer, in the void and in GTA, and take the first one that differs.
- Toggles at the end of this part: gta_worldfeed.txt, gta_spawn.txt, gta_goto.txt removed (feed back on).
- BUILT: every condition list of the Groundspike graph logged with its answer (inline hook on 0x105A7BF0,
  prologue 53 55 56 8B 31, filtered to the graph's memory); all Groundspike logging now behind
  `prototype_spiketrace.txt` = 1 (off by default; the hooks only pass through).
- SEEN, CORRECTS THE ABOVE: Groundspike's failure is NOT GTA's. A Prototype never linked to GTA, alone in the
  void with a made-up person locked on, failed 0 of 12 presses over two instances (tracing on and off), while
  an earlier fresh instance did 2 of 2 and 10-18c 2 of 3 - intermittent, with the same pad script. The traces
  of the void and of GTA are identical line for line. What separates success from failure: on success the
  master spike appears AT the locked-on person (0.2-0.5 m past them, 1.4-1.8 m from him) and the cluster's
  bank is entered; on failure it appears ~2.6-3 m ahead (the no-target spot, as in every GTA try) although
  `his target: person N` holds, and the master's own TargetingCondition goes yes -> NO. So the master does not
  take (or keeps losing) Mercer's lock-on target. Not explained; CIRCUIT BREAKER: same failure well past 3
  times - stopped here.
- SEEN (frame over GTA's loading screen, %TEMP%\umlab\gm_small.png): an impaled stand-in (spikes, person)
  composited into GTA's window - Prototype's impaled bodies do reach GTA's frame.
- NEXT (Groundspike): read where the master takes its target and its spawn point (who sends the master its
  target; the TargetingCondition / TargetAngleCondition on the master, TargetAngle +0xC = -pi, mode 2) -
  Ghidra with the games closed; then test with the person at several distances / angles.
- Toggles at the end: prototype_peopletest / labpad / spiketrace removed; floor 600, voidworld `0 16 1200`.
  GTA closed (PID 23424); Prototype left running alone.
- READ (Ghidra Query143, games closed): ai::TargetingCondition (0x102158F0) sends GetTargetMessage to whoever it is
  asked about (+0xC = else the auto target, +0xD = wanted); ai::AutoTargetingCondition (0x10215C30) the same with
  GetAutoTargetMessage; the master's update (0x1006F300) makes it Mercer's auto target once. TargetDistance /
  TargetAngle / Targeting / AutoTargeting slot 9 are all thiscall, ret 0x10 (capstone).
- BUILT (log only, behind `prototype_spiketrace.txt`): those four tests hooked, logged per instance for 2.5 s after
  each Y (`[fight] target check ...`).
- SEEN (Prototype alone, PIDs 3568 void, 20996 street, each closed by PID): his Groundspike asks TargetDistanceCondition
  on him (+0xC 2.0 m, mode 4): target within 2 m = the master on the target, else ~3 m ahead. The earlier
  "intermittent" results: the made-up person drifted from 1.2 to 5.5 m over the presses. But even at 1.2 m the void
  failed. A/B with Manhattan's street (void and floor off): there Prototype puts the master 4.5 m under the street
  (y 10.5), the master's SupportingSurfaceCondition says NO, then TargetingCondition & ReactionReceiverIsTarget,
  ClassName 8BC584E0 on him, cluster (+2C = the person), cones. In the void the master stays on our floor:
  SupportingSurface yes, that branch is never taken.
- BUILT AND SEEN (void, PID 13716): GroundSpikeMasterBehaviour update hooked (vt 0x10D95E0C slot 4, thunk 0x10023CD6,
  ret 8); in its first second a master not under his ground is put 4.5 m under it (his collision-state contact),
  every update, because our solid floor pushes it back up (`[fight] Groundspike master ... put 4.5 m under it`).
  SupportingSurface then NO, ClassName 8BC584E0 yes, cluster started; 4 of 4 presses with a person present killed
  them (WorldConeDamage), the body cut up in the frame (%TEMP%\umlab\gs_void_small.png). The cluster adapter now
  looks for the person at his height when the master is already under the ground.
- SEEN IN GTA (GTA PID 20264 story mode, Story Mode clicked by the agent after `idle` 125 s, second click took;
  Prototype PID 22312 started by the plugin; Legion Square): 3 presses, 3 masters sunk, 3 clusters. Person 147286
  (walked to, 1.4 m) lifted 1.5 m, killed; ped 18274 (~6 m, not walked to) pulled 3 m in and killed (GTA's log:
  `ped 18274: killed by Mercer (flung)`); person 129377 removed by GTA ("no longer listed") before its fate showed.
  Spikes in GTA's frame (%TEMP%\umlab\gta_gs1_small.png, gta_gs3_small.png). OPEN (seen): the compositor cuts the
  spikes into rectangles near walls - a patch of spike over a wall by the health bar and a straight vertical edge.
- NEXT: the compositor's occlusion on tall, thin Prototype geometry (the spikes); then the open mechanics (jolt guard
  firing, upper floors, thermal vision, water, interiors).
- Toggles at the end: prototype_labpad / labgo / spiketrace / peopletest removed, gta_spawn / gta_goto removed;
  floor 600, voidworld `0 16 1200` (baseline). GTA (PID 20264) and Prototype (PID 22312) left running.
- COMMIT: Groundspike works on our ground and in GTA - the master spike buried as Prototype does on its own ground;
  target-test tracer; FEATURES / README rows.

## Session 2026-10-19b - Groundspike's spikes through a wall (compositor)
- SEEN (GTA PID 20264, Prototype PID 22312; both windows captured in the same Groundspike): Prototype's own frame
  has the whole spikes; GTA's composite cuts them correctly at the wall and pillars in front, but in a rectangle
  at the top left (the health bar's corner) spike and smoke showed through the wall. `hostdepth` view: GTA's depth
  there is the wall, nothing missing. READ (guest, composeAndPublish): every extra pixel in kHudRect (x 2-48 %,
  y 3-20 %) got depth 0 - the first cut's rule, kept next to the measured HUD channel for keyed-only halo
  pixels - so effects and near meshes there were always in front.
- FIX (guest): in that corner, depth 0 only where no effect drew (blue channel 255); the HUD's own mirrored
  pixels keep 0, effects and near meshes Mercer's nearest depth (what CONTRACT already said; its row now says
  how the corner works). Rebuilt with GTA running (autostart 0 -> restore; Prototype PID 22312 closed by PID,
  the plugin started PID 21616).
- SEEN: the composite now matches Prototype's frame (%TEMP%\umlab\fix3_gta_small.png vs fix3_proto_small.png):
  spikes, smoke and debris over Los Santos, the wall in front hides what is behind it, no rectangles. Left:
  where the health bar crosses a spike, the bar's pixels carry the spike under them (once, a dark strip).
  Also seen: GTA's minimap writes near depth, so Prototype's debris in that corner is hidden by it.
- Toggles at the end: proto_compositor.txt `guest_reproject` (switched to hostdepth / mercerdepth for
  captures and back); prototype_labpad.txt removed. GTA and Prototype (PID 21616) left running.
- COMMIT: extras in the HUD's corner keep Mercer's depth when an effect drew there.
- SEEN IN GTA (same run, Legion Square): B by a spawned GTA ped took her (`free -> held`), the first X killed her in
  his hand (`dead (held)`), then she was flung; with claws on she was cut in two and both halves lay in GTA's frame
  (%TEMP%\umlab\hold2_small.png, lockcar_small.png). LT by a spawned GTA car (walked to with labgo `car`):
  `his target: car 302127`, Prototype's green brackets around it in GTA's frame (lockcar2_small.png). A first try
  by the wall failed: the lab walk stuck on the wall at 5.8 m and B grabbed nothing.
- COMMIT: FEATURES - strike the held person, lock-on on cars, halves in GTA's frame.
- SEEN IN GTA: thermal vision (D-pad right, lab pad) - Prototype's frame turns dark blue (0x0A0E2A), the extras find
  it as the background and key it out, so GTA's picture stays whole; Mercer (orange) and the debris (blue) are in
  thermal colours over Los Santos (%TEMP%\umlab\therm_gta_small.png / therm_proto_small.png). GTA's world and people
  stay normal - not 1:1; a GTA-side thermal pass is a design decision for the human. Thermal switched off again
  (background back to 0x000000).
- FEATURES: critical mass marked seen in GTA (from this session's first run: consumes 2700 -> 3022 -> 3344, spent by the
  Devastator); adrenaline surge still not seen.
- Toggles at the end: all lab files removed (prototype_labpad / labgo, gta_spawn / gta_goto); proto_compositor
  `guest_reproject`; thermal off. GTA (PID 20264) and Prototype (PID 21616) left running.
- NEXT: thermal in GTA needs the human's call; then water, interiors, upper floors, the jolt guard, adrenaline surge.
- DECISION (human, 10-19): thermal vision stays as it is - no GTA-side thermal pass.

## 2026-10-19c - Water: GTA's sea through Prototype's own water manager

- READ (Ghidra Query146/147, games closed): the water manager 0x11264740 is a
  `proto::WorldTriggerCollisionCallback` (made by 0x103B5040, 0x3C bytes). A contact with a water trigger
  volume (0x103B5600) adds a 0x38-byte record per object: +0 handle, +4 the volume's size, +8 depth,
  +0xC..+0x20 the volume's box (+0x1C its top = the surface), +0x28 kind (0 water, 2 kill volume), +0x2C
  updates since the last contact, +0x30 entered, +0x34 splash state. The per-frame update (0x103B51B0, from
  the game update 0x104E45C0) computes the depth, plays the water reaction once on entry (0x103B4DE0, a
  ReactionScriptedEvent; again every frame for the player deeper than 8 m, a person or car that deep dies),
  the splash (0x103B4A50), and drops a record two updates after the last contact.
  DistanceFromWaterSurfaceCondition (0x1009E6D0) reads +8 through 0x103B5980. Room for 50 records (seen).
- NEW (guest): `runWaterJob` stands in for the contact while his feet are under the host's surface: adds his
  record (kind 0, a 400 x 100 x 400 m volume whose top is the surface, tagged in the word nothing reads) or
  refreshes it every frame; logs every record (Prototype's own too) and his depth. `prototype_water.txt`:
  absent = the host's water, `off` = none, a number = lab water at that y.
- NEW (GTA): `fillWater` -> `ClientFrame.water_y` (cm, Prototype y) from GET_WATER_HEIGHT at his feet.
  CONTRACT (channel row + water field), README (prototype_water.txt; prototype_box.txt `m<hex>`), FEATURES.
- SEEN (Prototype alone, lab water): standing 1.5 / 3.5 / 10 m under it nothing happens (his record is there,
  depth 0.85 / 2.65 / 9.15, entered, splash); a jump (lab pad A) -> he comes down in it and Prototype leaps
  him out, again and again, with its splash rings and spray (%TEMP%\umlab\water_jump_sheet.png), 583 m
  along -z before the water was switched off - the same as in its own sea ("Below everything is the sea at y ~ 0", above).
- SEEN IN GTA (GTA 17364, Prototype 18120): gta_goto `-1540 -1420 8` (over the Vespucci sea) -> `GTA's water
  under Mercer: surface at GTA z 0.00 = Prototype y 592.15`; he fell in, sank 1.9 m, Prototype leapt him out
  again and again along his facing over Los Santos' sea (%TEMP%\umlab\gta_water_sheet.png), ~300 m, until he
  came down under Del Perro pier, where GET_WATER_HEIGHT said no water (water in the picture, his feet 1.4 m
  under it on the sand). FIX (built): the GTA probe also asks from 1 m over his feet and then probes down
  through all water, and logs which one answered.
- SEEN IN GTA (GTA 21712, Prototype 22664, the new probe): same drop; `its water height over his feet`, then `a probe
  down through all water` took over where the first went quiet - water stayed found along his path. He leapt the
  same ~300 m and came to rest under Del Perro pier with his feet 0.6 m under the surface on the sand: there the
  leap does not start (Prototype's own rule: too shallow for the depth it measures from his body).
- OPEN (compositor): there GTA's picture did not show him though the matte had him (%TEMP%\umlab\gta_pier_*_small.png).
  depthdiff: GTA's depth ~1.6 m over the lower frame, his ~4.7 m - Prototype's camera sat at the waterline (GTA z 0.7,
  calm surface 0.29), so GTA drew its half-under-water view, whose under-water part has near depth and covers him.
  Not water's fault; it needs a rule for GTA's waterline view.
- Toggles at the end: proto_compositor.txt `guest_reproject` (matte / hostdepth / depthdiff for captures and back);
  gta_goto.txt consumed; prototype_water.txt absent (= the host's). GTA (PID 21712) and Prototype (PID 22664) running.
- COMMIT: water - GTA's sea through Prototype's own water manager (ClientFrame.water_y).
- DECISION (human, 10-19): leave the waterline case as it is - "he wont be in the water much so its not a big issue".

## 2026-10-19d - Interiors: a 24/7 store

- SEEN IN GTA (GTA 21712): gta_goto `25.7 -1347.3 29.5` (inside the Strawberry 24/7) - GTA draws the store and
  its clerk, Mercer composited cleanly in it (%TEMP%\umlab\gta_store_small.png). Lab pad walk + jump
  (gta_store_walk_sheet.png): he stops at the counter, but each jump takes him up through the ceiling and the
  camera comes out over the roof. GTA log: `his cell (0, -153) is a column with a wall, top 35.51` - his
  cell inside the store was a solid column from the street to the roof, so Prototype had him inside a box
  and his jump became a run up it.
- CAUSE (diagnostic `[feed] a wall under a top ...` and `[interior] at his feet ...`):
  GET_INTERIOR_FROM_COLLISION answered 0 for every cell of the store, and 0 even at his feet in Michael's
  house; GET_INTERIOR_AT_COORDS found the store (33282), ready 0 right after the teleport, ready 1 a moment
  later. So the store's floor cells were judged by rays (the counter, the back wall) -> columns. A second run
  after the first fix attempt (interior wins over a wall within one visit) put him on the roof again: the
  cells were judged before the interior was ready.
- FIX (GTA, built): a cell under a room-high top is an interior when GET_INTERIOR_AT_COORDS finds one that
  IS_INTERIOR_READY (or the collision query answers); while the interior is still loading the cell waits up to
  8 s with no verdict (all sides looked at again); an interior verdict beats any wall ray. Cost: the box is
  coarse (around Michael's house ~500 cells), so a tall wall inside it is left open under its top too.
- Third run (still him on the roof after a straight jump, %TEMP%\umlab\gta_store_boxes2_small.png): the floor held
  now, but a jump from the shop floor (z 30.4) went through the 1 m slab under the roof (top 34.75) and he stood
  on the roof, GTA hiding the roof because he was still in the shop's room. The ray up had not found the
  ceiling. FIX (GTA, built): an interior's top reaches down to 4 m over the street beside it (about 3 m over
  the shop floor; at most 6 m thick).
- SEEN IN GTA (GTA 14400 -> new run, Prototype under it): straight jump (lab pad A) - up to the ceiling and
  back onto the shop floor (gta_store_jump2_sheet.png); walking into the back wall and the shelves and
  jumping twice - he stays in the shop and lands on its floor each time (gta_store_walk3_sheet.png). Left:
  an interior's own walls, shelves and counter are not colliders (its ground level is open by design), so
  he walks through them, and Prototype's camera swung out through the back wall for a moment.
- Diagnostics kept: `[interior] at his feet ...` (when the answers change) and `[feed] a wall under a top ...`
  (cells within 6 m of him, once each).
- COMMIT: interiors - interior cells by GTA's interior box once ready, wait while loading, a storey-high top.
- COMMIT: FEATURES - the Interiors row (left out of the commit above by a failed edit).

## 2026-10-19e - Target switching seen in GTA

- Upgrade menu: not touched - the human closed it on 10-06 ("not needed", Select swallowed, baseline `1`);
  `prototype_disable_select.txt` still reads `0` from the 10-06 look and is left as it is.
- Interior walls inside a shop: left for later (world fidelity, not a Prototype mechanic).
- SEEN IN GTA (Legion Square, gta_goto `195 -934 30.7`): two GTA people spawned (gta_spawn `ped`, him turned
  between them) - the first try they had walked out of the mirror's 25 m before the lock. Second try, lab pad
  `0 6000 LT` with right-stick flicks at 1.5 s (right), 3 s (left), 4.5 s (left): `his target: person 38521`,
  then at the left flick `his target: person 529427`; the other flicks changed nothing. Prototype's own
  target switching on GTA's people.
- COMMIT: FEATURES - target switching in GTA.
- SEEN IN GTA (same place): LB on the ground with the stick (lab pad) - no dodge: `[dash] press #1 ... sideways 4.3
  m/s before, peak 4.8`, and held 200 ms it opened the power wheel (gta_dodge_sheet.png). LT + A + stick left -
  his combat stance, then a quick sideways leap onto the low wall beside him, landing dust
  (gta_dodge2_sheet.png): Prototype's own move; not checked that it is the DiveRoll action by name.
- `[pad] last second: buttons 0x0002` (d-pad down) twice before the lab scripts: that line reports the real pad 0
  (an RT press shows earlier too) - a controller was touched, not the bridge.
- COMMIT: FEATURES - dodge seen in GTA.
- FEATURES: evolution points marked seen in GTA (66 EP from the Devastator on GTA's people, 10-19 entry above) - docs only.

## 2026-10-19f - Adrenaline surge

- Both games closed by PID (GTA 13332, Prototype 11072) for Ghidra; gta_autostart.txt backed up to
  %TEMP%\umlab\gta_autostart.txt.bak (unchanged).
- READ (Ghidra Query148/149): the surge's properties belong to proto::PrototypeHealthBehaviour (vtable
  0x10DE9080; the property table 0x102C4030): +0x1F4 adrenalineSurgeThresholdHealth, +0x1F8 HealthOnEntry,
  +0x1FC UndamageableTime, +0x208 minTimeBetweenAdrenalineDevastators, +0x20C lowHealthThreshold, +0x210
  adrenalineSurgeUnlockable. Its health-change slot (0x102C2A50): owned (0x105793F0 on +0x210) and health
  <= threshold -> +0x1F0 surging, invulnerable count +1, timer +0x200 from 0, health set to HealthOnEntry; the
  update slot (0x102C2DE0) ends the invulnerability after UndamageableTime. Stealth consume / Patsy
  strings found (StealthConsume, StealthConsumeFast, stealthConsumeUsable/InRange, patsyCreate...) - not read yet.
- NEW (guest, diagnostics): `[surge]` lines - his surge settings once, and when the surge starts and ends.
- SEEN (Prototype alone): `from health 300 (11% of 2700), health on entry 200, undamageable 1.8 s, 22.5 s
  between its devastators, needs unlockable 0x00000015; GTA's damage stops at 270`. prototype_heal.txt 10 ->
  `ADRENALINE SURGE on (health 200 of 2700)`, regenerated to 311 -> `adrenaline surge off`. The save owns it.
- So GTA's damage (floor 270) can reach the threshold (300) through the same ApplyDamage path [read, not seen
  from GTA damage]. Not 1:1 after it: at 200 he is under the floor, so GTA cannot hurt him further (death is
  out by design).
- COMMIT: adrenaline surge diagnostics; FEATURES.

## 2026-10-19g - Stealth consume (looked at)

- SEEN (Prototype alone, PID 3984, since closed by PID): prototype_peopletest 1, B + Y consumed person 1000,
  d-pad left -> `he passes for 8BA528A9AE0DB067 (a civilian: a disguise)`; the next made-up person 1100, B ->
  `free -> held`, the ordinary grab overhead (%TEMP%\umlab\proto_stealth_sheet.png), no stealth consume.
- READ (Ghidra Query150): stealth consume, Patsy and the air strike are the disguise actions: 0x101EB490 asks
  the target `proto::GetDisguiseActionInfoMsg` (id 0x2A sub 0x44), checks the unlockables 0x7E (Patsy), 0x31
  (air strike), 0x1D (stealth consume) and sets the disguise HUD (SetPatsyState / SetAirStrikeState /
  SetStealthConsumeState, 0x104CF8A0 / 0x104CF930 / 0x104CF9B0). [guess] They are for military targets;
  our stand-ins are all civilian pedestrians, so they wait for soldier stand-ins for GTA's police and army.
- Toggles at the end: prototype_peopletest.txt, prototype_labpad.txt and prototype_heal.txt removed (baseline:
  absent); gta_autostart.txt unchanged. Both games closed.
- COMMIT: FEATURES/MODLOG - stealth consume looked at.

## 2026-10-19h - Soldier stand-ins: factions (lab)

- READ (Ghidra Query151/153/154/155/156):
  - go_SetFaction's handler 0x1028CFF0 is cdecl(script handle, const char* name). It sets the object's
    Attribute<proto::Faction> (key 0x1126B3D8, 0x1028CCD0 on the object) and sends proto::RegisterAIMsg (0x2B).
  - go_IsFactionMilitary (0x102849E0): the object's ped type (GetPointPedTypeMessage 0x24/0x17) is 3; with no
    ped type, its faction is one of seven names (0x1047BAE0): military, commander, blackwatch, bwcommander
    and three more, not read.
  - The consume (0x100ABEC0) puts the victim's faction into proto::ObjectConsumedMessage. The id 0x1E sub 0xD
    message the mirror asks Mercer is GetTransformationFactionMessage: the faction of his disguise.
  - TransformationDescription's fields (0x10087AA0): streamPackage +0x10, drawable +0x18, bodyTemplate +0x20,
    power +0x48, faction +0x50, damageMultiplier +0x5C.
  - Perception (0x103C3EA0): with its military flag set, only military-faction observers send
    PlayerSeenPerceptionMessage.
  - The disguise HUD (0x101EB490): Patsy and air strike are shown only when Mercer's faction is military.
- NEW (guest, lab): prototype_standin.txt `faction <name>` and `descfaction <description key> <name>` (README).
- SEEN (Prototype alone, PIDs 13612, 15716, 7648, each closed by PID):
  - `faction military` on a stand-in -> `returned; go_IsFactionMilitary before no, after yes`.
  - Consumed (B, Y) and put on (d-pad left), that stand-in still left him `civilian` 8BA528A9AE0DB067. The
    victim's faction is not what he takes.
  - `descfaction 13B40B7B242EAD9E military` -> `it was 8BA528A9AE0DB067`, now B9A1A37A01E4C225 (the engine's
    hash of "military", as protohash.py predicted). B, Y, d-pad left -> Mercer's GetTransformationFaction =
    B9A1A37A01E4C225. The disguise icon by the map is a soldier's helmet, where a civilian disguise shows a head
    (%TEMP%\umlab\proto_military_disguise.png).
  - LT then locked on (green brackets, auto target = the military stand-in #1, which is not drawn). No
    Patsy / air strike / stealth consume prompt. [guess] Those come from the target's answer to
    GetDisguiseActionInfoMsg, and a bare-template stand-in has no AI behaviour.
- NEXT (planned):
  - GTA flags police / SWAT / army people (GET_PED_TYPE 6 / 27 / 29).
  - The mirror gives those stand-ins the military faction and, when he takes one in his hand, sets the
    pedestrian description's faction to military (civilian for the rest), next to dressForConsume.
  - Then the disguise in GTA (who sees through it) and the prompts, which need an AI behaviour on the target.
- Toggles at the end: prototype_standin.txt and prototype_labpad.txt removed (baseline: absent). Both games
  closed.
- COMMIT: lab faction commands; FEATURES, README.

## 2026-10-19i - Soldier stand-ins for GTA's police and army

- CHANGED (contract): ClientFrame.people flags bit 2 = police, SWAT or army (GTA `GET_PED_TYPE` 6, 27, 29).
  CONTRACT.md, protocol.hpp `people::kSoldier`.
- CHANGED (guest):
  - Such a person's stand-in gets go_SetFaction "military". Log: `[people] person N is police or army: a
    soldier to Prototype`.
  - When he takes one in his hand, `dressForConsume` also sets the pedestrian description's faction: military
    for a soldier, civilian for everyone else.
  - The disguise the host draws now counts the military faction as well as the civilian one.
  - prototype_peopletest.txt `N M 1` = the made-up people are police or army.
- CHANGED (host, lab): gta_spawn.txt `ped <model>` (e.g. s_m_y_cop_01).
- SEEN (Prototype alone, `1 0 1`, PID 22188, closed by PID):
  - `person 1000 is police or army: a soldier to Prototype (go_SetFaction military; go_IsFactionMilitary yes)`.
  - B -> `person 1000 (a man, a soldier) in his hand: ... the military faction: set`.
  - Y -> `held -> consumed`.
  - d-pad left -> `he passes for B9A1A37A01E4C225 (a soldier: a disguise)` and `he wears a disguise: the
    person consumed last was 1000`.
- SEEN IN GTA (story mode, Legion Square; GTA PID 13196, Prototype 21752; the human clicked STORY MODE this
  time):
  - gta_spawn `ped s_m_y_cop_01` -> `[spawn] a pedestrian (model 0x5E3DA4A4, ped type 6)`.
  - Guest: `person 167478 is police or army: a soldier to Prototype (go_SetFaction military;
    go_IsFactionMilitary yes)`.
  - labgo + labpad B, Y, d-pad left -> `person 167478 (a man, a soldier) in his hand: ... the military faction:
    set`, then `held -> consumed`, then `he passes for B9A1A37A01E4C225 (a soldier: a disguise)`.
  - GTA: `[disguise] ped 167478 (a man) kept as the body of his disguise`. He stands in Legion Square as the
    LSPD officer (%TEMP%\umlab\gta_cop_disguise.png, sheet gta_soldier2_sheet.png).
  - First try: labgo went for a nearer civilian (38698) and the grab ended in a throw. labgo takes the nearest
    free stand-in, so spawn the cop and go at once.
- LIMITS:
  - Prototype's own look for the disguise is still a civilian's (the void holds no soldier looks). In GTA he
    is drawn as the consumed officer anyway.
  - The disguise prompts (Patsy, air strike, stealth consume) are not seen yet (see 10-19h).
  - Whether GTA's police react to him in a cop's disguise: not looked at.
- Toggles at the end: prototype_labgo.txt, prototype_labpad.txt, gta_goto.txt and gta_spawn.txt removed
  (baseline: absent). Both games closed by PID.
- COMMIT: soldier stand-ins for GTA's police and army; CONTRACT, README, FEATURES.

## 2026-10-19j - Stealth consume (looked at again; Patsy and air strike left out)

- The human: "we can leave out patsy and air strike for now, continue".
- SEEN (Prototype alone; PIDs 15448, 25336, 5168, 9580, 6408, each closed by PID):
  - Disguised as a soldier, a soldier stand-in 1.3 m away: an orange glowing icon at the minimap's lower right.
    It is dim again while he holds someone.
    %TEMP%\umlab\stealthrb_hud.png. [guess] The disguise-action HUD's stealth consume state.
  - B (tapped, held 1.8 s, and from behind with `1 0 3`): the ordinary grab overhead.
  - RB: the power wheel. Y: a kick. B+Y: killed him (`free -> flung (dead)`).
  - `unlockable 1D 15 7E 31 1C 1E 1 2` -> all owned. The first try faulted the stack: 0x105793F0 is
    `RET 8` and loads ECX itself, so it is stdcall(0, id), not cdecl.
  - Mercer asked GetTargetSuspicionStateTargetMessage (0x10DCF168, id 0x20 sub 0xE) with markers
    DEAD/BEEF/FFFFFFFF: they come back unchanged. Nothing in him answers.
- READ (Ghidra Query157-163):
  - `stealthConsumeUsable` / `InRange` / `patsyUsable` / `airStrikeUsable` / `showAndHideOnly` are bool
    properties (+0x1C/+0x1B/+0x19/+0x18/+0x1A) of a HUD timeline event: the fight tree's own moves light the HUD.
  - Unlockable 0x1D is checked in code only by the HUD (0x101EB490), so the move itself is gated in data.
  - `stealthy` is a PropertyBool of proto::fightitems::motion::ConsumeByParentTrack. The consume's third
    argument (0x100ABEC0) is that flag; ObjectConsumedMessage carries it as `stealth`. Not stealthy -> it
    also posts 0x103B8C70(10, ...) [guess: the alarm].
  - The fight conditions 0x10215FF0 / 0x10216190 send GetTargetSuspicionStateTargetMessage to their
    subject. They compare its +0xC with {11, 51, 52, 53, 102, 101, 108, 110, 107, 106, 55, 57}[i]
    (0x10DCF0A0) or its +0x10 with {0, 1, 2}[i] (0x10DCF0FC). With no valid handle back, they are false.
- So stealth consume needs a target with Prototype's AI suspicion (a real soldier). The stand-ins are made from
  the bare template and have none. The void holds 407 templates with no military content. The story world
  loaded 9057, 824 of them game objects (MODLOG 'Content manager layout').
- CHANGED (guest, lab): prototype_standin.txt `unlockable <id> ...`; prototype_peopletest.txt S bit 1 = the
  first made-up person has its back to him. README.
- NEXT (planned): load Prototype's soldier content into the void (the package load 0x107FB450) and make the
  stand-ins for GTA's police and army real Prototype soldiers with their AI. That would open stealth
  consume, suspicion (the disguise blown) and target priority.
- Toggles at the end: prototype_peopletest.txt, prototype_labpad.txt and prototype_standin.txt removed
  (baseline: absent). Both games closed.
- COMMIT: lab unlockable query, made-up person facing away; FEATURES, README.

## 2026-10-20a - Real Prototype soldiers in the void (their AI woken)

- The human: "we'll leave interior walls, guns, and vehicles out for now resume".
- CORRECTION: MODLOG 10-19j said the void holds no military content. Wrong: the `Soldier` package
  (art\packages\missions\Soldier in art.rcf) is already loaded there (stream state phase 5). Its inventory
  DFF71B392C48D34E holds 382 entries: 36 MetaObjectTemplates, 13 GameObjectTemplateBuilders, 11 NPCDrawables,
  2 TransformationDescriptions. Names by the engine's hash: builders `Soldier` (DFF71B392C48D34E), `RocketSoldier`,
  `Blackwatch`, `BwOfficer`, `TankGunner`; templates `Commander`, `MilitaryGunner`, `BWGunner`, `rifle001`.
  (scratch %TEMP%\umlab\content_probe.py: read-only reads of the live content manager, with RTTI names.)
- READ (Ghidra Query164-199):
  - ai_NonManaged_Spawn / ai_Spawn make an AI the way our stand-ins are made (template + 0x107F2710).
  - stream_PackageLoad 0x1027FCE0 / the package by name 0x1027FCB0 / ready = definition+0x2C -> +0x8C == 5.
  - LODAIBehaviour (vtable 0x10DFEC40): mode +0x1C, level +0x20. Level 0 = mode 3 = frozen (no AI tree,
    drawable released); level 1 = mode 1 (0x103EA350, full AI). Message id 0x3A: sub 0 mode, 1/2 freeze,
    4 SetGameObjectLOD {level, force}. Spawners InstantFreeze what they make (0x103B9060).
  - The AI LOD manager [[0x11263AB0]+0x10] (entries of 0x50 at +0/+4): every frame 0x10388180 sets each
    entry's flags (+0x40), 0x10389360 decides its level (+0x3C), 0x10387110 applies it. Flag 8 = level 0.
    Flag 8 is set when the AI is outside every loaded world area (0x103873D0 -> +0x38) and its +0x28 byte is
    set. The void has no world areas, so every soldier sleeps there.
  - GetTargetSuspicionStateTargetMessage is answered by TargetSelectionBehaviour (0x10402750): state = +0x34,
    level = +0x35, handle = its target (+0x18). The fight conditions want that handle valid.
- SEEN (Prototype alone; PIDs 10068, 5480, 5988, 15568, 25336, 17104, 10496, 23688, 20772, each closed by PID):
  - `DFF71B392C48D34E` makes a GameObject with 35 behaviours (AiTree, Perception, TargetSelection, Aim,
    SquadMember, ThreatReceiver, LODAI, NPCRender ...); not drawn, AI mode 3, perception empty.
  - Raised by SetGameObjectLOD(1, force) or the manager's promote: mode 3 -> 1, and the next frame back to 3.
    `lodtrace`: the re-freeze is SetGameObjectLOD(0, 0) from the manager. `lodwatch` (hardware breakpoints):
    entry +0x3C written -2 at 0x10388E45 then 0 at 0x10389419 every frame. ai_SetCharacterBudget(20, 3) changed nothing.
  - `lodkeep` (entry +0x28 = 0 every frame): the manager raises it itself (mode 1, held 10 s); the soldier is DRAWN
    (balaclava, camo, rifle - %TEMP%\umlab\soldier_keep.png), its AI tree ticks, Mercer is in its perception
    (state 0x0B), the disguise-action icon glows orange.
  - `disguise 6F0CEF958E7833E0 1` (the Soldier package's description): Mercer is a soldier, helmet icon
    (%TEMP%\umlab\soldier_disg.png). B = the ordinary grab overhead (stealth_real1.mkv); Y = a kick that
    killed the soldier, EP given (stealth_real2.mkv). Suspicion answer: state 11, level 0, target none.
- CIRCUIT BREAKER (written down as the rule asks): three ways of raising the AI (LOD message, promote, budget)
  were undone the same way; changed approach to a hardware write breakpoint, which named the writer.
- CHANGED (guest, lab only): prototype_standin.txt `package`, `lod`, `promote`, `aibudget`, `lodkeep`, `lodtrace`,
  `lodwatch`. README.
- NEXT (planned): why its TargetSelection picks no target (Mercer is perceived); then make the stand-ins for GTA's
  police and army real `Soldier`s (hidden, kept awake, moved by GTA) instead of the bare template.
- Toggles at the end: prototype_standin.txt and prototype_labpad.txt removed (baseline: absent). Prototype closed.
- COMMIT: lab package / AI LOD commands; README, FEATURES.
- LATER, same session (Prototype alone; PIDs 24132, 25492, 24856, closed by PID):
  - READ: the soldier's perception state of Mercer comes from Mercer's own disguise system
    (proto::GetReactionDisguiseMsg, id 0x2A sub 0x24, 0x103B9300): no reaction -> 11 (no target). So an idle
    soldier has no target in Prototype too; my 10-19j reading ("stealth consume needs the target's suspicion")
    was not the blocker.
  - SEEN, inputs on an awake soldier, disguised (sheets %TEMP%\umlab\try_*_sheet.png): LT+B = lock on, then the
    overhead grab; LT+Y and Y = kick; B then Y = the ordinary consume; LB = the power wheel; d-pad right =
    thermal; a power used in front of him blew the disguise (alert marker, he fired at Mercer).
  - The control, from the web (GameSpot walkthrough; GameFAQs; Steam): HOLD RB, then B, from behind.
  - SEEN: `DFF71B392C48D34E back` + `lodkeep` + disguised, pad `0 1600 RB` / `500 300 RB+B`: STEALTH CONSUME -
    the disguise-actions wheel (stealth consume selected), Mercer takes the soldier from behind, close camera,
    consumes him (+48 EP), and wears his balaclava and helmet (%TEMP%\umlab\stealth_consume_grab.png,
    stealth_consume_after.png, try_rbb2.mkv).
  - The lab keeps 8 stand-ins (kStandinsMax); past that a new one is made but not watched (seen: not kept awake).
  - CHANGED (guest, lab): `<key> back` = made facing the way Mercer faces. README, FEATURES.
  - NEXT (planned): the stand-ins for GTA's police and army made from `Soldier` (hidden, kept awake like `lodkeep`,
    put where GTA has them), so stealth consume and the blown disguise work on GTA's police in Los Santos.
  - Toggles at the end: prototype_standin.txt and prototype_labpad.txt removed. Prototype closed.
  - COMMIT: stealth consume seen; lab `back`.
- THE PEOPLE MIRROR (guest), same session:
  - CHANGED: a person flagged police or army (people::kSoldier) stands in as the template `Soldier`
    (DFF71B392C48D34E; the old bare template if it is missing). Every tick it is hidden, with what sits in its
    grab slots (proto::GetGrabSlotsMessage 0x10D9E09C, id 0x1F sub 3 - its rifle), and its AI manager entry's
    +0x28 is cleared (keepAiAwake). Its pose attribute feeds the held-person skeleton as a whole body's does.
  - CHANGED: a held stand-in the engine removes is consumed (a stealth consume removes its victim before the
    "dead in his grip for 350 ms" rule): state consumed for kConsumedKeepMs, g_lastConsumedId set.
  - CHANGED: the faction poll counts Prototype's own seven military factions (0x1047BAE0's globals
    0x1126B390...) as a soldier disguise - the Soldier package's disguise passes for "commander" F8824B5203A81D12.
  - SEEN (Prototype alone, PIDs 20464, 10848; self-test `1 0 3`, disguised, pad RB then RB+B):
    `person 1000 is police or army: one of Prototype's own soldiers (the template Soldier) (... go_IsFactionMilitary yes)`;
    not drawn (%TEMP%\umlab\mirror_soldier.png), the stealth-consume indicator lit; the stealth consume plays,
    `free -> held`, `held -> consumed (the engine took its stand-in out of his hand: a stealth consume)`,
    `the person consumed last was 1000`; Mercer wears the soldier's look; no rifle left in his picture
    (first try, before hideCarried: a rifle flew off where the soldier died).
  - NEXT (planned): the same in GTA with a cop (gta_spawn `ped s_m_y_cop_01`).
  - COMMIT: police and army stand in as Prototype soldiers; stealth consume through the mirror.

## 2026-10-25a - Stealth consume on an LSPD officer, in Los Santos
- Both games (GTA PID 18812; Prototype PIDs 10956, 2176, 12164 - the last two started by GTA's autostart; closed by PID).
- CHANGED (host, lab): gta_spawn `ped <model> back` = 1.6 m ahead of the ped, facing the way it faces, TASK_STAND_STILL 30 s.
  The GTA ped's forward is not where Prototype's Mercer faces (first try: the officer stood at his side, he turned on the
  spot, no consume); `prototype_labgo.txt` `person 1000` walks him up to the stand-in, which did it.
- SEEN (both games): `disguise 6F0CEF958E7833E0 1` - Mercer drawn in Los Santos as a Prototype soldier
  (%TEMP%\umlab\gta_ls.png). `ped s_m_y_cop_01 back`: `person 352051 is police or army: one of Prototype's own soldiers
  (the template Soldier) (... go_IsFactionMilitary yes)`. labgo person, then pad `0 1600 RB` / `500 300 RB+B`: the
  disguise-actions wheel (3/3), he takes the officer from behind - GTA's ped posed by Prototype's victim animation, arms
  over his head - and consumes him: `free -> held`, `held -> consumed (the engine took its stand-in out of his hand: a
  stealth consume)`, `the person consumed last was 352051`; GTA: `held -> consumed (dead)`, `[disguise] ped 352051 (a man)
  kept as the body of his disguise`; he is drawn as that LSPD officer (gta_stealth2_sheet.png, gta_as_cop.png).
- SEEN, a bug: in the first try a whole-body civilian stand-in next to the awake soldier was hurt and killed with none of
  Mercer's actions on it (`hurt, health 16 of 20 ... none of his surveyed actions`, `dead (flung)`); GTA's woman lay dead.
  READ: a whole body is the infected template (C9B0D3B7EB8568DA) and only soldiers were given a faction - it passed for
  infected, which Prototype's soldiers attack.
- CHANGED (guest): every non-soldier person stand-in gets go_SetFaction "civilian" (8BA528A9AE0DB067).
  SEEN: `person 699662 is a civilian to Prototype (go_SetFaction civilian)`; two pedestrians and an officer spawned together,
  25 s: nobody hurt, no deaths (gta_civfaction.png).
- Rebuilding the guest with GTA up: GTA's autostart relaunches Prototype within seconds (`[autostart] ... start 1 of 3`) and
  the running game holds dist\prototype_headless.dll (LNK1104). gta_autostart.txt was moved to %TEMP%\umlab for the build
  and put back (restored, same content).
- TRIED, not working yet (both games): disguised as a soldier, three punches (X) in front of a mirrored officer, then the
  power wheel (LB + stick up: a power picked, `he passes for ... (himself)` for a moment) and three strikes: no alert, the
  disguise stays (gta_blow_sheet.png, gta_blow2_sheet.png). In the void a power in front of an awake soldier blew it.
- NEXT (planned): why the mirrored soldier does not see it - its TargetSelectionBehaviour state (+0x34) while it is put
  where GTA has it every tick, against the lab stand-in's.
- COMMIT: stealth consume seen in GTA; civilians are Prototype civilians; gta_spawn `back`.
- THE DISGUISE BLOWN, same session:
  - CIRCUIT BREAKER: three tries in GTA (punches; LB + left stick then strikes, twice) blew nothing. Changed approach:
    the mirror's self-test alone (GTA closed by PID 18812; Prototype restarted, PID 23128 - the first run still held
    Legion Square's feed boxes and put the soldier 4.27 m up on one). CHANGED (guest): a mirrored soldier's
    TargetSelectionBehaviour state / level / target logged on change.
  - SEEN (Prototype alone): punches = state 0x3A on Mercer (noticed), no fire; the same on a lab soldier (`lodkeep`)
    likewise - the input was wrong, not the mirror. The power wheel reads the RIGHT stick: `0 1400 LB` /
    `400 1000 LB 0 0 0 1` picks CLAWS; then X: he is himself again, the soldier goes to state 0x6E on Mercer and fires
    (%TEMP%\umlab\void_claws2_sheet.png).
  - READ (Ghidra Query203-206, games closed): 0x104016E0 picks the target and sets +0x34 from the perception's
    reaction to it (11 = none); a reaction >= 0x6C on a live target sets +0x2B (its hostile flag), 0x6E also +0x28.
  - CHANGED (both, CONTRACT): people row `state & 0x200` = hostile (+0x2B set, Mercer its target). The host gives its
    officer TASK_COMBAT_PED on his ped and guardHealth does not count that officer's hits (PeopleMirror::hurtByHostile).
  - SEEN (both games; GTA PID 17476, STORY MODE clicked after an idle check; Prototype PIDs 6904, 11240, 13656 via
    autostart): disguised, an officer 6 m away and one 1.6 m ahead; claws + X: the near one killed, `person 331278 (a
    soldier): suspicion state 110 ... (Mercer), hostile`, GTA `ped 331278: Prototype's soldier is hostile to him - this
    officer fights his ped`; the officer ran up and fired (gta_claws_sheet.png, gta_hostile_frame.png); his health 67%
    in Prototype; GTA `21 points from officers fighting him for Prototype's soldiers: not counted`.
  - SEEN, a bug: the dead officer was made again (the engine swaps a dead soldier for its corpse, GTA still listed
    the falling body) - a living soldier at the corpse, hostile. CHANGED (guest): a dead person whose stand-in the engine
    removes is kept as dead for kConsumedKeepMs, and an id that died is not made again for 60 s (not in the self-test).
    SEEN: `person 180835: dead, and the engine took its stand-in away - kept as dead, not made again`, then removed, no
    new stand-in.
  - Noted: GTA gave him a two-star wanted level of its own (GTA's crime system, not Prototype's alert).
  - Toggles at the end: lab files removed (prototype_labpad/standin/labgo/peopletest, gta_spawn/goto);
    gta_autostart.txt moved aside for each guest rebuild and put back each time (same content).
  - NEXT (planned): target priority among soldiers and civilians.
  - COMMIT: the disguise blown through the mirror (hostile bit); the dead stay dead.
- TARGET PRIORITY, same session (GTA PID 17476 and Prototype 13656 closed by PID; Prototype alone, PID 11088):
  - In GTA (before): lock-on took an officer, but he was also the nearest - no answer.
  - CHANGED (guest, lab): self-test `N M S` with S bit 2 = a civilian 1.3 m in front of him, a soldier standing 3 m in
    front and 1 m to the side, facing him.
  - SEEN (Prototype alone, `2 0 4`): as himself, LT = `his target: person 1001` (the soldier, ~3.2 m and off his line)
    over the civilian 1.3 m straight ahead; X = `his auto target: person 1001`, he went past the civilian and killed
    the soldier 2.9 m away. Disguised as a soldier (`disguise 6F0CEF958E7833E0 1`, the soldier not hostile): LT =
    `his target: person 1000`, the nearer civilian. So his priority is Prototype's own threat rule through the mirror.
  - Not seen in GTA: the same with GTA's people (GTA's AI moves them; no fixed layout).
  - COMMIT: self-test layout for target priority; seen.

## 2026-10-25b - Adrenaline surge from Los Santos' damage
- CHANGED (guest): kHurtFloor 10% -> 1%. The 10% floor (270 of 2700) lay above the surge's HealthOnEntry (200, read
  10-19f), so after a surge GTA's damage did nothing at all; at 1% death stays out (a Prototype death reloads a
  checkpoint the void does not survive) and the surge is Prototype's own. README, CONTRACT, FEATURES.
- CHANGED (host, lab): gta_spawn `boom [type]` = FIRE::ADD_EXPLOSION 3 m in front of him (0 = grenade).
- SEEN (both games; GTA PID 23500 - it entered Story Mode itself; Prototype PID 2852): Legion Square,
  prototype_heal 15 -> 405, regenerated to 669; `boom`: GTA `Los Santos took 500 points off the ped`, guest
  `540.0 off Mercer's health ... he had 669` -> `ADRENALINE SURGE on (health 200 of 2700, timer 0.2 s)`; the HUD in
  GTA shows the surge (%TEMP%\umlab\gta_surge_sheet.png, gta_surge_hud.png).
- SEEN: two explosions 2.6 s apart from 916: 916 -> 376, then 348.8 asked (to the 1% floor) -> the surge, 200.
  prototype_heal 12, `boom`, 2.3 s, `boom 1`: 374 -> surge 200, then `173.0 off Mercer's health ..., he had 200` ->
  27 of 2700 (1%) - hurt during the surge once its 1.8 s were over, down to the floor.
- Toggles at the end: gta_spawn.txt, gta_goto.txt, prototype_heal.txt removed.
- COMMIT: GTA's floor under the surge; gta_spawn `boom`.

## 2026-10-25c - Upper floors inside GTA interiors
- READ (world_feed.cpp): an interior cell was one slab from a ceiling ~4 m over the street up to the roof - every
  upper floor was inside it.
- CHANGED (host): an interior cell measures its floors once (a ray up from the storey one stands in to the next
  ceiling's underside, then the floor's top over it; a hit within 1.5 m of the start is the floor one stands on, up to
  4 floors) and the rebuild adds a slab per floor, row-merged, never around him; the roof slab reaches down to the
  roof's underside. `[feed] ... floors=N` in the feed line. Diagnostic: `[feed] cells z..` - the 5x5 cells around him
  when he rests on a box off GTA's ground (every 10 s at most; the throttle built, not run).
- SEEN (GTA PIDs 12384, 24744, 21700 restarted for builds, closed by PID; Prototype PID 2852 throughout): Michael's
  house, `floors=133`; gta_goto `-806.5 172.0 75.6` (Jimmy's room): `at rest ... on a box`. First version: he moved
  ~1.3 m and stopped each way - the dump showed floor tops -0.8 to +0.3 m around him: the centre ray had found a bed.
  CHANGED: the floor's top is the lowest of five short rays (centre and 0.6 m out). SEEN: tops -0.2 to -0.6, he walks
  5-7 m in each direction at the upper floor's height, along the upstairs hall (%TEMP%\umlab\gta_upfloor_sheet.png); he
  also walks out through the outer wall (interior walls are not modelled - left out by the human).
- Not seen: walking up the staircase itself (the stick sent him past it); the box budget is full in Michael's house
  (`boxes=320`, far tiles waiting - near tiles first).
- Toggles at the end: prototype_labpad.txt and gta_goto.txt removed. GTA closed; Prototype still running.
- COMMIT: upper floors inside interiors.

## 2026-10-25d - Feet on the ground (vision modes left out)
- DECISION (human): "we dont need the vision modes to work in gta" - infected vision (and thermal) are out.
- SEEN (GTA PIDs 13136, then 2852 after a build; Prototype PID 16152 throughout): Legion Square and ~175 m of streets
  south of it, two lab walks (~160 s, walk and sprint legs, a 2.5 s stop after each): no `at rest ... above GTA's
  ground` line at all once he stood on GTA's ground. A car-park ramp: the ground box climbs with him (`up to his feet,
  running`), feet on the ramp's kerb (%TEMP%\umlab\feet_walk1_small.png).
- SEEN: the two floats found - (1) `gta_goto` with "no ground found" puts him at the asked z and he rests ~1.0 m up
  until he walks (lab only); (2) Legion Square's tilted pink cube (GTA 228.1, -943.9): `at rest 0.85 m above GTA's
  ground`, his cell a wall column 1.5 m under his feet, the neighbours' tops 0.2 / 0.6 m under - one flat top per 2 m
  cell over a sloping face (%TEMP%\umlab\feet_spot2_small.png, feet_spot3_small.png).
- SEEN: a Grove Street pitched roof (gta_goto `-14.5 -1443 45`): Prototype's y stays 678.3 while GTA's roof under him
  goes 33.0 -> 33.6; the anchor's vertical offset follows (`settled=1 onStreet=1`), feet on the tiles
  (%TEMP%\umlab\feet_grove_small.png, feet_grove2_small.png).
- SEEN: the 10 s throttle of the `[feed] cells z..` dump (one dump for three `at rest` lines).
- BUILT, NOT SEEN FIRING (host, log only): with each `at rest` line, the boxes holding him (`... held by a cells /
  panel / turned / vehicle box`, how far it reaches past him) and GTA's ground 0.6 m around his feet.
- Toggles at the end: prototype_labpad.txt and gta_goto.txt removed. GTA (2852) and Prototype (16152) closed by PID.
- COMMIT: the feet check (log) and FEATURES.

## 2026-10-25e - Prototype's military alert and strike teams
- READ (Ghidra Query207-217, games closed; strings of prototypeenginef.dll): the Lua bindings (disguise_IsInAlert =
  0x1036E310: proto::GetAlertedDisguiseMsg 0x2A/0xD, descriptor 0x10DC8F70; ai_TryCallingStrikeTeam 0x10372A70;
  ai_TestStrikeTeamSpawn 0x103678E0). The strike-team manager is *(*(0x11263AB0)+0x20) (built by 0x10381810):
  +0 on, +4 a wait, +8/+C its teams (0x4C: +4 usable, +5 called, +0x30 hqa -> spawn test -> hqb), +0x1C a call
  under way, +0x6C the meter against +0x74 (100), +0x78.. its rates (ai_SetStrikeTeamMeterConfig), +0xA8..+0x3C8 the
  soldiers that register (their TargetSelectionBehaviour, 0x103FF260 with its +0x2B - the flag we read as hostile),
  +0x30/+0x40 two lists of alert areas swapped every frame (0x103808F0 adds one round each registered soldier's
  target when its +0x29, bit 7 of +0x0A and Mercer's reaction 0x6E hold; 0x1037F0E0), +0x3DC.. up to 32 team
  templates (0x10380FA0). A call (0x1037C860 may / 0x1037EB70 does) needs the meter full, a free team, the target
  inside an area whose timer is under 0; it then runs the spawn test 0x1037D6E0 -> 0x103C5040 (ten points round
  him), and the team is made from a template (0x1037CC30 picks by weight, 0x1037F4E0 / 0x1037F660:
  StrikeTeamSquad, a StrikeTeamUnit each, `StrikeTeamHeli_Engaging`, VehiclePowerOnOff, `$STRIKE_TEAM_INBOUND`).
- READ (art.rcf, zlib streams read in place, scratch in %TEMP%\umlab\rcf_strike, not in the repo): the templates come from the
  mission data - meta_ConfigureStrikeTeams reads gameflowData.missionInfo[previous mission].strikeTeam (weight +
  template); the template names are vehicles: GUNSHIP_BW, UAV (and the patrols' HELICOPTER_AIR, GUNSHIP_AIR, APC_ARMOR,
  TANK_ARMOR); the helicopters carry `spawningTroops`. So Prototype's strike teams are its vehicles.
- BUILT (guest, log only): `[strike] ...` - the manager, its teams, areas, registered soldiers and Mercer's alert, on
  change (the meter every 2 s); hooks on ShouldCallStrikeTeamCondition (vt 0x10DDF0FC slot 9) and the two
  CallStrikeTeamActions (0x10DDECA8 / 0x10DDECD8 slot 5); LAB `prototype_striketest.txt` = one spawn test, its inner
  calls counted through stubs put on their call sites for that one call (README).
- SEEN (Prototype alone, PIDs 18808, 24440, 23704, 4392, 6876, 6980, 2444, 13228, each closed by PID; self-test
  `2 0 3`): claws in front of two soldiers -> hostile -> `Mercer IN ALERT`, the meter 3 a second to 100, one area
  (r 100) round him; the soldiers ask ShouldCallStrikeTeam (yes) and run CallStrikeTeamAction; the area's timer then
  jumps (the failed call's 7 s) - no team. Spawn test: `NO place`; candidates 10 of 10, accepted 0 of 10, the height
  test 0x103C3480 0 of 10 (the strike team's settings cap a point at y 250 - p5[0xF]; the void's ground is 600);
  the ground grid exists; 0 team templates - in the void and with Manhattan loaded under him (voidworld 0 for one
  run, put back to `0 16 1200`).
- SEEN IN GTA (GTA PID 7548, it entered Story Mode itself; Prototype PID 24092 via autostart): Legion Square, gta_spawn
  `ped s_m_y_cop_01`, labgo `person`, claws + X: `person 697888 (a soldier): suspicion state 102` -> `110 ... hostile`,
  `[strike] ... Mercer IN ALERT`, the meter to 100, Prototype's red radio marker over the officer in GTA's frame
  (%TEMP%\umlab\gta_alert2_small.png), CallStrikeTeamAction run three times, no team.
- DECISION needed (not taken): strike teams are vehicles, which the human has left out; noted, not built.
- Toggles at the end: prototype_labpad / labgo / striketest / peopletest, gta_spawn / gta_goto removed; voidworld
  `0 16 1200`, floor 600 (baseline). GTA (7548) and Prototype (24092) closed by PID.
- COMMIT: the strike-team log, the spawn-test lab toggle; README, FEATURES.

## 2026-10-25f - Grab and throw loose objects (Prototype's own props as stand-ins)
- BUILT (wire, CONTRACT): host rows carry `kProp` (flags bit 3) and a kind (bits 8-10); 3 objects at most among the
  12 rows. GTA lists outdoor objects with physics, not attached, 0.6 - 4.5 m at their largest, within 8 m; the
  place sent is the middle of the base. Kind by size and shape: 4 dumpster (1.6 m or wider and 1.2 m or taller),
  3 bench (1.3 m or wider, lower than wide), 2 mailbox (1 m or taller), 1 bin (0.8 m or more), 0 traffic barrel.
- BUILT (guest): the stand-in is one of Prototype's own props from the void's props package (trafficBarrel001,
  garbageBin002, mailbox001, bench001, DumpsterOS001, with fallbacks), hidden like the car stand-ins, undamageable,
  no faction; one broken in Prototype is put away. Self-test `N M S P` (P made-up objects); labgo `prop MS`.
- BUILT (host): held = GTA's object frozen, collision off, its base put where the stand-in is; flung = the
  stand-in's velocity for the launch, no collision with his own ped, then GTA's physics; if GTA's object takes
  0 m/s (GTA holds benches and mailboxes fixed: neither SET_ACTIVATE_OBJECT_PHYSICS_AS_SOON_AS_IT_IS_UNFROZEN nor a
  pushed APPLY_FORCE moved one) it follows the stand-in's flight and is set on GTA's ground where the stand-in
  rests. LAB `gta_spawn.txt` `prop [model]` (README). A census line every 10 - 30 s says which objects within
  8 m are left out and why.
- FIXED (found in the run): the object list was read into 256 slots and GTA had 659 objects at Legion Square - the
  spawned bin was never seen; now its own 4096. A prop stand-in was lifted 0.87 m out of the ground box because
  feedLiftOut took every origin as a person's hips (1 m over the feet); it now takes how far the origin is over
  the feet (0 for an object). The bench was a dumpster (2.2 m long won); the kind rule now asks height too.
- SEEN (Prototype alone, PID 5764, self-test `0 0 0 5`): 5 hidden prop stand-ins; B on object 3000 -> `free ->
  held`, B -> `held -> flung`, 29 - 40 m/s, at rest 116 m away; relisted 8 s later as 3100.
- SEEN IN GTA (GTA PIDs 22140, 22856, 13724, 15400, 7364, 23344, 23276; Prototype via autostart; Story Mode clicked
  by the agent on the landing page for 22140, 7364, 23344 and 23276, entered by itself for the others; each pair closed by PID): Legion Square,
  `gta_spawn prop`: the wheelie bin held over his head in Prototype's lift pose (%TEMP%\umlab\bin_held_small.png),
  thrown `at the stand-in's own speed (37.7 m/s)`, at rest 35 m off; a bench held (bench_held_small.png), followed
  in flight (bench_thrown4_small.png) and set down upright 10 m off (bench_landed4_small.png); a dumpster (kind 4,
  dump_held_small.png) thrown as a GTA body at 37.9 m/s. Los Santos' own: a downtown mailbox at GTA (116, -930)
  held (street_held_small.png), followed and set down 8 m along the pavement (street_landed_small.png).
- NOT DONE: the stand-in's tumble is not copied (heading only); interior props stay out.
- Toggles at the end: prototype_peopletest / labpad / labgo, gta_spawn / gta_goto removed; voidworld `0 16 1200`,
  floor 600 (baseline). GTA (23276) and Prototype (14472) closed by PID.
- COMMIT: loose objects (wire, guest, host), CONTRACT, README, FEATURES row 82.

## 2026-10-25g - Loose objects turn and tumble as Prototype's
- BUILT (wire, CONTRACT): `ServerFrame.turned` = per held or flung prop stand-in its forward and up axes (x 1000, the
  guest's world), read from the stand-in's matrix. Host: GTA's object gets that turn as a quaternion every tick
  while held or followed, and at the launch also the spin between the last two turns (SET_ENTITY_ANGULAR_VELOCITY
  0x8339643499D1222E, called by hash: not in the SDK header). A followed object is set down lying as the stand-in
  lies (upright ones still go on GTA's ground). Log: `turned as its stand-in: its forward N deg off`, and the
  object's pitch / roll / yaw every 200 ms of a flight.
- SEEN IN GTA (GTA PIDs 25160, 23124; Prototype via autostart; Story Mode entered by itself; the human's own session
  (GTA 3592, Prototype 24916) closed by PID with their leave): Legion Square, a spawned bin held lying on its side
  over his head as Prototype holds it (%TEMP%\umlab\tbin_sheet.png), `forward 0 deg off`; thrown, the stand-in spun
  (6.1, -14.9, -3.3) rad/s and GTA's object (3.3, 1.0, -3.5) - it leaves spinning, slower than Prototype's (GTA's
  body; not chased). A Los Santos mailbox (model 0x51400793, GTA 155.7, -907.1) thrown and followed: pitch / roll /
  yaw 38/97/54, -71/-97/131, 56/98/77, -35/-40/176 ... over 1.4 s, set down `lying as the stand-in lies (pitch 89,
  roll -34)`.
- NOT SEEN: a picture of a tumbled object at rest - the mailbox was not in view after a goto next to it (GTA may have
  put its map object back once released: not checked), and three lab grabs of a spawned bench failed on a step
  (he ended up above or beside it; lab steering, not the tumble) - stopped there.
- Toggles at the end: prototype_labpad / labgo, gta_spawn / gta_goto removed. The games were left running.
- COMMIT: the turn on the wire (guest, host), CONTRACT, FEATURES row 82.

## 2026-11-26 - Spin and rest probes built; GTA's launch blocked by BattlEye after a game update
- BUILT (host, log only, not yet seen): `[people] object N spin: asked A rad/s, GTA's body has B rad/s T ms later` (one
  tick after the launch's first SET_ENTITY_ANGULAR_VELOCITY: GTA's cap or its flight damping), and for a minute
  after a thrown object comes to rest, every 5 s, where it is against where it rested and where it stood, or `gone`
  (does GTA put its map object back?). gta_bridge.asi built and deployed.
- SEEN: Steam updated GTA V today (buildid 24129523; GTA5.exe, PlayGTAV.exe and BattlEye\ dated 2026-11-26 18:46).
  Launched with commandline.txt `-nobattleye` as before: GTA5 (PID 22716) started and closed, PlayGTAV (13148) and
  RockstarErrorHandler (12104) left; the human reports BattlEye blocked the launch. gta_bridge.log was not written
  (the plugin never loaded). Not worked around (safety rules: no anti-cheat bypass). Prototype was not started.
- SEEN: %TEMP%\umlab had been cleared (temp cleanup): the screenshots the MODLOG names up to 10-25g are gone.
- SEEN: the human then entered Story Mode themselves (GTA PID 25424; ScriptHookV loaded both ASIs on the new build);
  autostart started Prototype (PID 9240) and the bridge connected, but Mercer was not drawn in GTA: ReShade.log
  `producer stale`, prototype_headless.log `d3d9: candidate ... not IDirect3DDevice9` (1933 times). Read from the live
  process (ReadProcessMemory on the candidate's vtable): slots 0, 2, 13 and 16 in apphelp.dll (0x5F320000), the rest
  in d3d9.dll - a Windows compatibility shim wraps the device (only Layers flag: HIGHDPIAWARE; SysWOW64\d3d9.dll is
  dated 2026-11-14, the last good run was 10-25). Not anti-cheat: our own hook in our own process.
- FIXED (guest, commit 0b278ce): the device check takes the first three methods in d3d9 or apphelp and 12 of the
  first 20 in d3d9 (and says when a shim wraps it). Prototype closed by PID (autostart paused with gta_autostart.txt
  `0` for the build, put back); relaunched by autostart (PID 22700): `d3d9: device 0x16AA95C0 ... vp=1920x1200`,
  Mercer drawn in GTA at Legion Square next to a spawned bin (%TEMP%\umlab\now2_small.png). That launch's device was
  not wrapped, so the shim path itself is read, not yet seen working.
- SEEN, a bug: the spawned bin (object 589067) was a world-feed fence post (`[feed] fence post ... entity 589067`),
  so its stand-in was put 1.16 m up on that solid (`put 1.16 m higher, on top of the feed's solid`) and B did not
  reach it. FIXED (host, built, not yet seen): the fence finder skips, and no longer sends, loose objects the mirror
  lists (Panel.entity; WorldFeed::ignoreObjects(people_.props())).
- SEEN IN GTA (the probes): a second bin (501001, open plaza at GTA 179.7, -962.5) held (`forward 0 deg off`), thrown
  at 33.0 m/s: first spin asked 3.2 rad/s, GTA's body had 3.8 one tick later; at the end of the launch the stand-in
  spun 15.5 rad/s, GTA's object (3.4, 1.0, 0.9). Came to rest at (205.1, -973.1); 5 s later `gone (GTA no longer
  has it)` - releasing it (SET_ENTITY_AS_NO_LONGER_NEEDED) lets GTA delete it, which also explains 10-25g's missing
  mailbox.
- CHANGED (host, built, not yet seen): a thrown object that comes to rest stays ours (the last 8; the oldest is
  released when a 9th comes, all on takeover off); the spin read-back is logged every launch tick.
- NEXT: restart GTA with the new plugin (the human's leave), then: a bin by a fence edge (no fence post), the spin per
  tick, a thrown bin and a Los Santos mailbox still there 60 s later (picture).
- GTA restarted with the human's leave (GTA 25424 and Prototype 22700 closed by PID): the second launch entered Story
  Mode by itself (GTA PID 21156) - BattlEye's block was the first boot after the update. Plugin 19:41 deployed.
- SEEN IN GTA (the fixes): a bin spawned by the yellow wall at Legion Square (object 680715, GTA 197.5, -935.2) - no
  fence post this time, the stand-in reachable, held (`forward 0 deg off`), thrown at 41.9 m/s, at rest at GTA
  (211.6, -934.9) lying (pitch 71, roll 90) and still there every 5 s for 60 s (`0.2 m from where it rested, 14.1 m
  from where it stood`).
- SEEN (spin, every launch tick): GTA's body has what it was asked one tick later (asked 4.4 -> 4.1, 7.7 -> 5.4,
  4.6 -> 4.3 rad/s): no cap near 4 rad/s. The asked spin itself jumps between ticks (1.2 - 7.7 rad/s) - it is taken
  from the last two turns only. This throw: the stand-in 5.0 rad/s at release, GTA's object 4.7. So 10-25g's 16 vs 5
  was the estimate's last sample, not GTA. Open: smooth the estimate over the launch.
- SEEN, a bug: Mercer not drawn in GTA again (Prototype 23216): the frame mapping held `published 0` (read from the
  live section, owner PID 23216) while the exporter counted publishes. The probe had found the device while a
  1024x1024 pass was set (`vp=1024x1024`), and the matte was made 512x512 then resized - the frames never reached the
  mapping (where exactly they stopped: not found). FIXED (guest): the matte is sized from the back buffer
  (GetBackBuffer + GetDesc). Prototype closed by PID and relaunched by autostart (PID 14028): `vp=1024x1024` again, now
  `mask downscale=2 -> 960x600 (backbuffer 1920x1200, viewport 1024x1024)`, the mapping's count climbing (253 -> 922),
  ReShade.log `reproject ...`, Mercer drawn in Legion Square (%TEMP%\umlab\fixed1_small.png).
- COMMIT c43184b: thrown objects kept, no fence posts for listed objects, spin per tick, matte from the back buffer;
  CONTRACT and FEATURES row 82.

## 2026-11-26b - Polish pass: spin over 80 ms, a Los Santos mailbox stays, docs brought in line
- Three child agents (T3 delegate, same model): a docs pass (commit 4cc0578), and two read-only studies.
  - DOCS (4cc0578, read from MODLOG / source, no game): FEATURES rows brought in line with MODLOG (alert / disguise
    blown, stealth consume, the held person, the disguise body, mirrored blows, consume health, surge: done in GTA as
    MODLOG shows; infected vision, vehicles, guns: left out by the human; pictures before 11-26 lost, new ones in
    %LOCALAPPDATA%\umlab); CONTRACT: `turned`, the ClientFrame fields, the events the guest actually sends; README:
    gta_skeldelay.txt and gta_skelforce.txt added to the toggles; field note gotchas 44-51. `um kb check` PASS (129).
    `um publish check`: 5 FAIL, 48 WARN - every FAIL is one of our own files that is also in the GTA folder
    (dist/gta_bridge.asi as deployed, our ProtoPassthrough.fx and its baseline-8j copy, ReShade's CC0 ReShade.fxh /
    ReShadeUI.fxh), none is Rockstar's; to sort out before any release.
  - STUDY, infected vision: the human left the vision modes out (10-25d: "we dont need the vision modes to work in
    gta"); if wanted, probably no code (the frame key is not thermal's own), but the save may lack the upgrade. Not built.
  - STUDY, upgrade menu: closed by the human on 10-06 ("not needed"); if reopened: detect Prototype's pause
    (gameflow_Pause 0x10836D10) and pass its whole frame to GTA full-screen with GTA's controls off. Not built.
- CHANGED (host): the spin given at the launch is the turn over the oldest kept turn 60 - 160 ms back (8 kept), not
  the last two (1.2 - 7.7 rad/s for one throw). CHANGED (lab): labtest `shot` saves to %LOCALAPPDATA%\umlab.
- GTA and Prototype restarted for it (idle 8 s first; GTA 21156 and Prototype 14028 closed by PID): the Rockstar launcher
  stopped at "Cloud Sync Error" - left to the human (saves), who chose; GTA PID 24956, Prototype 17912 (autostart).
- SEEN IN GTA: a Los Santos mailbox (object 191268, model 0x51400793, GTA 116.4, -928.8) held (`forward 0 deg off`),
  thrown: asked 5.2, 5.2, 4.2 ... rad/s (steady now; GTA holds mailboxes fixed, so 0 taken and it followed the
  stand-in), set down at (112.1, -938.1) `lying as the stand-in lies (pitch -90, roll -19)`, there every 5 s for 60 s
  (`0.0 m from where it rested, 10.3 m from where it stood`); the picture: lying on its side on the pavement by a tree
  (%LOCALAPPDATA%\umlab\mb_rest2_small.png), the other mailbox upright beside him (mb_land_small.png).
- NOT SEEN: a GTA-flown bin with the smoothed spin (only a mailbox was thrown this run).

## 2026-11-26c - Quieter stand-ins: contacts counted, cars lifted out of the feed, listing hysteresis, small re-fits held
- Why: the human hears "collisions, glitchy sounds" in Prototype. A study of the code and ~960 s of log: the free
  stand-ins are put on GTA's spot every tick with their velocity zeroed, and the engine still pushes them out of the
  feed's boxes and each other - 83 `put back with its physics going >3 m/s` (69 people, 9 objects, 5 cars, one car
  16.4 m/s straight up), 345 `put N m higher`, ~0.6 stand-ins made/removed a second, ~36 feed boxes retuned a second.
  settleHostPlace lifted people and props out of the feed's solid, never cars. (Implementation child agent; no game
  was started, stopped or deployed to.)
- CHANGED (guest, measurement): `[people] contacts in 5 s: N put back over 1 m/s (people a, cars b, objects c), fastest
  X m/s; M lifted out of the feed` every 5 s while there are stand-ins; the >3 m/s line ends `at <GetTickCount64> ms`.
- CHANGED (guest): a car stand-in is lifted out of the feed's solid like people and props (origin kCarAboveGround over
  its wheels; vehicle boxes left out, its own can still be in the feed). `prototype_standin_quiet.txt` = `0` = old.
- CHANGED (host): the people mirror keeps one already listed (listed within the last second) until 2 m beyond
  kRange / kCarRange / kPropRange. The world feed sends a building box that moved < 5 cm in its centre and every
  half-extent as it was (against the box sent, so never more than 5 cm off); `[feed] rev=... held=N`.
  `gta_standin_quiet.txt` = `0` = both old. README toggles and CONTRACT (feed, people mirror) updated.
- VERIFIED: both components build (scripts\build.ps1, worktree dist, no warnings). NOT SEEN in the real games yet.
- NEXT: deploy, play ~5 min by the same spots, compare the `contacts in 5 s` lines and `held=` with the toggles at `0`
  and absent; record the game's sound and match the `at N ms` lines to the noises.
## 2026-11-26d - Repeated collision sounds next to a resting object
- The human: "the issue with the audio is the repeated collision sounds for no reason, I was hearing it next to the bin
  and I hear it right now". (GTA's own sound dropping out was GTA losing focus - the human tabbed out; not a bug.)
- SEEN (Prototype log, live): the stand-in of a spawned bench (object 225866, prop_bench_01a; GTA had it on a planter)
  `put 1.30 m higher, on top of the feed's solid` and `put back with its physics going 3.5 m/s (1.5, -0.6, -3.1) -
  stopped` again and again: every tick the guest put it where the host has it, its physics slid it off the solid, it
  landed and was put back - a landing (a collision sound) each time, with nothing moving.
- SEEN (recordings of Prototype's own audio, %LOCALAPPDATA%\umlab\snd*.audio.raw, 48 kHz): idle, a busy street with
  blows, a bin grabbed and thrown - no dropouts, no clicks; loud only at landings, blows and the throw.
- FIXED (guest): a free car or loose object whose host place has not changed since its last put is left to settle in
  Prototype's own physics while within 1.5 m of that place (first try, within 15 cm, still put the bench back:
  72 of 314 ticks left alone). Log `[people] cars and objects in 5 s: N ticks left to settle, M put where the host has
  them`. Seen: Prototype 3664, `309 - 318 ticks left to settle, 0 - 2 put`; no more `put back ... 3.5 m/s` lines for the
  bench. The human listening: (pending).
- A child agent (worktree branch t3/quiet-standin-collisions, ea06439) built the rest of the study's fixes: a contact
  counter, cars lifted out of the feed, listing hysteresis, small feed re-fits kept; merged next.
- The human, after 813d4f8: "sound for sure isnt gone". Both games restarted with the merge (902cf13; GTA 17564,
  Prototype 25640). Measured by recording Prototype's own audio at Michael's house, Mercer idle, 20 s each
  (%LOCALAPPDATA%\umlab\snd_mh*.audio.raw; tools: snd_an.py / snd_onsets.py there - onsets by spectral flux, envelope
  autocorrelation, band energy):
  - snd_mh: thuds every 0.8 s (envelope autocorrelation 0.24 at 0.8 s), 0-200 Hz 2.81. The new contact counter: objects
    590338 / 591106 / 590594 (Michael's yard furniture, made a mailbox, a bench and a dumpster) put back falling
    4 - 5.5 m/s again and again - with nothing of ours under them, the settle rule let them fall 1.5 m and land.
    FIXED (guest): only a car or object with a feed box (or our floor) under its host place is left to settle; the
    rest are held where the host has them every tick. snd_mh2: the 0.8 s rhythm gone, 0-200 Hz 1.85, 2 - 3 put-backs
    over 1 m/s in 5 s (was 16 - 18).
  - Still double knocks ~0.7 s apart. Not his heartbeat: healed 70% -> 100% (prototype_heal.txt 100), unchanged
    (snd_mh3). With gta_carmirror.txt 0 (no car or object stand-ins): 0-200 Hz 0.80, the knocks gone (snd_mh4). The
    three stand-ins stood inside each other (made within 1.5 m, at Prototype y 603.7 - 605.9).
    FIXED (host): no stand-in for an object whose footprint (GTA's, or its stand-in's: ~0.4 m small, ~1.1 m bench /
    dumpster) overlaps one that has one, nearest first, held / thrown first of all; log `object N: no stand-in, it
    stands where another object's stand-in does`. GTA restarted (22420): one of the three left out; snd_mh5 0-200 Hz
    1.00, but bursts of small knocks every ~1.3 s; the mailbox stand-in lifted 1.72 m onto the feed's solid and put
    there every tick, touching it.
    FIXED (guest): a car or object put every tick is put 3 cm over its place (a tick's fall is a fraction of a mm).
    Prototype 23744: snd_mh6 = 5 onsets in 20 s (was 112), 0-200 Hz 0.86 (quiet baseline 0.80). The human listening:
    (pending).

## 2026-11-27 - A new player needs no save; Groundspike's spikes keep their own depth in GTA
- The human (11-26): "I dont want the player to have to bring their own save"; "most skills dont need to be checked
  except the claws big spikes at a distance, probably the other bigger moves"; "you can do that fresh profile check".
- Attack sweep (child agent, cancelled when the scope narrowed, notes in its T3 thread): seen in GTA - punches and
  combos, kick, Palm Slam, Groundshatter and Knuckle Shockwave (tap and charged; several GTA people killed per press),
  air stomp / dive / air shockwave / flying attack, the flying ground attack off a wall-run (dents on a taxi),
  Groundshatter Drop from a glide, grab / throw / charged throw / Grapple Slam / consume / sprinting grab and throw,
  car grab and throw, claws C1-C9, hammerfist H1-H3; the wheel: up claws, up-right hammerfist, right blade,
  down-right infected vision, down shield, ~200 deg armour, left whipfist, up-left musclemass, ~105 deg thermal,
  down-left / ~250 deg disguise slots (a pick needs LB held ~3 s). Not played / failed: launchers (B7-B10, B16 / B15
  missed), Body Surf, Bulletdrive, Powerbomb, stealth consume (3 tries, setup), C3 charged slash. Seen: walking into
  people gives storms of 80 - 120 stand-in put-backs over 1 m/s (fastest 25 m/s) and the stand-in is briefly
  unhittable (jolt grace) - why some launchers missed; FPS dipped to 39 during C9 (63 idle). Pictures
  %LOCALAPPDATA%\umlab\atk_*.png. The narrowed re-run hit the account's usage limit before it started.
- SEEN (sweep's atk_c4.png, read here): Groundspike's spikes in GTA cut along one straight screen row below
  Mercer's feet. READ (guest, prototype_d3d9.cpp): every effect / near-mesh pixel of the export carried Mercer's
  nearest depth, so GTA's ground nearer than that hid the spikes below the row where the ground reaches his depth.
  FIXED (guest): mirrorExtras keeps an opaque effect's / near mesh's own depth write into the matte's depth (blended
  ones still write none), and the export uses that depth where one was written, his otherwise.
  SEEN IN GTA (GTA 25588, Prototype 8536, Legion Square, claws on, LT + hold Y): proto_compositor.txt `mercerdepth`
  shows each spike in 1 m depth bands along its length (%LOCALAPPDATA%\umlab\gs_depth1_small.png; put back to
  `guest_reproject`); the composite with the ground in view: spikes out of the plaza, each cut where it meets GTA's
  ground at its own distance (gs_low1_small.png). Not yet: spikes on a person 10 - 20 m off (no lock-on target in
  these runs - the spawned people walked off).
- SAVES, SEEN (Prototype alone, PID 22172): Documents\Prototype backed up (um backup prototype-saves ->
  %USERPROFILE%\.universal-modder\backups\prototype-saves\20261127-005938.zip; restore: `um backup restore
  prototype-saves`), renamed away, Start-Bridge -SkipGtaLaunch: straight into the void, no dialog, no input, and no
  profile folder written; health 1890 of 2700; `unlockable 1D 15 7E 31 1C 1E 1 2` all owned; d-pad up + X = a claw
  slash (damage 52). So every power comes with the level start (args.txt Level=empty_e3), not from a save: a player
  needs no save of their own. Folder put back; `um backup diff`: nothing changed.
- The human re-confirmed the agent may click STORY MODE (memory note updated).
- SEEN (Prototype log, Legion Square, a spawned GTA ped, labgo `person` walking into it): `contacts in 5 s: 31 put
  back over 1 m/s (people 31 ...), fastest 3.4 m/s` - the stand-in put where the host has it, inside Mercer, every
  tick, and pushed out again (the sweep saw 80 - 120 at a sprint, fastest 25 m/s, and the stand-in "jolted", so not
  hurtable - launchers missed). FIXED (guest): a free person the host has within 1.25 m of Mercer (and 1.5 m in
  height) is left to Prototype's physics, not put back into him; log `people touching Mercer in 5 s: N ticks left to
  Prototype's physics`. Seen (Prototype restarted twice by PID, autostart paused for the builds): 0.9 m - 11 put-backs
  (fastest 2.3); 1.25 m - walk 5 + 2 (fastest 3.2), sprint 6 (fastest 6.0), the sprint's shove `it is Prototype's
  until it rests`.

## 2026-11-27b - The Devastators in GTA; effect smoke no longer cut at his feet
- SEEN: both games had closed (GTA shut down cleanly 05:46). Start-Bridge -GtaOnly relaunched GTA, but after the
  human's internet drop Steam was in offline mode: GTA stopped on "Activation Required" (offline activation data
  could not be loaded). Not worked around (ownership check); the human put Steam online and restarted GTA, autostart
  started Prototype.
- READ (guest): `prototype_heal.txt` only takes 1 - 100 (and SetHealth's handler stops at the maximum), so the
  attacks.md recipe `heal 120` did nothing - D1 with it was a plain 8 m Groundshatter. Critical mass comes from
  consuming GTA's people (G5: B, then Y): 4 - 8 consumes to 116 - 131%. attacks.md now says so.
- SEEN IN GTA (GTA 23472, Prototype 18584 / 25284 / after rebuilds, Legion Square, videos
  %LOCALAPPDATA%\umlab\D*v.mkv with 12-frame sheets D*.sheet.png):
  - D1 Groundspike Graveyard (hold X+Y, critical mass): 5 m damage-250 sphere, 7 - 9 GroundSpikeSpawnCluster,
    WorldConeDamage; spikes over the pergola, hidden by its pillars where they stand behind (D1v.sheet.png); GTA
    people killed (1, 2 on two runs), a car thrown; his health -400 / -600 (the Devastator's cost).
  - D2 Tendril Barrage (hold Y+B): tendrils across the street, 2 GTA people killed (D2v.sheet.png), -400.
  - D3 Critical Pain (LT + hold X+B): GTA's lock-on brackets on a GTA person, the beam, 3 GTA people killed, 299 EP
    (D3x.sheet.png), -400. The first two tries locked on a body / nobody: no hit.
  - D4 Air Groundspike (tap A, at 450 ms hold X+Y 1500 ms): fired (-600, clusters; D4c.sheet.png). A held A only
    charges the jump, so the pair pressed while it is held is a ground move: the first scripts (`0 700 A` /
    `1100 300 X+Y`, `0 1500 A` / `300 2000 X+Y`) gave ordinary air attacks.
  - D5 Air Tendril Barrage (same timing, Y+B): fired (-400, a 25 m sphere), 2 GTA people killed.
  - D6 Air Critical Pain (X+B, also with LT): **not triggered** in 3 scripts (ordinary air attacks; attacks.md lists
    it as needing Cannonball). Stopped there (circuit breaker).
- SEEN (D1v, D3x, D4c): the Devastators' smoke ended in a straight horizontal line at Mercer's feet. READ: a blended
  effect writes no depth, so the export gives it his depth; below his feet GTA's ground is nearer than he is and
  hides it. FIXED (guest, composeAndPublish): such a pixel whose ray meets the plane of his feet (Prototype y of
  playerPosition) in front of him takes that ground point's depth, 0.4 m towards the camera; a wall between the
  camera and him still hides it. First try also showed pale rectangles (additive particle quads found only by the
  colour key), so only pixels with measured coverage >= 0.08 take the ground depth. SEEN IN GTA (D1fix2.sheet.png):
  smoke and debris now reach the bottom of the screen over the plaza, no line at his feet.
- OPEN (seen, not chased): a pale flat slab under his feet in some frames when he stands on a step or kerb (D1d shot,
  D2v frame 6, D3v frame 6, D1fix2 frame 7), and some smoke edges cut along straight diagonals - perhaps the
  near-mesh replay drawing collision boxes from the world feed into the matte. The minimap corner's hard smoke edge is
  by design.
- NEXT (the human's order, 2026-11-27): (1) dissection (Prototype's cut-in-half kills) working on GTA's people,
  (2) lighting passthrough so Mercer is lit like GTA's scene, (3) Prototype rendering at 2560x1440 for quality.
- Commit adeab9b: the ground depth for blended effects, the Devastator results, the critical-mass recipe.
- Tried (GTA night now): claws on (d-pad up), two spawned people walked off, LT + hold Y: a 7-spike cluster came up
  ~3 m in front of him with no lock-on target, big spikes and smoke drawn right in GTA, hidden by the pillars in
  front (GSfar.sheet.png). Groundspike on a locked person 10 - 20 m away still not seen (nobody locked).
  Mercer looks lit as by day in GTA's night - the lighting item the human asked for next.
- Cleanup: removed prototype_labpad / labgo / heal (Prototype) and gta_spawn / gta_goto (GTA);
  proto_compositor.txt = `guest_reproject`, gta_autostart.txt = Start-Bridge. Field note gotchas 52 - 54. Tag
  `baseline-11-27`.

## 2026-11-27c - Groundspike erupts at the locked-on GTA person
- The human: "the claw move still doesnt work when I target peds it just comes up from under mercer fix that before
  continuing".
- SEEN (Prototype log, spike trace `prototype_spiketrace.txt` = 1, a GTA ped locked at 9.4 m): Prototype makes the
  master spike ~1 m ahead of him (row +24 opposite that offset: its facing is minus row +24); our adapter
  (sinkNewMaster) sank it right there, so the cluster always came up in front of him. READ (static_re):
  TargetDistanceCondition 0x1011E660 = |target - subject| < 2.0 m; TargetAngleCondition 0x1011E0B0 = angle between
  minus row +0x24 and the level direction to the target; engine::SupportingSurfaceCondition (vt 0x10E79760 slot 9,
  0x10809C00) = the collision state's "on the ground" byte against its +0xC.
- FIXED (guest, prototype_hook.cpp): in its first second the master goes 4.5 m under the ground 1 m short of his
  lock-on target (a mirrored person / car / object within 40 m, within 10 m in height), facing it. Under a far target
  the master's SupportingSurfaceCondition said yes (nothing to rest on among the feed's boxes) and no cluster came
  (3 runs); the one run where it erupted there it said NO, as it does under his feet and on Manhattan's street. So
  for 2.5 s after it is put under a lock-on target that one test answers NO for that master (logged once per master
  with Prototype's own answer). No lock-on: unchanged (in front of him).
- SEEN IN GTA (GTA 23472, Prototype restarted by Start-Bridge -SkipGtaLaunch - autostart had used its 3 starts;
  claws on, LT + hold Y, %LOCALAPPDATA%\umlab\GSN*.sheet.png, GSF*.sheet.png): 7 locked presses - targets at 22.5 m
  (GSF1: brackets on the person by the fountain, spikes and smoke there, the person thrown up, `ped 698650: killed by
  Mercer`), 13.7 m (before the support fix, GSlock), and 1 - 3 m (GSN2-4, GSF3): cluster target = the person, each
  killed. Two presses without a lock (the person had walked off) came up in front of him, as Prototype does.
- NEXT: dissection on GTA's people, then lighting passthrough, then Prototype at 2560x1440 (the human's order).

## 2026-11-27d - Dissection on GTA's people
- The human: next, dissection with GTA's people, then lighting, then 2560x1440; "run ghidra when necessary".
- READ (Ghidra Query218, games running with the human's OK): proto::fightitems::motion::SpawnGibAction (vt 0x10DA7D64)
  start = slot 5 (thunk 0x1002E2F3 -> 0x10117D80, thiscall, ret 8): +0x1C the body's handle, +0x20 its track (+0x28 a
  MetaObjectTemplate, +0x20 a bone, +0x30 / +0x3C offsets); it spawns one object from the template (0x107F2710, cdecl,
  five arguments), puts it at the bone, copies the body's collision state and wakes its physics.
- SEEN (guest survey, Prototype log `[gib]`): a claw slash that kills a free mirrored person runs SpawnGib twice - two
  GameObjects, each with the whole biped skeleton (67 or 69 joints) ragdolling on its own; the body is gone ~2 s later.
  Prototype reuses its piece objects for the next cut (the pieces followed for one person jumped 30 m to the next).
- BUILT + SEEN (guest): ServerFrame.cut (CONTRACT); pieces hidden from the matte; joints mapped by name (pure3d::Skeleton
  +0x4C name hashes, learnt from his own 67-joint pose) so 69-joint pedestrians pose too (`[skel] a 69-joint skeleton
  ...: the bridged joints found by name`).
- BUILT + SEEN (host, dissection.cpp / skeleton_pose.cpp collapseHalf): GTA's person hidden (mission entity, invisible,
  alpha 0, every tick - once hidden it was drawn whole again otherwise), two CLONE_PEDs (the second one a tick later: the
  second clone of one tick came back 0), each posed by its piece; the other half collapsed at SKEL_Spine1. Tried and
  seen: zero axes only in the object matrices - drawn whole (GTA rebuilds from the locals); zero in both - still whole
  (a degenerate matrix seems refused); 1/100 in both - the half goes, but the kept upper body under a shrunk Spine0 went
  too (one hand left); the kept bone's local now undoes the parent's shrink. Lower half's stump at its Spine0 (its
  Spine1 dangles in Prototype's piece and stretched the shirt a metre).
- SEEN IN GTA (GTA-only shots with proto_compositor `off`, %LOCALAPPDATA%\umlab\CUTH1_a/z/c.png; CUTG_z1/z2 before
  the last fixes): a GTA man in a hoodie and jeans cut by Mercer's claws lay by the wall as two halves - head, hoodie and
  both arms; jeans and a red sneaker - in GTA's own look, next to Mercer in the composite.
- Also fixed (guest): the player-mesh offset is scanned for again every 3 s while unknown (a start where Prototype's
  first 64 draw batches came before his object was known drew nothing of him in GTA - the human: "I dont see anything").
- NEXT: blood at the stumps (GTA decals), the halves' lifetime against GTA's corpse cleanup, other cuts (blade); then
  lighting passthrough, then Prototype at 2560x1440.
- The human after 2b0a4bd: "dissection still isnt 1:1 its just spitting out clones basically not making halves ... I do
  see missing arms sometimes". Close up (the lab's camera) the halves came out right; a guess: at a distance GTA draws a
  person with a lower level of detail, skinned to fewer bones than the collapse covers. BUILT (host, not yet seen):
  the clones get SET_PED_LOD_MULTIPLIER 10 and SET_ENTITY_LOD_DIST 500; lab toggle gta_cutshow.txt `upper` / `lower`
  draws only that half. Handed to the human to test.
- The human after 86fd7e5: "still two whole people and only arms sometimes". READ from the host log of their test: the
  collapsed bones read back at full scale every tick (`object scale 1.000, local scale 1.000`) - GTA rebuilds the
  skeleton after the script tick (its helper/roll bones and skinning ignore what the script wrote), so the halves do
  not reach the picture from a script. Asked; the human: "use prototypes halves for now but I do want you to work on
  the gta drawing hook aswell".
- BUILT + SEEN (both real games, %LOCALAPPDATA%\umlab\PI2.sheet.png, PJ_a.png, PJ_z.png): gta_cut.txt modes - 0 off,
  1 GTA's look (clones posed by the pieces, kept for the drawing-hook work), 2 (default) Prototype's pieces. Mode 2:
  GTA's cut person hidden every tick and deleted when Prototype's pieces go; ClientFrame.cut_by_host (false) has the
  guest leave its pieces visible, and the guest's mesh filter takes draws within 0.8 m of a shown piece into his
  picture like his own (d3d9hook::setExtraBodies, up to 8). Seen: after a claw cut the two pieces lie apart on the plaza
  in GTA's frame (Prototype's look, at the matte's 960x600 - pixelated at a distance, the 2560x1440 item).
- NEXT: the GTA drawing hook (GTA5.exe: where a ped's skeleton is finalised before skinning) for halves in GTA's own
  look; then lighting passthrough; then Prototype at 2560x1440.

## 2026-11-27e - Dissection in GTA's own look: a draw-side hook
- Research (web): CamxxCore's DismembermentASI (public domain, GitHub) hides ped bones by hooking the call sites of
  fragCache::DrawSkeleton (signature (fragCache*, drawBuffer, int, CBaseModelInfo*, int, int64, u8, u8, short
  startBone, short lastSibling, float drawScale)); 0x-FADED kept it alive to 2023; TeamHimes' "Dismemberment Ultimate
  v1.5 for Legacy" (gta5-mods, Aug 2026) works today. The 2017 patterns found nothing in GTA5.exe on disk (0 hits each);
  the human downloaded v1.5 (an in-browser step) - its ASI was only read, in an isolated folder, never installed or
  run: strings, a capstone look at its pattern use and a Ghidra decompile of its hook (ASI only, games closed).
- READ (their ASI): patterns `0F 18 ? 48 8B CA` (+0x170), `44 88 44 24 ? 45 8B C4` (-0x9B, +0xB, +0x7D),
  `41 0F 44 C5 48 8B D7` (+0x13) = the call sites of "CopyOffMatrixSet"; `0F BA 77 ? ? 44 8B D3` (rel32 at -4) =
  getEntityFragCache. Their hook: for a listed ped (fragCache == getEntityFragCache(ped)), before calling the original,
  every bone of the hidden range in the fragCache's matrix arrays (+0x10 and +0x18, 0x40 a bone, count at +0x20) gets
  zero axes and the seam bone's translation.
- BUILT (host, gta_bridge/src/controller/draw_cut.cpp, our own code): the patterns are scanned in GTA's running code
  (its executable sections, in process); the 5 call sites are pointed at a 12-byte jump stub near GTA's code; the hook
  does the collapse for the half-clones (lower half: SKEL_Spine1's subtree onto Spine0; upper half: all but that
  subtree onto Spine1), with SEH around the reads. Dissection mode 1 (GTA's look) uses it and is the default when the
  hook installs, else mode 2 (Prototype's pieces).
- SEEN (GTA 32292, gta_bridge.log): `[drawcut] patterns: CopyOffMatrixSet #1 1, #2 1, #3 1, getEntityFragCache 1`, all 5
  call sites -> one function, `5 of 5 call sites hooked`; `5313 draws cut by the draw hook in the last 5 s` with two
  halves. SEEN IN GTA (%LOCALAPPDATA%\umlab\DC_off.png - compositor off, GTA alone; DC_z1.png; DC_on.png - composite):
  a GTA woman cut by Mercer's claws lies as two real halves in her own clothes - blouse, arms and head; skirt, legs and
  shoes - where Prototype's pieces lie, Mercer between them.
- NEXT: the human's verdict; blood at the stumps; then lighting passthrough; then Prototype at 2560x1440.
- The human after 3d459e8: "they arent being cleanly cut anymore theyre just cloning a lot now", then "its actually
  still cutting just sometimes looks like clones at first". READ (their session's log): 8 cut people lying about at
  once = 16 halves = all 16 places of the draw hook, so further clones were drawn whole. FIXED (host): the draw hook
  holds 48 halves, at most 12 cut people at a time (the oldest go, with GTA's hidden person), and a clone is shown only
  once the hook has its fragCache (with a 600 ms fallback, logged). SEEN: `cut by the draw hook 0 ms after it was first
  posed` for every piece (GTA has the fragCache at once). SEEN (GTA alone, %LOCALAPPDATA%\umlab\CV_cut.png, 4 fps):
  Prototype's two pieces can land side by side, in line - drawn right, but from afar the pair reads as one person
  lying there: the missing blood at the stumps (Prototype's spray and gore) is what makes the cut read in Prototype.
- NEXT: blood at the stumps / the cut (GTA decals and particle effects at the seam) - then lighting, then 2560x1440.
- The human: "check if vertical cuts work aswell" - "there have been multiple cut vertical down the middle already".
  SEEN (the human's two vertical cuts at their feet, screenshots %LOCALAPPDATA%\umlab\userfeet.png / userfeet2.png with
  Prototype's own pieces): both were the gib pair 8AB46EA3 / E835481C (one arm and one leg, split down the middle); the
  waist cuts seen were A6800371 / 23B65545 and 709EE04E / 13108244 (043ED772 / 6DEA9E98 once, blade, not classified).
- BUILT (guest): ServerFrame.cut piece + 2 for that pair (a cut down the middle; CONTRACT, protocol comment).
  BUILT (host, draw_cut cutSide): a vertical half keeps one arm and one leg; the other side's arm and leg fold into the
  body (no axes, at their parent bone), and the middle bones (root, pelvis, spine, neck, head) are drawn half as wide
  across the body (axis: dropped thigh -> kept thigh) and moved a quarter hip width to the kept side - a bone can squash
  the torso, not cut its mesh down the middle. Piece 0 keeps the left side. SEEN in the log: `[cut] person 761884: cut
  down the middle (left / right halves)` during the human's play; the look not yet judged.
- The human: "is there anyway you can add gore". BUILT + SEEN (host, dissection.cpp gore(); %LOCALAPPDATA%\umlab\GO_b.png,
  GO_z1.png, GO_z2.png, GO_c.png - GTA alone): once a half is shown, GTA damage packs SCR_Torture + BigHitByVehicle and
  four ShotgunLarge wounds at its cut bone (Spine1 / Spine0, Spine2 for a vertical cut) - the halves lie blood-soaked
  at the stump; blood spurts (core / blood_stab on the cut bone, `started` in the log). Blood decals (ADD_DECAL 1010 /
  1015): none seen under the halves at first (18th argument TRUE, on the ground); changed to FALSE and 0.3 m above.
  The human: "those blood effects drop performance so dial them back especially pools" - now three spurts a half over
  1.3 s, no pools under the halves, one 1.2 m spatter where the cut happened. gta_gore.txt `0` = none.
- READ (Dismemberment Ultimate's dismemberment dlc.rpf, OPEN RPF7, read-only): its gore is 30 "cap" models - flesh caps
  for every cut (dsm_cap_upper / dsm_cap_lower for the waist; head, shoulder, upperarm, forearm, thigh, calf; _f, _ff,
  _xl sizes) - attached to the stump bones. Using them needs an OpenIV mods folder (this GTA has none) and their pack;
  the human chose to skip caps for now.
- NEXT (the human's order): GTA guns through Prototype's system (pick up GTA guns, fire them), cops not all carrying
  assault rifles; then lighting passthrough; then Prototype at 2560x1440.
- DECIDED (the human, 11-27): cops - the Prototype soldier stand-ins are disarmed and GTA's cops shoot with GTA's own
  weapons (patrol pistols, SWAT rifles), those hits damaging Mercer; Prototype's soldier AI still decides hostility.
  Picked-up guns - "GTA look, Prototype fire": a dropped GTA gun becomes a Prototype gun of the nearest type (rifle001,
  the RocketSoldier's launcher, ...) that Mercer grabs and fires by Prototype's rules, drawn in GTA's picture as the
  GTA gun in his hand (Prototype's model hidden), with GTA's sound.
- The human: "you can ignore the pistol I guess since he doesnt have a pistol animation": GTA pistols are not picked up; rifles, SMGs, machine guns and shotguns map to Prototype's rifle, launchers to its launchers.
- BUILT + SEEN (both real games; guest HookedShootStart on proto::fightitems::motion::ShootAction vt 0x10DA7440 slot 5,
  thunk 0x10007248 -> 0x101122F0; host combat.cpp counts officers' hits): two spawned LSPD officers turned hostile
  by Prototype's soldier AI (`hostile to Mercer ... the host's officer fights him`), the stand-in's shot was held back
  (`its shot held back (1 in 5 s) - GTA's officer fires GTA's gun`), and GTA's officers' pistol hits counted on Mercer
  (`Los Santos took 22 points off the ped`, 22 a hit, his health 68%). prototype_soldierfire.txt "1" / gta_officerdamage
  .txt "0" = the old way (Prototype's rifle as the damage).
- NEXT: GTA guns picked up through Prototype (GTA look, Prototype fire; no pistols); then lighting; then 2560x1440.

## 2026-11-28 - GTA's guns in Mercer's hands, fired by GTA

- The human: "make it so we can use the gta guns with the prototype system so we can pickup gta guns and use them";
  then "I want all the gta weapons to actually shoot like gta but aim with prototype"; pistols left out (no pistol
  animation); "LT is the aim not RT and shoot is x on prototype".
- BUILT (host, gta_bridge/src/controller/guns.cpp): armed GTA people within 60 m are noted with their gun (groups SMG,
  rifle, MG, shotgun, sniper) and SET_PED_DROPS_WEAPONS_WHEN_DEAD false; when one dies, the gun is listed in
  `ClientFrame.guns`. GTA's model is drawn on each Prototype rifle lying about (`ServerFrame.guns_lying`) and in his hands
  (`ServerFrame.gun`): barrel from his rear hand through the front one (turned the way he faces), upright about the
  barrel, grip in the rear hand. His GTA ped is given the real weapon (infinite clip) and, while Prototype's shot count
  rises (350 ms window), SET_PED_SHOOTS_AT_COORD at his lock-on target's chest (SKEL_Spine3) or 120 m along the barrel;
  removed when he drops it. The gun models are left out of the people mirror and the world feed.
- BUILT (guest): runGunsJob puts rifle001 (0x12B856284C91947B, grabbable `firearm`) at each listed spot, tracks who holds
  it, and sends `gun` / `guns_lying`; HookedHitPosStart blocks ShootCalculateHitPositionAction (vt 0x10DA7500 slot 5)
  for Mercer only, so Prototype's bullet finds no hit; ShootAction itself is no longer blocked for him (blocking it
  stopped firing after one shot). Lab spawn `ped <model> rifle` gives the GTA person a carbine.
- SEEN (both real games, the human playing): grab with B took the rifle lying where a SWAT officer died; "shooting is
  working", "it hurts people in gta" (GTA's carbine fire, GTA's damage). Fixed on the way, each SEEN: the gun was
  enormous (CREATE_WEAPON_OBJECT's 7th argument is the scale, not the heading); sideways / tilting while running (the
  barrel picked from his facing every tick flipped) -> placed from his hands; he slid while holding it (a prop stand-in
  was made for the GTA gun model and pushed him) -> the model is ignored by the mirror and the feed.
- SEEN (%LOCALAPPDATA%\umlab\HOLD2_on.png, HOLD2_aim.png): the carbine at normal size, level in front of his chest with
  both hands on it, barrel along his hands. LT aim looks the same as idle: Prototype's aim pose is not different there.
  The human's verdict on the hold, and whether the slide is gone, are still to come.
- NEXT: the lighting passthrough (a subagent built it on t3/gta-scene-lighting, off by default, not run yet); then
  Prototype at 2560x1440. Launchers not bridged yet.

## 2026-11-27 lighting passthrough (subagent)
- Task (the human's order, item 2 after dissection): Mercer looks lit as by day in GTA's night; make him and his
  effects look lit by GTA's scene. Worked in a worktree with both games owned by another agent's live test: nothing
  launched, injected, deployed or copied into either game folder. Evidence below is READ (source / static reads) and
  BUILT only - nothing of this has run in a game.
- BUILT (compositor, ProtoPassthrough.fx + addon.cpp; toggle `proto_lighting.txt` in the GTA folder, absent = off):
  a grade on Mercer's guest colour before the composite, `guest_reproject` only. Three new passes: GTA's frame at 1/8
  size (linear, each texel weighted exp(-|GTA depth - his depth| / 6 m), so the sky and far city count for nothing),
  a 1x1 estimate (62 samples on four rings round his hips plus two rows on the ground at his feet, at mip 1; log-average
  luminance + mean colour; eased with a 350 ms time constant), and a 1x1 store for the easing. The grade: GTA's level /
  `reference` (default 0.12 linear) as a gain, fused in log space with a clock prior (time of day, weather amounts,
  interior); 45% of the surroundings' colour taken as the light's; Prototype's own shading contrast pulled towards his
  mean luminance (measured by the addon over alpha-255 pixels with a real depth) and slightly desaturated as the gain
  drops; HUD pixels (guest depth 0) never graded, effects (alpha < 1) at 40%. Modes: `on`/`auto`, `screen`, `clock`,
  `split` (graded right of the screen's middle: an A/B on him), `debug` (the sample dots and three swatches top right:
  screen estimate with a confidence bar, clock prior, result), plus `[strength] [reference]`. ReShade.log line
  `ProtoCompositor: light ...` every 5 s. In full outdoor daylight he is never darker than 0.40 (linear).
- BUILT (host, gta_bridge scene_light.cpp): the block `Local\ProtoGtaLighting` (PGTL v1, 64 bytes) at 4 Hz:
  GET_CLOCK_HOURS/MINUTES, the weather transition (_GET_WEATHER_TYPE_TRANSITION, fallback _GET_CURRENT_WEATHER_TYPE)
  reduced to cloud / fog / snow by our own table of GTA's 15 weathers, GET_RAIN_LEVEL, GET_INTERIOR_FROM_ENTITY of the
  player ped (Mercer's place in takeover). `[light] clock ...` in gta_bridge.log every 10 s. A separate block, not
  placement v3, so mismatched plugin / compositor builds still work (no block = the picture estimate alone).
- READ (tools/static_re.py, small targeted reads of prototypeenginef.dll, no capstone sweep): Prototype has its own
  time of day driving its lights - strings proto::TimeOfDayManager, GlobalLightingRig (SkyParameters,
  GlobalLightParameters, CloudParameters, Light::LightData) as TimeOfDayVarChannels, script ops tod_SetTimeOfDay /
  tod_GetTimeOfDay / tod_SetSpeed / tod_StopTimeAt / tod_BlendTo / tod_SetBaseProfile, start option LockTimeOfDay.
  Registration block 0x1051DFE0 binds them as closures on the manager; the manager is the global [0x1126F968]
  (0x328 bytes, made by 0x1051F2C0, ctor 0x1051EF20). tod_SetTimeOfDay = 0x105162D0 thiscall(float hours) ret 4:
  skipped while +0x40 (lock) is set, clamps 0..24 ([0x10DE506C] = 24.0), stores +0x24, then 0x1004927E(1).
  tod_GetTimeOfDay 0x105143B0 = +0x24; tod_SetSpeed 0x10514580 writes +0x3C (skipped while locked), tod_GetSpeed
  0x105145A0 reads it; LockTimeOfDay = 0x10516330: set time, speed 0, lock byte 1.
- BUILT (guest + protocol, engine side; toggle `prototype_timeofday.txt` in the Prototype folder, absent = off):
  `ClientFrame.clock_hours` (GTA's clock, sent always, acted on only when asked); `host` = on the engine thread
  (runSimJobs -> runTimeOfDayJob) Prototype's speed is held at 0 and tod_SetTimeOfDay is called with GTA's clock in
  5-minute steps; a number = LAB hour; off restores the speed Prototype had. A locked manager (LockTimeOfDay in
  args.txt) is left alone. While it follows, the published frames carry descriptor flag 16 and the compositor drops
  its clock prior (keeps only shade / lamps / inside on top). `[tod] ...` log lines. CONTRACT, README, FEATURES updated.
- VERIFIED HERE ONLY: `scripts\build.ps1 -Component Both` builds gta_bridge.asi, ProtoCompositor.asi and
  prototype_headless.dll with no warnings (into the worktree's dist\); the shader's four entry points compile with
  fxc ps_5_0 after a mechanical ReShade->HLSL translation (ReShade's own compiler not run - load it in ReShade and read
  ReShade.log for errors first). A Python mirror of the grade gives (display values, his mid-grey 0.45): noon street
  0.46, noon shade 0.32, dusk 0.31, lamp-lit night street 0.20, dark night alley 0.14, a lit store at night 0.39.
- NOT KNOWN: whether Prototype's void level (empty_e3) has a time-of-day profile that changes his light (if not,
  prototype_timeofday does nothing visible - read the `[tod] ... reads back` line and look at him); what
  0x1004927E(1) costs per call; whether GET_INTERIOR_FROM_ENTITY follows a ped placed by SET_ENTITY_COORDS every tick;
  the right `reference` for GTA's tonemapped frame; whether the ring picks up Mercer's own effects' glow on GTA surfaces
  (it cannot: GTA's frame has no Prototype pixels before the composite).
- TO TEST (the human, both games closed for the deploy): copy dist\gta_bridge.asi and dist\ProtoCompositor.asi to the
  GTA folder, gta_compositor\shaders\ProtoPassthrough.fx to <GTA>\reshade-shaders\Shaders\, and (for the engine side)
  dist\prototype_headless.dll where Start-Bridge injects it from; start as usual. Then, at GTA night: `proto_lighting.txt`
  = `split` (A/B), `debug` (dots green round him, swatches), `on`; with `prototype_timeofday.txt` = `host` and
  `proto_lighting.txt` = `on` for Prototype's own night. Remove both files to go back.
- NEXT: the human's verdict and tuning (`reference`, kNightGain, kNightContrast at the top of the shader); GTA's sun
  direction needs either a normal buffer from the guest (another matte channel) or Prototype's own sun direction set
  from GTA's (GlobalLightingRig's light data, not read yet); then Prototype at 2560x1440.
- Commit ef419bc: the lighting passthrough (compositor grade, scene lighting block, Prototype's time of day from GTA's clock), built only.

## 2026-11-28b - GTA's gun on Prototype's rifle; no Prototype bullets

- The human: "he still isnt holding the gun correctly can you use the prototype rifle positon to line it up, and I dont
  want to shoot the prototype bullets". SEEN (%LOCALAPPDATA%\umlab\HOLD2_on.png): placed between his fists, the
  carbine lay across his chest, barrel sideways - his fists are not on a rifle's line.
- BUILT (host, guns.cpp): GTA's model is put on Prototype's rifle matrix every tick - its bounding-box centre on the
  matrix origin (GET_MODEL_DIMENSIONS), barrel and up two of the matrix rows. Default barrel row 2, up row 1 (Prototype
  is y-up); while he aims at a locked-on person the row pointing at their chest (|cos| > 0.9 for 20 ticks) becomes the
  barrel, kept across pickups, logged `[gun] learned from his aim`. Signs from his facing / the sky, with hysteresis.
  Every 3 s `[gun] on Prototype's rifle: ... his hands on GTA's model (along/up/right m)` - to tune the grip offset by.
  Lying guns use the same rows. gta_gunaxes.txt still overrides.
- BUILT (guest): Mercer's ShootAction does not start (no Prototype bullet, tracer, flash or sound); X held (from the
  pad hook) raises the count the host fires GTA's gun by. prototype_gunbullets.txt "1" = Prototype's shot again.
- Built clean; NOT yet run. NEXT: the human's test - aim at someone with LT once so the barrel is learned, then judge
  the hold; read the hands line for the grip offset.
- The human after 7bb3ad7: "shooting works but the gun placement isnt right its basically 90 degrees turned". SEEN
  (gta_bridge.log): learned from his aim `barrel -2 up 1`; his hands on the barrel line (front hand +0.32 m, rear hand
  -0.04 m along it, 0.06-0.14 m to its right, ~0 up) - Prototype's matrix is right; GTA's model was not: its box is
  x -0.34..0.41, y +-0.03, z -0.13..0.08, so GTA's gun models lie along +x, not +y. FIXED (host): the barrel goes on
  the model's +x (+y = up x barrel), the box centre likewise; one box read per model (the log repeated it). Built; the
  human's look pending (GTA must be closed to deploy the ASI).
- The human after 48f6793 (with the bridge restarted for them): "shotgun is lined up much better now if you can scoot it
  up a little so the hand looks like its on the grip". SEEN (log): his rear hand 0.07 m along, -0.02 m up from the
  model's origin. BUILT: the model lifted 0.05 m along its up by default; gta_gunlift.txt `<up> [<along>]` tunes it live.
- The human: "for now we wont worry about the placement but make sure each gun is firing what its supposed to the
  carbine sounds like a MG". READ (guns.cpp): SET_PED_SHOOTS_AT_COORD fires one shot per call and it was called every
  script tick (~60/s) while X was held - every gun became a machine gun. FIXED (host): one shot per the held gun's own
  time between shots (GET_WEAPON_TIME_BETWEEN_SHOTS 0x065D2AACAD8CF7A4, weapons.meta; a per-group value if that gives
  nothing in 30-5000 ms), logged at pickup; the fire stops 150 ms after X (was 350). The weapon itself was already the
  dead ped's own (GIVE_WEAPON_TO_PED with its hash). Built; not yet deployed (GTA running).
- NEXT (the human's order): helicopters as lock-on targets; finish the lighting passthrough.

## 2026-11-28c - Lighting passthrough in the game; Mercer's shadow by GTA's sun

- SEEN (GTA, both games; %LOCALAPPDATA%\umlab\LIGHT_split1.png): the merged shader compiled in ReShade
  (`Successfully compiled ProtoPassthrough.fx`), `proto_lighting.txt` = split drew the A/B line through him, the host's
  block was fresh (`clock=10.27 cloud=0.44`). The grade alone changed little: he looked dark in GTA's day.
- SEEN (prototype_headless.log, LIGHT_tod1.png): `prototype_timeofday.txt` = host -> `[tod] Prototype's clock was at 2.31
  h ... set to 10:30 (reads back 10.50 h)`: Prototype had lit him for 2 am all along. At 10:30 he is daylit - blue
  jeans, bright shirt - and sits in GTA's day. Both parts now ON by default (absent = on, `off` = off); the guest's
  default takes effect with its next build (the file says `host` meanwhile).
- The human: "I want to be able to see his shadow" - "do it with the lighting passthrough ... thats the entire point".
  BUILT (our own design): scene_light v2 sends GTA's sun (a Los Santos sun path from GTA's clock, lat 34, decl +15;
  gta_sun.txt turns / scales it) and a shadow strength (sun height x clear sky x outdoors); the add-on turns it into
  GTA's camera space; the shader steps from each GTA surface point within 9 m of him towards the sun through his guest
  depth (inside = behind his surface by < 0.45 m, body alpha) and darkens GTA's linear colour by 0.6 x strength.
- LAB: gta_spawn.txt `clock <hour> [minute]` sets GTA's clock (to judge the lighting at any hour).
- Built clean; not yet seen. NEXT: deploy (GTA restart), judge the shadow against GTA's own; then helicopters.
- SEEN (GTA, 08:03, EXTRASUNNY, sun (0.83 -0.06 0.55) shadow 1.00; %LOCALAPPDATA%\umlab\SHADOW_off.png / SHADOW_on.png /
  SHADOW_diff.png): with the passthrough on, his shadow lies on GTA's cobbles from his feet away from the sun; a GTA
  pedestrian spawned beside him (SHADOW_ref.png) casts GTA's own shadow the same way (screen right, a little up) - the
  bridge's sun path agrees with GTA's at 8 am. Its far edge was spiky (32 quadratic steps): now 48 even steps of ~12 cm,
  jittered per pixel. Copied into the GTA folder; ReShade loads it with the next start (no reload key set).

## 2026-11-28d - Helicopters as lock-on targets

- The human: "add helicopters being targeted". READ: Prototype's own helicopters (HELICOPTER_AIR, GUNSHIP_AIR) come with
  its mission data - none in the void; its lock-on already takes our car stand-ins ("his target: car 302127", 10-19).
- BUILT (host, people_mirror): GTA helicopters (IS_THIS_MODEL_A_HELI) within 150 m, at most 2, listed with the cars as
  kCar | kHeli (0x800, protocol.hpp) and size 1: the guest's car stand-in (hidden, its velocity zeroed and put where
  the host has it every tick) hangs where the helicopter flies, for Prototype's lock-on. Log `[people] helicopter N
  listed`. The gun fires at a locked-on vehicle's middle (not a ped bone), and learns its barrel from people only.
- LAB: gta_spawn.txt `heli [model]` = a police Maverick (unless named) with a pilot, 40 m ahead and 30 m up,
  TASK_HELI_CHASE on him at 30 m.
- Built; not yet run.
- SEEN (GTA restarted for the helicopter build): Prototype (PID 30168, running since the morning) had frozen - its game
  thread (0x4FA4) no longer presented (Present stuck at 197032) or read the pad; the bridge logged "Prototype's frames
  stopped". READ (thread context sampled 5x, modules mapped): EIP fixed at 0x1068231A, a loop at 0x10682310-0x1068231D
  walking a chain of 16-bit indices (in FUN 0x106822D0, a pool's linked-list removal) for an index never found - the
  chain had a cycle. Called from 0x10684685 (in 0x10684580) <- 0x106848A2 (0x10684840, through an object's +0xC4)
  <- 0x10657BEA <- prototype_headless.dll +0x6CAC5 / +0x90575 / +0x7586C (runSimJobs from the xinput hook) - one of our
  engine-thread jobs removed or moved something whose pool list was corrupt. Not yet pinned (needs Ghidra on 0x10657B..
  and the guest's map); the new Prototype (PID 29084) came up by itself. Watch for a repeat.
- SEEN: lab `heli` -> `[spawn] a helicopter (model 0x1517D4D9) with a pilot ... chasing him 30 m up`, `[people]
  helicopter 420946 listed 51 m from him`, guest `[people] car 420946: stand-in made at (40.0, 632.4, -0.1)` - in the
  air. The lock-on itself is the human's test (LT).
- The human: "he can now target and attack helicopters but the propellers do damage to him unlike in prototype". SEEN:
  LT locks on to GTA's helicopter (its stand-in) and he attacks it. FIXED (host, combat.cpp guardHealth): what the ped
  loses to a helicopter itself - WEAPON_HELI_CRASH (0x145F1012), or a helicopter within 40 m as the damaging entity - is
  not counted on Mercer (logged `[hurt] ... from a helicopter's rotor or body: not counted`); its crew's guns still
  count (their damage entity is a ped). Built; deploy with the next GTA start.
- The human after c32e516: "still got hurt by the rotors". SEEN (gta_bridge.log): `Los Santos took 11880 points off the
  ped` in one go - no `[hurt] ... from a helicopter` line: GTA credited the blade hit to neither the helicopter nor
  WEAPON_HELI_CRASH. FIXED (host, combat.cpp helicopterGuard, every tick): no collision between the ped he drives and
  any helicopter within 40 m (both ways; his collision is Prototype's, the helicopter has a stand-in), and damage counts
  as the helicopter's when it or its pilot is the damaging entity, or the ped was within a rotor's reach (11 m across,
  -4..+5 m in height) in the last 400 ms. Built.
- The human: "not getting hit by the rotors now" (SEEN fixed) "but after it blows up the hitbox seems weird I need to be
  able to grab the blown up helicopters and throw them aswell like prototype lets you". READ (people_mirror gather):
  every dead vehicle was skipped - no wreck ever had a stand-in, so a wreck was only the world feed's vehicle box.
  BUILT (host): wrecks (cars and helicopters, IS_ENTITY_DEAD) within 10 m are listed like cars (a helicopter's size by
  its length - the bus template for a Maverick), so Prototype's grab takes them and its throw throws them; a car
  Prototype wrecked is still left out only until it has blown up here. The rotor-reach backstop counts working
  helicopters only (a wreck's rotor is still). Built.
- The human: "it works now the hitbox is fine and I can grab and throw the helis" (SEEN: wrecks grabbed and thrown);
  "sometimes running off roofs mercer will keep running and I fell off something in a weird spot and prototype froze".
- SEEN (Prototype PID 29084, thread contexts sampled): the same freeze as before - EIP 0x1068231A, from our
  prototype_headless.dll +0x7586C via the physics context's remove 0x10657B60 (READ: if in the context, the world's
  remove, then 0x10684840 -> 0x10684580 -> 0x106822D0, which unlinks an item from an index-chained bucket with NO
  end check). The host's last `[air]` lines put him 1.8 m over anything of GTA's at (-791, 142) - on something of
  ours. The feed reports 0 failed operations in 64562 jobs, so the trigger is not pinned.
- FIXED (guest): 0x106822D0 is replaced (inline jmp, prologue checked) by the same unlink that stops at the chain's
  end (0xFFFF) or after 65536 steps - the item is left, counted (`%u chain unlinks that found nothing` on the [feed]
  line) and the game goes on. And a pooled feed box still in the context when it is re-shaped is taken out first
  (`%u found still in when re-placed`). SEEN: `hook: broadphase chain unlink (0x106822D0) replaced ...: yes` in the
  new Prototype (autostart paused while the DLL was linked, then restored). The roof run-on not looked into yet.

## 2026-11-28e - Frame dips in fights, lock-on below him, absorbed halves

- The human: "im fighting a lot but getting a lot of frame dip"; "sometimes the bodies take a little to disapear after
  absorbtion if theyre seperated"; "locking onto people that are below me seems bugged the lock on is always above
  their heads in the air".
- READ ([perf], this session): ticks 14-19 ms apart, max 33-98 ms; whole script tick ~3 ms avg, 8-16 ms max, most of it
  "people" (2.3 ms avg, 13.6 max) - which also held dissection and guns. BUILT: [perf] splits people / dissection /
  guns; the people mirror's object scan leaves out objects beyond its range before asking GTA anything else (every
  object of the world went through four more natives each tick); the shadow march is skipped outside his shadow's
  corridor (a distance-to-segment test, 1.7 m).
- READ (guest log): 1815 `put N m higher, on top of the feed's solid` this session (0.6 - 2.4 m) - the feed's ground is
  one 2 km slab with its top at his ground, so anyone downhill / below a ledge is inside it and their stand-in (where
  Prototype draws its lock-on) was lifted to the slab's top. BUILT (guest): a person who would go up > 0.8 m (out
  again under 0.4 m) is put where GTA has them with its physics off (engine::PhysicsSetEnabledMessage 0x10D94E68, id 3
  sub 0x11; only on change), physics back on once held, flung or dead. The same slab is the likely cause of "running
  off roofs mercer will keep running" (it follows his ground; not changed yet).
- READ (dissection): a cut person went only once BOTH pieces had been silent 3 s; an absorbed half stayed drawn,
  frozen. BUILT: the guest says a gone piece for 1 s ({person, 100 + piece} in ServerFrame.cut); the host hides that
  half at once (and any half silent 0.5 s) and removes the cut when both are gone.
- Built (host, guest compiled; deploy needs both games restarted); not yet seen.
- SEEN (host [perf] after faa48c3, the human fighting): whole tick 1.0 - 1.3 ms avg (was ~3), max ~5 ms; "people"
  0.36 ms avg (was 2.3); ticks at most 13 - 17 ms apart (was up to 98). Dissection spikes to ~4 ms (making clones).
- The human: "prototype is still dropping heavy frames in intense fights". READ: runSimJobs (every guest engine-thread
  job: stand-ins, feed, gibs, guns...) is called from the pad read AND from HookedWorldMatrix - once per world-matrix
  update, i.e. many times a frame with bodies, gibs and effects about; the guns job and others are not gated.
  BUILT (guest): runSimJobs runs at most once every 3 ms; `[jobs] N calls, M runs in 3 s | avg / max ms: feed, lab
  stand-ins, people, gibs, guns, the rest` every 3 s.
- The human: "the corpses seem to rise and lower depending on mercers y position". READ: the cut halves are posed by
  Prototype's pieces, which lie on the guest's ground slab - at his height - and the GTA rifles lying about are put on
  Prototype's rifles, likewise. BUILT (host): a piece within 0.6 m over the slab is moved to GTA's ground at its spot
  (GET_GROUND_Z_FOR_3D_COORD, read every 300 ms per half); a lying rifle is put on GTA's ground there.
- Built (host; guest compiled, linked at the next Prototype restart).
- SEEN (both games, the human fighting with 82ad72b): "everything was working I think" - [jobs] in fights 2158 - 2801
  calls -> 256 - 304 runs per 3 s (the gate cuts ~9x). Then "prototype froze when i was doing the big move where
  tentacles go in all directions" (the Tendril Barrage). READ (thread sampled): the game thread at 0x10689FE0 - 0x10689EE0's
  walk of the same 16-bit chain table (head [+0x3C], next [+0x34]) until 0xFFFF, which never comes: a cycle. The guard
  saw nothing before it (0 still-in, 0 unlinks that missed, 1743 lines). READ (the [feed] lines): the context held 413 -
  430 of its 512 objects all session, ours 300 - 320, the engine's own up to ~260 in fights - an old note in the source
  says past 511 the engine writes outside its link arrays and the chains go cyclic (both hangs seen before, in these
  two functions). A Devastator's burst outran the shedding (16 boxes a frame from 470).
- FIXED (guest): no feed add once the context holds 360 (was 430); shed from 400 (was 470), 64 boxes a run (was 16).
  The [jobs] line says the context's peak (`physics objects at most N of 512`). Prototype restarted alone (autostart
  paused for the link): `physics objects at most 334 of 512`.
- The human after 9fe6dbf (playing a while): "its a lot better but still drops some". READ ([jobs], 637 lines): no
  freeze; physics objects at most 457 of 512; people 1.8 ms a run on average with single runs of 34 - 42 ms (the
  hitches); guns ~1.5 ms a run while he holds one; feed up to ~18 ms once. BUILT (guest): the [jobs] line says how
  many stand-ins were made and the slowest (ms), and a stand-in over 5 ms to make is logged with its kind - to tell
  whether the people spikes are spawns; his hands for the gun row read every 200 ms (his whole pose was read every
  run). Compiled; linked at the next Prototype restart.
- SEEN (a84316e, Prototype restarted alone): stand-in spawns cost at most 0.5 ms (51 in the first 3 s, then 0 - 2);
  the people job still peaks at 6 - 12 ms in runs that made none - the spikes are in the per-tick work, not spawns.
  BUILT (guest): `[people-perf]` every 3 s, the people job by phase (host list + spawns, each stand-in, faction /
  disguise / held, cut pieces, rows), avg / max ms. Compiled; linked at the next Prototype restart.
- SEEN ([people-perf], fc924af, the human playing): "each stand-in" up to 14 ms, "faction / disguise / held" up to 21
  ms (0.2 - 0.4 avg). READ: the latter holds sweepLeftovers - a pass over all 16384 handle slots (VirtualQuery per
  region), once a second and five times a second while a death is fresh; its own line: `8 - 21 ms at worst` per pass.
  And every free stand-in was teleported (a script call) with a velocity read and reset 60 - 100 times a second.
- BUILT (guest): the sweep's pass is spread over runs, 2048 slots a run (memory regions asked afresh each run); a free
  stand-in is put again only when its person moved > 1 cm, it drifted > 5 cm, or 100 ms passed (its velocity read and
  reset only then); [people-perf] ends `puts N (M ms in all), K not needed`. Compiled; linked at the next Prototype
  restart. Note: the autostart starts Prototype at most a few times per GTA session (kStartsMax) - after that the
  start script is run by hand (`Start-Bridge.ps1 -SkipGtaLaunch -NoStoryModeWait -NoDeploy`).
- SEEN ([people-perf], 971224d, the human fighting): "each stand-in" 3 - 9 ms a run (puts only ~0.1 ms of it), "cut
  pieces" ~5 ms a run, steady. READ (tools/profile_guest.py - our own sampler: the game thread 0x5DBC suspended ~4000
  times, its EIP and stack mapped with dbghelp and the guest's PDB; ntdll leaves named from its exports): 78% of the
  samples had our code on the stack; ~75% of all samples in ZwQueryVirtualMemory under safeRead (and readers built on
  it: runGunsJob, bridgedIndices, readSkeletonAt, findBehaviour, contextUsed) - every safeRead asked the kernel first.
  Prototype's own waits ~5%.
- FIXED (guest): safeRead remembers what VirtualQuery said of up to 32 regions per thread for one timer tick (~16 ms);
  a read inside one is a plain copy under SEH. Compiled; linked at the next Prototype restart.
- SEEN: "fps seemed solid" (1bea32a) "but my prototype just froze when I tried a x + y move". READ (thread sampled):
  0x10689EE0's walk again, following chain index 0xE560 (esi 0x200 = the 512 limit); the context at 410 and being
  shed just before. Prototype restarted with our share cut (kFeedMaxLive 150, adds stop at 300, shed from 340) - and
  still held 307 - 326 with only 69 - 124 of ours: the engine's "own" share ~240.
- READ (guest log): 555 `[gun] ... no longer listed by the host - taken away` today (24 in the last short session),
  each a Prototype rifle we made, only hidden and sunk 900 m (sinkStandin) - still in the physics context for good;
  and a fresh Prototype made 41 rifles at once for the host's two-minute list of dropped guns.
- FIXED (guest): such a rifle is destroyed (destroyObject), not sunk; rifles are made only within 40 m of him, at
  most 6 lying about; one over 60 m away is destroyed and made again if he comes back while it is listed.
  Compiled; linked at the next Prototype restart.
- The human (6ff93d9): "randomly couldnt air dash not sure if that was because of a legit gameplay thing or a bug";
  "not sure devestators are working how they should". READ (guest `[dash] press` lines, A in the air, > 3 m up, stick
  held, < 10 m/s sideways before): with RT held 41 - 47% gained > 4 m/s sideways, without RT going down 15% (4 of 26) -
  the air dash wants RT; the misses with RT look like Prototype's per-jump limit, and the known low-health rule (no air
  dash at half health or below, MODLOG session 29) still applies. No bridge cause seen. Devastators: no log of theirs
  beyond the surge settings - waiting for what the human sees.
- The human: "my health is above half and its not working"; "its the critical mass X + Y one ... I dont think all the
  spikes are coming". READ: `prototype_heal.txt` 100 took him out of critical mass (3501 -> 2500 of 2700); the
  [dash] presses after: the first A (RT held) in a jump bursts (4.5 -> 18.0, 5.1 -> 11.4, 11.5 -> 16.7 m/s), a
  second one before landing does nothing (6.5 -> 6.5, 10.1 -> 10.1) - one air dash per jump, Prototype's rule.
- READ (spikes): the master on his ground (708.8) but the critical-mass Groundspike's clusters 35 - 65 m out at
  691.9 - on the slab, 17 m under GTA's ground there: with our share cut to 150 boxes the far terrain was gone.
  CHANGED (guest): kFeedMaxLive 220, adds stop at 340, shed from 380 (the context at rest was 136 - 207 once the
  rifle leak was fixed). Compiled; linked at the next Prototype restart.
- The human: "im on flat ground its still not working right" (the critical-mass X + Y). READ (guest log): ~20 clusters
  at ground height (586.2) within ~15 m - the spikes are there in Prototype. SEEN (both windows recorded for 150 s,
  %LOCALAPPDATA%\umlab\spikes\, frames at 35 / 36 s: cmp_35_36.png): Prototype's own picture has the whole ring of
  spikes round him, GTA's composite only the few in line with him. READ (prototype_d3d9.cpp): batched elements are
  kept only within kWorldReach of him - 40 m as a SUM of the three axis distances, so a spike 25 m off on both axes
  (sum 50) was left out as world; single meshes have 60 m straight-line (looseMeshNear). A `dumpfar` sweep during the
  move showed the single-mesh path keeping its near meshes. CHANGED (guest): kWorldReach 100 (~60 m diagonally).
  Compiled; linked at the next Prototype restart.
- The human (efba4dd): "still not really seing spikes". SEEN (both windows recorded again, frames at 69 / 71 s:
  %LOCALAPPDATA%\umlab\spikes\cmp2.png): Prototype's picture full of the spikes' mass, drawn near-black; GTA's
  composite shows the street straight through there. READ (composeAndPublish): a pixel whose mask was untouched and
  whose colour is near the black background is background - both in the two-pixel fast path and in the colour-key
  test - though an opaque mesh (mirrorExtras keeps its depth write) drew there. FIXED (guest): where an opaque mesh
  wrote its own depth the pixel is covered (alpha 1, its own colour and depth), whatever its colour. Compiled;
  linked at the next Prototype restart. To watch: any big opaque mesh of Prototype's that is not his would now show.
- The human (e39a74b): "its still bugged". READ (draw lab dumps during the move): single-mesh site 17 keeps only his 5
  meshes as "own"; per-site counts do not follow the spikes. TEST (draw lab `w0` - the world filter off - for 120 s,
  GTA recorded, %LOCALAPPDATA%\umlab\spikes\w0_cmp.png): Prototype's floor shows in GTA (the filter was off) but still
  no spike - so not the filter: the export. READ (worldDraw / mirrorExtras): a single mesh kept because its uploads
  are near him (g_worldNear, no readable matrix of its own) is drawn but never mirrored into the mask - no depth, no
  coverage - and a near-black one is then keyed out as background. FIXED (guest): such a mesh is marked g_ownMesh, so
  it is mirrored (opaque: its depth too) like his own. Compiled; linked at the next Prototype restart.
- The human (e242b74): "still not seeing them" / "most the time I just dont see the spikes". SEEN (tools/capture_on_spike.py:
  on the first `GroundSpikeSpawnCluster` line it reads the exported frame from Local\ProtoGtaFrame - colour and alpha
  - at 0.2 - 4.5 s; %LOCALAPPDATA%\umlab\spikecap\seq_all.png, caps_all.png): over 6 moves Prototype's own picture
  shows the blast ring and the smoke but (at most one faint thin spike) no spikes; the export and GTA match it. So
  now the loss is on Prototype's side: the clusters are made at ground height, the spikes mostly do not grow in the
  void. Suspect (not read yet): what a cluster's spike needs under it (Prototype's own ground / a supporting surface)
  - our feed's boxes may not count. GTA at night: Prototype's light follows its clock, the spikes are near-black.
  The export fixes on the way (kWorldReach 100, depth-written pixels covered, world-near single meshes mirrored) stay.

## 2026-11-28f - The critical-mass Groundspike field in the void

- The human: "dig ... dont forget to do the universal modder method so yes dig into the spike growth now".
- RECON (MODLOG 10-18c / 10-19, Ghidra Query131-137 outputs re-read): GroundSpikeSpawnClusterAction (start 0x100D0B90)
  -> 0x100CFF30 sends one GroundSpikeSpawnClusterMessage per spike to the cluster's master, at a random angle /
  radius / height, with the handle at the action's +0x2C (when its counter +0x74 is 0) - the handle its spikes are
  spawned round. On Manhattan Prototype's ground probe fills +0x2C; in the void (our floor, boxes, any material) it
  stays 0xFFFF and the cluster makes nothing; with a stand-in put there and the master 4.5 m under his ground the
  spikes rose (10-18c). Our adapter fills +0x2C only with a free stand-in within 2 m of the master.
- READ (today's guest log): the critical-mass field's clusters land all round him with +2C empty (masters at ground
  height) except the few next to a stand-in ("given the stand-in ..., master put 4.5 m under its ground") - matching
  "only sometimes" and the captures (no spike in Prototype's own picture over 6 moves).
- HYPOTHESIS: an empty +0x2C is why the field's clusters grow no spikes. LAB BUILT (guest, prototype_spikefield.txt,
  on unless "0"): a cluster still without a target is given its own master as +0x2C and the master is put 4.5 m
  under his ground (sinkSpikeMaster against his own collision state); log `[fight] GroundSpikeSpawnCluster with no
  target: given its own master (N in the last second) ...`. Compiled; to be seen in the real games.
- The human (f8d3f11): "ive used it a couple of times now I didnt see any though". READ (guest log): the lab worked as
  built - `given its own master (19 / 22 in the last second), master put 4.5 m under his ground`; physics objects
  peaked at 391 (242 at rest): something was made. READ (static disassembly): the master behaviour's handler
  (vt 0x10D95E0C slot 6 -> 0x1006F770) takes id 0x30 sub 2 - 10 only; the cluster message (0x30 sub 1) is sent to
  the master OBJECT (0x107E0810 on the object resolved from the action's +0x28) - another behaviour of it makes the
  spikes; only a cluster's first spike carries +0x2C, the rest an empty handle (0x107EE330).
- SEEN (tools/capture_on_spike.py, %LOCALAPPDATA%\umlab\spikecap\seq_new.png): in 2 of 3 moves big near-black spike
  shapes by him in Prototype's exported colour - over the smoke - with alpha 0 there (holes in the smoke's alpha):
  the spikes now grow (some or all of them: TO SEE), but the export calls them background.
- FIXED (guest, mirrorExtras): any other opaque draw that writes colour and depth (z on, z write on) and was kept by the
  world filter is mirrored into the mask with its depth (not his own batches; full-screen passes write no depth);
  counted in `d3d9: matte extras ... (N of them opaque near draws by the catch-all rule)`. Compiled; linked at the
  next Prototype restart. To watch: anything opaque of Prototype's near him now shows in GTA.
- SEEN (af07198 in the games): `matte extras: 545190 px` of a 960x600 frame, alpha 255 almost everywhere (the
  export read from Local\ProtoGtaFrame) - some full-screen opaque depth-writing pass was caught by the catch-all
  (suspect site 9 ProtoZPass: 1 draw of 2 prims a frame, z on, no blend); GTA showed a black backing behind his health
  bar and a black blob at the top left. FIXED at once (guest): the catch-all only for the sites in g_catchAllSites -
  default mesh batch (1) and single mesh (17); draw lab `m<site>` names others. SEEN after the restart: `matte
  extras: 13281 px ... (0 of them opaque near draws by the catch-all rule)` at rest.
- The human (before that restart): "dont see any spikes when I use that move sometimes the cars get hit though but
  not the people" - the spikes are there in Prototype (car stand-ins hit); why people are not: to read.
- READ (guest log, the last two sessions): of 150 field clusters 26 had a person within 2 m (given the stand-in), 106
  none (own master), ~7 stand-ins about. Prototype's own probe aims a cluster at the person there; ours did only within
  2 m - so the field mostly rose where nobody stood. BUILT (guest): a field cluster with nobody within 2 m but someone
  within 8 m is aimed at them (+0x2C = them, master put 4.5 m under their feet), at most 2 clusters a person a second;
  the rest keep their own master. Log `[fight] GroundSpikeSpawnCluster: the field's cluster aimed at the stand-in ...`.
  Compiled; linked at the next Prototype restart.
- SEEN (4e01ca0, three critical-mass moves near people): 150 clusters, 24 aimed at a person within 8 m, 6 within 2 m;
  WorldConeDamage hurt people 31 times, 12 killed - the field now hits people in Prototype. The catch-all mirrored 0
  draws during the moves (the spikes, if drawn, are not opaque depth-writing draws at sites 1 / 17). The captures
  (seq_new2.png) show NO spike shape; the third move's export held Prototype's SKY (alpha 255 over the top) - the
  kWorldReach 100 change let the sky dome count as near him. REVERTED (guest): kWorldReach 40. Compiled; linked at the
  next Prototype restart. The human: "im still not seeing ground spikes you might have seen another move and mistaken
  it for that" - so the "spike shapes" read from seq_new.png (af07198 entry) are NOT confirmed as spikes.
- STATE at the end of this stretch (the human compacting): the guest on 4e01ca0 + this revert unbuilt into the running
  Prototype (it runs 4e01ca0 with kWorldReach 100 - the sky can show until the next restart). Field clusters get a
  target (person within 8 m, else their own master, sunk 4.5 m) - people are hit; no spike is SEEN in GTA or in
  Prototype's export.
- NEXT: identify how the field's spikes are drawn, if at all - a per-frame dump of every draw (site, prims, blend,
  z / z-write, colour write, dropped-as-world) triggered by the guest itself on the first GroundSpikeSpawnCluster
  (+0.5 s, +1.5 s) against an idle frame; or read the GroundSpikeSpawnClusterMessage receiver on the master object
  (Ghidra, games closed). Also open: Prototype's own window during the move (the earlier "dark spike" frames may be
  another move's - Tendril Barrage).
- BUILT (guest, lab): the spike census - on the first GroundSpikeSpawnCluster of a move the d3d9 hook counts every
  draw of four frames (+0, +0.6, +1.5, +3 s) by class and fate and lists the draws within 15 m (`[census]`).
  SEEN (two moves): the four frames identical - no new draw near him, mesh-batch elements other than his all left out
  (kept 0). SEEN (draw lab `on mesh-1 w0`, Prototype's whole world drawn, export + Prototype's window captured during
  two moves, %LOCALAPPDATA%\umlab\spikecap\lab*): no spike anywhere. So Prototype never made them.
- READ (pinned build, capstone disassembly, no Ghidra): GroundSpikeBehaviour's 0x30 sub 1 handler 0x1006E010 asks
  0x1006DC90 (thunk 0x1001CD82; this, out, probe, targeted; ret 0xC) for the ground and spawns the cluster's spike
  object (0x107F2710) only on yes. Untargeted: the master's collision contact; targeted / probe: a ray from the master
  7 m straight up (0x10FEC250 = (0,1,0), 0x10FEC25C = 7), first surface facing up. Our master is buried 4.5 m inside
  the 100 m-thick ground slab: a ray starting inside a box hits nothing - every cluster said no.
- BUILT (guest): the probe wrapped (thunk retargeted to SpikeGround): when Prototype finds nothing and the ground the
  master was buried under (sinkSpikeMaster, <10 s old) is within the 7 m above it, the answer is that ground straight
  above the master. Toggle: prototype_spikefield / the spike adapter (g_spikeTarget). Log `[fight] Groundspike ground
  probe: N asked, ...`.
- SEEN (in the games, this build): `28 asked, 0 found by Prototype, 28 answered from the host's ground`; the human:
  "yes spikes are working now". The critical-mass Groundspike devastator works.
- REVIEW (the human: "look through our other features and ensure we dont need to use ghidra to polish"): READ (capstone,
  no Ghidra) - the physics ray query 0x106593A0 has 11 callers: the spike probe (fixed), camera collision (0x1035xxxx,
  SetCameraFade), the script line of sight (fre_LineOfSight, soldier AI), bullet tracers (BulletTracerKillModifier;
  Prototype's bullets are off), CollisionSqueezeBehaviour and engine internals. None starts from a buried object and none
  matches a reported fault. FEATURES updated: Groundspike field, helicopters, lighting. Remaining polish items need no
  Ghidra (see the reply / FEATURES "Order of work").
- REVIEW (the human: "what about dissection and gore is that also fully implemented and would you need to use ghidra").
  READ (Prototype log, the last ~60 MB of [gib] lines): five gib pairs. Classified: waist 709EE04E / 13108244 (180) and
  A6800371 / 23B65545 (7), down the middle 8AB46EA3 / E835481C (70) - all on bone FD0A471D. NOT classified, drawn by
  the host as a waist cut: A176C2D0 (bone A2C70F96, offset (-0.4 0 0)) + 89F137B2 (FD0A471D, offset (0 -1 -0.4)) - 56,
  and 93A4121F (A2C70F96) + ECD6CD94 (FD0A471D) - 44. Their first piece is made at a different bone, ~1.9 m over the
  body's place (e.g. person 452187: piece at y 607.1, body 605.2) - a higher cut (chest / shoulders / head), look not
  seen. NEXT for dissection: see those two cuts in Prototype's picture (prototype_showcut) and give the host their cut
  bone; no Ghidra needed (log + picture).
- SEEN (both games, the human's claw kills with captures cut*_A176_* in %LOCALAPPDATA%\umlab\spikecap, prototype_showcut 1):
  the two unclassified gib pairs are the CONSUME - `held -> consumed (dead)` then SpawnGib A176C2D0 (bone A2C70F96, the
  upper body) + 89F137B2 (root, the legs); 93A4121F / ECD6CD94 likewise. Prototype's frames: the legs flung with a blood
  burst at +0.15 s, both pieces absorbed by +1 s (`its body GONE`). GTA already drew them as upper / lower halves - right.
- BUG (READ, gta_bridge.log, person 759933): the consumed person is kept as the body of his disguise (keepBody), and the
  consume's cut then hid it (alpha 0) and DELETED it when the pieces were absorbed - his disguise lost its GTA body.
  FIXED (host): Dissection::setKeptBody - the disguise body is neither hidden nor deleted by a cut. Built; deployed at the
  next GTA restart. prototype_showcut.txt removed (baseline: absent).
- SEEN (55fed42 deployed, GTA restarted 22:08; the human played until both games were closed cleanly at 23:04): ped
  129580 kept as the body of his disguise, cut in two by the consume, both halves taken away when Prototype absorbed the
  pieces - and then `[disguise] he wears it: the consumed person is drawn in his place` (gta_bridge.log). The disguise
  body now survives a claws consume.

## 2026-11-29 - Cars near the held car "deleted"; getting ready for release

- The human: "most things work now we should probably start getting ready to move towards production" - publish-mod
  started: `um publish check` gave 5 FAIL (our own built / shader / ReShade header files also present in the GTA folder)
  and ~49 WARN (build folders, absolute paths, decompiler names in Ghidra query scripts and the guest source).
- The human: "while holding a vehicle i can run into other vehicles and they just get deleted". READ (host): nothing in
  gta_bridge deletes or hides a vehicle (no DELETE_VEHICLE / CLEAR_AREA / SET_ENTITY_VISIBLE on cars; every move is
  SET_ENTITY_COORDS_NO_OFFSET without clearing); the held car has collision off. SEEN: two recordings
  (%LOCALAPPDATA%\umlab\carhold.mkv, carhold2.mkv) - no car seen to vanish at the frame rates looked at; the log shows
  no state change for any car not picked up. BUILT (host, lab): `[watch]` - while a car is held, every vehicle within
  12 m of it is noted each tick; one that stops existing or turns invisible is logged with its model, driver, whether
  it is ours / listed, and its distance. Deployed at the next GTA restart.
- SEEN ([watch], the human carrying cars after the restart): 7 vehicles GONE, each 1.7 - 3.8 m from the held car (their
  bodies inside it), driven and parked alike, none ours, every one listed (a stand-in in Prototype). Prototype's log
  for them: the held stand-in knocked theirs (`put back with its physics going 5.8 m/s - stopped`); the host logged no
  state change or swing on them. So GTA itself removed ambient cars caught inside the frozen, collision-off mission car
  we teleport every tick. BUILT (host, lab): gta_heldcar.txt - 0 as before, 1 attached to his ped, 2 teleported but
  solid (shoves what it meets, never his own ped). Deployed at the next GTA restart; [watch] says which mode keeps them.
- The human (mode 2): "its still deleting the cars", "it does it to people aswell". SEEN ([watch], mode 2): 13 more
  cars GONE at 2.8 - 4.1 m. READ: nothing in gta_bridge deletes peds or vehicles there; only gta_bridge, NativeTrainer,
  ProtoCompositor and ReShade are loaded. Mode 1 (attached, no warp): no [watch] GONE over five carries - but the
  human: "I cant see the cars when I grab them" (what hangs on his hidden ped is hidden with it). HYPOTHESIS: GTA clears
  the ambient cars / people a warped vehicle lands in; every mode that warps the car each tick (0, 2) loses them.
  BUILT (host, lab): mode 1 now sets the attached car visible; mode 3 = no warp at all, the car steered to the stand-in
  by its velocity each tick (no gravity, solid, never against his ped; warped once only if more than 8 m off).
- SEEN (mode 3 after the restart): the human: "ok the car is actually hitting stuff now so we might not need to change
  it"; [watch]: no vehicle GONE while carrying. The Prototype-side alternative (a car stand-in knocked by the carried
  car going to flung, its knock passed to GTA's car) was read and planned, not built - not needed for now.
  CHANGED (host): gta_heldcar default 3 (absent = 3). Built; the running GTA already has the file at 3.
- The human: "nothing vanishes but i do notice a slight flash of the prototype car sometimes when running across cars",
  and "I dont want people in cars immune they should be vulnerable like in prototype", then publishing.
- READ (guest): a car / prop stand-in is hidden by its place (g_hiddenPlaces, rebuilt at the end of each people run
  from the live stand-ins). Two gaps: a removed stand-in left the list at once while the engine let go of the object in
  its own time, and a new one was registered only at the end of the run while the draw side drew in between. Running
  past cars swaps the four car stand-ins all the time. BUILT (guest): a removed car / prop keeps its place hidden for
  1 s; a new one is registered at its creation. Compiled at the next Prototype restart (the DLL is in use).
- READ (host): people in cars were skipped by every rule (melee spheres, shove / landing; the mirror lists people on
  foot only) and Prototype's car stand-ins carry nobody. BUILT (host): hurtOccupants - a blow on a car gives the people
  in it half its damage (a power attack, 150 and up, kills); a world-damage slam of strength 1 and up hurts them (3.5 and
  up kills; sprint steps on the roof do not); the car he throws kills whoever is in it when it blows up. Built.
- SEEN (d68a3a7 in both games): the human: "I still see them flash in sometimes when theyre being dented" and "I want the
  devestator moves to also damage the people in the cars". `swing #475 on a car: 1 person(s) inside hurt` (blows reach
  occupants). READ (guest log): 119 `drawn ... outside its hidden reach` lines, most 4.0 - 4.6 m from a car's place -
  just past the 4 m reach: a dented car's own parts thrown off. READ (host log): world-damage strengths seen - steps
  0.3 - 0.5, blows 0.7 - 2, slams 3 - 4, and 5 / 6 / 8 only with the Devastators.
- BUILT: guest - car hidden reach 2 m more (6 / 6.5 / 8 / 10); host - a world-damage ray of 5 and up on a car blows it
  up and kills everyone in it (logged `[combat] world damage N on a X: n person(s) inside killed, the car destroyed`).
  Host built; guest compiled at the next Prototype restart.
- SEEN (b7aa704): the human: "still see the cars flash in sometimes, mercer kind of pushes them slightly by just walking
  into them it looks buggy". READ (guest): with the wider reach the `outside its hidden reach` draws moved out to 6 - 14 m
  (median 7.4) - a spread, not the dented parts; what flashes is not yet known. Capture running: the export frame
  grabbed on each such line (%LOCALAPPDATA%\umlab\flash).
- BUILT (host): against cars within 7 m that stand still or crawl (under 3 m/s) his ped has no collision this frame -
  his ped, put where Prototype has him every tick, was left a few cm inside GTA's car (Prototype's stand-in is a smaller
  box) and GTA's physics shoved the car. Moving cars still hit him. Built; deployed at the next GTA restart.
- SEEN (flash capture, one trigger): the export frame held his blade trail and dust, no car - the `outside its hidden
  reach` draws are his own effects, not the flash. The human: "I keep seeing it it looks like a taxi or something" -
  Prototype's own car stand-in (its New York cars). READ: only the mesh batch's elements are tested against the
  stand-ins' places; single-mesh draws (site 17) are not. BUILT (guest): the places are taken once a frame; a
  single-mesh draw centred within 1.2 m of a car / prop stand-in (never his own body) is left out and counted
  (`matte extras: ... (N of them single meshes centred on one)`). Compiled; linked at the next Prototype restart.
- SEEN (f9cac0f + 276f1ee in both games): the human: "no more flashing and the nudging is fine now". Guest log:
  `(35 / 37 / 68 / 74 of them single meshes centred on one)` per 5 s while near cars - the taxi was a car stand-in drawn
  as a single mesh. Blows on cars: `swing #306 on a car: 1 person(s) inside hurt`. Devastator on an occupied car not yet
  in the log this run (rule built in b7aa704).
- NEXT (the human): move towards publishing the mod.
- DECIDED (the human, 11-29, release): Prototype loads the guest through an ASI loader (no injector), a GitHub release,
  open source under MIT. Audit: logs unbounded (565 MB / 281 MB), an unknown engine build only warned, 78 lab toggles,
  the injector quarantined by Defender, the install a dev flow; the Prototype folder already has a binkw32.dll proxy
  (a community fix, original as binkw32Hooked.dll), so the ASI loader goes in as winmm.dll.
- The human: "seperate the decompiled prototype work for the prototype decompiled project". DONE: the engine knowledge
  moved to %USERPROFILE%\Documents\prototype-decomp-master - annotations/functions.jsonl (60 `bridge::` names),
  labels.jsonl (68), comments.jsonl (195 notes), notes/bridge-findings.md, ghidra_scripts/bridge/ (the 68 query
  scripts) and tools/static_re.py; STATE.md says so (not applied to its Ghidra project yet; not committed - not a git
  repo here). In this repo: tools/ghidra_scripts and tools/static_re.py removed, 1698 FUN_/DAT_ names in source and
  docs replaced by bare addresses (comments, log strings, lab labels only); both components compile.
- BUILT (release prep, not yet run):
  - logs: each session starts a new file, the previous kept as `.old`; a file past 50 MB rolls over the same way
    (shared/log.hpp) - at most ~100 MB per component.
  - version gate (guest): engineBuildIsPinned() hashes prototypeenginef.dll before anything is hooked; another build
    logs one error and the guest stays off (it used to warn and hook anyway).
  - ASI loading: Ultimate ASI Loader v10.0.2 x86 (2026-10-27, MIT, zip sha256 c8cb3676...) fetched and hash-checked by
    scripts/fetch-deps.ps1 into third_party/ultimate-asi-loader/winmm.dll (git-ignored). Start-Bridge.ps1 (default):
    copies prototype_headless.dll as prototype_headless.asi + winmm.dll into Prototype's folder when changed, writes
    prototype_bridge_session.txt and the bridge's args.txt (the player's own backed up as args.txt.bridge-backup and
    put back once the guest's port is up), starts Prototype; `-Inject` keeps the injector path. The guest turns on only
    with a marker written within 3 minutes of its process start (otherwise a no-op: Prototype unmodified), and starts
    its hooks 8 s into the process (the injector's old timing).
- SEEN (cf5c69f, GTA's autostart running the new launcher after Prototype was closed): winmm.dll and
  prototype_headless.asi copied in, Prototype started by Steam, `prototype_headless: loaded 457 ms into the process;
  starting at 8 s`, port up, `Your own args.txt is back in place`, GTA connected - the bridge runs with no injector.
  The 566 MB log rotated to prototype_headless.log.old. One `attached` line.
- READ: Prototype's binkw32.dll is Ultimate ASI Loader 6.7.0 (version info), installed with a community fix
  (prototype_fix.asi): two loaders, each ASI still loaded once (Windows loads a DLL once). BUILT (launcher): an
  existing Ultimate ASI Loader under any proxy name is used; winmm.dll only goes in when there is none. Ours here
  (winmm.dll, same hash as the pinned one) is redundant on this machine - to remove while Prototype is closed.
- The human: "see if theres anything meaningful to contribute to [github.com/pablopenna/prototype-decomp], and
  continue preparing for release". READ (upstream, cloned to the scratchpad): active to 2026-10-18 - an xinput1_3
  proxy, the main loop replaced, 28 functions verified in game; annotations 72 functions / 19 labels / 87 comments,
  notes/addresses.md as the index (name, signature, convention, status partial/mapped/implemented/verified, notes);
  no licence. Overlap with ours: 6 addresses (their names are better). Worth offering: the handle table, message send,
  spawn-from-template, the fight actions, Groundspike's ground probe, the physics context's 512-object limit (cyclic
  chains past 511), the render sites - curated to their format. A PR is the human's call (and needs their GitHub).
  The decomp copy's CLAUDE.md now says to commit reviewed steps without waiting (the human allowed it).
- BUILT (release): scripts/Install.ps1 (finds both games through Steam's libraries, checks ScriptHookV / ReShade,
  copies the GTA-side files and release/baseline settings, adds the bridge's effect to the ReShade preset,
  -nobattleye, PauseOnFocusLoss off, gta_autostart; everything recorded in install-manifest.json, changed files
  backed up), scripts/Uninstall.ps1 (undoes it, removes the launcher's Prototype-side files and logs, restores
  args.txt), scripts/package.ps1 (release\out\PrototypeGTA-Bridge-0.1.0.zip, 1.9 MB, 26 files), release/baseline
  (the 8 tested settings + preset), LICENSE (MIT), THIRD_PARTY_NOTICES.md, CHANGELOG.md, VERSION 0.1.0, docs/PLAYING.md
  (the players' README). SEEN: Install -DryRun on this machine finds both games and keeps the existing settings;
  `um publish check` on the package: PASS, 0 failures, 0 warnings. NOT yet run: a real install from the zip.
- RELEASE INSTALL TEST (both games closed; the dev files moved to %LOCALAPPDATA%\umlab\devstate-20261129-0302;
  the zip unzipped to %LOCALAPPDATA%\umlab\release-test and installed with its own Install.ps1): SEEN - the install
  found both games, wrote only the release files; GTA's autostart ran the release launcher, it used the existing
  binkw32.dll loader (no winmm.dll), loaded the guest, engine MATCHES, GTA connected. The human: "I dont see mercer".
  READ: GTA received `source=SIMULATED` 161 times - without prototype_headless.ini player_capture defaulted to off,
  GTA never followed the real Mercer and he fell through Prototype's void. FIXED: the ini (the dev file) in
  release/baseline/Prototype, the installer copies .ini too, and player_capture defaults to on in the code. With the
  ini: `source=PROTOTYPE`; the human: "working as expected".
- The human: "an area near the gta mini map wear nothing from prototype will show ... tendril devestator theres and
  noticeable missing area". READ (guest): the radar corner (3 - 25 % x, 64 - 99 % y) dropped every pixel no mirrored
  effect covered and skipped colour keying - the additive effects (tendrils, glows) are never mirrored, so they were
  cut from the whole corner. Prototype's radar map / icons are screen quads from prim-stream sites 6 and 8 (z off).
  BUILT (guest): sites 6 / 8 drawn with depth off are mirrored as HUD (green); in the corner only what the HUD drew is
  left out, and colours are keyed there as everywhere. Built (03:18) into the release test folder; to be seen.
- SEEN (efc752b in the release test): the human: "prototypes minimap isnt hidden" - the radar's quads record no
  coverage (additive), so counting them as HUD did not hide them. BUILT (guest): sites 6 / 8 with depth off also mark
  where they draw in the mask's red channel (cleared to 0, unused till now; constant blend factor, so 255 whatever
  their blend); in the radar corner exactly the pixels the HUD drew or a radar quad marked are left out. Built (03:23),
  in the release test via its launcher.
- The human: "an area near the gta mini map wear nothing from prototype will show". Tried in the GUEST (the radar
  corner cut, 3 - 25 % x, 64 - 99 % y, of the exported frame): (1) sites 6 / 8 as HUD - the human: "prototypes
  minimap isnt hidden"; (2) a red presence mark for 6 / 8 - cut the whole corner (READ with the draw lab: 6 / 8 are
  full-size glow masks, the radar is Scaleform, sites 4 / 5); (3) the mark on Scaleform's coloured pixels, alpha test
  off in the marking pass, then a stencil-only replay of 6 / 8 (reverted) - ring outlines / glow lines still escaped.
  Circuit breaker: changed approach - the strict rule only inside an ellipse round the radar (kRadarShape), marks for
  the rest. SEEN (export frames, %LOCALAPPDATA%\umlab\corner7_*): the corner clean in normal play, tendrils through it;
  small leftovers in Devastator frames. BUT the human: "it hasnt changed at all ... I couldnt see the prototype radar in
  gta ... I just think its something from [GTA's minimap] causing that area".
- FOUND (GTA, proto_compositor `hostdepth` debug view, %LOCALAPPDATA%\umlab\hostdepth_small.png): GTA's minimap block
  (bottom-left, ~0 - 27 % x, ~76 - 100 % y) is one flat value in GTA's depth buffer - the compositor's host-occlusion
  test takes it for GTA geometry in front of Mercer and hides everything of Prototype there. That is the gap the human
  sees; the guest-side corner cut was a second, hidden one.
- STATE (before a compact): guest builds up to 03:41 are in the release test only (dist + release-test\dist);
  committed source = the guest radar work through the ellipse (this commit). The release test is installed (dev files
  in %LOCALAPPDATA%\umlab\devstate-20261129-0302, settings.xml copy there too); proto_compositor.txt restored to
  guest_reproject after the debug view.
- NEXT: (1) the shader (ProtoPassthrough.fx host occlusion): do not let GTA's minimap depth occlude - find the exact
  depth value the minimap writes (hostdepth view / a readback) and treat it as "no host geometry", or skip host
  occlusion where the host depth is that flat value; deploy (ReShade reloads .fx on change; GTA restart not needed for
  the shader). (2) the human confirms the gap is gone, then judge whether the guest ellipse still matters.
  (3) then the release test's end: Uninstall.ps1, check both folders clean, restore the dev state; rebuild the zip.

### 2026-11-29 (after the compact) - the minimap gap: GTA's near-plane block, and Prototype's radar left undrawn

- Shader (ProtoPassthrough.fx, HostLinear): GTA's minimap block is written at the NEAR PLANE (reversed-Z depth 1.0 ->
  0.15 m, the dark band in the hostdepth view). Depth >= 0.999 (closer than ~0.15 m) is now "nothing" (1e9, the sky):
  nothing real is that close to the camera. NOTE: ReShade here does NOT hot-reload the .fx - the human pressed Reload
  in the overlay. SEEN (hostdepth view after, %LOCALAPPDATA%\umlab\gap_depth_small.png): the block is black (far).
  The human: "its better I think but theres still stuff there".
- Guest (prototype_d3d9.cpp, drawHud): the rest was Prototype's own radar, drawn over his effects in Prototype's frame
  and then cut out of the export (holes where it covered the tendrils). Now its HUD draws (Scaleform, sites 4 / 5)
  are clipped by two scissor rects to the frame minus the radar corner (x < 26 %, y > 62 %), the mirror replay too, so
  the radar is never drawn and nothing of it covers the effects. The ellipse rule (kRadarShape) is removed; the
  inRadar / red-mark rule stays (harmless now). BUILT, deployed to the release test. The human: "finally works now".
- NEXT: the human checks the tendril Devastator by the minimap. Then the release test's end (Uninstall.ps1, both
  folders clean, restore the dev state from %LOCALAPPDATA%\umlab\devstate-20261129-0302, rebuild the zip).

### 2026-11-29 - GTA's police and his disguise: they search, as Prototype's soldiers do

- Human: "finally works now" (the minimap gap, commit 556033b). Next: "I can go into a disguise and the police start
  searching but when they walk up on me they will act like they found me although they dont shoot, we need them to act
  like they are still searching like prototype".
- READ (docs/FEATURES.md rows 95 / 127): GTA's own wanted level runs beside Prototype's alert; nothing in the bridge
  touched it, so GTA's officers saw through every disguise and came to arrest the player ped (low stars: no fire).
- Host (mercer_controller.cpp, PeopleMirror::anyHostile): while he wears a disguise (ServerFrame.disguise != 0) and no
  Prototype soldier stand-in is hostile to him (Prototype's own recognition rule), SET_POLICE_IGNORE_PLAYER(TRUE) each
  tick: GTA's stars stay and its police search; recognised or himself again -> off. Logged "[disguise] GTA's police
  ...". BUILT, deployed (GTA folder + release-test dist); GTA restarted. Not yet seen.
- SEEN (gta_bridge.log, 5 stars): "[disguise] GTA's police do not see him ..." logged and held, yet the human: "they still
  act like they see me with the wanted status not like theyre searching" - SET_POLICE_IGNORE_PLAYER alone does not start
  GTA's search. Added: while blind and the stars are not grey, FORCE_START_HIDDEN_EVASION (0x2F41A3BAE005E5FA, invoked
  by hash: not in our natives.h), at most every 500 ms; a "[disguise] GTA's police search: ... stars grey/solid" line
  every 3 s. BUILT, deployed, GTA restarted. Not yet seen.
- SEEN (gta_bridge.log): the forced evasion turned the stars grey for ~10 s, then solid again and re-forced every 500 ms
  without holding; the human: "they still go out of search mode once im in view in the disguise". Added: while blind,
  every 250 ms GTA's police / SWAT / army (ped types 6, 27, 29) within 250 m get seeing and hearing range 0 (listed);
  recognised or himself again -> 60 m back ("[disguise] N officer(s) see and hear again"). BUILT, deployed. Not yet seen.
- SEEN (gta_bridge.log): seeing/hearing range 0 on 15 officers - stars still solid, evasion re-forced 163 times. Third
  failure: circuit breaker, approach changed. MercerController::policeSearch: while disguised and unrecognised, GTA's
  wanted level is HELD BACK (stored, set to 0, max wanted 0 so GTA reports no new crimes while disguised), the stars
  stay on the HUD (SET_FAKE_WANTED_LEVEL), officers on foot within 200 m of his last place get TASK_WANDER_IN_AREA
  (40 m round it); search time 15 s + 8 s per star -> "he got away" (fake stars off, officers let go). Recognised (a
  soldier stand-in hostile) or himself again during it -> the held wanted level is set back, max 5. The perception and
  evasion code is removed. BUILT, deployed. Not yet seen.
- The human: "air tendril devestator causes mercer to disappear for a shortwhile". Logs (no timestamps in the guest's)
  could not place it: no implausible-batch guard hits, the compositor valid throughout. Added a guest logger:
  "[gone] Mercer not drawn into the mask for N frame(s) ..." with what the filters did meanwhile (disguise skips,
  implausible batches, stand-in drops). BUILT, deployed. Next: one air Tendril Barrage, read [gone].
- SEEN (gta_bridge.log): the held-back search ran ("2 officer(s) searching ... he got away") and the held level came
  back on "himself again". The human: "a lot of cops despawn ... they arent really searching the area ... it does
  still show the stars solid white"; Mercer no longer vanished in the air Tendril Barrage. [gone] lines: ~0.9 s runs
  without his batch, several with the disguise's skips (transformations), under kPlayerSeenMs - kept as a watch.
- Host: officers given the search are KEPT (mission entities, their cars too) until it ends: on foot -> searching
  (TASK_WANDER_IN_AREA, keep task); in a car -> TASK_LEAVE_VEHICLE, then searching; helicopter pilots ->
  TASK_HELI_MISSION go-to 40 m over the place. They are taken BEFORE the wanted level is held back. The fake stars
  blink (500 ms) while they search. Release: tasks cleared (not on the one the people mirror made hostile), no longer
  needed. BUILT, deployed, GTA restarted. Not yet seen.
- The human (after the kept-officers build): "make it so mercer can get wanted for attacking people ... in disguise
  they ignore me but they casually walk to the last spot searching for me they need to be more aggressive and if I
  transform in their sight it shouldnt work".
- READ: every blow, ray, grab, consume and kill reaches GTA's people with no attacker (APPLY_DAMAGE_TO_PED,
  SET_ENTITY_HEALTH), so GTA's crime system never saw him attack anyone.
- Host, new crime.cpp (crime::attacked): called at each of those sites (combat.cpp: hurtOccupants, the two melee
  paths, the area blast; people_mirror.cpp: held = assault, consumed / killed by Prototype / a thrown car's occupants
  = killing). REPORT_CRIME (eCrimeType 11 / 12 / 33 / 40) and the wanted level raised to at least: blow 1, blow on an
  officer 2, killings 1 + kills in the last minute / 4 (max 3), officer killings 2 + officer kills / 2 (max 5).
  Logged "[crime] ...". While disguised max wanted is 0, so nothing is raised.
- policeSearch: transforming with a wanted level while an officer within 80 m has a clear line to him (LOS trace 17)
  -> "seen transforming": no search, GTA's police stay on him until no officer has seen him for 5 s. The search is
  now aggressive: officers run (2.0) to the last place with their guns up (TASK_GO_TO_COORD_WHILE_AIMING_AT_COORD),
  then to random points 6 - 40 m round it, a new one on arrival or after 12 s; checked every 500 ms.
  BUILT, deployed, GTA restarted. Not yet seen.
- The human: "they now still get on me in disguise but they dont attack much until I attack and they dont search my
  last spot if they see me, killing civilians filled my stars to 5 fast ... and they stop being as aggressive even if
  they see me transform". SEEN (log): every change that session was "in an officer's sight"; no [crime] line at all
  (REPORT_CRIME had already raised the level past `need`).
- Fixes: crime.cpp no longer calls REPORT_CRIME (its own wanted points stacked), civilian killings 1 + kills / 5;
  people_mirror: a soldier no longer hostile only calls GTA's officer off when GTA's wanted level is 0;
  policeEngage: while GTA wants him and the disguise does not hide him, officers within 120 m not in combat with him
  get TASK_COMBAT_PED every 500 ms ("[police] ..."); the search starts at GET_PLAYER_WANTED_CENTRE_POSITION (where
  GTA's police last knew him). BUILT, deployed, GTA restarted. Not yet seen.
- The human: "now its closer to how I want it I just want the police to continue en route until the search expires
  when theyre searching at last location, and transforming in front of them they seem to go for a arrest if I dont
  move id rather they just shoot for mercer mode".
- Host: police cars within 600 m of the place (on the way) are taken into the search too (kDriving): the driver drives
  on to it, siren on, rushed style (1074528293), TASK_VEHICLE_DRIVE_TO_COORD_LONGRANGE; within 30 m (or stopped for
  8 s) they get out and search; up to 32 officers. Two stars is the least while GTA's police are after him (one star
  is GTA's arrest of an unarmed player): crime.cpp kLeast = 2, policeEngage raises one star to two. BUILT, deployed,
  GTA restarted. Not yet seen.
- The human: "they still dont really shoot if I transform in front of them and just stand there but they shoot when I
  start moving in disguise but will stop again if I stop moving, also stop the strike team spam". SEEN (log):
  "[police] ... 2 officer(s) near him told to fight him" every ~0.5 s - never IS_PED_IN_COMBAT, re-told each time.
- [guess, being tested] his hidden ped was SET_ENTITY_VISIBLE off: not visible = not seen by GTA's AI; officers only
  heard him moving. main.cpp: he stays visible to the world, drawn alpha 0 + SET_ENTITY_LOCALLY_INVISIBLE (+ player
  invisible locally); gta_hide_player.txt "2" = the old way. Must be checked on screen: no Michael, no depth hole.
- policeEngage: an officer is told to fight at most every 8 s (engageTold_), with combat attribute 46 (always fight).
- Guest: ShouldCallStrikeTeamCondition never holds (returns expected == 0; its answer is matched against +0xC, seen
  YES with 1 / no with 0) - no more strike-team calls; "[strike] N call(s) refused" every 30 s.
  BUILT (both), deployed, GTA restarted. Not yet seen.
- The human: "they only refuse to shoot when im not moving if im disguised as a cop" (so the visibility change did its
  part; no Michael reported on screen). READ: the kept body of a cop disguise is an officer standing where his ped is,
  and GTA's officers do not fire through a fellow officer. keepBody: SET_PED_AS_COP false and the CIVMALE / CIVFEMALE
  relationship group. BUILT, deployed, GTA restarted. Not yet seen.
- The human: "they still are being less agressive when I transform into a cop in front of them and the helicopters
  still shoot at me when they are searching for me in disguise". SEEN (log): the search had 3 officers "in helicopters"
  - only the pilot was re-tasked; the gunners kept their fight, and since the alpha-0 hide GTA's AI sees his ped.
- Host: every officer taken into the search gets SET_BLOCKING_OF_NON_TEMPORARY_EVENTS (off again at release);
  helicopter gunners get CLEAR_PED_TASKS; SET_POLICE_IGNORE_PLAYER = blind, every tick.
- Cop disguise [guess]: the group change was not enough - GTA's officers treat the body (ped type 6, unchangeable)
  as a fellow officer in the line of fire. PeopleMirror::remakeCopBody: the first time an officer's body is worn it
  is remade as a civilian ped (type 4 / 5) of the same model, dressed by CLONE_PED_TO_TARGET (0xE952D6431689AD9A,
  invoked by hash); bodyFrom_ keeps the id the guest knows (ServerFrame.disguise). Logged "[disguise] the officer's
  body ... remade". BUILT, deployed, GTA restarted. Not yet seen.
- The human: "they still are reluctant to shoot me". SEEN (log): the remade body was type 5 once and type 6 the next
  time (a cop model makes a cop whatever CREATE_PED is asked); officers told to fight every 8 s, never in combat.
  READ: the officers that fought hard were the people mirror's (hostile soldier: events blocked + TASK_COMBAT_PED); in
  a cop disguise Prototype's soldiers accept him, none turns hostile, and only policeEngage's order was left - which
  GTA's police events took back. policeEngage now blocks the officer's non-temporary events too (engaged_), lifted in
  policeDisengage (wanted 0, or the disguise hides him). remakeCopBody kept (harmless; does not help with cop models).
  BUILT, deployed, GTA restarted. Not yet seen.
- 14:24 GTA: officers fighting him may fire past a friendly. **Seen in the real game** (log, 11-29): after a cop-disguise transform in sight, Prototype's soldiers turn hostile and the officers get their fight orders, yet the human still saw them "reluctant to shoot". The cop body already has collision off; what remains is GTA's friendly-fire hold, with an officer-typed ped standing where his ped is. **Read from source, untested:** policeEngage now gives `SET_CAN_ATTACK_FRIENDLY(TRUE)` to every officer within 120 m while GTA wants him, and policeDisengage lifts it. The people mirror's hostile path no longer re-tasks an officer already in combat with him. Each flicker of the soldier's hostile flag (seen: off and on within a second, over and over) had restarted that officer's aim. Built and deployed 14:24.
- 14:33 GTA: officers that hold fire are made to shoot. **Seen in the real game** (human, 11-29): `SET_CAN_ATTACK_FRIENDLY` did not do it, "they still start to hold theyre fire for my police peds". The log shows 11-14 officers re-told to fight every 8 s, so none of them stays in combat with him. **Read from source, untested:**
  - While his body is an officer, an officer with clear sight of him that hasn't fired for 1.5 s gets `TASK_SHOOT_AT_ENTITY` (full auto, 4 s), then TASK_COMBAT_PED again.
  - A new "[police] his body: ...; officers: ..." line every 3 s gives up to 4 officers' combat, shooting, sight and SCRIPT_TASK_COMBAT status, and how many were made to shoot. It is for telling GTA dropping the fight apart from GTA holding fire.
- 14:45 GTA: helicopter gunners in the search have their guns put away.
  - **Seen in the real game** (human, 11-29): the forced shot works, "ok that works". Officers that held fire with his cop body in their line are made to shoot. The log showed 8-9 made to shoot every 3 s, all in sight and none shooting by themselves.
  - Still seen: on his return, disguised, the search's helicopter gunner shot at him again, after one CLEAR_PED_TASKS and with its events blocked.
  - **Read from source, untested:** a gunner taken into the search is holstered (WEAPON_UNARMED, switching weapons off). Every 500 ms, one found shooting or in combat with him is cleared again ("[disguise] N helicopter gunner(s) ... stopped"). It gets its best weapon back when the search ends.
- 15:01 GTA: the gun on his hidden GTA ped is hidden too.
  - **Seen in the real game** (human, 11-29): the search's helicopter gunners no longer shoot, "ok thats working now".
  - New bug: "a copy of the gun behind his back pointing downward". **Read from source:** the cause is the alpha-0 hide (14:0x). guns.cpp gives the player ped the real weapon, and SET_ENTITY_VISIBLE(false) on the ped used to hide its weapon entity with it; alpha 0 on the ped doesn't reach it.
  - Every hidden tick, GET_CURRENT_PED_WEAPON_ENTITY_INDEX is now set not visible and locally invisible; it is made visible again on un-hide. Untested.
- 15:10 **Seen in the real game** (human, 11-29): "the extra gun is now gone". Committed with the alpha-0 hide in main.cpp (commit "Hidden GTA ped seen by GTA's AI ..."). CONTRACT.md and FEATURES.md now describe the wanted level following the disguise, the refused strike-team calls and the alpha-0 hide.
- 15:22 Mercer can die; F5 opens Prototype's pause menu. **Read from source, built and deployed, untested.** Asked for by the human (11-29): "we also need to let mercer die aswell I guess just give a wasted screen and respawn", "add like f5 for the pause menu".
  - Protocol:
    - ServerFrame.health is his share of the bar; -1 means not read.
    - ClientFrame.heal_seq: a new value heals him to the full bar (engine::SetHealthMessage, the prototype_heal.txt path).
    - ClientFrame.menu_seq: a new value presses Start on Prototype's pad for 150 ms.
    - For both seqs, the first value the guest sees is not a request.
  - Host deathTick: he dies when Los Santos takes 25 or more GTA points while his health is at or under 1.25% (the guest's floor is 1%), or when GTA's ped dies by itself.
    - It lets go of everything (people mirror, cuts, guns, the search and fake stars), stops the takeover, gives the ped its own health back and sets it to 0, so GTA's own wasted screen and respawn run.
    - Nothing of him is drawn meanwhile (hide_body).
    - Back when the ped is alive, the player playing and the screen faded in: heal_seq + 1, then movement reset and placement::reanchor at the respawn.
  - Host menuTick: F5 (keyboard handler) toggles.
    - Open: menu_seq + 1, SET_GAME_PAUSED(true), all three control groups disabled every tick.
    - Close: F5 again (another Start) or the pad's Start (which reached Prototype itself; keyboard P/Esc doesn't count).
    - Open question: whether Prototype's pause menu shows in the composite at all.
- 15:33 F5 menu shown, respawn outdoors.
  - **Seen in the real game** (human, 11-29):
    - "PROTOTYPE PAUSE MENU DOESNT SHOW UP": the guest log shows the Start pulse arrived (`stateRequest id=1`, `stateCommit -> 1`), so Prototype paused. Its menu is plain picture, none of it mask, effect or mirrored HUD, so the matte left it out. Mercer also stopped being drawn into the mask (`[gone] 149 frames`).
    - "mercer gets stuck in the hospital building after respawn because hes falling back in": the takeover resumed at the fade-in, at (-448.6, -343.5, 34.5), while GTA's ped was still walking out of the hospital doors.
  - **Read from source, untested:**
    - ClientFrame.menu_open: while it is set, the guest publishes its whole main frame at alpha 254, depth 0 (in front).
    - deathTick waits for IS_PLAYER_CONTROL_ON plus 1.5 s, then moves the ped to GET_SAFE_COORD_FOR_PED (pavement + not interior, else not interior; within 80 m) before reanchoring.
- 15:41 Menu frames keep coming; no float after respawn.
  - **Seen in the real game** (human, 11-29):
    - "respawn works correctly".
    - "it just briefly shows prototype": the guest publishes only on frames where Mercer was drawn into the mask (g_maskDirty). Paused, he isn't drawn, so only the first frame or two went out, and the host logged "Prototype's frames stopped".
    - "floating slightly above the ground": after the respawn `[follow] start: ped root 1.30 m above ground`. The ped had been put at the safe coord's ground z, and was still settling when it was measured.
  - **Read from source, untested:**
    - While menu_open, the guest publishes every frame, flagged camera override (identity warp).
    - The respawn places the ped at safe z + 1 m.
    - follow() takes a measured root height only within 0.9-1.1 m, else 1.0.
- 15:48 GTA: the ground drops at the edge, not a cell past it.
  - **Seen in the real game** (human, 11-29): "his feet are on the ground now", so the root-height fix works. Still seen, running off the hospital's roof: "the floaty cartoon run ... it takes a second for him to start falling".
  - The log shows `[follow] ... ground=41.2` (GTA's street already under him) a line before `ground 639.65 -> 587.15 (down past an edge)`. The drop waited for his 2 m cell's centre to be lower.
  - **Read from source, untested:** moveGround also drops on GTA's ground under his exact feet (GET_GROUND_Z, 1.2 m+ lower). When he is faster than 3 m/s, it also checks where he will be in 0.1 s (the trip to the guest). Same speed and on-ground gates as before.
- 15:55 **Seen in the real game** (human, 11-29): the roof-edge drop works, "that seems good aswell". Committed with the F5 menu publish.
- 16:08 Review fixes. A review (code-review skill) of HEAD~2..HEAD found 10 problems. **Read from source, built and deployed, untested in game:**
  - Edge drop: the look-ahead now counts only where the grid cell ahead is measured and lower. GTA's ground probe doesn't see buses or props.
  - F5 follows Prototype:
    - ServerFrame.proto_paused: 1 when he hasn't been drawn into his mask for 400 ms, -1 while the host draws a disguise.
    - The host closes its side when Prototype has run for 600 ms after the first 1.5 s.
    - F7 with the menu open closes it first. The Start pulse is applied on pad 0 whatever drives the pad.
    - F5 also has a polled fallback.
  - Death:
    - exit() and onReconnect() reset the death state.
    - After a respawn his health counts again once a full-ish bar is reported, or after 5 s.
    - The 90 s give-up is gone: the host waits on a dead ped. A ped that won't die in 10 s is let be and healed.
  - CONTRACT.md documents health, heal_seq, menu_seq, menu_open, proto_paused, and the death and pause-menu lifecycle.
- 16:30 Release double-check of the scripts. **Read from source, plus a scratch-copy round trip** (Install's edit code, then Uninstall's undo, on copies: a real settings.xml, a preset, and commandline.txt with no final newline, with one, and empty). All came back byte-identical; no game folder was touched.
  - Uninstall used to restore whole backups of settings.xml, ReShadePreset.ini and commandline.txt, which also undid every setting changed after the install.
    - Install now records each edit in install-manifest.json (`edits`: kind, path, newlineAdded).
    - Uninstall takes back just that edit and deletes the backup.
    - Old manifests without `edits` still restore backups as before.
  - Files are edited in their own encoding. settings.xml has no BOM, and PS 5.1 `Set-Content -Encoding UTF8` added one. The preset is no longer written as ASCII.
  - `-nobattleye` goes on a line of its own (Install and Start-Bridge). Add-Content had glued it to the last argument of a file with no final newline.
  - Start-Bridge finds the games from install-manifest.json, else Steam's libraries, when no paths are passed. GTA's autostart passes none, so a game outside the first Steam library was "not found": a release blocker.
  - Start-Bridge puts the player's args.txt back on any failure after setting the bridge's (trap). Three warnings printed a literal "{0}" (-f bound to the last string only).
  - Checked: both sockets on 127.0.0.1, Origin handshakes refused. The engine sha256 gate keeps the guest off on another Prototype build. No binaries tracked. `um publish check`: the 10 FAILs are our own files also deployed in the GTA folder and ReShade's CC0 headers; the WARNs are absolute paths in dev notes and untracked build dirs.
  - Open for the human: all 294 commits are authored with a personal e-mail address; the dev notes carry the Windows user name.
- 16:40 Windows user name removed from tracked files (paths -> %USERPROFILE% / ~; LICENSE holder -> "the Prototype x GTA V Bridge contributors"). Git history (author name and e-mail) not touched yet: the human decides on a GitHub address next.

## 2026-11-30 - full review pass before release (6 reviewers, 5 fixers, subagents)

The human asked for a full double-check of the codebase. Six read-only reviewer subagents covered all of our ~30k lines and reported ~70 findings. Five fixer subagents, each owning a separate set of files, fixed them. Two fixers were cut off by a usage limit and resumed. **Read from source and built only: nothing below has been seen in the games yet.**
- **Guest, prototype_hook.cpp:**
  - safeRead's first read SEH-guarded.
  - Handle 0 is never Mercer (MELEE_VOLUME filter, damage/health/heal, messages, shot hooks).
  - The ChaseCamera rescan backs off from 5 s to 60 s.
  - Engine ranges rebased through g_base.
  - Wall corrections are consistent and retried.
  - Inline hooks set their original via origOut before the jump goes live; the d3d9 raw hooks do too.
  - The leftover sweep skips gun stand-ins and cut pieces.
  - feedRemove is idempotent and a shed slot is not retuned back in.
  - Pad input only on pad 0.
  - g_protoCam is under a seqlock.
  - Mirror-off clears posed/cut/skeleton outputs.
  - Non-finite matrices are skipped.
  - g_posValid is cleared when the drawable is lost.
- **Guest, d3d9 and server:**
  - New IDirect3DDevice9::Reset hook (releases our DEFAULT-pool targets and readback slots; they are made again at the next Present). Present skips our work unless TestCooperativeLevel is OK.
  - Targets are created on the render thread, not the bridge thread.
  - The depth-stencil is always restored.
  - resolveDepth saves/restores the vertex declaration and stream 0 and forces its states through the original SetRenderState.
  - The 1 Hz matte/depth BMP dump is now opt-in (`prototype_mattedump.txt` = 1); it ran for everyone before.
  - Deferred readback recovers after a failure.
  - A failed target creation backs off.
  - The listener retries with backoff when 8080 is busy.
  - The release ini has no recon scan; recon reads are SEH-guarded.
  - The crash handler uses static buffers, ignores the guarded probe functions, and is capped at 32 reports / 4 MB.
  - No logging in process-exit DETACH.
- **Host core:**
  - policeReset() on F7 off, on death, and when there is no guest or takeover (police logic only runs with a live guest and the takeover following). The max wanted level is saved and restored.
  - Story-mission entities are never taken (search, engage, seize).
  - The held car is dropped on F7 off and on death.
  - A player-ped change releases the old ped (health, freeze, ragdoll, alpha, gun) and guards the new one without counting a loss.
  - F5 and F7 polling only while GTA has focus.
  - engaged_ is pruned and capped; attribute 46 and keep-task are reset.
  - The autostart quoting also doubles curly quotes.
  - The TELEPORT and SWAP_MODEL handlers are removed.
  - labGoto rejects non-finite values.
  - Guns are reset when the takeover stops.
- **Host people and shared:**
  - letGo restores a car's gravity and detaches it.
  - Guns::reset takes back the rifle and its infinite clip.
  - Dissection empties the draw-hook slots.
  - draw_cut slots are double-buffered.
  - Skeleton probing keeps the found chain, with per-ped retry.
  - People mirror reset() releases kept objects and the disguise body and calls off hostile officers.
  - No-collision is applied per frame while held or flung.
  - The officer model is released after the remake.
  - The armed_ map is pruned.
  - Cut ids are accepted only if listed lately.
  - protocol.hpp writes only finite numbers.
  - websocket: 5 s client idle timeout, drain only when writable with a 16 MiB cap, SO_EXCLUSIVEADDRUSE.
  - Log rotation never truncates on a failed rename.
- **Scripts, compositor and docs:**
  - Install saves the manifest after every step and records folders.
  - winmm.dll is backed up and recorded (no delete by hash).
  - gta_autostart.txt is UTF-8; an absolute PresetPath is used as written.
  - Uninstall keeps shared ReShade headers and a preset still in use, removes crash logs and empty folders it created.
  - Start-Bridge checks who owns 8080.
  - fetch-deps pins json.hpp and the SDK files by sha256.
  - /PDBALTPATH:%_PDB% everywhere, and package.ps1 fails on `\Users\` in shipped binaries.
  - Static CRT for gta_bridge and the guest.
  - ReShade 6.8+ in docs and checked by Install; the add-on warns once when registration keeps failing.
  - Shader refine-step row flip.
  - Compositor re-checks the slot seq after upload, rejects slots > 3, and takes its uniforms from g_lastFrame.
  - THIRD_PARTY_NOTICES with full licence texts.
  - PLAYING/CHANGELOG/README/CONTRACT updated (death, F5, police, mattedump toggle, removed events, finite numbers).
- **Built** 13:00: all targets, 0 compiler warnings. The binaries contain no `\Users\` path and import no VC++ runtime DLL (byte search).

## 2026-11-30 (evening): F5 menu swallowed, the chase camera left behind at spawn

- **Seen in the real game** (human, 11-30): "F5 pause isnt working right now", and "sometimes ... the camera has to
  catch up to mercer when we first spawn I sometimes have to wait a jump around until the camera finds mercer".
- **F5, read from the logs** (gta_bridge.log, prototype_headless.log, 11-30):
  - One F5 opened (`[menu] Prototype's pause menu opened (F5)`). The guest pressed Start and Prototype paused: Mercer froze mid-jump, `pos=(71.9,602.2,12.8) vel=0` from then on.
  - About 1.5 s later the host logged `Prototype is running again` and let GTA go on, with Prototype still paused. The old proto_paused hint (Mercer not drawn into his mask for 400 ms) said "running": his paused game still drew him behind the menu.
  - Every later F5 logged only `Prototype is running again`. menuTick set menuOpenedMs_ only at the state change below the "running again" check, so each F5 opened and closed the menu in the same tick and no Start went out.
- **F5, fixed (read from source, built, not yet run):**
  - Host: menuOpenedMs_ is set when F5 opens.
  - Host: the menu closes by itself only after proto_paused was 1 after this F5 and has been 0 for 600 ms since. A flag never seen set leaves closing to F5.
  - Guest: proto_paused is now Prototype's own gameflow_IsPaused. 0x10836D70, cdecl, returns al = SimulationDriver(+dynamic_cast of [0x1130DFE0])+0x88. Found statically from the `gameflow_IsPaused` registration at 0x10838096.
  - Guest: submitHostMenu takes menu_open. No Start when the flag already matches what the host wants. "Running" is trusted only after the flag was once seen set.
  - Guest: transitions are logged as `[menu] Prototype's gameflow is paused/running`.
  - The mask hint (g_lastMaskMs, pausedHint) is removed.
  - Open question: whether the pause menu sets that flag. The log line answers it in the next run; F5 still opens and closes either way.
- **Camera, read from the logs:** at takeover start the GTA log showed `Prototype's camera is 455 m from Mercer`, then 162, 152, 142 ... (10 m every 2 s).
  - The guest's ChaseCamera dump at that moment (0x1B125200): follow target +0xE4 = (0, 547.9, 0), Mercer in the void.
  - Smoothed target +0x16C = +0x190 = (0, 97.8, 0); eye +0x1EC = +0x1F8 = +0x204 = (0, 93.5, 1.0).
  - The camera was left where the game loaded and creeps after him.
- **Camera, fixed (read from source, built, not yet run):** runCameraCatchUpJob (engine thread, in runSimJobs) moves the smoothed target and the eye by the same step onto him when the smoothed target is more than 30 m from the follow target.
  - Only when the copies agree within 1 m and the eye is within 30 m of the smoothed target; else one warning every 5 s.
  - Logged `[camera] the chase camera was N m behind him ...: moved onto him`.
  - Prototype's own `cm_ResetChaseCamBehind` (0x1033F990) only turns the camera, so it is not used.
- CONTRACT.md and protocol.hpp describe proto_paused as the engine flag.
- **Built** 21:29: all targets, 0 warnings. gta_bridge.asi and prototype_headless.asi copied to the game folders (sha256 matches dist).
- Next: one run. Check F5 open/close, Resume in Prototype's menu, and the first spawn's camera. Read `[menu]` and `[camera]` lines in both logs.

## 2026-12-02: GTA's pause pauses Prototype (synced, no menu); the guest build had not been deployed

- **Seen in the real game** (human, 12-02):
  - "f5 pause works".
  - "pressing the gta pauses prototype aswell and if I unpause fast it makes me have to unpause again to see mercer". The pad's Start reached both games: Prototype's menu opened behind GTA's and toggled out of step.
  - "i dont want mercer to be visible on the pause screen though so maybe just have it synced?"
  - "the camera still seems to have to find mercer at first".
- **Why the camera fix did not run:** gta_autostart.txt runs the release-test copy's Start-Bridge (%LOCALAPPDATA%\umlab\release-test\PrototypeGTA-Bridge-0.1.0). It copied that copy's older prototype_headless.dll over the one deployed on 11-30.
  - Prototype folder hash ec899ba0 against dist f3af792b.
  - The guest log has the old `[menu] the host pressed F5: Start on Prototype's pad` and no `[camera]` lines.
  - So 43405c0's guest half (camera catch-up, engine pause flag) was never run; its host half was ("f5 pause works").
  - Deploys now also update that dist.
  - The camdump of 12-02 has the same layout (+0x16C/+0x190 smoothed target at y 97.8, eye +0x1EC.. at y 93.5, target y 547.9).
- **Changed (read from source, built 0 warnings, not yet run):**
  - Guest: the real pad's Start is taken out of pad 0 unless the host's F5 menu is open (g_hostMenuOpen from ClientFrame.menu_open).
  - New ClientFrame.gta_paused: the host sets it while UI::IS_PAUSE_MENU_ACTIVE and its own F5 menu is not open (logged `[menu] GTA's pause menu is up/closed`).
  - Guest submitHostPause: calls gameflow_Pause (0x10836D10, cdecl) when Prototype isn't paused already, and gameflow_Unpause (0x10836D40) only for a pause it made. Logged; also undone when the host's frames go inactive.
  - Compositor: the lighting block's reserved field (offset 60) is now hide_guest. The host writes it at once (scenelight::setHideGuest) and the compositor draws nothing of Prototype while it is 1 and the block is fresh (< 3 s). Logged `ProtoCompositor: GTA is paused - Prototype hidden`.
  - CONTRACT.md updated.
- Deploy: the release-test dist updated now. A background watcher copies gta_bridge.asi, ProtoCompositor.asi and prototype_headless.asi into the game folders once GTA and Prototype are closed (they were running).
- 12-02, later: **Seen in the real game** (human): "the game loses mercer mid disguise transformation and sometimes when he is mid air doing tendril devestator".
  - The guest log has 23 `[gone] Mercer not drawn into the mask for 115-170 frame(s), 700-1000 ms`, each with "his batches left out 0, implausible batches 0". So no element was within reach of the tracked point.
  - That point is the ChaseCamera follow target (+0xE4); the Drawable route is not valid for characters. Read: such moves carry the follow point off his body.
  - **Changed (source, built 0 warnings, not yet run):** an element also counts as his when it is within reach of his followed GameObject's own matrix translation (new hook::playerObjectPosition), or of where his elements were last matched (kept 600 ms and moved with every match).
  - Logged as `[matte] N of his elements in 5 s found by his object or where he was last drawn`.
- Deployed: the watcher copied 7b0e211f (gta_bridge.asi), fed91d29 (ProtoCompositor.asi) and 656e523c (prototype_headless.asi) once the games were closed (PIDs 15040/19064/19300, killed by PID at the human's "go ahead and restart"). The release-test dist has the same files.
- 12-02, later: **Seen in the real game** (human): "air tendril devastator is fine now", so 966ce51's extra matching works for that move. "but everything still cuts out during the disguise transformation".
  - The log shows `[gone] Mercer not drawn into the mask for 54-57 frame(s), 890-953 ms` right after `his body is left out of the picture` and right after `his body is drawn again`. Only 3 of his batches were seen in those 54 frames: the morph is not drawn through his mesh batches.
  - A frame without his body was never published, so after 300 ms the compositor switched Prototype's whole layer off.
  - **Changed (source, built 0 warnings, not yet run):** for up to kPlayerSeenMs after his body was last drawn, Present still publishes the frame. It carries what the mirror drew (the morph's effects) and the camera captured at Present.
  - kPlayerSeenMs is raised from 1000 to 1500 ms so the world stays left out through the gap.
  - Counted in the `[gone]` line as "frames still sent N".
  - The release-test dist has the new guest (dc173cd3); a watcher copies it into the Prototype folder once the games close.
- 12-02, later: **Seen in the real game** (human): "it follows now", so 2853e42 keeps the layer through the morph. "but you can also see the disguise npcs standin shortly".
  - Read: in the morph gap the published frames carry Prototype's morphing body. It is drawn as single meshes (site 17) at his own matrix, kept as "own meshes near him" and mirrored into the picture next to GTA's disguise ped.
  - **Changed (source, built 0 warnings, not yet run):** while the host draws a disguise (g_bodyHidden), a single mesh whose matrix stands at his feet (within 0.35 m across and 0.3 m up or down of the tracked point or his object) is left out. Logged `[matte] N single meshes of his own body left out`.
  - Guest dist and release-test dist updated; the game folders get it at the next start.
- 12-02, later: **Seen in the real game** (human): "now I only see it when switching back to mercer". So f55500d hides the morph into the disguise.
  - Read: on the way back the guest reported disguise 0 at once. The host took its disguise body away and dropped hide_body, so Prototype's ~0.9 s morph back (not through his batches) was mirrored in.
  - **Changed (source, built 0 warnings, not yet run):** disguiseNow() holds the old disguise for the host until his own body batch is drawn again (more than 300 ms after the end, so a stray morph batch doesn't count), or 1.5 s. Meanwhile GTA's disguise body stays and his feet-anchored single meshes stay out. Logged `[people] the disguise ends for the host N ms after Prototype's`.
  - prototype_d3d9 exports bodyDrawnMs().

## 2026-12-02 (late): GTA's pause stops our script; disguise bodies unposed (skeleton chain)

- **Seen in the real game** (human): "cant seed the stand in ped", so e78a6d9 works. "but the disguise is now bugged they arent rigged correctly anymore". "the gta button pausing stuff isnt working".
- **Pause, read from the log:**
  - No `[menu] GTA's pause menu is up` line ever. Tick gaps of 1.5-4.8 s (`[perf] ... max 4825.4`), then `link silent for 2 s - takeover released`.
  - ScriptHookV scripts do not run while GTA's pause menu is open; SET_THIS_SCRIPT_CAN_BE_PAUSED(FALSE) covers only the focus-loss pause. Also: the guest's gameflow_IsPaused never went 1 with Prototype's F5 menu open (`gameflow is running` only), so that flag does not follow Prototype's pause menu.
- **Pause, changed (source, built 0 warnings, not yet run):**
  - main.cpp PauseWatch thread: no script tick for 400 ms (GTA's pause menu or a load), F7 on and the F5 menu not open → every 100 ms it re-sends the last ClientFrame with gta_paused (inputs cleared, new seq) and sets hide_guest.
  - scenelight::setHideGuest is thread-safe and refreshes the block's time stamp while hidden.
  - Logged `[menu] GTA's script stopped / runs again`.
  - MercerController::tick: a stall over 500 ms counts as fresh contact, so the link watchdog no longer drops the takeover on the first tick back.
- **Rig, read from the log:** `[skel] the body went without his pose in 494 of 494 ticks` (and 359 of 359).
  - This session's only probe found the chain entity +0x8, +0x200, +0x220 on the person in his hand. The session before found +0x50, +0x30, +0x20.
  - Since the 11-29 review, once any chain was found no other ped was ever probed, so the remade disguise body (another ped) was never posed. Not caused by today's changes; it depends on which chain the first probe hits.
- **Rig, changed (source, built 0 warnings, not yet run):**
  - SkeletonLab keeps up to 4 found chains (chains_), and skeletonOf tries each. A hit must also have a parent table starting at -1.
  - poseFromGuest probes a ped none of them holds for, at most once every 5 s per ped.
- 12-02, late: **Seen in the real game** (human): the disguise body is posed again (a392718's skeleton chains), "now the ped is only rigged incorrectly as hes transforming back into mercer". On pause: "we might want the pause screen up or input paused in prototype while the gta pause screen is up and toggle back when its unpaused".
  - The logs show the pause sync running: `[menu] GTA's script stopped` / `runs again`, gameflow_Pause / Unpause and `ProtoCompositor: GTA is paused - Prototype hidden` each time.
  - **Changed (source, built 0 warnings, not yet run):**
    - Disguise hold: while disguiseNow holds the end (g_disguiseHeld), his joints keep going to the host (people job and skeletonAtDraw). Before, g_skeletonOut was cleared at the end itself, so the kept body went unposed.
    - Pause: while ClientFrame.gta_paused, pad 0 reads as at rest in Prototype (g_gtaPausedNow; buttons, sticks and triggers zero, packet kept). The pad then drives GTA's menu only.
- 12-02, late: **Seen in the real game** (human): "both work now" (disguise morph-back rig, pad at rest during GTA's pause). "it did seem like the camera had to find mercer at first again though".
  - Read: `[camera] the chase camera was 450 m behind him ... moved onto him` worked (GTA logged 80 m, then followed). Then he was moved twice more (ANCHORED at proto y 504.02, then 600.57). The next check found the camera 299 m behind with its copies metres apart (moving) and refused (`fields do not read as expected`). GTA showed its own camera at 187-191 m for many seconds.
  - **Changed (source, built 0 warnings, not yet run):** the copies need only be within 60 m of each other (was 1 m); each is still moved by the same step.
- 12-02, late: **Seen in the real game** (human): "camera was immediately on him that time".
  - The log agrees: `[camera] the chase camera was 450 m behind him ... moved onto him`, then `344 m behind him (smoothed target y 252.1, Mercer y 595.8): moved onto him`.
  - GTA logged no `Prototype's camera is N m from Mercer` at all and followed Prototype's camera from the start.
  - So today's fixes (F5, pause sync, pad at rest while paused, disguise morph in and out, disguise rig chains, air Devastator matte, camera at spawn) have each been seen working by the human.

## 2026-12-02 (night): release test end

- At the human's "go ahead with release test". Both games closed by PID (10636, 19000, 27548).
  - settings.xml copied to %LOCALAPPDATA%\umlab\reltest-20261202\settings.xml.before. The session's logs and the old install-manifest.json are kept in the same folder.
- **Old install (11-29 zip, release-test copy) removed with the current Uninstall.ps1** (dry run first):
  - Every recorded file, the per-start files and the logs went.
  - Its manifest showed an old Install.ps1 bug: `version` held a whole PowerShell object. The current Install.ps1 writes "0.1.0" (seen below).
- **Left behind and fixed in Uninstall.ps1:**
  - 12 `gta_bridge.HHMMSS.log` and 16 `prototype_headless.HHMMSS.log` from 10-03, a 194 MB `prototype_headless.prev.log` (10-10) and `d3d9_mercer*.bmp` (11-29 matte dump). All dev-era, but today's log.hpp can still make `.HHMMSS.log` on a failed rename.
  - Uninstall now also removes `gta_bridge.*.log`, `prototype_headless.*.log` and `d3d9_*.bmp`.
  - The old files were moved (not deleted) to reltest-20261202\old-dev-files.
  - Not ours and kept: NativeTrainer.asi, ReShade, ScriptHookV, binkw32 / binkw32Hooked (the binkw32 loader), prototype_fix.*.
- **package.ps1:** Compress-Archive (PowerShell 5.1) wrote backslash entry names (`unzip`: "appears to use backslashes as path separators"). It now writes the zip with System.IO.Compression and forward slashes.
  - New zip: release\out\PrototypeGTA-Bridge-0.1.0.zip, 27 files, sha256 35D964BF…A347. `unzip` is clean.
- **Fresh round trip from that zip on the real folders, all seen:**
  - Install wrote 15 files; the binaries, shader and inis are byte-identical to the zip. Manifest version "0.1.0". No settings edit: PauseOnFocusLoss was already 0, so that path stays tested on scratch copies only.
  - Dummies of what a run leaves were added: prototype_headless.asi, the session file, logs, a time-stamped log, a bmp.
  - Uninstall then left both folders identical to the clean snapshot (root listings and the GTA tree, no diff). settings.xml byte-identical to before.
- **Dev state restored** from devstate-20261129-0302:
  - The dev files (session file and bmps skipped), with today's dist binaries and shader (hashes match).
  - gta_autostart.txt points at the repo's Start-Bridge again (no more release-test launcher copying an older guest).
- In-game evidence for the release binaries: today's whole session ran through the release-test copy's launcher.
- Left for the human: the GitHub address (history rewrite), then publishing. %LOCALAPPDATA%\umlab\release-test is now an orphan copy (no manifest) and can be deleted.

### 2026-12-02 — publish lint (um publish check, universal-modder 0.2.0)
- Ran with both games closed (output seen in the terminal):
  - Staged release vs the GTA folder: 5 FAIL, 0 WARN; vs the Prototype folder: 2 FAIL, 0 WARN. Every FAIL is one of our own shipped files matching its installed copy (the dev deploy), not a game file: the uninstall round trip (885232a) left both folders as they were before the install.
  - Repo: 0 FAIL, 23 WARN: `\Users\<name>` placeholders (CMakeLists.txt, package.ps1, two vendored KB notes) and CMake caches in the untracked build/ and out/ (not published). No decompiler names in code.
- Packaged README (read from the stage) has requirements, install/uninstall, troubleshooting with log locations, credits and the AI disclosure.
- agents.md: lint steps now point at the staged release; stale decompiler-name gotcha fixed.

### 2026-12-03 — nobody else's mod in the repo
- The repo tracked universal-modder's skills, knowledge base and its Minecraft x GTA V example mod (238 files, someone else's work, MIT upstream but vendored without its licence). Untracked and git-ignored; the files stay on disk for the agent. Our own field note moved to docs/FIELD-NOTE.md (a copy stays in the local KB).
- Checked [source]: no other mod's code in ours. 12 of ~16k long source lines match the example, all boilerplate (ReShade add-on registration, a depth-linearize formula, a socket() call). Shipped zip: only our files, ReShade's CC0 headers and Ultimate ASI Loader (MIT, credited with its licence in THIRD_PARTY_NOTICES). ScriptHookV's SDK is fetched at build time, never committed or shipped.
- Git history before this commit still holds the vendored kit; publish from a fresh repo (see 12-02 note).

### 2026-12-03 — monitor resolutions, player README, fresh public history
- Resolution [source]: Mercer's matte is half Prototype's back buffer and is composited by screen UV, and Prototype renders from GTA's fov/aspect with its own-aspect correction, so sizes adapt. Seen working [run, earlier sessions]: GTA 2560x1440 (16:9) with Prototype 1920x1200 (16:10).
- Bug [source]: GTA's aspect came from GET_SCREEN_RESOLUTION, which is always 1280x720 (MODLOG 10-xx: active 2560x1440), so every monitor counted as 16:9: a 16:10 / 21:9 / 32:9 GTA would project Mercer wrong. Now gta_bridge/src/screen_aspect.hpp: _GET_SCREEN_ASPECT_RATIO(FALSE), then the active resolution, then 16:9. Built; NOT yet run (on this 16:9 monitor it should log aspect=1.778 as before).
- frame_export: a Prototype above 5120x2880 overflows the shared frame; now logged once instead of Mercer silently missing [source, built].
- Docs: README.md is now the player guide (requirements, setup order, ScriptHookV / ReShade steps, install, play, resolution, troubleshooting table, uninstall); the zip ships it. The old README is docs/DEVELOPING.md; docs/PLAYING.md removed. Package rebuilt: um publish check on the stage PASS (27 files, 0 FAIL, 0 WARN).
- Notes: decompiler variable names (param_N, iVarN, FUN_/DAT_) in MODLOG, notes and FIELD-NOTE rewritten as plain names / addresses.
- Git: commits from now on as Tendo432-Dev <339392115+Tendo432-Dev@users.noreply.github.com>. The old history is kept locally on branch archive/dev-history; main restarts as one fresh commit (what GitHub gets).

### 2026-12-03 — release install played; rights check; named Mercer Mode
- First run after the 12-02 dev-state restore FAILED [run]: the bridge latched onto three false ChaseCamera matches (0x040EF57C, 0x040EF4B0, 0x18340E4C: vtable value inside other data, not 16-aligned) and never the real camera; Mercer stayed at (0, 0.2, 0), playerOff 0, exportFrames 0. The folders then held the 11-29 dev state (recon scan on in prototype_headless.ini, ~20 lab toggles) that the working 11-29..12-02 sessions never used. Not a release bug; open question for later why the scan picks those (validCamera accepts them as fallback).
- Dev files archived (moved, not deleted) to %LOCALAPPDATA%\umlab\devstate-20261203 (43 files); both game folders back to the reltest-20261202 clean listings; the release zip unzipped to %LOCALAPPDATA%\umlab\release-0.1.0 and its Install.ps1 run, as a player would.
- Release install, both real games [run, 01:59-02:02]: ChaseCamera located 0x1B1B4100 (real), Mercer moving (pos 87.8,584.7,39.2 -> 97.7,586.8,49.7), playerOff 0x5C, exportFrames 1795, compositor layers 960x600, GTA asp=1.78 (the new screenAspect() on a 16:9 screen). User: the camera was on him from the start, F5 works. One `[camera] ... 278 m behind him ... left alone` warning at start, no visible effect reported.
- Bug reported by the user [run]: attacking civilians while disguised as one gives no wanted stars. Listed as a known issue (README, CHANGELOG); not fixed.
- Rights check: ReShadeUI.fxh dropped (nothing includes it; crosire/reshade-shaders states no licence); shipped third-party now Ultimate ASI Loader (MIT) and ReShade.fxh (CC0), compiled-in nlohmann/json and ReShade add-on headers (MIT); ScriptHookV SDK never shipped. LICENSE holder: Tendo432-Dev and the Mercer Mode contributors.
- Named Mercer Mode: repo mercer-mode-gtav, zip MercerMode-GTAV-0.1.0.zip (um publish check: PASS, 26 files). Installer's last line points at Uninstall.cmd.

## 2026-12-03 evening - "the airdash again randomly stopped working" (release install, GTA 24412 / Prototype 13316, both from 15:42)
- READ (guest `[dash] press` lines, A with RT held in the air): no stretch where it was gone. Of the last 20 such
  presses, 11 burst (e.g. #449 3.5 -> 14.4, #452 1.9 -> 11.7, #455 4.2 -> 10.6 m/s sideways, the newest ones). The misses
  were at 2377 - 3289 of 2700 health, so not the half-health rule. They look like a second A in the same jump: the
  sideways speed doesn't rise (#419 14.0 -> 14.0, #446 15.2 -> 15.2) or he is at the top of a jump (#418, #426). That fits
  Prototype's one-air-dash-per-jump rule. Not the stuck state of 2026-10 (every dash at ~5 m/s and glide capped until
  Prototype restarted): bursts of 10 - 15 m/s still came at the end. Nothing changed. Waiting for a time-stamped miss
  on a fresh jump.
- CORRECTION, 19:01 (the human: "it randomly started working and now its not again"): it is real. READ: presses #571 - 574
  burst (7.0 -> 14.7, 2.8 -> 14.2 m/s) at 1350 of 2700, exactly half; then #580 - 585, all with RT, 14 - 37 m up, at
  1935 of 2700 (72%), all fail (16.1 -> 17.1, 15.3 -> 15.5, 9.1 -> 9.1, 14.2 -> 14.2). So health doesn't decide it, and
  the session-29 "gone at half" rule doesn't hold here either. Cause NOT found. Guess (not shown): Prototype gives back the
  per-jump air dash only on a landing it counts as one, and some landings on Los Santos (feed boxes, the ground
  follow) don't. The press log can't show that. Next: log his locomotion state (engine::AnimationQueryLocomotionStateMessage
  0x10D94690) with each press and at each landing.
- BUILT, Prototype only (19:06, not run yet), to test the human's guess "prototype isn't recognizing we have landed":
  `[land]` logs each change (held 100 ms) of Prototype's own on-the-ground byte (CharacterQueryCollisionStateMessage, as
  the Groundspike reads it), with the bridge's height over the ground box and vertical speed. `[fightvars]` dumps his
  proto::FightVariablesBehaviour (vtable 0x10D95A4C; ctor 0x10068C20: vectors at +0xC/+0x1C/+0x2C, float +0x3C) when it
  changes, at most 4 a second. Each `[dash]` press now says what Prototype had him as (on or off the ground, for how
  long) and the vars at its start and end. Deployed to %LOCALAPPDATA%\umlab\release-0.1.0\dist (the release DLL kept
  as prototype_headless.dll.release). Nothing crosses the bridge differently: CONTRACT unchanged.
- READ (Ghidra Query220, games closed; the human's leave): proto::FightVariablesBehaviour handles message 0x23 (sub
  0-9: set/clear variables), 2 and 0x39; its update (slot 4, 0x10066C90) runs the +0x2C vector's 16-byte entries
  (+8 a timer, +0xC count up/down) and fires a FightEventMessage when one crosses zero - timers, so a "used this jump"
  flag would show there. How Prototype itself decides a jump has landed (HunterLandedAction's update, 0x100D7B80): it
  asks CharacterQueryCollisionStateMessage and, only when the first byte (on the ground) is set, sends
  SetJumpLandedMovementMessage (0x26 sub 0x55). So that byte, which `[land]` now logs, is the engine's own "landed".
  AirDodgeAction is an enemy's (target-based) move, not his air dash; "AirDash" / "AirDash2" are unlockable names.
- RUN (both real games, 19:10-19:17, the first logging build): the human, "it stopped again". READ: presses #1 - #31 burst,
  #32 - #40 mostly not (#34 5.2 -> 6.8, #36 4.6 -> 5.6, #38 / #39 / #40 none), health 1890 all along. Prototype's
  on-the-ground byte is OFF for whole 10 - 20 s stretches of roof running (e.g. 17.2 s, 20.6 s, 16.3 s) and dashes burst
  many times inside each one, so that byte is not what gives the dash back. The guess "Prototype doesn't see the landing"
  is not shown. v2 (the timers) is the same at working and failing presses. v0 (0xE0 bytes) and v1 (0xF0 bytes) were
  over the 32-word dump limit and are not read yet.
- BUILT 19:19 (Prototype only, deployed to release-0.1.0\dist): v0 / v1 / v2 dumped whole (up to 64 words each) at
  each press; `[fightvars] vN` lines list every v0 / v1 word that changes (at most 20 lines a second).
- RUN 2 (19:20-19:29, the full-dump build): the human, "it stopped again", then "sometimes it stops midair mid glide".
  READ: v0 is a table of 16-byte entries (8-byte name hash, value, a 0/1 word). The air dash's per-jump counter is
  4857884B.C233B5D6. A jump writes it with 1, each dash adds 1, a third press does nothing (#11, #13, #16 at 2), and it
  is replaced on landing (by 46A4B619.21F6A850, which looks like "on the ground"). While the dash works, every jump
  writes it. While it fails (lines 3286 - 8220 and after 9952), no jump writes it at all. The air state then goes to
  5E45B1BC.CD6ECA18 instead (value 1 in the air, 0 on the ground), which looks like "falling": the jump is not counted
  as a jump. It went wrong at line 3063 (4857 -> D1203389, his fall at 64 m/s from about 100 m), then 79419A0A, then
  A65B9CE1 = 1 (at a grab and consume), which stayed in that slot. It came back at 8220 by itself, with no event the
  log names. Run 1 broke with no consume, so the consume is not the cause. Names of the hashes: not known.
  Next: hook FightVariablesBehaviour's set-variable message (0x23 sub 1 / 3, slot 6 0x10067C70 -> 0x10066530 /
  0x100667D0) and log who writes 4857 / 5E45 (the move or track and its caller). That shows which jump branch
  runs and what chooses it.
- READ (Ghidra Query221 / 222, games closed; the human's leave to restart): v0 is the int variables (16 bytes: core::Name,
  int, a byte "kept in the save"), v1 the name variables (24 bytes), v2 the float timers. The table is fixed-size; a
  lookup (0x100663E0) reuses the last entry whose name is empty or whose value is 0, so entries move about and a set
  is dropped only if all are in use (they never were). Set by proto VariableIntSetAction (0x10DA9AE8, start slot 5 =
  0x10128E50: track +0x10 name, +0x1C how, +0x20 operand, +0x24 kept), VariableIntTemporarySetAction (0x10DA9BA8,
  slots 5 / 6, start / restore; asks GetGrabbedObjectMessage) and read by VariableIntCompareCondition (0x10DC5B7C slot 9
  = 0x10128670, thiscall, 4 stack words: +0x10 name, +0x18 how, +0x1C operand).
- BUILT 19:4x (Prototype only, deployed): `[var]` lines for every int set / temporary set on Mercer (the track's
  address and words) and every int compare on him whose answer changes (at most 60 lines a second). Games closed by
  PID (GTA 696, Prototype 39392) and GTA started again through Steam.
- CRASH (19:40, 19:42, mine): the `[var]` build crashed Prototype at the first int set (EIP 0x3C92D129). The actions' start
  (slot 5) is thiscall with two stack words (ret 8 at 0x10128EF2 / 0x101295AA) and my hook took none. FIXED: the starts
  are hooked as thiscall(self, a, b); the temporary set's end (plain ret) takes none. The compare's subject is one of
  his behaviours (go 0x1B0F32A0, c 0x1B0F39B0), so "him" now means c inside his object. Prototype restarted alone
  (Start-Bridge -SkipGtaLaunch -NoStoryModeWait, GTA 47100 kept): running (PID 38096), no new crash, `[var]` lines for him.
- RUN 3 (19:4x-19:55, the `[var]` build): the human, "its broken now". READ: presses #16 - #22 dashed; #23 - #40 never did
  (no `+1` track 0x1BF4CA90, no "air press" track 0x1BF4F950; each press ran node 726D773B / track 0x1BF56100 instead,
  and the 4857 compares were never asked again). It broke right after track 0x1BF61060 set 4857 to 2 (the only time it
  ran). Mercer's Prototype-space position (`[backend] source=PROTOTYPE`) at the presses: every dash at x < ~600; the
  break at x 617; every later press at x 634 - 1377 (he kept going the same way across Los Santos).
- READ (live fight data through ReadProcessMemory, read-only; RTTI names from the DLL): his tree is fight::Chunk ->
  Bank / Store / Node (+0x18 parent, +0x1C first child, +0x20 next, +0x28 condition count, +0x2C conditions linked by
  +4, +0x30 tracks linked by +4). The dash is node 1F4EE86F: "4857 == 0" or ["AirDash2" unlockable and "4857 == 1"].
  Store EFA5A02E has nodes A658E73E / 07603E55: "0DAF708A == 0" and HeliBoundaryStatusCondition 1 or 2 -> Execute
  node 7A040919 (tracks 0x1BF61060 / 90 / C0: 4857 = 2, 46A4B619 = 1, 70B8B84A = 1). HeliBoundaryStatusCondition
  (vtable 0x10DAC7E4, slot 9 thunk 0x1001318D -> 0x1009E620) asks the boundary manager (*0x11263AB0, 0x10360C20, called
  only from there): 0 inside Manhattan's inner region, 1 between inner and outer, 2 outside both, -1 none. So the
  dash stops when Los Santos travel carries his Prototype position past Prototype's island edge, and comes back when
  he returns inside: the "random" stop and return, and the stop mid-glide.
- FIXED (built 19:57, Prototype only, deployed to release-0.1.0\dist): `installMapBoundaryHook` answers every
  HeliBoundaryStatusCondition as status 0 (inside the map). The world is GTA's; Prototype's island edge has no place
  in it. Each override is counted (`[boundary]` line at the 1st and every 500th). Prototype restarted alone (killed
  PID 38096; Start-Bridge -SkipGtaLaunch -NoStoryModeWait; GTA 47100 kept): running as PID 20440, log line
  "[boundary] map-edge condition hooked". In-game check pending.
- RUN 4 (20:0x, the boundary build, PID 20440): ~115 presses over Prototype x -615 .. 81, z -726 .. 406; every press
  dashed or was a third press in one jump; no `[boundary]` override needed (never reached the edge that way). The human:
  "do a better test" / "teleport me". The GTA-side `gta_goto.txt` cannot do it (GTA re-anchors; Prototype's position
  stays), so ADDED `prototype_goto.txt` (LAB, Prototype space, `callTeleport` like the walls).
- VERIFIED (both real games, 20:0x, PID 8860): `prototype_goto.txt` = `900 -8` -> "[goto] Mercer put at Prototype
  (900.0, 599.3, -8.0) ... ok", GTA "[follow] Prototype position jumped 884 m - re-anchoring", then "[boundary]
  Prototype's map edge would answer YES for 'status 2' ...; answered as inside the map". The human pressed: 9 presses,
  7 dashes, 13 jump resets, 0 edge exhausts, last dash at x 1175 (500 overrides by then). Before the fix: 0 dashes from
  18 presses at x 634 - 1377. THE AIR DASH IS FIXED.
- TRIMMED: the `[var]` / `[fightvars]` / `[land]` diagnostics are gone from the source (kept as
  notes/patches/airdash-diagnostics-2026-12-03.patch); kept the boundary hook and `prototype_goto.txt`. Built 20:09,
  deployed to release-0.1.0\dist (also as prototype_headless.dll.release), Prototype restarted (PID 22444): no `[var]`
  lines, "[boundary] map-edge condition hooked", goto to x 900 -> "[boundary] ... answered as inside the map". Seen.
  Docs: DEVELOPING (toggle row), FEATURES (air dash row), FIELD-NOTE (gotcha 37 solved), CHANGELOG.
- The human (20:1x): "mercer didnt show up at first the camera again had to find him". READ: at the 20:09 spawn the
  guest logged "the chase camera was 450 m behind him ... moved onto him", "306 m ... moved", then "188 m behind him but
  its fields do not read as expected ...: left alone" (its copies > 60 m apart while moving), and GTA "Prototype's
  camera is 94 m from Mercer - using GTA's camera". Reproduced with `prototype_goto.txt` (camera 0x1B205200 sampled
  every 20 ms by ReadProcessMemory): the snap takes ~6 passes (617 -> 549 -> 440 -> 316 -> 214 -> 96 m) because the
  camera keeps a history of targets from +0x324 (stride 0x10) that pulls the smoothed target back for a few frames.
- FIXED (built 20:14, deployed, Prototype restarted alone): runCameraCatchUpJob no longer refuses when the copies
  disagree; both smoothed targets go onto him and each eye keeps its own offset (<= 30 m, else the first eye's, else
  4 m back). SEEN at the next spawn: 450 -> 179 -> 95 -> 37 m, all "moved onto him", no "left alone"; GTA: "camera
  is 577 m from Mercer - using GTA's camera" once, then "GTA follows Prototype's camera". Whether Mercer is on screen
  at once: SEEN by the human ("I seen him right away after spawn that time"). Release zip rebuilt with this build.
- The human: "civs disapearing during certain executions". READ (`[execdiag]`, since removed): the body dies in his
  grip, stays "in hand" 7 - 8 s, and the absorb's heal (+322 of 2700) lands 1.8 - 3.5 s after the death; the old rule
  made it consumed at 350 ms. FIXED: consumed when his health rises by 5% of his bar (or a cut in his grip, from the
  gib spawn's body handle; or 5 s at the latest). SEEN by the human: "they all now work".
- The human, after a hospital respawn: the camera had to find him again (548 -> 499 -> 600 m moves at a spawn).
  FIXED: after a catch-up it keeps catching up down to 2 m for 3 s. SEEN: "I seen mercer right away".
- The human: consumed bodies "lingering and keep floating around being pulled into mercer". READ: his health 3863 of
  2700 (143%, the cap), every consume "no heal seen: the latest" at 5 s. FIXED: at the cap, consumed at 3 s. SEEN in
  the log ("consumed 3000 ms ... his health at its cap", two "cut in his grip - consumed") and by the human: "the
  consumes work now".
- The human, after a Prototype-only restart: "dont see mercer". READ by ReadProcessMemory (camera 0x1B1840E0): target
  and smoothed target on him, but +0x204 (the rendered eye; GTA's "camera is 455 m from Mercer") 250 - 450 m off;
  writes to +0x204 and +0x28 are rebuilt each frame; the source is +0xCB4, the distance behind him, at -217 m creeping
  at 1.3 m/s. Set by hand to 4 m: settled within a second, GTA took Prototype's camera. FIXED in the catch-up: over
  30 m it is set to the first eye's distance (else 4 m). SEEN at the next restart (PID 29036): "distance behind him was
  455 m: set to 4.0 m", "169 m: set to 4.0 m", no "using GTA's camera" warnings after it.
- RELEASE (21:1x): the human: "go ahead and continue with the release" and gave a screenshot (Mercer on the Del Perro
  Pier coaster), added as docs/images/mercer-pier.jpg at the top of the README. Release zip sha256 FB2C6CB5...; um
  publish check: only our own files matching their installed copies (GTA 5, Prototype 2), 0 WARN. Pushed main; v0.1.0
  created as a DRAFT release with the zip for the human to publish.
- README: manual install and manual uninstall sections (from Install.ps1 / Start-Bridge.ps1 / Uninstall.ps1, read
  from source, not run by hand); release notes point to them. Zip rebuilt (sha256 B44E0C86...), draft asset replaced.
