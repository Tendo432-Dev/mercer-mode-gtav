---
kind: game
title: "Real Prototype (2009) Alex Mercer inside GTA V (passthrough mod)"
game: "Grand Theft Auto V"
games_also: ["Prototype (2009)"]
game_version: "GTA V Legacy (Steam 271590; buildid 24129523 from 2026-11-26) + ScriptHookV + ReShade 6.8.0 add-on; Prototype Steam 10150, prototypeenginef.dll sha256 d331be20...7071"
platform: windows
engine: rage
route: passthrough
tools: ["ScriptHookV", "ReShade 6.8 add-on API", "Ghidra 12.1", "Capstone", "MSVC x86/x64", "CMake", "ReadProcessMemory probes (Python ctypes)"]
anti_cheat: "BattlEye guards GTA Online only: story mode with -nobattleye, never online. Prototype has none."
status: in-progress
agents: ["opencode (deepseek-flash)", "Claude Code (Opus 5.5)"]
humans: []
date: 2026-11-26
links: []
tags: [mashup, passthrough, d3d9, dll-injection, reshade-addon, depth-compositing, input-injection, focus-gate, camera-override, shared-memory, takeover, collision, world-streaming, ravenphysics, entity-mirror, app-compat-shim]
---

# Real Prototype (2009) Alex Mercer inside GTA V (passthrough mod)

> The real Prototype 2009 runs next to GTA V Legacy and stays authoritative for Alex Mercer. An injected
> 32-bit DLL reads his state, drives his controller from GTA's stick and isolates his draw. It ships his
> matte, colour, depth and camera through shared memory to a ReShade add-on, which composites him into GTA
> with GTA's depth. Verified in the real games: Mercer appears in Los Santos fully shaded, full body,
> correctly occluded by walls. GTA's controller drives him while GTA has focus. In takeover mode he drives the
> (hidden) GTA player around Los Santos, with GTA's camera following Prototype's.

## Setup
- Windows 11, Steam installs of both games. Single-player only.
- GTA V Legacy: ScriptHookV and its `dinput8.dll` ASI loader. ReShade 6.8.0 **add-on** build loaded as
  `ReShade64.asi` through that same ASI loader, not as a dxgi proxy.
- Prototype: `prototypef.exe` (32-bit launcher) + `prototypeenginef.dll` (x86 MSVC8, image base
  `0x10000000`). Every address below is from one pinned build; check the sha256 before reusing them.
- Build: MSVC with both x86 and x64 toolsets, CMake, two build trees (Win32 DLL + injector; x64 ASI +
  add-on).

## Route and why
Passthrough (mashup-mods Pattern 2), the same shape as the Minecraft × GTA V note:
- GTA's ASI is a reconnecting WebSocket **client**; the DLL injected into Prototype hosts the **server** on
  `127.0.0.1:8080`. Startup order doesn't matter.
- Small JSON frames carry state and inputs. GPU-sized data (matte, colour, depth, guest camera) goes
  through named shared memory (`Local\ProtoGtaFrame`), read by a ReShade add-on.

Porting Mercer as GTA content (Pattern 1) was rejected on purpose: the goal is the *real* Prototype
simulation and render, not a reimplementation.

## How the game works (what we had to learn)
- **Player position** comes from the active `proto::ChaseCamera` follow target, found by vtable scan.
  Character render actors carry no Drawable attribute, so the GameObject → Drawable path can't find the
  player.
- **Handles** are `(generation << 16) | index`, valid only if the table entry's generation matches. Never
  use a bare index.
- **Input:** the engine polls the pad through its `XInputGetState` import. An IAT hook that overrides the
  thumbsticks and A drives the real character. Jump/charge-jump is XInput **A**.
- **GTA stick sign:** GTA reports `MOVE_UD` negative for forward, while XInput `sThumbLY` is positive for
  forward. Convert once, at capture.
- **Rendering** is D3D9 (Pure3D, pass based). The player's mesh is submitted through a batch-draw slot on
  the engine's dx context. Elements are matched to the player by world position and redirected into a
  half-res mask target, giving coverage + R32F depth.
- **Camera:** the engine's render-view push (`0x106DCE40`) copies the camera transform and recomputes
  everything derived from it. Feeding GTA's (mapped) transform *into* that push keeps the view object
  consistent. Poking the field afterwards produced ragged renders and a crash race.
- **Projection must match too.** Write GTA's vertical FOV and aspect into the guest camera, or the guest
  draws Mercer ~24% bigger than GTA's view and depth occlusion breaks.
- **Bootstrap without a save:** `args.txt` (one option per line) accepts `Level=<mission>` +
  `NoFELoadingPrompt`, which boots straight into a level with no menu. `Level=empty_e3` is Manhattan with
  no traffic or NPCs, a clean canvas. `nofocus` / `NoSleepOnLostFocus` keep the sim running unfocused.
  Retail Prototype has no dev room or test level: there is one streamed Manhattan.
