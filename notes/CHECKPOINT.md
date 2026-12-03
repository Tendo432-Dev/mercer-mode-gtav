# CHECKPOINT - Prototype -> GTA V passthrough bridge

> Handoff snapshot. Companion journal: `MODLOG.md` (chronological). Detailed recon log:
> `notes/prototype-recon.md`.
>
> **START HERE: SESSION 8j is the NEW BASELINE.** The inside-out ("hollow") render is FIXED.
> Mercer composites into GTA fully SHADED and correctly oriented, and Prototype's own world +
> buildings render solid (no see-through geometry). Root cause: the camera transform fed to the
> engine flips the handedness of the WHOLE guest scene, so front faces were being culled for the
> world, the buildings and Mercer together. Fix: an `IDirect3DDevice9::SetRenderState` vtable hook
> (`prototype_d3d9.cpp`, `kVtSetRenderState=57`) that inverts `D3DRS_CULLMODE` (CCW<->CW) while
> `cameraOverrideActive() || cameraXformSubActive()`. No mirroring, so no body-rotation drift.
> See MODLOG SESSION 8j. (Everything before this - sections 24/25 and sessions 7-8i - is history.)
>
> Baseline runtime toggles (Prototype dir): `prototype_camoverride.txt=1`,
> `prototype_xformsub.txt=1`, `prototype_diag.txt=mercer_matte`, `prototype_feetoffset.txt=0.15`,
> no `prototype_mirror.txt` / `prototype_fovoverride.txt`. GTA dir:
> `proto_compositor.txt=guest_reproject`, `gta_hide_player.txt=1`.
>
> **Open issues after 8j:** (1) Mercer vanishes when Prototype's upgrade menu (Select) opens;
> (2) the ~30-min engine crash (`engine+0x663ED0`) soak; (3) true unfocused-input fix (deferred);
> (4) radar/minimap overlap of the composite (deferred).
>
> Also: do NOT put window topmost in the ASI (crashes GTA) - use `scripts\Set-GtaTopmost.ps1`.
> Windows Defender must keep the repo exclusion or `dist\injector32.exe` is deleted (Start-Bridge
> then fails or silently runs a stale/un-injected game).

### QUICK START (reproduce the session-6 baseline)

```powershell
# 1. Build both sides (BOTH changed: protocol + camera capture + hook + compositor).
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Component Both
# 2. Launch: GTA first (pick Story Mode on the landing page), then Prototype + inject.
powershell -ExecutionPolicy Bypass -File scripts\Start-Bridge.ps1
```
Then set these in the Prototype game dir (mirroring `prototype_headless.ini`/runtime files):
```
prototype_camoverride.txt   = 1        # legacy override (the working 1:1 render)
prototype_feetoffset.txt    = 0.15     # feet on the ground (live-tunable)
prototype_diag.txt          = off      # set to "mercer_matte" AFTER you are in gameplay
```
GTA dir: `proto_compositor.txt = guest_reproject`, `gta_hide_player.txt = 1`.
Occlusion bias is HARDCODED in `gta_compositor/shaders/ProtoPassthrough.fx`
(`kDepthBias=0.02, kSlopeBias=0.2, kMaxBias=0.15, kCoincidentTol=0.12, kOcclude=true`) because
the ReShade preset pins the uniforms; edit + copy to the GTA `reshade-shaders\Shaders\` and
click **Reload** in the ReShade overlay to apply. ReShade here does not hot-reload .fx.

The pieces added in session 6 (all deployed): `placement.cpp`/`input_capture.cpp` use the final
rendered camera; `CameraState.aspect` in `shared/protocol.hpp`; `hook::setCameraProjection`
(`prototype_hook.*`) writes GTA's FOV/aspect to the render-view camera; `hooks.cpp` passes them;
`ProtoPassthrough.fx` direct-samples the mask when the warp is identity. `prototype_d3d9.cpp`
also has the scoped-override experiment (`cameraScopedActive`, `computeScopedCorrection`,
`engineViewMatrix` at +0x50) kept for the next milestone.

---

## 0. TL;DR (current, verified)

- **Transport works end to end**: real GTA V ASI <-> real injected Prototype DLL,
  WebSocket on `127.0.0.1:8080`, protocol, controllers.
- **REAL Prototype -> GTA state path is LIVE and is the regression baseline**:
  - `player_capture=1` -> backend is always `source=PROTOTYPE` (no silent SIMULATED).
  - Real position + heading + derived velocity stream to GTA; GTA consumes them.
  - Verified in-game: walking changes x/z, jumping drives y, turning changes heading
    with stable position, no SIMULATED contamination.
- **F7 is forward-only** (NOT takeover): GTA remains fully controllable; the ped is
  not suppressed or driven. Mercer mode now also **auto-enables ~3 s after Story Mode**
  is detected, so F7 is optional.
- **Controller input injection WORKS at engine level** (focused): hooking Prototype's
  own `XInputGetState` and returning a synthetic gamepad drives real Mercer. Now driven
  by the **real GTA stick mapping** (forward/back/left/right/jump), no forced-forward
  test: verified 2026-10-03 ~21:17 while Prototype was focused (pos/vel tracked the
  sticks; frozen at `fg=0`). GTA keeps capturing+sending the pad while unfocused.
- **BLOCKER: unfocused input.** When GTA has focus (`fg=0`), Prototype polls the pad
  (~80 Hz) and injection is active, but it does NOT process gameplay input -> Mercer
  is static. Forcing the engine focus flag (`0x111CA914=1`) does NOT unblock it.
  The gate is below the focus flag. Not yet solved (see section 7).

Artifacts: `dist\gta_bridge.asi` (x64), `dist\prototype_headless.dll` (x86),
`dist\injector32.exe`, `dist\injector64.exe`.

---

## 1. How to resume

### Build
```powershell
# from repo root
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Component Prototype   # x86 DLL
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Component GTA          # x64 ASI
```
- The running games HOLD the deployed files, so stop them before rebuilding/injecting:
  `Get-Process GTA5,prototypef | Stop-Process -Force`.
- `gta_bridge.asi` is loaded by GTA; to redeploy it, GTA V must be closed.
- `prototype_headless.dll` is loaded from `dist\` by the injector; Prototype must be
  closed to rebuild it.

### Run (real games)
```powershell
powershell -ExecutionPolicy Bypass -File scripts\Start-Bridge.ps1 -AutoLoadSave
```
Host/guest order (mirrors the Universal Modder Minecraft x GTA passthrough run):
1. deploys the ASI + writes GTA `commandline.txt` `-nobattleye`.
2. launches **GTA V** (AppID 271590, the HOST) first.
3. waits for Story Mode + ASI ready (tails `gta_bridge.log` for "story mode detected";
   pick Story Mode on the landing page when prompted).
4. launches **Prototype** (AppID 10150, the GUEST), injects the DLL, optional `{ENTER}`.
5. waits for port 8080, then for the GTA client to connect.

- Roles: GTA = host/renderer; Prototype = guest/Mercer source. GTA ASI is the
  WebSocket client; the injected Prototype DLL hosts the server. Startup order is NOT
  a dependency (client reconnects, server re-arms), so either can start first or be
  restarted alone.
- Extra params: `-NoStoryModeWait`, `-SkipGtaLaunch`, `-SkipPrototypeLaunch`,
  `-StoryModeTimeoutSec`, `-PeerTimeoutSec`.
- Auto-load of the Prototype save is best-effort (Prototype uses DirectInput;
  synthetic keys may not register) - load manually if needed.

### Read logs (LIVE - no need to kill the games)
`shared/log.hpp` opens the file with `_fsopen(_SH_DENYNO)`, so logs are readable while
the games run:
```powershell
Get-Content 'C:\Program Files (x86)\Steam\steamapps\common\Prototype\prototype_headless.log' -Tail 40
Get-Content 'C:\Program Files (x86)\Steam\steamapps\common\Grand Theft Auto V\gta_bridge.log' -Tail 40
```

### Config / launch options
- `C:\Program Files (x86)\Steam\steamapps\common\Prototype\prototype_headless.ini`:
  ```ini
  player_capture=1      ; explicit backend: PROTOTYPE (never auto-falls back)
  feet_offset_y=0       ; vertical calibration (follow target is the player root)
  recon=
  ```
  `inject_test` was REMOVED 2026-10-03 ~21:17; the real per-axis mapping
  (forward/back/left/right/jump) is now in use and validated (see section 10.1).
  NOTE: config is read ONCE at injection (`PrototypeReader::initialize`); changing it
  requires restarting Prototype + re-injecting.
- `C:\Program Files (x86)\Steam\steamapps\common\Prototype\args.txt`:
  `nofocus`, `NoSleepOnLostFocus` (Prototype reads it: `0x10848CF0("args.txt")`);
  keeps the sim running while unfocused.
- GTA `settings.xml`: `PauseOnFocusLoss=0` (BOM stripped) so GTA keeps running when
  Prototype is focused. GTA ASI calls `SET_THIS_SCRIPT_CAN_BE_PAUSED(FALSE)` and
  `INVALIDATE_IDLE_CAM` while active.

### GTA compositor (new workstream - see section 14)
Build/deploy/run for the GTA-side ReShade add-on, the frame transport, the guest
camera, and the reprojection step live in **section 14** (and the tail of MODLOG).
Quick: `scripts\build.ps1 -Component GTA` (x64) -> deploy `gta_bridge.asi` +
`ProtoCompositor.asi` + `reshade-shaders` into the GTA V folder; ReShade runs as
`ReShade64.asi` via the ASI loader; Prototype publishes with `prototype_diag.txt =
mercer_matte` in gameplay.

### Ghidra + static tooling (temps may be gone)
- Ghidra 12.1.4 + JDK 21 at `%USERPROFILE%\AppData\Local\Temp\opencode\ghidra-tools\`
  (`projects\ProtoTest`, `scripts\`, `run_queryN.cmd`). Query scripts `Query.java`,
  `Query2..30.java`, `Vtable*.java` are archived in `tools\ghidra_scripts\`.
  Run: `run_queryN.cmd` (Java scripts work directly; Ghidra 12 needs PyGhidra for .py).
- No Ghidra (Capstone): `python tools\static_re.py <proto::Class>`,
  `--callers 0xADDR`, `--disasm 0xADDR [before]`.
- decomp snapshot: `%USERPROFILE%\Documents\prototype-decomp-master` (no compiled SDK;
  reference only).

---

## 2. Exact-build fingerprint (runtime-verified)

| Item | Value |
| --- | --- |
| `prototypeenginef.dll` SHA-256 | `d331be205bdde99897952ee88261ab7e63c5c65e36a4660e2a367886a3537071` |
| `prototypef.exe` SHA-256 | `ac1542512ab5eddffcbf949919f3dcc4b26e38f07b57cb6a094def2a621b0b82` |
| Engine image base / size | `0x10000000` / `0x01424000` (no ASLR relocation observed) |
| Exe image/runtime base | `0x400000` |
| Arch / compiler | x86-32, MSVC 8 (VS2005), RTTI intact |

Matches the pinned `github.com/pablopenna/prototype-decomp` build, so its Ghidra
address convention applies. Runtime rule: **never hardcode the base** - always
`engineBase + (ghidraAddr - 0x10000000)`. `verifyBuild()` logs MATCHES/SUSPECT.

---

## 3. Project layout (relevant files)

```
shared/protocol.hpp          # ClientFrame / ServerFrame (state + events + semantic inputs)
shared/websocket.hpp         # header-only async RFC6455 client+server
shared/clock.hpp/.cpp        # system-wide ms clock
shared/math.hpp              # vector/angle helpers
shared/log.hpp               # thread-safe logging; file opened _fsopen(_SH_DENYNO)

