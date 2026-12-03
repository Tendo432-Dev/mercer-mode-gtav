# MODLOG — Prototype (2009) <-> GTA V passthrough bridge

Journal for this project. Append-only; newest facts at the top of each section.
Full history: `notes/CHECKPOINT.md`, `notes/prototype-recon.md`.
Agent: opencode (deepseek-flash). Human: the project owner. Offline/single-player only.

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

## Current status (2026-10-03 late)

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

- Blind heap vtable scanning; PoiManager record+0x20 handle; SimulationDriver `+0x20`
  (always 0); `0x10896E40` owner hook (never fires in the tested state);
  GameObject->Attribute<Drawable> for the player (characters have no Drawable attr).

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

- Single-player only; never GTA Online. Consider launching GTA with BattlEye off.
- Kill by exact PID; never by name pattern.
- Never commit game files/decompiles. Decomp lives outside the repo.
- Don't auto-focus a game with an online mode while the human is active.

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