- **Physics** is Radical's own `ravenphysics` (no Havok). Collider types are a 32-bit mask named by
  `ravenphysics::ColliderTypeNames` (bit 16 = Building, 22 = World, 2 = SupportingSurface, 26 = Player...).
  Content names are stored only as a 64-bit hash: seed 0, per char `h = h * 0x1003F; h ^= (signed) c`.
  Hashing candidate names recovers them.
- **Script bindings** (~1000: `go_`, `phys_`, `stream_`, `psm_`, `amb_`...) are {name, cdecl handler}
  objects, so each handler is a ready-made engine entry point. Most send a message to a GameObject and must
  run on the engine's main thread (we run them from a hook on that thread). Binding handles are
  `(index << 16) | gen`, the reverse of the engine's internal `(gen << 16) | index`.
- **Building collision vs parkour:** `go_EnableBuildingCollision(player, 0)` lets Mercer pass through
  buildings, but wall-run still sees them. Wall-run is data-driven (motion tracks gated by conditions) and
  doesn't go through the vault sensor, the cached wall message or the physics broad phase (all surveyed;
  none fired for the player's wall-run). Building collision isn't in the physics manager's object lists
  either. (Corrected later: Manhattan's collision *is* in the physics context's static list, as
  cell-sized objects of 18-50 mesh volumes. The first dump decoded the wrong offsets. Each volume has a
  collider-type mask at +0x1C: ground is `0x08400005`, wall-runnable building walls add the Building
  bit, `0x08410005`.)

## Build steps
1. `scripts\fetch-deps.ps1` (nlohmann/json, ScriptHookV SDK), then `scripts\build.ps1` → `dist\`.
2. Into the GTA folder: `gta_bridge.asi`, `ProtoCompositor.asi`, `ReShade64.asi`, `ReShade.ini`,
   `ReShadePreset.ini` and `reshade-shaders\Shaders\ProtoPassthrough.fx`.
3. GTA `settings.xml` `PauseOnFocusLoss=0`; Prototype `args.txt` as above.
4. `scripts\Start-Bridge.ps1`: GTA first (you pick Story Mode), then Prototype, inject with the
   same-bitness `injector32.exe`, wait for the peer.
5. Runtime toggles are text files beside each exe (`prototype_diag.txt=mercer_matte`,
   `proto_compositor.txt=guest_reproject`, ...). Set `mercer_matte` only after gameplay loads.

## Verification
- Logs on both sides at 1 Hz (`source=PROTOTYPE` counts, `recv` vectors, focus state), opened shared-read
  so they can be tailed while the games run.
- The Prototype DLL writes diagnostic BMPs (frame, matte, depth); an external script reads the shared
  memory and computes the reprojection warp numerically.
- The human looked at the composite: full body in the open, hidden behind walls, shaded and oriented
  correctly.
- Unfocused input: Prototype's log showed `fg=0 changed=yes` with Mercer's position moving under the
  forwarded stick, and the human confirmed it in game.
- Takeover (real run): Mercer moved ~49 m in Prototype and the hidden GTA player ~49.6 m; the log shows
  `det=-1.000`, and the compositor's guest camera matched GTA's camera. The human confirmed that orientation
  and movement line up. X/Y presses ragdoll GTA peds and push cars (log + human).
- Link watchdogs (real run, 2026-10-09): killing Prototype by PID released takeover within ~1 s; killing
  GTA released Mercer's stick after 1.0 s. Void world: screenshots before, during (Mercer falling through
  empty fog) and after (city streamed back).
- Combat both ways (real run, 2026-10-11): the guest's log shows each world-damage ray with its
  strengths, the host's log the dents it made; the host's lost health points arrive as lines like
  `GTA took 39 points off the ped: 42.1 off Mercer's health ... he had 1890 of 2700`, and the human saw
  his health bar go down under police fire and car bodies bend.
- Ground following (real run, 2026-10-11): the host logs every move of the guest's ground with its
  reason and how long he had been over lower ground (`... down past an edge; over lower ground for
  0 ms`); the human confirmed that running downhill no longer alternates between level and falling.
- Loose objects (real runs, 2026-10-25 to 2026-11-26, both games, the agent driving through lab toggles):
  host and guest logs per grab and throw (`free -> held`, `at the stand-in's own speed (37.7 m/s)`,
  `turned as its stand-in: its forward 0 deg off`, pitch / roll / yaw every 200 ms of a flight), a resting
  check every 5 s for 60 s after a throw, and frames of GTA's bin, bench, dumpster and a Los Santos
  mailbox held overhead in Prototype's lift pose. The frames from before 2026-11-26 were lost to a temp
  cleanup; the log lines remain.
- **Not verified:** a long soak (an engine crash around 30 min is open); the
  hide-player-only-while-live fix (built 2026-10-09, not yet run); roof dents placed by a ray on the
  car's body and repeated until they show (built 2026-10-11, not yet run); vehicles with Mercer, missions.
- The ownership, units and lifecycle contract is `docs/CONTRACT.md` in the mod's repo.
- Prototype's Select/Back menu hides Mercer while it's open. That's expected, so the bridge swallows the
  button (`prototype_disable_select.txt = 1`); the menu isn't needed for the mashup.