gta_bridge/src/main.cpp      # ASI entry, F7 handler, tick; SET_THIS_SCRIPT_CAN_BE_PAUSED
gta_bridge/src/bridge_client.*
gta_bridge/src/controller/   # input_capture (GET_CONTROL_NORMAL), world_query, movement,
                             # orientation, combat, camera_controller, effects,
                             # mercer_controller (forward-only + auto-enable + INVALIDATE_IDLE_CAM)

prototype_headless/src/dllmain.cpp
prototype_headless/src/bridge_server.*       # WS server, frame pump, applies inputs
prototype_headless/src/mercer_state.*        # SIMULATED dev model (keep for regression)
prototype_headless/src/hooks.*               # backend selection, telemetry, input mapping
prototype_headless/src/prototype_reader.*    # config (player_capture, feet_offset_y, inject_test)
prototype_headless/src/prototype_recon.*     # RTTI vtable/instance scanner (diagnostic)
prototype_headless/src/prototype_hook.*      # ALL runtime hooks (see section 6)
prototype_headless/src/frame_export.*        # Local\ProtoGtaFrame writer (matte+depth+camera)

gta_compositor/                              # GTA side ReShade add-on (see section 14)
gta_compositor/src/proto_frame.*             # Local\ProtoGtaFrame reader
gta_compositor/src/addon.cpp                 # ReShade add-on -> PROTOCOLOR/PROTODEPTH
gta_compositor/shaders/ProtoPassthrough.fx   # composite effect (flat overlay/impostor)
gta_bridge/src/placement.*                   # GTA player world->screen -> Local\ProtoGtaPlacement