## Gotchas
1. **Mercer ignores GTA's stick while GTA is focused.** **Cause:** the pad manager's update
   (`0x10649EC0`) calls the per-pad read (`0x10649D90(pad, active)`) with `active` = a byte on the
   manager (`+0x100`, gated by `+0x101`), which is 0 while Prototype isn't the active window. The read
   still calls XInput, which is why every device-level probe looked healthy. But with `active == 0` it
   feeds an all-zero pad to every control (`0x10649C90`). Forcing the engine's focus flags
   (`EngineWindowFocus`) doesn't touch this byte; finding it took several sessions of dead ends. **Fix:** a 5-byte
   detour on `0x10649D90` that sets the argument's low byte to 1 while the bridge drives the pad. The
   caller pushes all of EAX but only AL is meaningful, so test and set the byte. Physical buttons, the
   right stick and the forwarded left stick then reach Mercer whichever window has focus.
2. **GTA froze whenever Prototype was focused.** **Cause:** `PauseOnFocusLoss=1` in `settings.xml`.
   **Fix:** set it to 0 (strip the BOM if editing by hand), and call `SET_THIS_SCRIPT_CAN_BE_PAUSED(FALSE)`.
3. **Forward walked backward.** **Cause:** the GTA vs XInput Y-axis sign. **Fix:** negate once at capture
   and log all three layers.
4. **Injection "succeeded" but nothing loaded.** **Cause:** a 64-bit injector passes a 64-bit
   `LoadLibraryA` to a 32-bit process. Separately, Defender silently deleted `injector32.exe`. **Fix:**
   same-bitness native injector, and a Defender exclusion for the build folder.
5. **The composite smeared during motion.** **Cause:** the guest published at ~15 fps, so the warp was
   rebuilt from the live host camera against a stale guest frame. **Fix:** when the guest renders from
   GTA's camera, use an identity warp. Halve the mask resolution (guest fps 17.8 → ~75).
6. **Legs vanished behind nothing.** **Cause:** projection mismatch (guest FOV/aspect ≠ GTA's), so the
   depth ray-march sampled off the body. **Fix:** push GTA's final-rendered FOV/aspect into the guest
   camera and sample the mask directly at the GTA pixel.
7. **The whole guest scene rendered inside-out, and later Mercer seemed to rotate and move against GTA's
   world.** **Cause:** the world mapping was mirrored. Prototype (Direct3D) is a *left-handed* Y-up world and
   GTA is *right-handed* Z-up, so the axis map has to be a reflection, `(x, y, z) → (x, z, y)` (det −1).
   A proper rotation (det +1) maps the guest camera's screen-right to GTA's screen-left. Feeding GTA's
   camera into Prototype through it flipped triangle winding (inside-out); once GTA followed Prototype's
   camera, it showed up as Mercer swinging the wrong way when the camera turned. A cull-flip hook had
   hidden the first symptom for a while. **Fix:** solve `T_align` as reflection plus yaw (rows
   `[c,s,0] [0,0,1] [−s,c,0]`), checked numerically (mapped right · GTA right = +1 for any orientation);
   the cull flip is now opt-in. Log the determinant: −1 is right for D3D → GTA.
8. **Crash at Prototype's main menu.** **Cause:** matte export enabled before gameplay. **Fix:** keep
   `prototype_diag` off until the level loads, or use the save-free `Level=` bootstrap.
9. **Showing GTA's player ped to fill holes** gives a double image: different scale, and the guest's
   head sits at the host's chest. Hide the host ped instead.
10. **Prototype dropped from ~104 to ~24 fps with the capture on.** **Cause:** two things, found
    only with per-stage timers. First, `GetRenderTargetData` waits for *all* queued GPU work on this
    driver, even when copying a surface finished earlier, so a StretchRect-plus-event-query ring
    gained nothing. Second, a flood-fill hole fill over the whole frame cost ~9 ms of CPU.
    **Fix:** the Minecraft example's three-slot async readback, done the D3D9 way: queue the
    `GetRenderTargetData` copies into per-slot SYSTEMMEM surfaces (returns instantly) and only lock
    a slot from an *earlier* frame. Locking this frame's slot waits for the whole frame, and
    `D3DLOCK_DONOTWAIT` is ignored there. Also limit the fill to the silhouette's bounding box.
    Result: ~3 ms per frame, 64 fps.
11. **Mercer kept snapping backwards inside Prototype.** **Cause:** the camera override. Writing GTA's
    camera into Prototype's *engine* camera disturbs its gameplay, not just its rendering (found by A/B with
    runtime toggles: it stopped only when the override was off). **Fix:** reverse the camera. GTA's
    scripted camera follows the camera of the published guest frame, and the guest is never overridden.
    This also suits takeover: Prototype owns Mercer *and* the camera, GTA follows both.
12. **Mercer underground in GTA right after launch.** **Cause:** the takeover anchor was solved on
    Prototype's placeholder position (x = z = 0) before Mercer spawned. The downward ground probe then
    found nothing, so neither ground easing nor the floor clamp ran. **Fix:** never anchor on exactly
    x = z = 0, re-anchor when the guest position jumps > 30 m, and lift the *anchor* (not just the ped)
    when clamping to the floor, so the camera and the composite come up with him.
13. **Host-side walls can't stand in for guest collision.** GTA ray casts blocked Mercer and teleported
    him back in Prototype, but the guest keeps walking him into the wall, so he bounces. `go_Teleport`'s
    look-at reverses the facing you pass, so each correction turned him 180 degrees. GTA's simplified map
    collision is bulkier than the buildings, and parkour needs the guest to *see* the wall. Stopping or
    sliding him is all this gives.
14. **The "obvious" wall sensor isn't wall-run's.** The obstacle-context ctor and its collider-type
    condition fired constantly, but only for ground and street props (lamp posts: Static|Health|Grabbable|
    Pole), never with the Building bit: that's the vault sensor. Decoding the masks with the recovered
    bit names is what showed it. After three surveys, stop hooking on guesses.
15. **A script handler built for co-op crashes single player.** `psm_SetStreamerPOI` activates player
    slot 1's proxy GameObject; with no second player that's a null write in the object update loop. Push
    the point on player 0's own stream stack instead, then send the stream driver its resync message.
16. **Crash at injection from a hook race.** A thread entering a freshly patched function jumped through
    a still-null trampoline pointer (EIP = 0). Publish the trampoline before writing the jump, and keep
    hot-path survey taps opt-in.
17. **Each side needs a watchdog for the other.** If Prototype dies during takeover, GTA's hidden, frozen
    player keeps following stale state with its controls disabled. If GTA dies, Prototype keeps applying
    the last forwarded stick. Release control after a short silence on both sides (verified in game
    2026-10-09 by killing each process by PID). Keep the host player visible when the guest is gone.
18. **Moving the stream focus off the map unloads nothing.** World streaming follows a stream-driver
    GameObject that the driver behaviour places on the top entry of the player's POI stack (fixed point or
    followed object). Pushing (3000, 16, 3000) moved the driver there (read back live), but Manhattan stayed:
    the streamer only evicts resident cells when it needs room for new ones. Pushing an *on-map* point
    ~1.2 km away unloaded everything around Mercer within 20 s (he fell through fog), and popping it
    streamed the city back. That's a guest-side "void world", but it removes the floor too.
19. **Making your own collider in a closed engine: call its factories, don't fake its structs.** The
    engine has no script binding for a solid collider, but its physics has small factory classes
    (found by RTTI name). `SimplePhysicsObjectFactory` + `CollisionPlaneFactory`, both built with the
    engine's own constructors and allocator, then `Create` and the context's add-object call, gave a
    working infinite ground plane in about 40 lines. Read the collider masks off the game's own
    ground with a read-only memory probe and write the same values. Verified: with Manhattan
    unloaded, Mercer stands on the plane and the human walked him through where buildings are drawn.
20. **Engine-thread jobs stopped running in the empty world.** **Cause:** they were pumped from a hook on
    the world-matrix broadcast, which only fires when some drawable moves; a void has none. Even the
    request to leave the void waited a minute. **Fix:** pump from a hook that runs every frame on the
    same thread whatever is loaded (here the pad read).
21. **A plane blocks from both sides, and the sea is underneath.** Raising the floor 2 m in one step left
    Mercer under it. Below street level Prototype has water at y = 0; Mercer can't swim and leaps out
    forever, which looks like a physics bug but is game behaviour. Move a floor in small steps and keep
    it above sea level.
22. **"He clips up through the floor" after leaving the void.** The city streams back above a player
    who is still below street level, and street meshes are one-sided. Put him on a floor at street
    height before streaming the city back.