tools/static_re.py           # Capstone RTTI/vtable/xref helper
tools/ghidra_scripts/*.java  # Ghidra queries (through Query30)
tools/injector/              # same-bitness injector
scripts/fetch-deps.ps1, build.ps1, Start-Bridge.ps1
notes/prototype-recon.md, notes/CHECKPOINT.md, MODLOG.md
```

Not a git repo - nothing committed.

---

## 4. SIMULATED vs REAL (explicit backend, no auto-fallback)

- Backend is chosen explicitly by `player_capture` in the ini:
  - `player_capture=1` -> `readMercerState()` ALWAYS tags `source=PROTOTYPE`. If the
    live sample is momentarily unavailable it **holds the last real sample** and marks
    paused; it never switches to SIMULATED.
  - `player_capture=0` -> SIMULATED (dev model in `mercer_state.cpp`).
- SIMULATED is retained for regression tests only. Never present it as real.
- Guardrails: the `source` tag on every `MercerState`, and 1 Hz telemetry
  (`[backend] source=...` in the Prototype log; `[gta] recv source=...` in the GTA log).

---

## 5. Player position / heading / velocity (the working source)

### Identity chain (engine-faithful)
`proto::ChaseCamera` (vtable `0x10DF29A4`) is a single active instance. Slot `[11]`
(`0x10341EE0`) reads a **followed-GameObject handle at `camera+0x20`**, resolves it
through the handle table (`0x1128348C`, engine generation rule), and compares
`camera+0xE4` to `GameObject+0x1C -> Attribute<Matrix>` translation (`attr+0x34`).
Slot `[7]` references `"Character_Root"`. Verified live:

```
ChaseCamera* (unique; found by vtable scan 0x10DF29A4)
  + 0x20 -> handle {index(low16), gen(high16)}
      -> handleTable 0x1128348C + index*8 { GameObject* (+0x00), u16 gen (+0x04) }
         (valid iff gen matches and ptr != 0 - engine invariant)
  + 0xE4 -> Vec3 follow target == the followed GameObject's matrix translation
GameObject + 0x1C -> engine::Attribute<math::Matrix>* (vtable 0x10DE25C4)
  attr + 0x04 = 64-byte math::Matrix, row-major
     translation = m[12],m[13],m[14]  (feet/root level: offset ~0)
     heading     = atan2(m[2], m[0]) in degrees (row0 = forward axis)
```

- The follow target is the player **root** (feet-level), NOT chest/head. So the earlier
  "chest +14" guess was wrong; `feet_offset_y` default 0.
- `prototype_hook.cpp` reads position from `camera+0xE4` and heading from the followed
  GameObject's matrix. `hook::playerPosition/playerHeading/playerVelocity` expose them.
- Camera selection: `scanForChaseCamera` prefers the instance whose follow handle
  resolves (`cameraFollowValid`); only then falls back to the first valid ChaseCamera.
  (Without this, it sometimes picked an inactive instance -> position/heading wrong.)
- Velocity: engine exposes no trustworthy value here; derived from successive
  timestamped position samples with light EMA (`hook::playerVelocity`). `sample_ms`
  carries the timestamp (age available host-side).
- Recreation-safe: re-resolve on every read; never cache the GameObject*.

### Validation done
- Walking changes x/z; jumping changes y (~13-unit swing); turn-in-place changes
  heading with `dpos ~0.30`; all mirrored by `[gta] recv`. Regression: 0 SIMULATED.

---

## 6. Runtime hooks (`prototype_hook.cpp`)

All target the pinned build and resolve `engineBase + (ghidra - 0x10000000)`.

1. **World-matrix detour** at `0x107ED9B0` (`push esi; sub esp,0x40; mov eax,esp`,
   6-byte patch + trampoline). Diagnostic; captures the 64-byte world matrix where
   `*(uint32*)thisPtr` is the engine::render::Drawable*. Used by the Drawable path
   (section 8) - not the player source.
2. **Owner-capture detour** at `0x10896E40` (7-byte patch) - diagnostic; the object
   passed in ECX. Never fired in tested states; kept for reference.
3. **XInputGetState IAT hook** at `0x11332378` (ordinal 2 of `XINPUT1_3.dll`):
   `HookedXInputGetState` calls the original, then, when active, overrides
   `sThumbLX/sThumbLY` and the A button from `hook::setGamepadInput(moveX, moveY, jump)`
   (left-stick axes scaled to `[-32768,32767]`). This is the controller injection
   seam. `applyInputsToEngine()` maps `ClientFrame.inputs` to it when
   `playerCapture && frame.active`, and clears otherwise. Focus-independent at the
   device layer; engine input path does the rest.
4. **EngineWindowFocus hook** at `0x1085E6D0` (`__cdecl(int)`; 5-byte patch
   `push ebx; mov ebx,[esp+8]`): drops `(0)` while injecting and forces `(1)` once.
   **Ineffective** for the focus gate (section 7) - review/remove.

`installWorldMatrixHook()` installs 1-4; called from `hooks::initialize()`.
Note: after the next session removes `inject_test`, the normal per-axis mapping
(forward/back/left/right/jump) is what `setGamepadInput` receives.

---

## 7. BLOCKER: unfocused input gate (not solved)

Facts (all verified this session):
- XInput is polled ~80 calls/s even when Prototype is unfocused (`fg=0`), and
  `padActive=1`; injection reaches the engine.
- But at `fg=0` Mercer is static (`vel ~0`, `changed=no`); at `fg=1` the same injected
  input drives him. So input is discarded when the window is unfocused.
- Forcing the engine focus flag: `EngineWindowFocus(1)` / hooking it to drop `(0)`
  left `0x111CA914=1` (focus ON) yet input was still NOT processed. So **the gate is
  not the engine focus flag**.
- Option 2 (inject below the gate, at the intention/action layer): time-boxed trace of
  `engine::CharacterIntentionBehaviour` (`0x10E87E4C`) and
  `engine::CharacterIntentionInputMap` (`0x10E6E268`) found only behaviour/message
  handlers (e.g. `0x1091C580`, `0x1091C770`), no clean writable intent vector.
  No seam found in the box.

Also known: the XInput device module (`0x10649D90` poll -> `0x10649BA0` mapping via
tables `0x110BD178/184/18C/190`, stride 0x1C) runs unfocused, so the gate is between
the mapped input and the gameplay intent/character.

Next options (unbounded - decide with the human):
1. Find exactly what calls the `InputSystem` per-frame and whether it is skipped when
   unfocused (a focus/OS check below the flag). `engine::controller::InputSystem`
   vtable `0x10E684C0`, singleton `0x11283290`; per-controller records stride `0x2C8`
   (ctor `0x108A15F0`), sub-managers `SlotManager` (`0x108A1CA0`),
   `PhysicalControllerManager` (`0x108A0BB0`).
2. Accept focused-only for now (keep the working seam + auto-enable) and revisit.
3. Alternative architecture not gated by Prototype window focus.

### Static + dynamic passes (2026-10-03 late) - gate is NOT a flippable state
- `engine::controller::InputSystem` (singleton `0x11283290`, get `0x107DF530`,
  ctor `0x107DFAD0`) vtable `0x10E684C0` has 4 virtuals: `[0]` dtor, `[1]`
  `0x107DF960` (calls PhysicalControllerManager at `+0x44`), `[2] 0x107DFF50`, `[3]
  0x107E0400`. `0x107DF960` is NOT per-frame (dynamic probe: 9 calls vs ~12k XInput
  polls), so it is not the input consumer we seek.
- `EngineWindowFocus` sets `0x1131558C` (3/1) and `0x111CA914`, zeroes controllers
  via `0x107DFE70 -> 0x108A0A20(...,0,...)` (transition only), sets
  `0x11317800+0x80` which is `engine::OnlineAdvert` (ad flag, NOT input), and sends an
  event via `0x10877B00`. `0x1131558C` is read only by `EngineWindowFocus`/
  `EngineService`. GameFlow pause (`SimulationDriver+0x88`) is skipped because args.txt
  sets `NoSleepOnLostFocus`. `GetForegroundWindow` is only used in window init;
  `EngineService`'s param-gated `0x10838B40` is the task dispatcher (not input).
- CONCLUSION (bounded pass): no clean "player controller disabled/released" state exists
  on focus loss to flip. Stop this line of attack (per plan); the gate is below/around
  the focus path at a layer not yet located. Pivot to the rendering workstream (#2/#3).

Do NOT use OS SendInput / focus stealing. Do NOT revert to SIMULATED.

---

## 8. Rejected hypotheses / dead ends (do not redo)

1. Blind heap vtable-instance scanning (false positives, address reuse).
2. PoiManager record `+0x20` as a handle: it is inside a WorldStreamerPOI entry (float).
3. SimulationDriver `+0x20` as the controlled handle: always 0 in tested states.
4. `0x10896E40` owner capture: never fired.
5. GameObject -> `Attribute<Drawable>` for the **player**: characters carry NO Drawable
   attribute (probe `drawableAttr=0`); Drawable path kept diagnostic only.
6. `EngineKeyboardService` (`0x1085E560`, `0x108D6AD0`) as gameplay input: the win32
   recorder object `*(0x11318A28)` is disabled (`+0x34=0`) during gameplay; the human
   plays with a controller. Rejected.
7. Forcing the engine focus flag to unblock unfocused input: verified ineffective.

---

## 9. Other recovered engine facts

- Per-frame: `EngineService 0x1085EB20`; focus `EngineWindowFocus 0x1085E6D0`;
  init `EngineInitialize 0x1085EFB0` (calls `0x10848CF0("args.txt")`);
  `HasOption 0x10848E70`.
- Focus/pause: `EngineService` sleeps ~100 ms/frame unfocused unless `NoSleepOnLostFocus`
  or `windowed` (args.txt present). Simulation continues unfocused; **input does not**.
- Input: `EngineKeyboardService 0x1085E560` -> `0x108D6AD0(obj=*(0x11318A28), msg
  (0x100/0x101), vk, flags, shift, ctrl)`. `EngineMouseService 0x1085E590` (msg
  0x200/0x201..). XInput imported by ordinal (`XInputGetState` IAT `0x11332378`), sole
  caller `0x10649D90`.
- Vtables: `proto::CharacterPedBehaviour 0x10E04258`,
  `proto::CharacterMotionBehaviour 0x10D95540`,
  `engine::CharacterIntentionBehaviour 0x10E87E4C`,
  `engine::CharacterIntentionInputMap 0x10E6E268`,
  `proto::TransformationBehaviour 0x10D9808C/9C`,
  `engine::controller::PlayerInfo 0x10E78AF0` (ctor `0x108A19C0`, factory
  `0x108A19F0`), `proto::ChaseCamera 0x10DF29A4`, `proto::GameCamera 0x10DF3F24`,
  `engine::CharacterSolverBehaviour 0x10E86144`, `engine::world::Location 0x10E7FC94`,
  `engine::GameObject 0x10E686C0` (ctor `0x107E1670`),
  `engine::BehaviourController` ctor `0x1083AAA0`,
  `engine::controller::InputSystem 0x10E684C0`.

---

## 10. Current state & next steps (prioritized)

Regression baseline (do not break): real Prototype -> GTA position/heading/velocity,
`source=PROTOTYPE` only, no SIMULATED, F7/auto forward-only, focus-loss handling.

1. ~~Remove `inject_test=forward` and verify the real GTA stick mapping drives Mercer
   while Prototype is focused.~~ **DONE 2026-10-03 ~21:17** (MODLOG: "Step 1 DONE").
   Real stick vectors (`forward (0,-1)`, `left (-1,0)`, `right (1,0)`, `back (0,1)`,
   diagonals) drove real Mercer: pos/vel tracked every direction while `fg=1`; static at
   `fg=0`. GTA keeps capturing+sending the pad while unfocused, so no GTA-side change is
   needed once the gate is solved. Controller seam locked in.
2. **Unfocused input** (blocker, section 7): bounded RE pass DONE, no flippable
   player-control state found. Deferred (not abandoned): to be revisited with a
   different mechanism (e.g. a synthetic/replay input path or calling the engine input
   consumer directly) - do NOT run another broad input search.
3. **NEXT WORKSTREAM - rendering/compositing (#2/#3/#4):** capture REAL Prototype's
   Mercer render (colour + mask and depth) -> transport -> GTA compositor -> place
   Mercer with the already-verified Prototype position/heading. Prototype is D3D9
   (d3d9 import); GTA is DX11/DX12 - composite via a ReShade add-on like the Minecraft x
   GTA passthrough (shared memory frame + GTA depth test + GTA camera/projection).
   Follow the Minecraft example's architecture, not its code.
   D3D9 bring-up (2026-10-03) - DONE: the engine's live `IDirect3DDevice9*` is at
   `0x11276D38` (engine+0x276D38; set by `0x106182C0` from `CreateDevice`).
   `prototype_headless/src/prototype_d3d9.*` reads it, validates via
   GetCreationParameters/GetViewport/GetDeviceCaps, then patches `GetViewport`(48) and
   `Present`(17) IN PLACE on the per-instance vtable. WARNING: swapping the device's
   vtable pointer crashed prototypef (null call) and inline-hooking the COM functions
   also crashed - patch the existing per-instance slot only.    Live result: GetViewport
   thousands/s, Present hundreds/s, one render thread -> Prototype presents while
   unfocused and Present is the frame boundary.
   Capture stage (2026-10-03) - DONE: at Present (toggle `prototype_diag.txt` =
   "capture", read every 500 ms, no restart) it reports and reads the current frame:
   backbuffer/render-target 1920x1200 `X8R8G8B8` (fmt22) NO MSAA; **depth-stencil
   1920x1200 `D24S8` (fmt75) = full depth + 8-bit STENCIL**; viewport 1920x1200. Writes
   `d3d9_frame.bmp`. No crash. => a clean Mercer mask is feasible via stencil OR by
   identifying his draw submission.
   Draw path: Pure3D is pass-based (`pure3d::pddi::basecontext`, `pass::RenderTargetManager`,
   `proto::ProtoRenderManager`; passes `ProtoLitRootPass`/`ProtoMotherPass`/...).
   `prototype_d3d9.cpp` has a runtime draw-state diagnostic (in-place vtable hooks:
   SetVertexShaderConstantF 94, DrawPrimitive/DrawIndexedPrimitive 81/82, Draw*UP 83/84,
   Present 17; toggle `prototype_diag.txt` off/capture/mercer_hidden).
   DEAD END (human-verified): matching Mercer's position against uploaded VS 4x4
   constants and skipping the following draws removes his TEXTURE but not his geometry
   => that match is not the geometry submission. Do not pursue position/shader-constant
   matching. Anchors for the real path: `pure3d::Drawable::vftable` @ 0x10E55238
   (3 virtuals), RTTI 0x110C6E18; `proto::ProtoRenderManager` ObjRenderEvent/Method
   vtables ~0x10DEB1B4..0x10DEB2C4.
   GEOMETRY SUBMISSION FOUND (2026-10-03): `0x1061FB40` @ 0x1061FB40 (__thiscall,
   virtual; xref = vtable slot 0x10E34180) is the per-primitive-stream submitter. It
   binds the material/state (`*primStream`) and calls `IDirect3DDevice9::DrawPrimitive`
   (0x11276D38+0x144) or `DrawIndexedPrimitive` (+0x148). primStream (int*): +0x00
   material/state, +0x2C index-buffer handle (0=>non-indexed), +0x34 prim type,
   +0x44/0x48 counts. So D3D9 Draw* maps 1:1 to 0x1061FB40 calls.
   `0x1061FB40` = `pure3d::dxContext::vftable[1]` (vtable 0x10E3417C; ctor
   0x1061F410; dxContext singleton 0x1127F354). Its callers (return-address capture):
   `0x106F3630` = GENERIC prim-stream submit - `drawPrimStream(builder+0xC, builder+0x10)`,
   called by ~dozens of pure3d element renderers (0x102D8170, 0x10779700, 0x1077A630,
   0x1075BF50, ...) => the Drawable->stream link runs through 0x106F3630; and
   0x1095F9A0/0x1095FB30 = PARTICLE submits (not the character).
   Verified chain: element renderer -> 0x106F3630 -> dxContext::drawPrimStream
   (0x1061FB40) -> IDirect3DDevice9::Draw*. NOT yet attached to the player Drawable;
   per the rule, stopped at this strongest call-chain finding.
   0x106F3630 instrumented (safe 6-byte hook). Gameplay-active callers = 7:
   0x102D1464 (0x102CFF50), 0x105A0700, 0x1076EDFD (0x1076EA30), 0x107ACC90
   (0x107AC550), 0x108FD5A8, 0x108FD68F, 0x10B89733. The `builder` is a SHARED
   object (0x0B698910) for all callers; only builder+0x64 differs and points into static
   .rdata => the per-element/Drawable identity is in the CALLER, not the builder.
   Caller fn identities: 0x102D1464=0x102CFF50(6678, vector/effect math),
   0x105A0700=0x105A0330(1007, YCrCb y_tex/cr_Tex/cb_tex/a_tex -> video/post),
   0x1076EDFD=0x1076EA30(1050), 0x107ACC90=0x107AC550(2055, material/technician
   callers FUN_1075xxx/FUN_107Axxx), 0x108FD5A8/68F=0x108FD2E0(1073; callers
   0x108BCC50/BC8B0),    0x10B89733=0x10B891D0(1484; vtable callers).
   Body pass DONE on all strong candidates: 0x1076EA30 (debug lines), 0x108FD2E0
   (immediate VB), 0x107AC550 (HUD, screen-space scale, primitive 0x2021),
   0x10B891D0 (immediate virtual) - ALL immediate-mode/HUD/debug/particle/video. NONE
   is the character mesh submission. NEW LEAD: 0x106F3630 is the IMMEDIATE-MODE path;
   the character (static/skinned INDEXED mesh) must use a DIFFERENT dxContext virtual
   method / device-Draw path we have not hooked.
   FOUND the mesh path: pure3d::dxContext vtable (base 0x10E3417C) - [1]=0x1061FB40
   (immediate drawPrimStream), [2]=0x10623250, [5]=0x10621060 (xref 0x10E34190).
   0x10621060(this, int* elementArray, uint count) is the BATCH INDEXED-MESH DRAW: loops
   elements, binds stream/indices, calls DrawIndexedPrimitive (+0x148) with element fields
   +0x70/+0x78/+0x7C. This is the character/static-mesh submit.
   Live-captured: 0x10621060 hook works. self(dxContext)=0x0B151580, elementArray=
   0x0B98F0BC (stable), counts 442/63/38. Element fields: +0x00 type id (1/2), +0x04
   buffer/stream ptr, +0x24 index sub-object, +0x70 prim type, +0x78 index count,
   +0x7C draw count. Globals: 0x11276D80 (state bits), 0x11276D7C/78 (resolved
   streams), 0x11276DEC (bound-stream cache), 0x11276DCC (current buffer).
   PLAYER ELEMENT IDENTITY FOUND (2026-10-04): each `0x10621060` element stores the
   object's own WORLD POSITION as a float triple at byte `+0x5C`. `noteMesh21060` scans
   elements and learns `g_playerElementOffset=0x5C` by matching that triple against the
   tracked player position (`hook::playerPosition`); live-verified 3 player elements
   (`+0x5C=(9.15,33.81,-0.71)` vs player `(9.15,33.84,-0.71)`). In `mercer_hidden` mode
   `Hooked10621060` rebuilds the batch excluding elements whose `+0x5C` triple is within
   1.0 of the live player position and submits the filtered batch (fixed stack buffers;
   no vector/TLS). Live: `mode=2`, `elSkipped=2724`/`elBatches=681`. Direct-pointer and
   Drawable-vtable matching were dead ends (window empty; Drawable-vt false-positives).
   Ground truth still exposed via `hook::playerGameObject()` / `hook::playerHandle()`.
   MATTE + TRANSPORT + R32F DEPTH DONE (2026-10-04): `mercer_matte` draws ONLY the
   player's elements into a dedicated 1920x1200 A8R8G8B8 mask RT (`g_maskRT`, coverage
   in A) plus its own INTZ depth texture (`g_maskDepthTex`/`g_maskDS`), while the main
   RT gets everything else. `Hooked10621060` gates on `D3DRS_COLORWRITEENABLE != 0` so
   depth-only/shadow passes do NOT feed the mask. At Present (1 Hz) it readbacks the
   matte, resolves the INTZ depth into `g_depthRT` = `D3DFMT_R32F` (support checked with
   `IDirect3D9::CheckDeviceFormat`; fullscreen fixed-function quad; full float, no
   quantisation), logs the float distribution, and publishes colour RGBA8 + float32
   depth to shared memory `Local\ProtoGtaFrame` (see `prototype_headless/src/frame_export.*`).
   Live: `depthRtFmt=0x72`, `depthCovered == mattePx`, matte/depth bboxes identical,
   `depthOnlySkipped` rising, depth range ~0.018-0.026 (was a flat 8-bit band), no crash.
   New mode `prototype_diag.txt = depth_diag` captures without hiding Mercer. Runtime
   mode left at `off`. Details: MODLOG "R32F depth upgrade".
   Next: the GTA ReShade add-on + .fx compositor (reads `Local\ProtoGtaFrame`); NOT
   started until this R32F export is verified (it now is).
4. Later: keyboard/mouse via the semantic bridge; velocity-based GTA-side
   interpolation; map Prototype actions/events into GTA presentation/effects.
5. Keep SIMULATED for regression.

---

## 11. Runtime validation protocol

1. Prototype gameplay + GTA Story Mode; Mercer mode auto-enables (~3 s) or F7.
2. Stationary -> capture; walk; stop; turn in place; jump/fall; repeat.
3. Confirm: position/heading/velocity track, GTA mirrors them, `source=PROTOTYPE`
   only, no SIMULATED.
4. Recreation: new game / load save / respawn - re-resolve chain, no stale pointer.
5. Input: press/hold/release forward/back/left/right/jump; observe real Prototype
   state and that it returns through the bridge.

---

## 12. Warnings / invariants

- **Single-player only. Never GTA Online.** BattlEye off for story mode
  (`commandline.txt: -nobattleye`); never automate the landing page.
- Do not present SIMULATED as real; `source` + 1 Hz telemetry are the guardrails.
- Do not bypass engine invariants lightly (the gen-rule handle check is enforced).
- Do not use OS SendInput / focus stealing as the final mechanism.
- The hooks in section 6 are temporary/diagnostic; gate or remove before shipping.
- Offsets valid ONLY for the pinned engine sha256 `d331be20...7071`.

---

## 13. Ephemeral artifacts (may be lost; re-create)

- Ghidra + JDK + `ProtoTest` + scripts under `...\Temp\opencode\ghidra-tools\`.
- `prototype-decomp` snapshot: `%USERPROFILE%\Documents\prototype-decomp-master`.
- `rtti.txt`, `static_re.py`, and test harnesses under `...\Temp\opencode\`.

---

## 14. GTA compositor + guest camera (2026-10-04)

GTA-side ReShade compositor built and working (see MODLOG "GTA ReShade compositor" ..
"GUEST CAMERA VALIDATED"):
- Project `gta_compositor/` -> `dist/ProtoCompositor.asi` (x64 ReShade add-on,
  header-only API): reads Prototype's `Local\ProtoGtaFrame`, uploads PROTOCOLOR
  (RGBA8) + PROTODEPTH (R32F), and `ProtoPassthrough.fx` composites over GTA.
  Installed as `ReShade64.asi` + `ProtoCompositor.asi` via the ScriptHookV ASI loader
  (NOT a dxgi proxy). Runtime diag: `proto_compositor.txt` = off/color/matte/bbox/depth.
- Impostor scaffolding (temporary): `gta_bridge/src/placement.cpp` projects
  `PLAYER_PED_ID` through the GTA camera to `Local\ProtoGtaPlacement`; the add-on
  places the matte there. GTA custom world->screen == GTA native `_WORLD3D_TO_SCREEN2D`
  within 0.4 px (validated), so the GTA projection is correct; residual error is
  guest-vs-host + aspect (GTA 2560x1440 16:9 vs matte 1920x1200 16:10).
- GUEST CAMERA RECOVERED (Ghidra pass): render camera = `pure3d::Camera`
  (vtable 0x10E54E94, factory 0x106DD480). Live instance captured by inline-hooking
  `0x106DCE40` (ECX = render-view object; engine RVA 0x06DCE40; 5-byte patch).
  Fields: +0x14 hfov(rad), +0x18 vfov(rad), +0x1C aspect(1.6), +0x20 near(0.3),
  +0x24 far(7500), +0x28 tan(hfov/2), +0x2C tan(vfov/2); +0x90 = camera WORLD
  transform (orthonormal basis rows + translation = camera position; validated:
  camera (139.70,202.59,7.21) vs player (138.35,202.42,4.78)).
- GUEST CAMERA IN THE TRANSPORT (steps 1+2 DONE, externally verified): slot descriptor
  extended 128 -> **256 bytes**. New fields: `+88 aspect`, `+128 float view[16]`,
  `+192 float proj[16]` (row-major); camera x/y/z at `+48/56/64`, near/far/fov at
  `+32/36/40`. `prototype_hook` exposes `cameraWorldMatrix()` /
  `cameraProjectionParams()` / `renderViewObject()`; `prototype_d3d9::publishMatte`
  derives view (inverse rigid) + proj (D3D perspective). Verified by reading
  `Local\ProtoGtaFrame` (`%TEMP%\opencode\proto_cam.py`): campos (39.76,193.95,20.31),
  hfov 74.1 deg, aspect 1.6, near 0.3, far 7500; campos*view = ~(0,0,0);
  proj[0]=1/tan(hfov/2)=1.324, proj[5]=2.119, proj[14]=-near.
  NOTE: the descriptor format change means Prototype AND ProtoCompositor.asi must be
  rebuilt/redeployed together (both now use 256-byte slot descriptors, kSlotDescBytes).

### 14.1 Step 3 - guest-depth reprojection (intermediate) - DONE (2026-10-04)
Per the agreed plan, an intermediate geometric stage (NOT the final compositor):
backward ray march from the GTA camera into the guest surface using the recovered
guest view/proj + `T_align` + matte depth, with NO host depth test yet. See **14.4**
for the math, conventions and evidence. Next: the final Universal-Modder-style
compositor - `GTA pixel/ray -> aligned proto world -> guest camera -> sample matte +
depth -> compare vs GTA depth -> composite` (host occlusion), then sync/latency.

### 14.2 Build / deploy / run (GTA side)
- Build GTA-side (x64): `powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Component GTA`
  builds `gta_bridge.asi` + `ProtoCompositor.asi` (+ injector64). To build only the
  compositor use cmake `--target proto_compositor` in `build\gta_x64`.
- GTA V needs ReShade: `ReShade64.asi` (6.8.0 add-on build, extracted from
  ReShade_Setup_6.8.0_Addon.exe; temp copy in `%TEMP%\opencode\reshade_rt\`), loaded
  by the ScriptHookV ASI loader (`dinput8.dll`) - NOT a dxgi proxy. Deploy
  `gta_bridge.asi`, `ProtoCompositor.asi`, `reshade-shaders\Shaders\ProtoPassthrough.fx`
  (+ `ReShade.fxh`/`ReShadeUI.fxh`), `ReShade.ini`, `ReShadePreset.ini` into the GTA V
  folder. `proto_compositor.txt` = off/color/matte/bbox/depth/guest_reproject/
  guest_reproject_debug (runtime toggle).
- ReShade headers at `third_party/reshade/` (v6.8.0); fxh at `third_party/`.
- The Prototype side must publish frames: `prototype_diag.txt = mercer_matte` +
  gameplay. `Local\ProtoGtaFrame` (matte+depth+camera), `Local\ProtoGtaPlacement`
  (GTA bridge: projected GTA player point).
- Readers (temp): `%TEMP%\opencode\proto_cam.py` (camera+matte), `placement.py`,
  `protoframe.py`.

### 14.3 TEMP diagnostics to strip before shipping
- prototype_headless: `[camdump]`, `[camdump2]`, `[rv]`, `[p3d]`, `[view]`,
  `[proj]`, `[rigid]`, `[vsstate]` (all one-shot/periodic logs added during the
  camera RE). The 0x106DCE40 detour itself is production (camera capture); the
  dump functions are diagnostic.
- Do NOT leave `mercer_matte` enabled at the menu (VCRUNTIME crash) - the g_maskDirty
  gate prevents matte work without a player, but the workflow is off-at-menu.

### 14.4 Guest-depth reprojection (step 3, intermediate) - DONE (2026-10-04)
Intermediate geometric validation, NOT the final compositor. Files:
`gta_bridge/src/placement.{hpp,cpp}`, `gta_compositor/src/addon.cpp`,
`gta_compositor/shaders/ProtoPassthrough.fx`; `gta_bridge/src/main.cpp` now carries the
streamed Prototype heading.

World alignment `T_align` (row-vector `P_gta = (P_proto . R) * scale + t`), from the
player correspondence (Prototype player root/heading <-> GTA PLAYER_PED_ID/heading),
NOT hardcoded: the ROTATION is solved once and HELD; the translation tracks the player
every tick. (Re-solving the yaw each tick from `GET_ENTITY_HEADING` spun the scene -
that native swings ~100 deg while a ped barely moves; hold-R fixes it.)
- proto forward from heading = atan2(m[2],m[0]): `(cos h, 0, sin h)`, up = +Y;
  GTA forward from GET_ENTITY_HEADING: `(-sin h, cos h, 0)`, up = +Z.
- up-axis map `Q(x,y,z) = (x, -z, y)`; yaw `delta` solved about +Z from the two
  forwards; `R = Q then Rz(delta)`; `t = gta_pos - R(proto_pos)`; scale 1.
- Live: `det(R)=1.000`, `T_align(proto player) == GTA ped` exactly. `[align]` log in
  gta_bridge.log prints the correspondence + det.

Reprojection (addon): `W = inv(V_host) * inv(T_align) * V_guest` (row-vector), uploaded
as `WarpC0/C1/C2` + `WarpT`; `pm = dot cols + WarpT` maps a GTA camera-space point to
the guest camera. Effect modes: `guest_reproject` (ProtoDebug 4, clean composite) and
`guest_reproject_debug` (5: white coverage + cyan anchor cross + green impostor box).
For each GTA pixel: ray `((2u-1)*tanH_host, (1-2v)*tanV_host, 1)`, march `zNear..zFar`
(~ProtoDepth +/-12 m), map via W, project to guest UV with `1/proj[0]`, `1/proj[5]`,
guest distance `z = n*f/(f - d*(f-n))`; first crossing samples PROTOCOLOR. No host
depth test yet.

Verified live: ReShade compiled the .fx (benign `pow` warning only); ReShade.log
`reproject guestCamGta=... gtaCam=... anchorNew==gtaPlayer ... guestTan=(0.755,0.472)
hostTan=(0.829,0.466)`. Screenshots: the reprojected silhouette lands on Michael and
moves with the GTA camera/world (geometric placement, not a billboard). Residual: a
small lateral offset observed; NOT yet numerically measured, and NOT tuned with
constants. New placement `Block` is v2, 256 bytes, offsets: cam_right 128, cam_up 140,
cam_fwd 152, tan_half_v 164, tan_half_h 168, align_scale 172, align_r[9] 176,
align_t[3] 212, proto_pos 224, proto_heading 236, gta_pos 240, gta_heading 252.
Requires rebuilding `gta_bridge.asi` + `ProtoCompositor.asi` together and a GTA restart
(ReShade does not hot-reload the .fx here). Transport/exporter/GTA projection/impostor
fallback/orchestrator unchanged.

### 14.5 CRITICAL: GTA->Prototype sync is ABSENT (2026-10-04) - fix this before reprojection
Same-frame diagnostic (`%TEMP%\opencode\sync_diag.py`; reads `Local\ProtoGtaPlacement` +
`Local\ProtoGtaFrame` at 5 Hz) while the human walked Michael in GTA (GTA focused,
Prototype unfocused, `mercer_matte`), 25 s:
- GTA Michael moved (range x=22.35, y=20.48, z=6.97 m).
- Prototype Mercer world position: range 0,0,0 -> **STATIC; does NOT follow GTA**.
- Prototype render camera: static (it tracks Mercer at ~3 m, but Mercer did not move).
- Frame id advanced +432 (~17/s) and the matte bbox changed frame to frame -> the
  export/camera/compositor pipeline IS live and consuming successive frames.
DECISION (per plan): the capture/compositor half works, but **world/state
synchronization (GTA->Prototype) is missing** - the unsolved unfocused-input gate
(section 7). Fix synchronization first; do NOT tune the impostor/reprojection with 2D
constants. The step-3 reprojection (14.4) stays as the geometric stage (its flicker
root cause was fixed: the warp is now rebuilt every GTA frame from the cached guest
camera, not only on new guest frames). Keep the Michael-screen-position impostor as a
fallback diagnostic ONLY; the reprojection anchors on guest depth + T_align, not
Michael's screen position.

### 14.6 Sync fix attempt (approach A: dynamic localization) - no convergence (2026-10-04)
Human chose dynamic localization of the unfocused-input gate.
- Injected-DLL diagnostics (`prototype_hook.cpp`): capture call chain + thread + focus at
  `XInputGetState`. Confirmed the engine polls the pad unfocused (~80/s) from
  `0x10649D90` (the device binding/VIBRATION manager; writes motor values and calls
  `XInputSetState`) on one thread. So the gate is AFTER the device read.
- External `ReadProcessMemory` probe (`%TEMP%\opencode\probe_is2.py`; engine base
  confirmed 0x10000000 via EnumProcessModules, no ASLR): scanning InputSystem
  `+0x00..0x1000` while the stick moved showed only `+0x10C`/`+0x114` changing (not an
  axis). `0x1131558C` read 0 at runtime, not 1/3 - so it is not a usable focus tag as
  documented.
- CIRCUIT BREAKER: stop A. The `[hook] xinput ... stack(RVA)=...` diagnostic in
  `prototype_headless` is TEMPORARY - strip before shipping.
- Remaining options: (B) RE `prototypef.exe`'s per-frame driver / message loop (untried);
  (C) pragmatic - keep Prototype focused (injection works) and make GTA visible/topmost
  so the same controller drives both (not the target architecture); (D) drive Mercer via
  a higher-level engine movement API. Sync is still ABSENT.

Current state: GTA V story mode running; prototypef injected; bridge connected;
Prototype `prototype_diag.txt = off`; `proto_compositor.txt = guest_reproject`.

### 14.7 Pragmatic workaround (option C) - focused Prototype + topmost GTA (2026-10-04)
Human approved C. Keep Prototype FOCUSED (its injected-input path works then) and float
GTA's window on top so it is still visible; the same physical controller drives GTA
(directly) and Prototype (via the bridge). Temporary scaffold.
- Helper: `scripts\Set-GtaTopmost.ps1` (external) finds the real `grcWindow` via
  EnumWindows+GetClassNameA (NO GetWindowText) and SetWindowPos(HWND_TOPMOST,
  SWP_NOACTIVATE); `-Off` restores. Run order: Start-Bridge (both up) -> helper (GTA on
  top) -> Alt+Tab to Prototype -> play with the controller.
- CRASH LESSON: doing this INSIDE the GTA ASI with EnumWindows+GetWindowTextA hung GTA's
  main thread (GetWindowText sends WM_GETTEXT cross-process and blocked); Windows logged
  an Application Hang and closed GTA. REVERTED from the ASI; the helper is external and
  cannot hang the game.
- Set up now: `prototype_diag.txt = mercer_matte`, `proto_compositor.txt =
  guest_reproject`; matte exporting (`mode=3`, `exportFrames` rising).
- This is NOT the target architecture. The true unfocused-input fix remains open
  (sections 7, 14.6). TEMP diagnostics still to strip: prototype `[view]`/`[hook] xinput
  ... stack(RVA)` and the camera/RE logs listed in 14.3.

### 14.8 Reprojection residual under motion (2026-10-04)
Under C the human confirmed both players move, but the reprojected Mercer is not placed
correctly. Findings:
- The MATTE is clean (`Local\ProtoGtaFrame` alpha via `matte_ascii.py`): bbox
  (890,435)-(1110,885), ~220x450 in 1920x1200 -> the SMEAR is in the reprojection.
- `guest_reproject_debug`: the reprojected coverage is a large diagonal smear.
- The heading-based T_align yaw is unusable (`inst_delta` 15..172 deg in lockstep; protoH
  and gtaH do not correlate). The rotation is HELD from the first sample -> arbitrary.
- Static Mercer reprojected cleanly before C; the smear is motion-only -> a view/matte
  desync (the guest `view` read at Present may not be the camera that rendered the matte)
  and/or the wrong held yaw folding space.
NEXT (dedicated): robust yaw from the MOTION trajectory (2D Procrustes on the proto-vs-
GTA position history); verify the guest view is the same object/frame as the matte
(capture the render-view at the mask draw, not at Present); re-test still vs moving.
`proto_compositor.txt = guest_reproject`; `prototype_diag.txt = mercer_matte`.

### 14.9 Reprojection yaw = camera VIEW directions; camera-drive attempted+reverted (2026-10-04)
- Yaw source decided by live measurement: heading (noisy), player->camera positions
  (swing -43..94), motion-trajectory Procrustes (inconsistent -22.9 vs +77.2; the two
  independent sims don't trace a mappable path) all fail; the two cameras' VIEW
  directions are STABLE (~88 deg) and give a clean compact silhouette. `addon.cpp` now
  computes `delta = atan2(Q(guestFwd) x gtaFwd)` using `f.view[2]/[10]` and
  `pl.cam_fwd`. Result: a person-shaped matte at Michael's scale/place; the human saw
  "much more lined up ... close but still distorted".
- The residual is single-layer-reprojection disocclusion (two different camera
  positions). The real fix is driving the guest camera to GTA's: bridge
  `placement::cameraToProto(out) = gtaCamWorld * inv(T_align)`, carried in
  `ClientFrame.camera_xform`, written to `pure3d::Camera +0x90`; with the same A on both
  sides the warp becomes identity.
- ATTEMPTED + REVERTED: the write was implemented by turning the `0x106DCE40` hook from
  a naked tail-`jmp` into a `__fastcall` call-through, which BROKE THE STACK (`__thiscall`
  `ret 4` pops the hook's arg while the caller also cleans it) -> Prototype black-screened
  entering gameplay. Reverted to the safe naked tail-jump; override disabled
  (`setCameraOverride` and the `ClientFrame.camera_xform` plumbing remain). To re-enable:
  a naked wrapper that saves/restores ESP around the original call, then writes +0x90.
- Current stable state: C workaround (focused Prototype + `Set-GtaTopmost.ps1`), forward-
  based reprojection, matte exporting (`mode=3`).

### 15. NEXT SESSION - START HERE (2026-10-04, end of session)

**Where we are.** GTA V + real Prototype bridge with a working GTA-side ReShade compositor.
Everything below was built and DEPLOYED at ~10:55 this session; games are STOPPED and no
topmost is applied. The one new thing is the guest-camera override, which is BUILT BUT NOT
YET RUNTIME-TESTED (the previous attempt black-screened; the cause was found and a proper
naked wrapper written).

**What works (verified, keep as the baseline):**
1. Transport + real Prototype->GTA state (position/heading/velocity, source=PROTOTYPE),
   bridge/WS, orchestrator, matte+depth export (`mode=3`, `Local\ProtoGtaFrame`), guest
   camera in the 256-byte slot descriptor (view/proj).
2. GTA compositor: `ProtoCompositor.asi` + `ProtoPassthrough.fx`; modes off/color/matte/
   bbox/depth/guest_reproject/guest_reproject_debug.
3. Customer workaround C for the unfocused-input blocker: `scripts\Set-GtaTopmost.ps1`
   (external; float GTA on top). Run order: Start-Bridge -> helper -> Alt+Tab to Prototype
   -> play with the controller (Prototype focused consumes the bridge-injected pad).
   - IMPORTANT: while GTA is topmost you cannot interact with Prototype; run the helper
     with `-Off` to load Prototype's save, then `-On` again.
4. Reprojection yaw = cameras' VIEW directions (stable, clean silhouette); the residual is
   single-layer disocclusion.

**The new (untested) work - guest-camera override, to make the warp IDENTITY:**
- bridge `placement::cameraToProto(out) = gtaCamWorld * inv(T_align)`; sent in
  `ClientFrame.camera_xform`; guest writes it to `pure3d::Camera +0x90` at the exact
  `0x106DCE40` camera-push (naked wrapper `HookedViewPush`, seqlock-coherent snapshot).
- addon uses the bridge's `align_r/align_t` verbatim so `W = inv(V_h)*inv(A)*V_g` is
  identity.
- TEST: `Start-Bridge.ps1` -> load Prototype into gameplay (focus Prototype; GTA topmost
  OFF) -> set `prototype_diag.txt = mercer_matte` -> focus Prototype + `Set-GtaTopmost.ps1`
  -> move; check (a) Prototype is not black, (b) the reprojected matte is clean and on
  Michael.
- IF PROTOTYPE BLACK-SCREENS: the naked wrapper's stack/ABI is wrong. Revert to the old
  naked tail-`jmp` `HookedViewPush` and disable `setCameraOverride`; restore the addon's
  forward-based yaw (all recorded in MODLOG this session). Then the baseline (C + forward
  reprojection, "close but distorted") is back.

**Open blockers / next steps (priority order):**
1. Test/repair the guest-camera override (above). This should remove the reprojection
   distortion.
2. True unfocused input (section 7 / 14.6): still unsolved; C is a workaround. Needs the
   deep engine trace (debugger watchpoint on the character intent/velocity write). A + B
   approaches exhausted.
3. Aspect 16:10->16:9 and FOV differ between guest/host; the shader already maps via
   HostTan/GuestTan, but once the override is stable revisit whether the guest should
   render at GTA's aspect/FOV.
4. Occlusion: add the GTA-depth test in the compositor (reference `MCPassthrough.fx`).
5. STRIP TEMP DIAGNOSTICS before shipping: prototype_headless `[camdump]`, `[camdump2]`,
   `[rv]`, `[p3d]`, `[view]`, `[proj]`, `[rigid]`, `[vsstate]`, `[hook] xinput ... stack
   (RVA)`; and don't leave `mercer_matte` enabled at the menu (VCRUNTIME crash; enable in
   gameplay only).

**Build/run:** `scripts\build.ps1 -Component Both` (x64 GTA ASIs + x86 Prototype DLL into
`dist\`); `scripts\Start-Bridge.ps1` (launches GTA via Steam first, then Prototype,
injects). Close both games to rebuild (they hold the files). Ghidra projects live at
`%TEMP%\opencode\ghidra-tools\projects` (`ProtoTest` = engine DLL, `ProtoExe` = exe).

**Key decomp facts added this session:** `0x106DCE40` = camera push (ECX = render-view
object, +0x90 = world xform, +0x14/0x18/0x1C = hfov/vfov/aspect); `prototypef.exe` only
resolves 6 engine exports via GetProcAddress (EngineInitialize/Service/Terminate/
WindowFocus/MouseService/KeyboardService) and does not read input; `0x10649D90` is the
XInput device/VIBRATION manager; `EngineService` focus branches are skipped with
NoSleepOnLostFocus; both A (dynamic) and B (exe) exhausted for the gate.

---

## 16. SESSION 2 UPDATE (2026-10-04) - override verified, smear fixed, lag cut ~3x

**Status: the guest-camera override from section 15 is now runtime-VERIFIED. Prototype does
NOT black-screen, and the motion smear is fixed.** Full detail in MODLOG ("IDENTITY-WARP FIX"
and "Lag fix: downscaled mask + per-frame transport").

**1. Guest-camera override works.** Wrote `view+0x90` at the `0x106DCE40` push via the naked
wrapper. Live proof: bridge `[align]` shows `guestCamGta == gtaCam` exactly.

**2. Motion smear root-caused + fixed.** An external shared-memory probe
(`%TEMP%\opencode\warp_diag.py`) rebuilt `W = inv(V_h)*inv(A)*V_g`:
- still: `|W-I| = 0.0000` -> identity, clean;
- walking: `|W-I|rot` ~0.49, `|Wt|` ~2.9 m -> smear.
Cause: the guest feed was ~15.5 fps, so `V_g` carried the GTA camera from ~65 ms ago while the
addon rebuilt `W` from the LIVE GTA camera -> `W = inv(V_host_now)*V_host_then`.
FIX: when the override is active, the addon uses an **identity warp** (the guest already
rendered from the mapped GTA camera -> FOV-correct straight overlay). Wired via transport
flag bit 8 (`kFlagCameraOverride`), no descriptor size change:
- `prototype_hook.{hpp,cpp}`: `cameraOverrideActive()`;
- `frame_export.{hpp,cpp}`: `publish(... bool camera_override)` -> flag bit 8 at `+44`;
- `prototype_d3d9.cpp publishMatte`: passes `hook::cameraOverrideActive()`;
- `gta_compositor/src/addon.cpp computeReprojection`: `if (f.flags & 8)` -> `WarpC*=identity`,
  `WarpT=0`.
Human: "clean but laggy" -> smear gone.

**3. Lag cut ~3x** (`prototype_d3d9.cpp`):
- Mask targets **half res**: `kMatteDownscale = 2` (960x600 on a 1920x1200 backbuffer);
  `Hooked10621060` saves/sets/restores the viewport around the mask draw. Guest frame rate
  went **~18 -> ~72-82 fps**.
- **Transport every frame** (dropped the 33 ms throttle): transport **~16.8 -> ~45 fps**
  (mask-draw-bound), Present ~51 fps. Human: "a lot better".

**Crash note (not our change):** the first relaunch died at the MAIN MENU in
`VCRUNTIME140.dll` (fault offset 0x161ee) because `prototype_diag.txt = mercer_matte` was left
on at the menu and auto-load could not focus Prototype. WORKFLOW: set
`prototype_diag.txt = off` before injection, load into gameplay, THEN `mercer_matte`.

**Deploy reminder:** the guest DLL only changes need `scripts\build.ps1 -Component Prototype`
(close Prototype, re-inject via `Start-Bridge.ps1 -SkipGtaLaunch` while GTA stays up). The
compositor change needs `ProtoCompositor.asi` copied into the GTA folder (no build step deploys
it) and a GTA restart; ReShade does not hot-reload the .asi.

**Current runtime state at handoff:** GTA V story mode + Prototype in gameplay (2nd save), GTA
topmost ON, bridge live, `prototype_diag.txt = mercer_matte`, `proto_compositor.txt =
guest_reproject`. `dist\prototype_headless.dll` 11:21, `ProtoCompositor.asi` 11:07.

**Next steps (priority):**
1. Optional: `kMatteDownscale` 3 (640x400) or 4 to cut readback further (check depth
   precision before the occlusion step).
2. Host-depth occlusion in the compositor (the true final pass; reference `MCPassthrough.fx`).
3. True unfocused input (section 7 / 14.6) - still the deep blocker; C is a workaround.
4. Strip temp diagnostics (section 14.3) before shipping.

### 16.1 Host-depth occlusion attempted then REVERTED; override/world finding

- ReShade depth works for GTA (`hostdepth` debug showed a correct grayscale depth map via the
  raw `DepthBuffer` inverse-projected with GTA near/far).
- Occlusion was implemented (`.fx` `ProtoOcclude`/`HostDepthParams`/`HostDepthBias`; add-on
  config; a `gta_hide_player.txt` bridge toggle to hide Michael) then **reverted** to stabilize.
  See MODLOG "HOST-DEPTH OCCLUSION attempt + revert".
- Two hazards found: (a) the `0x10621060` element-offset learner mis-learns when the live
  player position reads `(0,0,0)`, redirecting the WHOLE scene into the mask RT (world+Mercer
  vanish) - needs a guard; (b) crashes: an engine fault `prototypeenginef.dll` RVA `0x717a04`
  in gameplay, and an intermittent `VCRUNTIME140.dll` `0x161ee` at the menu on injection
  (reproduced with the matte OFF, so not the matte-at-menu cause).
- ISOLATED: the **guest-camera override breaks Prototype's own view** (drives the render camera
  to GTA's viewpoint; world streaming/culling drops buildings/street; Mercer gets holes). The
  compositor only uses the Mercer MATTE, so the GTA passthrough still looks right, but this is
  the likely engine-crash trigger.
- New safety: `prototype_camoverride.txt` (`0`/`off`) disables the override at runtime (guest
  world normal, reprojection smears). Default = override ON. `applyCameraOverride` also rejects
  non-finite/degenerate transforms.

**Current stable runtime (verified):** both games up, bridge live, `prototype_diag.txt =
mercer_matte`, `proto_compositor.txt = guest_reproject`, GTA topmost ON, override ON ->
clean-but-laggy passthrough ("a lot better"). World normal with the override OFF.

**New next priorities:** (1) stop the override breaking guest streaming (or scope it to the
mask/character pass only); (2) guard the offset learner on invalid positions; (3) get crash
dumps and fix both faults; (4) then retry occlusion with the host ped hidden.

---

## 17. GAMEPLAY BOOTSTRAP recon (2026-10-04, session 3) - menu -> Load Game path

Goal: launch Prototype and land directly in gameplay without manual menu navigation (the
Universal Modder `passthrough` equivalent). Static RE done; no unknown functions called yet.
Full detail: MODLOG "GAMEPLAY BOOTSTRAP recon" + `notes/prototype-recon.md`.

Recovered addresses (image base `0x10000000`):
- `proto::FrontEndState` vtable `0x10E18BE0` (ctor `0x104DDA20`, enter `0x104DD060`, exit
  `0x104DD3C0`); `proto::InGameState` vtable `0x10E1A7E8` (ctor `0x104E51E0`, enter
  `0x104E5250`, exit `0x104E5E30`).
- `engine::GameState` vtable `0x10E6F1D4`; `engine::GameStateRequest` vtable `0x10E6F234`.
- `proto::SaveGameManager` vtable `0x10E099BC`, ctor `0x10487C30` (singleton `0x1126B474`),
  getter `0x1047F920`.
- GameFlow: init `0x10837D00` (from EngineInitialize @ `0x1085F158`); request state
  **`0x10838B40(id,a,b)`** -> `0x108389D0`; commit `0x10838340` (sets `0x111C6494`);
  status `0x108373B0(id)`; flags `0x10836AE0`; tick `0x10837560`.
- SaveGameManager requests state 2; `0x104E2540` requests state 2 with the `Level`/`Replay`
  options else state 3. Exact id->state map needs runtime logging (factories dispatched via
  unreferenced thunks).
- Script names: `sgm_LoadGame`, `sgm_NewGameFromExistingSlot`, `sgm_QuerySaveData`,
  `sgm_RestartGame`, `sgm_LoadCheckpoint`, `gameflow_*`, `fe_StartGame`.

Candidate entry point: `0x10838B40(inGameStateId, payloadA, payloadB)` after engine/frontend
init + a save-slot load via the SaveGameManager.

NEXT: `prototype_bootstrap.txt` (0/1)-gated **logging-only** detours on `0x10838B40` /
`0x10838340` / state enters + SaveGameManager, capture a manual `Load Game -> Game 2`, then
implement the guarded direct call and validate vs a manual load. Dedicated passthrough save
(re: never modify user saves) to be decided once the save-slot read is understood. Do NOT
simulate clicks.

### 17.1 Capture DONE - InGameState id = 2 (2026-10-04, session 3)

Logging detours added to `prototype_hook.cpp`: `0x10838B40` (state request, patchLen 5) and
`0x10838340` (state commit, patchLen **7**). Captured manual `Load Game -> Game 2`:
`stateRequest id=4` (menu) -> `id=5` (intermediate) -> **`id=2` (gameplay)** from caller
`+0x47FEBC` in `0x1047FE94` (SaveGameManager helper: `0x10838B80(2)` + `0x10838B40(2,0,0)`).
After `stateCommit id=2` the player read goes valid (`pos=(9.1,34.2,-0.8)`, Mercer spawned).
Confirmed: **InGameState = state 2**, FrontEnd = 4, 5 = intermediate.
- Fix recorded: a 6-byte patch on the commit prologue (which is 7 bytes) caused a wild-jump
  crash (`0x24a80001`); use 7.
- The save-load itself (`sgm_LoadGame`) is dispatched indirectly (thunk `0x10040089`); whether
  the bootstrap must call it (vs. just requesting state 2) is the next thing to test.
NEXT: implement the `prototype_bootstrap.txt`-gated guarded `0x10838B40(2,0,0)` after frontend
init and compare the resulting state to a manual load.

### 17.2 sgm_LoadGame confirmed; bootstrap wired; VCRUNTIME crash blocker

- `sgm_LoadGame` resolves to `0x1047FD20` (registration `0x10487380`, str `0x10E099A8` ->
  thunk `0x1001C792` -> `0x1047FD20`). Hooked (`HookedLoadGame`, patchLen 7) and confirmed live:
  on a manual `Load Game -> Game 2`, `[boot] sgm_LoadGame this=0xF159670 caller=+0x4831FA`
  (`this` = SaveGameManager singleton, caller `0x104831FA` = frontend action); engine then
  reached state 2.
- Bootstrap wired: `prototype_bootstrap.txt` (0/1, default 0). When 1, the per-frame resolver
  hook (`HookedResolveOwner`, main thread) calls `sgm_LoadGame(singleton)` then
  `0x10838B40(2,0,0)` once, ~6 s after the FrontEnd state first commits. Not yet validated
  end-to-end.
- BLOCKER: the recurring `VCRUNTIME140.dll` fault at offset `0x161ee` now also fires right after
  the load reaches state 2 (it has hit at the menu, during boot and during the load), killing
  Prototype before gameplay. Our injected DLL links VCRUNTIME140; the engine uses MSVCR80, so
  this is most likely a bug in the DLL's own runtime usage (or a badge/thread race), not the
  2009 engine's.

**Current files at handoff:** `prototype_bootstrap.txt = 0`, `prototype_camoverride.txt = 0`,
`prototype_diag.txt = off`. `dist\prototype_headless.dll` has the recon+bootstrap hooks
(state request/commit, `sgm_LoadGame`, resolver bootstrap). GTA V still running (PID 16528);
Prototype crashed.

## 18. NEXT SESSION - CRASH DUMP DEBUG (VCRUNTIME140 0x161ee)

Focus entirely on the recurring `prototypef.exe` crash in `VCRUNTIME140.dll` (`c0000005`,
fault offset `0x161ee`). It reproduces at the menu, during boot and during the load, and now
blocks the gameplay-bootstrap test.

Plan:
1. Enable WER local dumps for `prototypef.exe` (registry; ask the human first) OR attach a
   debugger. Key:
   `HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\prototypef.exe`
   with `DumpFolder` (e.g. `%TEMP%\opencode\protodumps`), `DumpType` = 2 (full).
2. Reproduce (launch + inject, then either idle at the menu or load). Collect the `.dmp`.
3. Analyze with `cdb`/WinDbg or `minidump` tooling: the faulting stack in `VCRUNTIME140` +
   the caller (our DLL symbol from `dist\prototype_headless.pdb` if built with symbols; else
   map RVAs). Likely suspects: our DLL's `std::`/`fopen`/string/thread usage (bridge server
   thread vs render thread), or `frame_export`/websocket.
4. Since it happens with the matte OFF and even at the menu, suspect the DLL's startup/threads,
   not the d3d9 mask path.

After the crash is fixed: re-run the `prototype_bootstrap.txt = 1` test (the guarded
`sgm_LoadGame` + `0x10838B40(2,0,0)` is already wired) and compare the resulting state
(handle, position, level, camera) against a manual `Load Game -> Game 2`.

## 19. SESSION 4 UPDATE (2026-10-04) - crash logger + DEV MENU recon

### 19.1 Crash instrumentation (built, partially validated)
- `prototype_headless/src/crash_handler.{hpp,cpp}`: allocation-free VEH installed in DllMain.
  On a fatal-ish exception it appends the CONTEXT (regs) + a symbolized stack scan (module+RVA)
  to `prototype_crash.log` (game dir) and continues normal handling. `crash::addIgnoredRange`
  suppresses the benign `readU32At`/`readElements` SEH-probe faults. Prototype target now builds
  `/Zi /DEBUG /MAP` -> `build/prototype_x86/prototype_headless.map` (+ `dist\prototype_headless.pdb`).
- `VCRUNTIME140.dll` fault `0x161ee` = the `rep movsb` inside `memcpy` (vcruntime 14.51.36247.0)
  => a bad-pointer/length `memcpy` from our VS-CRT DLL.
- NOT reproduced in 3 menu->load->gameplay runs; the Event Log shows it ~every 30-90 min
  (intermittent). One run died with an EMPTY crash log (no VEH entry) => likely a
  `__fastfail`/GS stack-cookie failure (`0xC0000409`, bypasses VEH) or engine corruption.
- Hardened the camera-push naked wrapper `HookedViewPush` to preserve EAX/EFLAGS around
  `applyCameraOverride`.
- NEXT crash: read `prototype_headless.log` + `prototype_crash.log` + the Application event log
  together (also `prototype_crash.log` is only created at attach, so it lives in the game dir).

### 19.2 DEV MENU / save-free bootstrap recon (RECON ONLY - nothing patched)
- Community method VERIFIED against the pinned build: hex-edit `prototypeenginef.dll`, replace
  `RAD_FINAL` with `RAD_RELEASE`. `RAD_FINAL` is the build-type string at VA **0x10E0F3AC**
  (getter `mov eax,0x10E0F3AC; ret` = 0x104B0930 via thunk 0x10012EB8, and 0x108E1C90);
  `RAD_RELEASE`/`RAD_TUNE`/`RAD_DEBUG` are registered `core::Name`s (0x10D66400). This enables
  the main-menu `DEV MENU` (mission select + free-roam modes) and a tilde debug menu in-game.
- args.txt `DEVMENU` (`FrontEndState::Enter` 0x104DD060; FE+0x5C/0x5D/0x5E flags) changed the
  boot chain (5->4->2->1) but did NOT show a dev menu => different mechanism from the build gate.
- **Save-free launcher FOUND:** `0x104E2540` (thunk 0x10044B84; called at 0x104E3A78) reads
  option `"Level"`; if present it sets `"DevSelect"` and requests **`0x10838B40(2,0,0)`**
  (InGame state 2) with NO `sgm_LoadGame`. Mission/level registry = 128*0x60 at 0x1109D158;
  `0x104E04C0(index)` sets `DevSelect`. Live entries: empty_e3, manhattanTest(_mini),
  e01m00..e11m01, PropTest_*, worlds `manhattan`/`manhattan_mini`/`minimal`/`loco_test_bed`.
- OPEN: does 0x104E2540/state-2 with a Level spawn player+world without save data? (Bare
  0x10838B40(2,0,0) does NOT spawn Mercer.) How is `Level` populated?
- NEXT: enable the dev menu via an in-memory build-type patch from the injected DLL
  (reversible, no game-file change), capture a dev-menu free-roam launch with the existing
  GameFlow/SaveGameManager hooks, and compare vs manual `Load Game -> Game 2`. Keep the
  sgm_LoadGame bootstrap as the fallback.
- Full detail: MODLOG "DEV MENU / direct-level bootstrap recon"; notes/prototype-recon.md.

### 19.3 Runtime state at handoff
- GTA V still running (PID 16528). Prototype running (PID 37152) with `args.txt` RESTORED to the
  original (`nofocus`, `NoSleepOnLostFocus`), `prototype_diag.txt=off`,
  `prototype_bootstrap.txt=0`, `prototype_camoverride.txt=0`.
- `dist\prototype_headless.dll` = 12:52 build (crash logger + clean probe filter + view-push fix).

## 20. SAVE-FREE BOOTSTRAP FOUND (2026-10-04, session 4)

**The gameplay bootstrap is solved via args.txt - no DEV MENU, no menu clicks, no save
dependency, no `sgm_LoadGame`.** Two engine options:
- `Level=<name>`: the FE start handler `0x104E3840` -> `0x104E2540` validates `<name>`
  against the 128-entry mission table at `0x1109D158` (`0x104DF950`) and requests
  **`0x10838B40(2,0,0)`** (InGameState 2) directly, bypassing SaveGameManager.
- `NoFELoadingPrompt`: suppresses the loading screen's "Continue" button (HasOption at
  `0x104AA7B0`), so the level starts with zero input.

**CHOSEN args.txt (current, working):**
```
nofocus
NoSleepOnLostFocus
Level=empty_e3
NoFELoadingPrompt
```
- `empty_e3` = Manhattan with **no traffic/NPCs** (best passthrough canvas).
- `manhattanTest` = Manhattan with normal NPCs/traffic.
- `Test_Props1` (world `minimal`) = not usable.

Live-verified: boots straight into a playable level; Mercer spawns at `(0,25,0)`; player
GameObject resolves; bridge/exporter runs; **no `[boot] sgm_LoadGame`**. This also sidesteps the
`sgm_LoadGame` step where the VCRUNTIME `0x161ee` crash occurred. Keep the old
`prototype_bootstrap.txt` sgm_LoadGame path as a fallback.

Runtime files: `prototype_bootstrap.txt=0`, `prototype_camoverride.txt=0`, `prototype_diag.txt=off`,
`prototype_devmenu.txt=0`. The `RAD_FINAL`->`RAD_RELEASE` in-memory DEV MENU patch is ineffective
post-launch (engine caches build type at init) and is NOT used.

Full detail: MODLOG "SAVE-FREE BOOTSTRAP FOUND"; notes/prototype-recon.md.

## 21. VISUAL BASELINE ESTABLISHED (2026-10-04, session 4) - A/B/C PASS

On the `empty_e3` bootstrap, a controlled A/B/C test of the Mercer silhouette PASSED. New
visual baseline: **`empty_e3` + camera override ON produces a clean Mercer image from the GTA
viewpoint** (rotates front/back/side, correct scale, no split).
- CAPTURE FIX: mask targets are created at D3D9-device hook time from the viewport; with the new
  bootstrap the device is sometimes hooked during the loading screen (1024x1024) -> a 512x512
  mask against a 1920x1200 render (distorted). Added a per-Present viewport check in
  `HookedPresent` that recreates the mask on size change (`d3d9: mask resize ...`). Now 960x600.
- Test A (`camoverride=0`, `diag=mercer_matte`): matte 960x600, bbox `(425,187)-(535,487)`
  (~110x300), coverage ~16.2k px, depth aligned exactly (R32F ~0.916-0.935), ~50-54 fps.
- Test B (`camoverride=1`): published `flags=9` (override active); ReShade
  `guestCamGta == gtaCam` and `anchorNew == gtaPlayer` -> guest camera follows GTA. Visual clean.
- Test C (compositor `guest_reproject`): aligned, no split/stretch.
- Also built (deploy on next GTA restart): `gta_bridge.asi` auto-floats GTA topmost while Mercer
  mode is active (class-only `FindWindowA("grcWindow")`; safe vs the earlier GetWindowText hang).

**Baseline toggles:** `prototype_diag.txt=mercer_matte`, `prototype_camoverride.txt=1`,
`proto_compositor.txt=guest_reproject`, args.txt `nofocus / NoSleepOnLostFocus /
Level=empty_e3 / NoFELoadingPrompt`. NEXT: host-depth occlusion (reference `MCPassthrough.fx`).

## 22. Host-depth occlusion attempted - partial (2026-10-04, session 4)

Implemented host-depth occlusion (per the Minecraft reference `MCPassthrough.fx`):
- `ProtoPassthrough.fx`: `HostLinear`/`HostDepth` sample `ReShade::DepthBuffer` with GTA's
  near/far (from the placement block) + reversed-Z; guest_reproject shows a pixel only if
  `zm < zh + allow`, `allow = HostDepthBias + HostSlopeBias*|ddy(zh)|` (clamped). Debug mode 5
  also renders GTA depth (near=bright) so the occluder is visible.
- `addon.cpp` sets `HostPlanes`; `gta_bridge.asi` has `gta_hide_player.txt` (hides
  PLAYER_PED_ID every frame while Mercer mode is on).
- Capture: mask targets now resize to the live viewport (`HookedPresent` -> `ensureMatteTargets`).

Live result:
- Occlusion WORKS (Mercer hides behind real geometry, shows in the open).
- BLOCKER 1: the host ped (Michael) still writes DEPTH even hidden per-frame with
  `SET_ENTITY_VISIBLE(false,0)` -> a bright humanoid in the depth debug wrongly occludes chunks
  of Mercer. Try `SET_ENTITY_LOCALLY_INVISIBLE` / `SET_PLAYER_INVISIBLE_LOCALLY`.
- BLOCKER 2: the guest-camera OVERRIDE eventually crashes Prototype at `engine+0x717a04` (the
  known override instability, section 16.1). `prototype_camoverride.txt` is back to 0.
- In-ASI auto-topmost CRASHES GTA; use `scripts\Set-GtaTopmost.ps1` (external).
- `gta_hide_player.txt` = 1; `proto_compositor.txt` = `guest_reproject`; `prototype_camoverride.txt`
  = 1 (the override is still needed for a clean reprojection, but see below).
- STRONG SIGNAL the remaining "only head/neck shows" is the guest CAPTURE, not occlusion: the
  camera override breaks Prototype's OWN render (holes / dropped geometry, section 16.1) AND
  eventually crashes the engine at `0x717a04` (faults at 14:10 and 14:30). So the override is
  the root blocker, not the depth test. NEXT priority: scope the camera override to the
  mask/guest-character pass only (so the guest world render is unaffected), or replace the
  override with another way to get the guest camera - then the occlusion tuning can be finished.
- Depth-debug modes added: `hostdepth` (GTA depth bands), `mercerdepth` (guest depth bands),
  `depthdiff` (signed zh-zm), `guest_reproject_debug` (visibility + host depth grayscale).
  `HostCoincidentTol` (default 0.8 m) ignores a host surface at ~the guest's own depth (the
  un-removable host ped) - set 0 for a strict test.
- CRASH ROOT CAUSE (engine+0x717a04): the getter at 0x107179D0 does
  `eax = *(esi+0x210); if (eax==0) return default; eax = *(esi+0x210); use [eax+8]`
  (0x107582A0 is literally `mov eax,[ecx+0x210]; ret`). The fault means the camera
  sub-object pointer at `+0x210` is cleared CONCURRENTLY between the null-check and the use -
  an engine data race, triggered by our per-frame camera-transform writes (the override)
  racing the engine's camera update. So the override crash is a race, not a bad pointer we set.
- Capture-vs-occlusion A/B: with the override OFF the composite smears even standing still
  (the guest camera differs from GTA's -> single-layer disocclusion), so override-off is not a
  clean test and cannot substitute. The guest-camera override is REQUIRED for a clean picture
  but BREAKS Prototype's own render and crashes it. Scoping the override to the mask/guest pass
  is the unblock.

## 23. SAFETY FIXES + refreshed next steps (2026-10-04, session 5)

Two contained `prototype_headless/src/prototype_d3d9.cpp` fixes (compiled clean; NOT yet
deployed - the running Prototype holds `dist\prototype_headless.dll`, so close Prototype and
rebuild/re-inject to deploy). Neither touches the engine-camera override, so the stable
baseline (`prototype_camoverride.txt=0`) is unchanged.

1. **Element-offset learner guard** (16.1 #2 - the "whole scene redirected into the mask"
   failure mode): position-based learning now requires a non-origin player position
   (`|x|+|y|+|z| > 0.5`); it counts matches per candidate offset and accepts only the
   fewest-hit offset (<= 8 hits), with direct GameObject/handle pointer matches taking
   precedence; and `Hooked10621060` bails out (resets the offset, draws the batch untouched)
   if a batch would classify > 32 elements / > 1/8 of the batch as the player.
2. **Same-frame mask camera** (14.8 NEXT): the render-view camera is snapshotted at the exact
   mask draw (`captureMaskCamera`, seqlock) and exported, instead of being read live at Present
   (which can catch a later pass's camera -> warp desync). `publishMatte` prefers the snapshot,
   falls back to live. Prerequisite for making override-OFF reprojection usable.

**Next priority (unchanged):** finish BLOCKER 2 - scope the guest-camera override to the
mask/guest-character pass only, or drop it using the new same-frame camera; then retune the
host-depth occlusion. **BLOCKER 1 still open:** the host ped writes depth despite
`SET_ENTITY_VISIBLE` + `SET_ENTITY_LOCALLY_INVISIBLE` + `SET_PLAYER_INVISIBLE_LOCALLY` (all
already applied per-frame in `gta_bridge/src/main.cpp`), so the depth debug still shows a
humanoid occluder. Depth-debug modes `hostdepth`/`mercerdepth`/`depthdiff` and
`HostCoincidentTol` remain available to isolate it.

## 24. OCCLUSION SOLVED - full body + correct wall hiding (2026-10-04, session 6)

The depth/occlusion workstream now works end-to-end (human-verified). Key chain:
1. **Final rendered camera** (not the gameplay cam) drives the guest render + host depth:
   `placement.cpp`/`input_capture.cpp` use `GET_FINAL_RENDERED_CAM_COORD/ROT/FOV` (in this SDK
   the mislabeled `CAM::_GET_GAMEPLAY_CAM_COORDS/_ROT` = 0xA200EB1EE790F448 / 0x5B4E4C817FCC2DFB;
   FOV 0x80EC114669DAEFF4; near/far 0xD0082607100D7193 / 0xDFC8CBC606FDB0FC). `CameraState.aspect`
   added to the protocol and sent from GTA. This removed most of the vertical sink.
2. **Feet offset**: `prototype_feetoffset.txt` (runtime, ~1 Hz) added to the reported Proto player
   Y. Calibrated LIVE to **+0.15** (feet on the ground; was ~0.9 m sink before the final-rendered
   camera fix, and ~+0.05 before the projection match).
3. **Projection match**: `hook::setCameraProjection(vfov_rad, aspect)` writes GTA's FOV/aspect into
   the guest render-view camera (+0x14 hfov, +0x18 vfov, +0x1C aspect, +0x28/+0x2C tan halves)
   whenever the override is armed. The guest renders Mercer with GTA's exact projection (verified
   exported hfov 1.384 rad, aspect 1.7778).
4. **Direct mask sampling**: `ProtoPassthrough.fx` detects the identity warp and samples
   PROTOCOLOR/PROTODEPTH at the GTA pixel UV directly (no ray-march): `zm = GuestLinear(mask
   depth)`, `cover = maskColor.a`. The ray-march had been the bug (it sampled off the body and
   returned garbage depth, clipping the lower body).
5. **Tight occlusion bias**: `kDepthBias=0.02, kSlopeBias=0.2, kMaxBias=0.15, kCoincidentTol=0.12`
   (hardcoded; the preset pins the uniforms). The old 0.8 m coincident tol forgave walls near
   Mercer's own depth, so he showed through them.

RESULT: in the open, Mercer's full body shows; behind walls, he is hidden.

STILL OPEN: this uses the **legacy** override (`prototype_camoverride.txt=1`), which visually
corrupts Prototype's own world and still eventually crashes at `engine+0x717a04`. The world
corruption is irrelevant (only the mask is used). The scoped path (`=2`, world normal, no crash)
does not render 1:1 yet (~0.06 screen-u and ~24% size off; the engine character pipeline is not
`pos*M*V*P`), so the direct-sampling/projection-match trick doesn't apply to it. Reconciling the
scoped placement is the route to a crash-free version.

**NEW BASEPOINT (2026-10-04):** full Mercer on the ground with correct wall occlusion.
Runtime: `camoverride=1`, `prototype_feetoffset.txt=+0.15`, occlusion ON (0.02/0.15/0.12),
`prototype_diag.txt=mercer_matte`, `proto_compositor.txt=guest_reproject`, final-rendered
camera + projection match + direct mask sampling. Only open issue: the legacy override's
world corruption (harmless) and eventual `engine+0x717a04` crash.

## 25. SESSION 7 - scoped world-matrix correction is a dead end; use the VIEW (2026-10-04)

Goal was to reconcile the crash-free scoped path (`prototype_camoverride.txt=2`) to the legacy
1:1 render. Result: the scoped path CANNOT work by correcting the per-object world matrix.

What was established (all runtime-verified):
- `V(+0x50)` is EXACTLY `inv(E(+0x90))`; the base correction `C = invG*invV` makes the corrected
  view space equal the legacy view space to 4 decimals (once the stale `kSinkUp=0.9` is removed).
- The engine's character projection pairs the render-view hfov we write (GTA's, 79.32 deg) with
  the ENGINE viewport aspect (1.6) -> vfov 54.78 deg; added `S=diag(1, aspect_gta/aspect_engine,1,1)`
  into C (`computeScopedCorrection`, `hook::cameraAspect`, `g_engineAspect`).
- At the corrected draw the uploaded matrix (`c4..c7`) equals `Mprime`, i.e. the correction IS
  delivered to the device.
- **BUT a `prototype_scopedoffset.txt` probe (world +3 on X) changed `Mprime` from 0.3993 to
  3.3993 in the dump while `align matteBBox` stayed identical** ((441,188)-(527,471) both).
  => the mask/character draw does not use that matrix. The engine pre-transforms character
  vertices into world space, so the scoped per-object correction is a visual no-op.

Why legacy works: it moves the ENGINE CAMERA (+0x90) = the VIEW, which affects all world-space
geometry. It is the real lever, and also the crash source (`engine+0x717a04`, a camera-update
race). The scoped "mask" we saw was just Prototype's own camera view (E).

Next direction (affect the VIEW for the mask pass only, crash-free):
1. At the mask draw (`Hooked10621060`, after binding `g_maskRT`, before `g_orig21060(playerEls)`),
   temporarily upload GTA's view/projection (`V=inv(G)`, `P_gta`) to the VS constant register(s)
   the mask shader uses, draw, then restore. Needs the real VP register identified (c0..c3 had the
   camera orientation but its origin w was 4.02 vs 7.35 for `V(+0x50)*P`, so it is not confirmed).
2. Or temporarily write `+0x90 = G` only for the duration of the mask draw and restore right
   after: the engine's camera-update pass (where the race lives) is elsewhere, so the race window
   may vanish.

Diagnostics added this session (keep; off by default): `prototype_xformdump.txt` -> `[xform]`
draw-time dump (`M`, `Mprime`, `E`, `V`, `G`, `C`, aspects, all non-zero VS constants);
`prototype_scopedoffset.txt` -> world offset probe. `dist/prototype_headless.dll` rebuilt.

### §25 addendum - scoped view levers all tested and failed

- Mask-draw `+0x90` swap: no effect (view baked at frame start).
- Mask-draw `c0..c3` = GTA VP override: no effect (c0..c3 is not the character VP).
- Compositor reprojection in scoped mode (clear identity-warp flag + publish real engine
  projection): shows nothing.
Per-object world matrix (`c4..c7`) already proven ignored. => No per-object/per-draw lever works.
Legacy (`=1`) is the only working render; the route to crash-free is to neutralise the engine
camera race (getter `engine+0x7179D0`/`0x717A04` reading `[obj+0x210]`) rather than replace the
view. Runtime left on legacy.

### §25 addendum 2 - crash neutralised (legacy) by guarding the getter twins

See MODLOG session 7b. `installCameraGetterGuard()` inline-hooks engine RVA 0x717990 + 0x7179D0
(the two `[obj+0x210]` double-read getters) and reimplements a single validated read falling back
to the engine default. Legacy override ran ~10 min + gameplay with 0 faults (was fatal in ~1-8 min).
This makes the LEGACY (correct, 1:1) render usable; scoped remains unresolved (see addendum 1).