23. **A collider you create needs an owner object, even if it never moves.** Prototype crashed (null
    `this` in the engine's message dispatch) about a minute after our floor went in, when Mercer fell
    onto it from a height. **Cause:** a fight condition asks "what am I about to hit, and how fast is it
    moving?", takes the owner GameObject from the physics object (+0x48) and messages it without a
    null check. Content-made objects always have an owner. **Fix:** point every collider we create at a
    GameObject that lives as long as the player and ignores physics messages (the stream driver).
    Read the crash log's stack for your own handles before blaming the engine's "old" crash.
24. **The mask is enough for parkour.** One box with the Building collider mask gave everything a
    Manhattan building does: blocked at the wall, wall-run, ledge vault, standing on the roof. The
    first test said otherwise only because an old toggle still told Mercer to ignore buildings. Put
    toggles at baseline before a test, not only after.
25. **The host's world as guest colliders: sample it on a grid laid out in guest space.** GTA measures
    the highest surface per 2 m cell around the player (cheap ground probe from far above), sends
    what stands above the guest's ground plane as axis-aligned boxes, and the guest mirrors them.
    Because the grid is in guest space the boxes need no rotation. A horizontal ray from the lower
    neighbour tells a wall from a bridge deck. Cut boxes per fixed tile so a newly measured far cell
    cannot reshape the box the player stands on. Verified: Mercer on Michael's roof, GTA's own ground
    probe under him agreeing within 0.1 m.
26. **The engine's physics tables are a fixed size and adds are not checked.** Our first box pool
    added a new set before removing the old one; Prototype then spun forever inside its own
    remove-object routine (a hash chain with a cycle). **Diagnose a hang** by sampling the stuck
    thread's instruction pointer and stack from outside (suspend, get context, resume) and mapping
    it with the DLL's map file. **Fix:** remove before adding, read the table's capacity from the
    live structure and keep headroom, reuse objects instead of creating new ones, and add a self-test
    toggle that cycles far-away boxes so the pool can be proven without the other game.
27. **A flat guest floor plus a drifting height offset is fragile; let the host move the guest's
    ground instead.** With a fixed floor, everything about height went through one number (the
    anchor's vertical offset), fed by the host's ground probe. That probe sees through some interior
    floors and, from below the terrain, finds deeper ground, so the offset ran away by 28 m. **Fix:**
    the ground is one more collider the host owns. It comes up to the player's feet when he rests on
    something and drops when he walks off an edge (he really falls) or is in the air. The offset only
    follows slopes, from a probe that is believed only when it finds ground within 1 m of his feet.
28. **A top-down height grid needs side rays from every cell the player can stand in.** Testing a
    tall cell only from a lower neighbour left the wall behind a roof overhang hollow: the player
    walked under the eave and through the wall. Spread "open underneath" inwards cell by cell and
    treat everything never shown open as solid.
29. **"The tables have room" is not the limit, and neither is your first guess.** The physics tables
    hold 768 objects, yet the engine hung twice well below that. Two data points suggested "about
    255"; a live read of the table header disproved it (316 objects, still running) and showed three
    `{pointer, 0x200}` pairs next to the tables: hash link arrays for 512 object indices. The
    limit is 512 objects in all, and the engine's own content counts (Manhattan around the far
    stream point grows to ~170 over minutes). Read the counters live before believing a limit, log
    them with every change, and shed your own objects when the engine's share grows.
30. **Mind what is under the guest's world.** Prototype has sea at height 0 and Mercer cannot swim.
    Once the host could lower the guest's ground, it went below sea level and he bounced on the
    water wherever a box was missing. Start the guest high above anything like that, clamp the
    ground, and add a safety net that puts the player back on the ground when he is under it.

31. **Part of the character is not drawn like the character.** The whip cord of one power is 27 to
    56 separate draws of one small mesh per frame, each with its own matrix inside the mesh record
    and no world matrix uploaded for it, so a filter that follows uploaded transforms dropped it as
    "world". **Fix:** hook the call site where the engine reads a single mesh's own matrix just
    before drawing it, and keep the draw when that matrix lies near the player. Keep a "draw lab"
    toggle that can dump what was left out (matrix, vertex format, bounds) - that dump is what
    showed the cord.
32. **The guest's "area damage" under the player was a ray.** What crushes the car he stands on,
    lands on or slams is a ray straight down from him (a sprint step 0.4 strong, a blow 1, a slam
    4 to 5), cast through one thunk with five callers. **Fix:** hook the thunk, send each of his
    rays (start, end, width, strengths; rate-limited), and let the host intersect it with each
    nearby vehicle. Use the host's own ray on the vehicle for the point: a model's bounding box is
    as tall as its cabin, so over a bonnet or boot the box's top hangs in the air.
33. **`SET_VEHICLE_DAMAGE`'s radius is not metres, and bodies need far more than windows.** With
    radius 0.5 to 2.5 cars were only shoved. With damage = radius = 60 to 400 (what
    deformation-sync scripts pass) windows broke and nothing bent. At ten times that, bodies dent.
    `GET_VEHICLE_DEFORMATION_AT_POS` tells whether a dent showed.
34. **Host damage to the guest: hold the host's ped at a high health and send what it loses.**
    The hidden ped is kept at 3000 health with its armour set aside; the losses are summed into a
    number that only grows, and the guest takes the difference out of the player's health with the
    engine's own apply-damage message, so its damage scale, invulnerable moments and HUD apply.
    Message structs in this engine carry their vtable as a type tag, which makes them easy to
    find by RTTI name. Keep a floor (10% here): the guest dying reloads a checkpoint that the
    emptied world does not survive. (2026-10-25, seen in game: 10% lay above the guest's own
    adrenaline-surge health, so after a surge nothing of the host could hurt him; the floor is now
    1%. Put the floor under every guest rule that sets health, not just above death.)
35. **Do not gate ground following on "he is not moving vertically".** At a sprint the guest
    reports enough vertical speed to never count as settled, so going downhill the anchor stopped
    following the ground: he ran level into the air, the ground dropped, he fell, again and again.
    Gate on where his feet are (on the host-owned ground plane or not) instead. The same flag
    delayed roof-edge drops by 0.3 to 0.7 s.
36. **When the guest already has a rule, leave it.** The player regenerates only to half his bar
    (the rest comes from consuming people, and the emptied world has none). A bridge-side
    regeneration was written and dropped at the human's word: the point of a passthrough is that
    the guest stays itself. Find out first whether a report is the bridge deviating or the guest
    being the guest.
37. **A 1 Hz log cannot tell you which button failed.** An ability (the air dash) vanished
    mid-session and came back later. Two guesses made from screenshots and from memory of the game
    were both wrong (a power that removes it; the button it is on), and so was a third ("the guest
    does not see the landing"). Log every press with the state around it before theorising. The
    cause (found 2026-12-03, fixed and seen in game): **the guest's own map edge.** Mercer's
    guest-space position wanders with his host travel; past Manhattan's boundary (x ~ 600 from the
    start, heading +x) Prototype's fight data (HeliBoundaryStatusCondition -> a node that sets the
    dash counter to 2) takes the air moves away, and they return when he wanders back in. Found by
    walking the guest's live fight tree (fight::Node / Bank, RTTI-named vtables, conditions linked
    by +4) with ReadProcessMemory instead of guessing; the bridge now answers that condition as
    "inside", since the host's world has no such edge. Any guest rule keyed to its own map
    (boundaries, out-of-bounds, streaming) will bite a passthrough once the player roams.
38. **The guest's mechanics need guest objects: mirror the host's entities instead of imitating the
    mechanic.** Grab, carry, throw, consume, lock-on and disguise were first imitated on GTA's side
    (GTA picked the victim, attached it, added health) and never felt like Prototype. What worked:
    for each GTA person or car next to Mercer the guest keeps a stand-in made from its OWN template
    (people: the bare pedestrian MetaObjectTemplate, which is not even drawn; cars: the template
    behind a loaded VehicleSpawner, hidden with the engine's visibility message), teleported to where
    the host has the entity every tick. Then the guest's own input, grab, auto-target, consume
    animation, health rule and throw run unchanged, and only the outcome goes back per entity as a
    snapshot row: free / held / flung / consumed, dead, position, velocity. Seen with Prototype
    alone and with a script playing the host over the socket; GTA's half was still unrun when this
    was written. (2026-10-17 to 2026-10-25, seen in both games: grab, carry, throw, consume, blows,
    the held victim posed by the guest's own animation, police as the guest's own soldiers with its
    stealth consume, blown disguise and alert - see gotcha 44 for loose objects.)
39. **A test rig without the host pays for itself.** The guest alone reaches gameplay in its emptied
    world; a scripted pad inside the XInput hook presses the buttons, a self-test makes up the
    entities the host would list, a 100-line WebSocket script plays the host. Every guest-side claim
    above was checked that way with nobody at the controller.
40. **Script handles are the internal handle with its words swapped** (seen again: `go_Teleport`
    silently did nothing with a stand-in's own handle). "Attached to nothing" comes back as a handle
    with index 0xFFFF, not 0xFFFFFFFF.
41. **What a stand-in lacks, the engine's consume silently skips.** A consume copies the victim's
    TransformationDescription; the look comes from the victim's pedestrian type (package
    `<type>_Disguise`) and the name from its model. A stand-in has neither, so the disguise slot
    filled with something d-pad left could not use, with no error anywhere. Giving the stand-ins'
    one description a civilian type's look and name while he holds the person made the whole
    disguise work (transformation effect, both ways). A description with an empty name is refused by
    the slot code before the package is even asked for.
42. **Prototype's pedestrian manager cannot make people in an empty world** (it is switched off
    there and wants a walkable surface near the spot), but all its content stays loaded: 12
    pedestrian types, 7 vehicle types, 28 transformation descriptions.
43. **A car with its physics off cannot be grabbed** (auto-target finds it, the grab does nothing).
    So a car stand-in keeps its body, and the host stops sending that car as a collision box.
44. **Loose host objects: use the guest's own props as stand-ins, picked by size and shape**
    (seen in both games, 2026-10-25). The void's props package already holds a traffic barrel, a bin,
    a mailbox, a bench and a dumpster. The host lists outdoor objects with physics, not attached,
    0.6 - 4.5 m, within 8 m (3 at most), sends the middle of the object's base rather than GTA's
    origin, and a kind from its bounding box. The guest makes that prop hidden and undamageable, and
    its own grab lifts it overhead in Prototype's lift pose and throws it at ~30 - 40 m/s. While held
    or flying, the guest also sends the prop's forward and up axes, and the host sets them as a
    quaternion every tick, so a bin lies on its side over his head as Prototype holds it. Two bugs
    found on the way: the host read GTA's object pool into 256 slots while Legion Square had 659
    objects (the test bin was never listed; read 4096), and a lift-out-of-the-ground rule treated every
    origin as a person's hips 1 m over the feet, so props floated 0.87 m up.
45. **GTA holds some map objects fixed, whatever you ask** (seen in game). A thrown bench or mailbox
    took 0 m/s: neither `SET_ACTIVATE_OBJECT_PHYSICS_AS_SOON_AS_IT_IS_UNFROZEN` nor a pushed
    `APPLY_FORCE` moved one. Bins and dumpsters fly as GTA bodies. **Fix:** if the object does
    not take the launch velocity, move it along the guest stand-in's flight every tick and set it
    down where the stand-in comes to rest, lying as the stand-in lies.
46. **Releasing a thrown object lets GTA delete it within ~5 s** (seen in game, 2026-11-26). After
    `SET_ENTITY_AS_NO_LONGER_NEEDED` a bin that had come to rest was `gone` at the first 5 s check;
    that also explained a mailbox missing after an earlier throw. **Fix:** keep thrown objects as
    mission entities (here the last 8, the oldest released when a ninth comes, all when the takeover
    ends). Seen after the fix: a thrown bin still at its resting place every 5 s for 60 s.
47. **The world feed can turn a loose object into a wall** (seen in game, 2026-11-26). The host's
    fence finder (a ray between two ground cells) hit a spawned bin and sent it as a fence post, so
    the guest put the bin's stand-in 1.16 m up on top of that solid and the grab could not reach it.
    **Fix:** the fence finder skips, and does not send, objects the mirror lists (their stand-in's
    body is their collision). Seen after the fix with a bin in a different spot (no fence post,
    reachable); the original spot was not re-tested.
48. **A Windows compatibility shim can wrap a D3D9 device's vtable** (read from the live process,
    2026-11-26). After the device stopped being found (`candidate ... not IDirect3DDevice9`, 1933
    times), reading the candidate's vtable showed slots 0, 2, 13 and 16 in `apphelp.dll` and the rest
    in `d3d9.dll`. A check that every vtable entry lies in `d3d9.dll` then rejects the real device.
    It is our own hook in our own process, not anti-cheat. **Fix:** accept the first three methods in
    `d3d9.dll` or `apphelp.dll` and 12 of the first 20 in `d3d9.dll`, and log when a shim wraps the
    device. The next launch's device was not wrapped, so the shim branch itself is read from source,
    not yet seen working.
49. **Size readback targets from the back buffer, not the viewport** (seen in game, 2026-11-26). The
    device probe sometimes catches the device while a 1024x1024 shadow pass's viewport is set; the
    matte was then made 512x512 and resized, and its frames never reached the shared mapping
    (`published 0` while the exporter counted publishes). **Fix:** `GetBackBuffer` + `GetDesc` for the
    size. Seen after: `vp=1024x1024` at the probe, the matte 960x600 from a 1920x1200 back buffer, the
    mapping's count climbing, Mercer drawn.
50. **A GTA update's first boot can be blocked by BattlEye even with `-nobattleye`** (seen,
    2026-11-26, build 24129523; the human reported the block). GTA5 started and closed, the plugin
    never loaded. Nothing was worked around; the second launch entered Story Mode normally with the
    same `commandline.txt`. Relaunch once before suspecting the mod, and never try to bypass it.
51. **`SET_ENTITY_ANGULAR_VELOCITY` takes what you ask within one tick** (seen in game, 2026-11-26;
    called by hash `0x8339643499D1222E`, it is not in the old SDK header). Logged every launch tick:
    asked 4.4 -> 4.1, 7.7 -> 5.4, 4.6 -> 4.3 rad/s a tick later, so no cap near 4 rad/s. An earlier
    "Prototype 16 rad/s, GTA 5" was the bridge's own estimate (the spin between the last two sampled
    turns, which jumps 1.2 - 7.7 rad/s between ticks), not GTA. Measure the read-back per tick
    before blaming the host's physics.

52. **A blended effect needs a depth that GTA's ground in front of the character does not hide**
    (seen in game, 2026-11-27). Smoke and dust are drawn without a depth write, so the export gave
    them the character's own depth; below his feet the screen shows host ground that is nearer than
    he is, and the host's depth test cut every Devastator's smoke along one straight row at his feet.
    **Fix (guest):** for such a pixel, intersect its ray with the plane of his feet; if that ground
    point is nearer than him, give the effect the ground point's depth, 0.4 m towards the camera (a
    wall between the camera and him still hides it). Only for pixels whose draws measured coverage:
    colour-key-only pixels (the faint fill of additive particle quads) showed as pale rectangles
    once the ground stopped hiding them.
53. **Critical mass has to be earned in game, not set** (read and seen, 2026-11-27). Prototype's
    SetHealth handler stops at the maximum, so a debug "heal to 120%" does nothing; consuming 4 - 8
    host people (B, then Y) took Mercer to 116 - 131%. The air Devastators need the jump tapped:
    held A only charges the jump, and the pair pressed during the hold is a ground move.
54. **Steam offline mode after a network drop stops GTA at "Activation Required"** (seen,
    2026-11-27). The connection was back but Steam stayed offline; GTA could not load its offline
    activation data. Not worked around (an ownership check): the human put Steam online and
    relaunched.

55. **A guest-side fake underground has to answer the guest's own ground questions too** (seen in game,
    2026-11-27). Prototype's claw Groundspike makes a master spike 1 m ahead of Mercer; on its own street it
    is buried and the graph erupts the cluster at the lock-on target. Our adapter buried it where it was
    made, so the spikes always came up in front of him. Moving it under the target was not enough: its
    engine::SupportingSurfaceCondition (the collision state's "on the ground" byte) answered differently
    there than under his feet, because the host world is rebuilt as solid boxes with gaps. Answer that
    one test for that one master as it is answered under his feet, for a short window, and log
    Prototype's own answer beside it.
56. **A script cannot hide half of a GTA ped; the draw-side copy can** (seen in game, 2026-11-27). Bone
    matrices written from a ScriptHookV tick (object and local, zero or 1/100 scale) read back at full scale
    the next tick and the ped is drawn whole: GTA rebuilds the skeleton after the script. What works is
    CamxxCore's DismembermentASI method (kept current by 0x-FADED and TeamHimes): hook the call sites of
    fragCache::DrawSkeleton / "CopyOffMatrixSet" and, for the listed ped (its fragCache from
    getEntityFragCache), give the hidden bones zero axes and the seam's translation in the fragCache's matrix
    arrays (+0x10, +0x18; 0x40 a bone; count +0x20; crSkeletonData at +0x0, parents at its +0x38) just before
    the copy. The 2017 patterns still match the Aug 2026 Legacy build - but only in the running game's memory,
    not in GTA5.exe on disk. A cut person = two CLONE_PEDs posed by the guest's two pieces, each with its other
    half hidden this way.
57. **"Consumed" is the absorb's heal, not the death** (seen in game, 2026-12-03). A body dead in his grip stays
    in his hand, animated, for 7 - 8 s; the execution plays for 1.8 - 3.5 s of that, and its end is when Mercer's
    health rises (+322 of 2700 here). Hiding the GTA person at the death cut executions short; waiting for the
    heal plays them out. Two exceptions: a cut in his grip (the gib spawn names the body) is a consume at once, and
    with his health at its over-heal cap (143%) no heal comes, so a fixed 3 s stands in for it.
58. **A Prototype chase camera has three smoothed things, not two** (seen in game, 2026-12-03). After a teleport:
    the smoothed target (+0x16C/+0x190), the eyes (+0x1EC/+0x1F8, +0x204 rebuilt each frame from the target) and
    the distance behind him (+0xCB4, ~1.5 - 4.7 m in play). After a Prototype-only restart the distance alone read
    -217 m and crept back at ~1.3 m/s while the target was already on him; the rendered view (= +0x204) stayed
    hundreds of metres off. Writing +0x204 or +0x28 does nothing (both derived); +0xCB4 settles in a second.
## Assets
None generated. Mercer's look comes from the user's own running Prototype install, rendered live.

## Cost and time
About ten days and 30 agent sessions (2026-10-03 to 2026-10-12). Most of it went into reverse engineering
the render and camera path, then Prototype's collision. The mirror, the disguise, the soldiers and loose
objects took about 25 more sessions (2026-10-13 to 2026-11-26).

## Open questions
- `docs/FEATURES.md` in the project lists every mechanic by category with its status. Since 2026-10-17
  the mirror runs in GTA (gotcha 38): the disguise is the consumed GTA person posed by Mercer's own joints;
  GTA's police are Prototype soldiers, who see through or are fooled by the disguise by Prototype's rules.
  Left out by the human: vision modes, interior walls, Prototype's vehicles and guns (so its strike
  teams, which are vehicles, never come), Patsy and the air strike.
- Loose objects: the spin sent at release is the last two turns only and jumps between ticks (gotcha
  51); a Los Santos mailbox kept after a throw is not yet seen at rest after 60 s.
- Blows on cars are still GTA's own, not through the car stand-in; target priority among GTA's people is
  seen with the guest's self-test only.
- **Los Santos as Prototype's world: first slice works** (gotchas 18-19, 23-26). Still rough: slopes
  become terraces of boxes, the box set is re-cut whenever the anchor's height offset moves, nothing
  thinner than a 2 m cell exists for Mercer, and the guest's ground plane ends 1000 m from its origin.
- The engine crash after ~30 min.
- Stray effect draws (steam) that pass the
  "near the player" test while he swings.
- Feet: on the ground on streets, slopes and a pitched roof (seen in game, 2026-10-25), but 0.8 - 0.9 m
  above a sloping object face, where one flat top per 2 m cell cannot follow it.
- The radar/minimap overlaps the composite.
- Lighting (2026-11-27, built, not seen): Prototype lights Mercer with its own fixed light, so he looks lit by day in
  GTA's night. Two halves built: a compositor grade from GTA's own frame around him (depth-weighted, log-averaged)
  plus GTA's clock / weather / interior; and Prototype's own TimeOfDayManager ([0x1126F968], tod_SetTimeOfDay
  0x105162D0, thiscall(float hours)) set to GTA's clock. Whether the void level's time-of-day profile changes
  his light is not known yet.
- Before any release: decompiler names and retail addresses are compiled into the source and need a
  publish-check pass.
