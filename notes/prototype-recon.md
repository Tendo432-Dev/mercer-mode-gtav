# Prototype reconnaissance notes

Status: **recon in progress**. The bridge still runs a `SIMULATED` backend by
default; the real read path exists but no player offsets are configured yet.
Nothing here is a guessed offset — everything is either a static fact from the
binary or a runtime-resolved address.

## Exact-build fingerprint (this machine)

| Item | Value |
| --- | --- |
| `prototypeenginef.dll` SHA-256 | `d331be205bdde99897952ee88261ab7e63c5c65e36a4660e2a367886a3537071` |
| `prototypef.exe` SHA-256 | `ac1542512ab5eddffcbf949919f3dcc4b26e38f07b57cb6a094def2a621b0b82` |
| Engine image base (preferred) | `0x10000000` |
| Engine image size | `0x01424000` |
| Engine runtime base (observed) | `0x10000000` (no ASLR relocation) |
| Exe image base / runtime base | `0x400000` / `0x400000` |
| Architecture / toolchain | x86-32, MSVC 8 (VS2005), RTTI intact |

The engine hash **matches** the pinned build of the public decompilation project
(`pablopenna/prototype-decomp`), so its address convention (Ghidra image base
`0x10000000`, RTTI names) applies. The launcher exe hash differs from theirs
(Steam stub variation); the exe is only a launcher, so this does not matter.

Runtime verification is built in: `PrototypeReader::verifyBuild()` hashes the
loaded modules and logs `build: engine MATCHES …` / `SUSPECT`.

## Referenced reconnaissance material

- `github.com/pablopenna/prototype-decomp` — confirms: game code is in
  `prototypeenginef.dll` (not DRM-wrapped), `prototypef.exe` is a launcher, x86,
  RTTI with `proto::`/`engine::`/`content::` namespaces, Ghidra-based behavioral
  verification, addresses tied to the exact build.
- Its `STATE.md` facts we rely on:
  - `EngineService` @ `0x1085eb20` — called every frame; sleeps 100 ms when
    unfocused unless `NoSleepOnLostFocus` or `windowed` launch option is set.
  - `EngineInitialize` @ `0x1085efb0`; `EngineWindowFocus` @ `0x1085e6d0`.
  - `HasOption` @ `0x10848e70`; options table globals; option strings
    `windowed`, `NoSleepOnLostFocus`.
  - `sizeof(math::Vector) == 12` (three floats), inlined everywhere.

## Player/character subsystem (from the engine's own RTTI)

Recovered via `prototype_recon` (MSVC RTTI walk, no offsets guessed):

| Class | Vtable (runtime) | Notes |
| --- | --- | --- |
| `proto::CharacterPedBehaviour` | `0x10E04258` | ped-level behaviour |
| `proto::CharacterMotionBehaviour` | `0x10D95540` | motion |
| `engine::CharacterIntentionBehaviour` | `0x10E87E4C` | intention/input |
| `proto::TransformationBehaviour` | `0x10D9808C`, `0x10D9809C` | powers/disguise state |

Related names found but not yet resolved: `engine::CharacterIntentionInputMap`
(axis/button maps, `PlayerSpaceTranslationMapEntry`), `engine::CharacterSolverBehaviour`,
`engine::BehaviourController`, `proto::PedBehaviour`/`InfectedPedBehaviour`/`CopPedBehaviour`,
motion/combat `proto::fightitems::motion::*` (e.g. `FallAction`, `GroundSlideAction`,
`CharacterJumpAction`, `CharacterSteerAction`), camera `proto::chasecamera`/
`proto::CameraManager`, world transform `engine::world::Location`.

### First live character object found

A runtime scan of class instances found a **single character object with embedded
behaviour sub-objects** (vtable pointers at each object's `+0x00` verify the class):

| Address | First dword | Resolved class |
| --- | --- | --- |
| `0x167686B8` | `0x10D95540` | `proto::CharacterMotionBehaviour` |
| `0x167686D8` | `0x10E87E4C` | `engine::CharacterIntentionBehaviour` |
| `0x167686E8` | `0x10D9808C` | `proto::TransformationBehaviour` |
| `0x167687B8` | `0x10E04258` | `proto::CharacterPedBehaviour` |

This is the strongest anchor so far: a character/actor allocation embeds these
behaviours at increasing offsets. The parent object (and thus the world
transform) is the next target. Transient heap buffers can produce false
positives, so only vtable-verified instances (as above) are trusted.

## Focus / pause

Confirmed path: `EngineService` (`0x1085eb20`) sleeps ~100 ms per frame when the
window is unfocused unless `NoSleepOnLostFocus` or `windowed` is set. This is the
first candidate for keeping Prototype updating while GTA has focus. The reader
already tags `kMercerPaused` when Prototype is not foreground. Not solved yet;
deliberately isolated after a trustworthy focused read exists.

## Tooling added to the bridge

- `prototype_reader.*` — module bases, engine image range, build hash check,
  config file `prototype_headless.ini`, image-base-relative pointer-chain reads
  (all `VirtualQuery`-validated). Emits `source=PROTOTYPE` only when it actually
  reads the game; otherwise the backend stays `SIMULATED`.
- `prototype_recon.*` — RTTI class → vtable resolver + instance scanner; invoked
  once after a configurable delay when `recon=` classes are listed.
- `prototype_headless.ini` (game folder):
  ```ini
  recon=proto::CharacterPedBehaviour,proto::CharacterMotionBehaviour,engine::CharacterIntentionBehaviour,proto::TransformationBehaviour
  recon_delay_ms=8000
  ```

## Next steps (in order)

1. Scan the parent allocation around `0x167686xx` (search for a class vtable at
   the allocation base, and for back-pointers from a behaviour to its owner).
2. Identify the transform by correlating a `math::Vector` (12 bytes) in the
   parent against movement in the running game; confirm it changes as expected.
3. Resolve the player object robustly (a stable global/owner pointer, not a heap
   address), then record `chain`/`pos`/`vel`/`heading` in `prototype_headless.ini`.
4. Only then flip the backend to `PROTOTYPE` and verify the GTA side logs
   `source=PROTOTYPE` and reacts to movement.
5. Solve focus/pause (start with the `NoSleepOnLostFocus` option / `EngineService`
   gate) as an isolated problem.

Reminder: never hardcode the module base; always
`engineBase + (ghidraAddr - 0x10000000)`.

## Update: second runtime pass (reverse RTTI + allocation dump)

- Reverse RTTI now works: a vtable pointer is resolved to its class name
  (`classNameFromVtable`), and instances are only accepted when their first dword
  equals the class vtable (transient heap buffers are tagged `(unverified)`).
- The `Character*Behaviour` instances are **transient**: their addresses differ on
  every run and even within a run (menu/streaming rebuilds the actor). They are
  not yet a stable player anchor.
- A wider allocation dump (`anchor-0x8000 .. +0x2000`) resolved only the
  `TransformationBehaviour` vtables; the `CharacterPedBehaviour` /
  `CharacterIntentionBehaviour` vtables were already gone by dump time - further
  evidence the object is short-lived at the main menu.
- A static-pointer scan of the engine image found a small cluster of globals in
  the engine `.data` (e.g. `0x108BAB44`, `0x108BAB5C`, `0x108BAB74`, `0x108BAB94`,
  spaced `0x18` apart) whose first dword points into the same heap region as the
  character object (`0x16686850`). **Candidate player/manager globals** - to be
  confirmed during gameplay, not assumed.

### Conclusion

The behaviour classes and the per-frame/focus entry points are identified, but a
*stable* player object requires the game to be in **gameplay (story mode)**, where
the player actor persists. The automated menu-time recon cannot produce a
trustworthy transform. The next pass must run with the player spawned, and must
verify a candidate field by moving Mercer and seeing it change - exactly the
behavioral-verification step, not a guess.

### Tooling ready for that pass

- `recon=` in `prototype_headless.ini` lists classes to resolve and scan.
- `dumpVtables` identifies containing objects by reverse RTTI.
- `findPointersInto` finds static references to a heap region (stable-anchor hunt).
- `logInstance` dumps candidate float triples for a found object.

Suggested next run (gameplay): add more player-facing classes to `recon=`
(`proto::PedBehaviour`, `proto::CopPedBehaviour`, `engine::GameObject`,
`engine::world::Location`, `proto::CharacterMotionMessage`) and, on the first
persistent instance, dump it repeatedly while Mercer moves to identify the
position/velocity/heading fields.

## Update: gameplay passes and the limit of dynamic scanning

Three live gameplay passes (player spawned, moving/fighting) added:

- Resolved more classes, including `engine::controller::PlayerInfo`,
  `engine::controller::InputSystem`, `proto::ChaseCamera`, `proto::GameCamera`,
  `engine::CharacterSolverBehaviour`.
- Candidate actor roots were observed: `engine::GameObject` +
  `engine::BehaviourController` pairs; a `GameObject` referenced by both cameras
  (`0x166B6974` in one run).
- A camera/PlayerInfo reference dump produced a suspiciously regular table
  (`0x20`-spaced entries, class names cycling: CharacterPedBehaviour, InputSystem,
  PlayerInfo, TransformationBehaviour, ...). That is a **type/registry block, not
  a live actor**: 0x20-byte "objects" cannot be these classes, and the same scan
  found 0 candidates on every subsequent pass.

### Conclusion: dynamic vtable scanning is not a reliable locator

`first dword == vtable` is necessary but **not sufficient** to identify a live
object; heap buffers and registries routinely contain vtable pointers, producing
false positives (e.g. `PlayerInfo x52`, `GameObject x98`). Persistent addresses
that look like a result are often transient buffers, and genuine actors move.

**The player/transform must be located by static analysis, not by scanning.**
The correct next step is the decompilation project's own methodology:

1. In Ghidra (image base `0x10000000`, pinned build `d331be20...`), find the
   player's global / the controller that owns it. Strong candidates to start
   from: `engine::controller::PlayerInfo`, `engine::BehaviourController`,
   `proto::CharacterSolverBehaviour`, and the strings/asserts near them.
2. Recover the transform offset from the player object (a `math::Vector`, 12
   bytes) and a stable pointer/global to that object.
3. Record `base`/`chain`/`pos`/`vel`/`heading` in `prototype_headless.ini`
   (module-relative; runtime resolves `engineBase + (ghidraAddr - 0x10000000)`).
4. Verify behaviorally: move Mercer, confirm the values change and the backend
   flips to `source=PROTOTYPE`, then confirm GTA receives them.

The recon tooling (`prototype_recon.*`) remains useful for *verifying* a
hypothesis once Ghidra yields an address (resolve vtable/class, read fields), but
it will not be used as a blind locator again.

## Static analysis pass (Capstone, no Ghidra)

Ghidra/WSL/JDK were unavailable here, so a lightweight static analyzer was
written instead: `tools/static_re.py` (capstone + pefile). It resolves a class's
MSVC RTTI to its vtable, finds vtable references (constructor sites), finds
`call`/`jmp` callers, and disassembles around addresses. Its output matched the
runtime vtables exactly, validating the approach.

Findings (Ghidra addresses, image base `0x10000000`):

| Item | Address | Notes |
| --- | --- | --- |
| `engine::controller::PlayerInfo` vtable | `0x10E78AF0` | |
| `PlayerInfo::PlayerInfo()` | `0x108A19C0` | `mov [ecx], 0x10E78AF0; call 0x108A1990; ret` |
| `PlayerInfo` factory | `0x108A19F0` | `push 0x20; call operator new; jmp ctor` → **sizeof == 0x20** |
| `engine::GameObject` vtable | `0x10E686C0` | matches runtime |
| `GameObject::GameObject()` | `0x107E1670` | sets base vtable then GameObject; `lea ecx,[esi+0x20]; call 0x1083AAA0` |
| `engine::BehaviourController` ctor | `0x1083AAA0` | embedded at GameObject `+0x20` |
| `proto::CharacterPedBehaviour` vtable | `0x10E04258` | matches runtime |

`PlayerInfo` is only 0x20 bytes — a controller record, not the actor. `GameObject`
is the actor root and embeds `BehaviourController` at `+0x20`; its ctor zeroes
`+4..+0x1c`, so the world transform is set later / lives in a derived part.

### Next static steps

1. Find the **player global / spawn path**: follow the two direct callers of the
   GameObject ctor (`0x107EED80`, `0x108D7720`) and the `PlayerInfo` factory
   callers to the manager that stores the player pointer in a global.
2. Identify the **transform offset** in the player GameObject (or its derived
   object) by finding the code that integrates position (reads/writes a
   `math::Vector`), and confirm it against the camera target.
3. Wire `prototype_headless.ini` and verify behaviorally.

Usage: `python tools/static_re.py <proto::Class> ...` or
`--callers 0xADDR` or `--disasm 0xADDR [before]`.

## Ghidra installed and analysis complete

Ghidra 12.1.4 + Temurin JDK 21 were installed natively (no WSL needed; Ghidra
runs on Windows). The pinned `prototypeenginef.dll` was imported and fully
auto-analyzed (1201 s). Ghidra recovered symbols from RTTI.

Project: `ghidra-tools\projects\ProtoTest` (import of the DLL copy).

Decompiled facts (Ghidra addresses):

- `engine::GameObject::GameObject()` @ `0x107E1670`:
  `*this = content::LoadObject::vftable; ... *this = engine::GameObject::vftable;`
  `0x1083AAA0(this)` (BehaviourController ctor); **sizeof 0x60**.
- GameObject factories: `0x107EED60` and `0x108D7710` (`alloc(0x60)` -> ctor);
  `0x108D7710` is stored in a table at `0x10E800BC`.
- `engine::controller::PlayerInfo::PlayerInfo()` @ `0x108A19C0`;
  factory `0x108A19F0` (`alloc(0x20)`), factory pointer stored at `0x10E684A0`.

Scripts: `ghidra-tools\scripts\Query.java` (decompiles targets + lists refs).
Run: `run_query.cmd` (Java scripts work; Ghidra 12 needs PyGhidra for `.py`).

### Next Ghidra queries

1. Find the **player actor / transform**: decompile the `GameObject` vtable
   methods (`0x10E686C0`) and the camera methods; find the function that reads a
   `math::Vector` (12 bytes) from the player and hands it to the camera/target.
2. Find where the player `GameObject` pointer is stored (a global) by following
   the GameObject factories' callers and looking for a store into `.data`
   (`0x112xxxxx`/`0x113xxxxx` range).
3. Once a stable pointer + transform offset exist, wire `prototype_headless.ini`
   and verify `source=PROTOTYPE`.

## Ghidra query log (decompiled symbols)

- `engine::GameObject::GameObject()` sets `content::LoadObject::vftable` then
  `engine::GameObject::vftable`; size 0x60; `0x1083AAA0(this)` = BehaviourController.
- GameObject factories `0x107EED60` / `0x108D7710` (used by camera/other spawners,
  e.g. `0x1032C740` builds `"Cinematographer%d"`).
- `engine::controller::PlayerInfo` @ 0x108A19C0 / factory 0x108A19F0 (0x20 bytes);
  `0x10888C10` is a PlayerInfo load/apply routine (switch over a stream), it walks
  `0x108441E0()+0x94 -> +0x18` array of `0x38`-stride entries and touches `+0x2C0`.
- Globals: `0x108441E0() -> 0x1130E738`, `0x107DF530() -> 0x11283290`.
  However `0x1130E738` turned out to back an `engine::ExceptionManager`/console
  subsystem (callers are exception/console managers), **not the player**.
- `engine::world::Location` vtable methods are refcount/copy/update helpers, not a
  position getter.

## Breakthrough: the GameObject world transform

Ghidra symbol search + decompilation recovered the transform path:

- `engine::GameObject` vtable `0x10E686C0`, slot `[5]` (`0x107E1A00`) does
  `__RTDynamicCast(<looked-up attribute>, 0, &engine::BaseAttribute::RTTI_Type_Descriptor,
   &engine::Attribute<math::Matrix>::RTTI_Type_Descriptor, 0)` and stores the result at
  **GameObject + 0x1C**.
- `engine::Attribute<math::Matrix>` vtable `0x10DE25C4`; its constructor
  (`0x1028AB90`) writes `[0]=vftable`, `[1..0x10]` = **64-byte `math::Matrix` at
  attribute + 0x04** (initialised from the identity globals `0x111BB9E0..1C`).
- `engine::Attribute<math::Vector>` vtable `0x10E2AC94`; ctor writes `[1..3]` =
  **12-byte `math::Vector` at attribute + 0x04**.
- Strings: `MatrixAttribute` @ `0x10E73FC4`, `VectorAttribute` @ `0x10E73F9C`.

So the chain to a world position is:

```
player GameObject          (need the pointer - last missing piece)
  + 0x1C -> Attribute<math::Matrix>*
       [0]      = vtable 0x10DE25C4   (validates it is really a matrix attribute)
       [1..0x10]= math::Matrix (64 B) = the world transform
                  -> translation = one row/column of that matrix
```

`0x10DE25C4` is a second, independent vtable check on top of the GameObject vtable,
which makes runtime identification far more reliable than a single-vtable scan.

### Runtime validation plan (next)

1. Extend the recon scan: for each verified GameObject instance, read `+0x1C`, and
   accept it only if `*(attr) == (engineBase + (0x10DE25C4 - 0x10000000))`. Log the
   matrix translation candidates (both `+0x3C/+0x40/+0x44` and `+0x18/+0x28/+0x38`
   rows of the 64-byte matrix, since row/column-major is not yet known).
2. Watch those across scans while moving Mercer; the player is the object whose
   translation changes continuously, stays put when stationary, and sits near the
   camera.
3. Only then record the pointer/chain and field offsets; do not put anything in
   `prototype_headless.ini` until validated against movement.

Still missing: a stable **pointer to the player GameObject** (global or getter).
Candidates to follow next: the `0x2C8`-stride character-record array
(`0x107DFED0` indexes `manager+0x1C`, pointer at record`+0x2C0`), and
`engine::controller::PlayerInfo`.

## Runtime transform validation (double-vtable) — results

The scan enumerated **73–96 GameObjects with a valid `Attribute<math::Matrix>`**
(GameObject vtable + attribute vtable both matched), proving the transform
mechanism is real. Two concrete facts:

- Translation lives in the **last row** of the 64-byte matrix:
  `m[12], m[13], m[14]` (`col = m[3],m[7],m[11]` was `(0,0,0)` for every object).
- Values look like world coordinates (e.g. `row=(-220.0, 30.2, -276.0)`).

**Blocker found:** tracking by heap address is unreliable. Across ~15 s scans the
same address often reports deltas of 200–700 units, which is address **reuse from
object pooling**, not movement. So we cannot yet say "this address is Mercer" —
no stable identity.

Conclusion: the transform representation is recovered and readable, but the
**player GameObject pointer is still unverified**. Per the validation rules, no
candidate is being written to `prototype_headless.ini`.

Next step (stable identity): obtain a persistent pointer to the player from
Ghidra — most promising is the `0x2C8`-stride character-record array reached from
a real manager (`record+0x2C0`), or a `PlayerInfo`/camera target that stores the
player GameObject. With a stable pointer, `GameObject+0x1C -> attr -> matrix+0x30`
gives the verified position.

## PoiManager hypothesis — tested and rejected

`0x100B7690(i)` = `0x1130D31C + i*0xE0` (from `poimanager.hpp`). At runtime the
global is stable (`array=0x0B00B284 count=2`), but dumping both records shows
almost all-sentinel contents (`0x0000FFFF`, `0`, `0xFFFFFFFF`) and **no pointer to
a GameObject** (no vtable-class links). Conclusion: this array is a streaming/POI
table, **not** the local player's controlled object. Rejected as the player anchor.

(For reference the earlier `engine::controller::PlayerInfo` vtable scan resolved
real PlayerInfo objects at e.g. `0x0980A7F0..0x09812DF0` with cross-references at
stride `0x20`, but no link to a GameObject transform either.)

### Where we are, precisely

- **Recovered and verified statically:** GameObject world-transform mechanism
  (`GameObject+0x1C -> Attribute<math::Matrix>` vtable `0x10DE25C4`, matrix at
  `+0x04`, translation in the **last row** `m[12],m[13],m[14]`). Confirmed at
  runtime: 72–96 GameObjects expose a valid matrix attribute.
- **Not yet found:** a *stable, persistent pointer to the player GameObject.*
  Blind heap-address tracking is invalid (pooling/reuse), and the PoiManager and
  PlayerInfo leads do not carry the GameObject pointer.
- **No offsets wired** into `prototype_headless.ini`; backend remains `SIMULATED`.

### Most promising next step

Find the code that **sets the controlled object** (`0x10826330`, called by
`0x108265B0` "PushControlledObject") or the **camera target** — both should
reference the player GameObject directly, giving a stable pointer. Alternatively,
identify the active `proto::ChaseCamera` instance and read its target.

## Controlled-object path — resolved but transform is LOCAL

Reverse engineering completed the controlled-object relationship:

- `0x100B77B0`: the player record holds a **GameObject handle** at `+0x20`
  (u16 index, u16 generation).
- Handle table `0x1128348C`: `entry = { GameObject* ptr (+0x00), u16 gen (+0x04) }`.
- `0x10826330(oldHandle, newHandle)` looks up `0x1128348C + index*8` and
  asserts "Expecting valid GameObject" — so this is a genuine GameObject* path.
- `0x108265B0`/`0x10826660` push/pop handles on the record's
  ControlledObjectStack.

Runtime read of the full chain:
```
0x1130D31C (PoiManager array)          -> record (8 bytes/handle)
record + 0x20 (index,gen)                -> 0x1128348C + index*8
  -> GameObject*                         (stable, engine-owned identity)
GameObject + 0x1C -> Attribute<math::Matrix> -> matrix + 0x04
```

> **CORRECTION (later session): the `record + 0x20` handle is bogus.** `record+0x20`
> lies inside the first `WorldStreamerPOI` entry (a cached float). The real
> controlled handle is on the `engine::SimulationDriver` singleton at `+0x20`
> (`0x1130DFE4`, vtable `0x10E77B20`), with the PoiManager player index at
> `+0x10`. See the "Note on the handle generation" and "BREAKTHROUGH" sections at
> the end of this file.


**Problem found:** for the player handle (`idx=0 gen=0`) the resolved GameObject
(`0x09838F30`) reports `m[12..14] = (0,0,0)`. Across the whole handle table almost
every object reports `(0,0,0)` or a single non-zero axis (e.g. `(0, 4.82, 0)`).
Only one static object had a full coordinate triple. Therefore the
`Attribute<math::Matrix>` at `GameObject+0x1C` is a **local/relative transform,
not the world position** — the world transform is composed from the parent chain
(and/or lives in the render `Drawable`), which is why we never see a moving world
position here.

### Corrected target for the first real slice

We need the **composed world transform**, not the local attribute matrix. Best
leads: the render `Drawable`/`engine::render::RenderEvent2<Drawable,Matrix>` world
matrix, or the `fight::PropertyVector<engine::SetTransformAttributeTrack>` that
writes the transform (to see the coordinate space). Confirm by checking the
matrix's translation changes with Mercer's world movement.

### State

- GameObject identity via the handle table is **stable and engine-owned** (good).
- The transform attribute is **local**, so `GameObject+0x1C -> m[12..14]` is **not**
  the verified world position. No offsets wired; backend remains `SIMULATED`.

## World matrix: where the position actually lives

- `0x107ECC40` constructs `engine::render::RenderEvent2<Drawable, math::Matrix>`
  (vtable `0x10E694C4`) from a Drawable + a caller-supplied 64-byte matrix.
- `0x107ED9B0(drawable, worldMatrix)` copies a 64-byte matrix (`arg2`) and
  broadcasts the event to render listeners. **This is the composed world matrix.**
- The broadcast has **many callers** (`0x10820EB0`, `0x102CF2A0`,
  `0x102D34A0`, `0x103E9C30`, `0x10820830`, `0x1081C260`, …), i.e. it is the
  general render path, not player-specific. The world position is the matrix
  passed here, or the matrix stored on the `pure3d::Drawable`.

Next target: read the `pure3d::Drawable` world matrix directly (the Drawable owned
by the player GameObject), or hook `0x107ED9B0` / `0x107ECC40`, filter for the
player's Drawable, and read the 64-byte matrix (`+0x30 = m[12..14]`). This is a
larger slice than the local attribute.

## Temporary runtime hook on 0x107ED9B0 — results

Implemented a 6-byte inline detour on `0x107ED9B0` (`push esi; sub esp,40;
mov eax,esp`) with a trampoline (`prototype_hook.cpp`). The controlled GameObject
is re-resolved every call from `0x1130D31C -> record+0x20 handle ->
0x1128348C` (recreation-safe by construction).

Outcome:
- The detour **works** — no crash. It captures the **64-byte world matrix** for
  every render broadcast; values are plausible world coordinates.
- A **mover detector** (per captured id, log when xyz delta > 0.5) found ~1562
  moving samples. One id (`0x0333241F`) traced a smooth continuous walking path
  (`(-56.8,30.9,202) -> (-91.3,54.2,254)`), and others moved smoothly too.
- **However**, the identifier we can extract from `thisPtr` is not a clean
  `Drawable*` (values unaligned), and the cross-reference test against the
  controlled GameObject (`go`) matched **0** times. So we have world matrices and
  movers, but **we have not proven which mover is the player.**

Conclusion: the world-matrix path is real and readable, but the
**GameObject -> Drawable link is still missing**, so identity is unproven. Per the
rules, nothing is wired; backend remains `SIMULATED`.

Next: find the GameObject -> Drawable (render component) offset in Ghidra (or
which field of the controlled GameObject references the Drawable), then filter
`0x107ED9B0` calls by that Drawable. That closes the identity. Only then wire.

Note: `0x107ED9B0(this, worldMatrix)`: `this` is a holder whose relation to the
Drawable is not yet clear; the decompilation showed `0x107ECC40(&0x107E8380,
*arg1, <matrix>)` — the Drawable/holder distinction needs one more Ghidra pass.


The reader must **never cache a GameObject heap pointer**. Each read must
re-resolve the chain:

```
0x1130D31C (PoiManager array, stable global)
  -> record[playerIndex]
  -> handle at record+0x20 (u16 index, u16 gen)
  -> 0x1128348C + index*8  { GameObject* (+0x00), u16 gen (+0x04) }
  -> GameObject*
```

Because the record/table are stable globals and the handle is re-read every frame,
a recreated player (new game / load save / respawn) is picked up automatically as
soon as the record's handle is updated. The generation counter guards against
stale/reused slots. Tests to run once the position is wired:

1. new game, 2. load save, 3. respawn/death, 4. verify the resolved GameObject* and
   position both recover (and that a stale pointer is never used).

## BREAKTHROUGH: GameObject -> Drawable -> world matrix

The missing `GameObject -> Drawable` link is found. Method: follow the script
binding `go_SetDrawable` (string `0x10de38f4`, handler `0x1028B800`), which is a
`content::LoadObject` typed-attribute op on the GameObject.

### GameObject attribute layout (`0x107E0C00`)

`0x107E0C00(this=GameObject, name)` is the attribute getter:
- inline array: `[go+0x08 .. go+0x0C)`, entries stride `0x10`
- overflow list at `*(go+0x18)` -> `[list .. list+4)`, same stride
- entry: `{ u64 core::Name key @ +0x00, attribute-object ptr @ +0x08 }`
- match = `0x10061F10` = 8-byte equality (dword0 == dword0 && dword1 == dword1)
- returns `entry+0x08` (a `BaseAttribute*`)

`engine::GameObject` vtable slot `[5]` `0x107E1A00` uses this with the Matrix
attribute name `0x11283510`, RTDynamicCasts to `Attribute<Matrix>`, and stores it
at `go+0x1C` (this is why the local matrix is `go+0x1C -> +0x04`).

### The Drawable

`go_SetDrawable` calls `0x107E0C00(go, &0x112834C8)`; the returned
`Attribute<Drawable>* + 0x04` is the `engine::render::Drawable*`
(`0x1004AB6A` is just a thunk to `0x10061F10`; the name key is 8 bytes, so the
statically-initialised bytes at `0x112834C8` are a `core::Name` hash, not a
string).

### Render broadcast identity

Raw `0x107ED9B0`:
```
push esi; sub esp,0x40; mov eax,esp
...
mov ecx,[esp+0x50]        ; matrix source (stack arg)
call memcpy(dest, matrix, 0x40)
mov edx,[esi]             ; esi = ECX (this) -> *this
push edx                  ; = engine::render::Drawable*
push 0x107e8380
call 0x107ECC40         ; RenderEvent2<Drawable,Matrix>
```
So **`*(uint32*)thisPtr` in the hook is the Drawable***. Also confirmed by the
player-path caller `0x102DA3A0`: `this = [esi+0x1C]` (a `RenderBehaviour`'s
Drawable slot), matrix source = `[([esi+4]+0x1C)]+4` (the GameObject's
`Attribute<Matrix>` payload).

### Consequence

Full verified-by-construction chain:
```
controlled GameObject*
  0x107E0C00(go, 0x112834C8) -> Attribute<Drawable>*  -> [+4] Drawable*
render hook: if (*(uint32*)thisPtr == Drawable*) capture m[12..14]
```

Implemented in `prototype_hook.cpp` (`refreshPlayers()` +
`HookedWorldMatrix`), consumed via `hook::playerPosition`. Backend still
`SIMULATED`; enable with `player_capture=1` only after behavioural verification.

### Note on the handle generation (INVESTIGATED, engine rule not a bug)

Last live log showed `player0 handle idx=0 gen=0` but `handle[0] gen=1`. This was
investigated to a conclusion:

- **Decoding is correct.** A controlled-object handle is a 32-bit
  `(generation << 16) | index`. `0x100B77B0` reads index as `word[rec+0x20]` and
  generation as `word[rec+0x22]`; `0x10896E40` reads the whole dword at `rec+0x20`
  then does `shr eax,0x10` for the generation. Both agree.
- **Generation equality is a real engine invariant**, enforced in at least:
  `0x100B77B0` (push), `0x100B7840` (pop), `0x10826330` (control-changed
  broadcast, `engine::PlayerControlChangedMessage`), `0x10896E40` (per-frame
  resolver), and the `go_PlayerTeleport` script handler (`0x10285DD0`).
- **Therefore a mismatch means the object is stale by the engine's own rule.**
  Falling back to the slot index would hand us a GameObject the engine itself
  refuses to use. That fallback was wrong and has been removed.
- **Real cause:** we read only PoiManager record index 0. The record array has
  `sMaxPlayers` entries (`0x1130D318`); the live controlled object is the record
  whose active handle passes the check, and `0x10896E40` shows the engine also
  falls back to the record's **ControlledObjectStack top** when `+0x20` is stale.

Record layout (`poimanager.hpp`, stride `0xE0`):

| Offset | Meaning |
| --- | --- |
| `+0x00..0x0C` | ControlledObjectStack slots 0..3 (handles) |
| `+0x10` | ControlledObjectStackIndex (count) |
| `+0x1C` | playerIndex (set from `0x107F2800(GameObject)`) |
| `+0x20` | active controlled handle `(gen<<16)|index` |
| `+0xD4` | WorldStreamerPOIStackIndex |

### Implemented resolver (engine-faithful)

`prototype_hook.cpp` now:
1. scans records `i in [0, 0x1130D318)`;
2. tries `record[i]+0x20` with the gen+non-null check;
3. else tries the ControlledObjectStack top `record[(count-1)*4]` (mirrors
   `0x10896E40`);
4. returns the first GameObject that passes the engine's rule, else 0.

It logs `[hook] record[i] handle=... (i=.. g=..) -> obj=...` on change, so the next
live run will show which record is the local player. If none validate, the next
step is to find the owning object of `0x10896E40` (its `+0x20` handle, `+0x10`
record index, `+0x14` transform) rather than the PoiManager records.

## SOLUTION (live-verified): ChaseCamera follow target

The Drawable route and the PoiManager/SimulationDriver handle routes all failed to
identify the **character's** position (characters have no `Attribute<Drawable>`;
the controlled handle is not where the checkpoint assumed). The working source:

- There is exactly **one** `proto::ChaseCamera` instance (vtable `0x10DF29A4`).
  Found live by scanning committed private memory for that vtable (skip the engine
  image). It is created per session, so re-scan if it is lost.
- The camera's **follow target** is a `Vec3` at `camera + 0xE4` (also copied to
  `+0x118/+0x124/+0x13C/+0x16C/+0x190/+0x23C`; `+0x1EC` is the camera position,
  a few units behind). Live sampling showed it drop from the main-menu height
  (y~154) to the character (y~35) and follow running (z -416 -> -553) with
  ~13-unit y swings during jumps.
- `prototype_hook.cpp` now scans/locates the camera, reads `+0xE4`, and exposes it
  via `hook::playerPosition()`. `player_capture=1` -> `source=PROTOTYPE`.

Caveats / next:
- `+0xE4` is chest/head height; subtract ~14 (or a configurable offset) for feet.
- The camera-focus is a smoothed follow target, so it lags the character slightly;
  diffing gives a usable velocity but exact character-object reads would be better.
- The character's own object is a `proto::Character*` whose behaviours were found
  in memory (`CharacterMotionBehaviour/IntentionBehaviour/TransformationBehaviour`
  cluster), but no stable parent transform offset was pinned this session.

## Gameplay bootstrap recon: the menu -> Load Game path (Ghidra, image base 0x10000000)

Goal: land directly in gameplay (the Universal Modder `passthrough` equivalent) without
manual menu navigation. Method: static RE of `Load Game -> Game 2`, then (planned)
logging-only instrumentation.

### Recovered classes / vtables (Ghidra names recovered from RTTI)

| Symbol | Address | Notes |
| --- | --- | --- |
| `proto::FrontEndState::vftable` | `0x10E18BE0` | ctor `0x104DDA20`; `[0]` enter `0x104DD060` (via thunk `0x10024726`); `[1]` exit `0x104DD3C0` (via `0x10030959`) |
| `proto::InGameState::vftable` | `0x10E1A7E8` | ctor `0x104E51E0`; `[0]` enter `0x104E5250`; `[1]` exit `0x104E5E30` |
| `engine::GameState::vftable` | `0x10E6F1D4` | base state; ctor `0x108366D0` |
| `engine::GameStateRequest::vftable` | `0x10E6F234` | request record; `[0]` `0x108390F0` |
| `proto::SaveGameManager::vftable` | `0x10E099BC` | ctor `0x10487C30`; getter `0x1047F920` -> singleton |
| SaveGameManager singleton | `0x1126B474` | set by ctor `0x10487C30` |

`0x104DD060` (FrontEnd enter) loads `art/hud/fe_frontend.p3d`, runs the legal/logo/bootup
movie path (options `NoMovie`, `MissionSelect`, `NoBootup`, `FERenderTest`), and starts the
"Frontend Task". `0x104E5250` (InGame enter) does the full gameplay bring-up: HUD
(`art/hud/protohud.gfx`), startup art (`art/startup*.p3d`), `FE_ingame.p3d`, the world/level
package loads (`startup_effects`, `pedestrianShared`, `vehicleShared`, `Soldier`,
`meta_FreeRoamEvents`, `%s_midground`, `%s_props`, `Prototype_%d`, ...), then starts
"InGame Realtime/Simulation Tasks". It reads game-data globals `0x1126E548`/`0x1126E568`.

### GameFlow state machine (`engine::GameFlow*`, 0x10836xxx-0x10839xxx)

- `0x10837D00` = **GameFlow init** (called from `0x1085F158`, inside `EngineInitialize`).
  Allocates the state descriptor array `0x1130DFC8` (stride `0x20`), the state stack
  `0x1130DFD0` (stride `0x28`) with count `0x1130DFD4`, the request queue
  `0x1130DFB8` (stride `0x18`), and registers `gameflow_Pause/Unpause/SingleStep/IsPaused/
  TickRate/TimeDilation/EnableHardPause`.
- `0x108389D0(target, a, b, c)` = **request a state**: builds a `GameStateRequest{vftable,
  target, payload, flags}` and inserts it into the priority-ordered queue `0x1130DFB8`.
- `0x10838B40(target, a, b)` = wrapper -> `0x108389D0(target,a,b,0)`. Callers include
  `EngineService` (`0x1085EB37`, with `(0,2,0)`), `EngineWindowFocus` (`0x1085E7CE`),
  FrontEndState (`0x104DD5D9`), **SaveGameManager (`0x1047FE8B`)**, InGameState
  (`0x104E25A5`, `0x104E25E3`, `0x104E4916`).
- `0x10838340` = **commit**: pops the queue, sets the current state id `0x111C6494` and
  payload globals `0x111C649x`, then switches the task (`0x108C7750`).
- `0x108373B0(id)` = state status (`0` invalid, `2`/`3` loading, `4` queued, `5` done,
  `1` ok); `0x10836AE0(flags)` = set flags on the current state; `0x10837560` = tick the
  current state.

### State ids observed (need dynamic confirmation)

- `0x1047FE40` (SaveGameManager region) requests **state 2** (`0x10838B40(2,0,0)`), after
  `0x10838B80(1..2,0,0)` and status checks on ids 1/2.
- `0x104E2540`: if option `Level` is set -> loads a level then requests **state 2**;
  option `Replay` similar; otherwise requests **state 3** with payload `2`
  (`0x10838B40(3,2,0)`).
- FrontEndState `0x104DD530` (attract/bootup movie done) -> requests **state 2**.
- The InGame/ FrontEnd factories (`0x104E18F0`/`0x104E1920`) are dispatched indirectly
  (thunks `0x1002E479`/`0x100324D4` have no static callers/xrefs), so id->state mapping could
  not be resolved statically; needs runtime logging.

### HasOption helpers
`0x10848E70(name)` -> bool (HasOption); `0x10848EE0(name)` -> int (option value / `Level`
payload). Options seen in the boot paths: `NoMovie`, `MissionSelect`, `NoBootup`,
`FERenderTest`, `Level`, `Replay`, `SimpleShaders`.

### Candidate smallest stable entry point
`0x10838B40(inGameStateId, payloadA, payloadB)` - the same pure state-request the engine
itself uses - invoked after engine/frontend init, with the save-slot loaded first via the
SaveGameManager. The exact `inGameStateId` and the save payload must be confirmed by
instrumentation.

### Planned instrumentation (logging only, no unknown calls yet)
1. `prototype_bootstrap.txt` (0 = normal, 1 = bootstrap) gate, default 0.
2. Inline-detour (log + pass through): `0x10838B40`, `0x10838340`, `0x108389D0`,
   FrontEnd/InGame enter+exit, and the SaveGameManager ctor/getter; log the state id,
   payloads, and the caller return address (RVA).
3. User performs a manual `Load Game -> Game 2`; capture the exact request id + payload and
   the save-load function that fires first.
4. Only then implement the guarded direct call (or script-function invocation) and validate
   against a manual load (handle, level identity, streaming, camera, render manager, position,
   save flags).

### Dynamic capture (logging hooks, manual `Load Game -> Game 2`) - DONE

Added logging-only inline detours (in `prototype_hook.cpp`):
- `0x10838B40` (state request): logs `id`, `a`, `b`, caller RVA. PatchLen 5
  (`push esi; mov esi,[esp+8]`).
- `0x10838340` (state commit): calls the original, then reads `0x111C6494`. PatchLen **7**
  (`push esi; mov esi,[0x1130dfb8]`) - a 6-byte patch CRASHED the game (wild jump
  `0x24a80001`); always decode the full prologue instructions.

Captured `[boot]` sequence during a manual load:
```
stateRequest id=4 a=2 b=0  caller=+0x875D1E   -> stateCommit id=4   (FrontEnd menu)
stateRequest id=5 a=1 b=.. caller=+0x8E3F34   -> stateCommit id=5   (intermediate)
stateRequest id=5 a=0 b=.. caller=+0x838D99   -> stateCommit id=5
... (id 5 churn) ...
stateCommit id=4
stateRequest id=2 a=0 b=0  caller=+0x47FEBC   -> stateCommit id=2   (GAMEPLAY)
```
After the `id=2` commit the guest player read goes valid (`pos=(9.1,34.2,-0.8)`), i.e. Mercer
spawned. Confirmed mapping: **InGameState = state id 2**, FrontEnd = 4, 5 = intermediate.
The `id=2` request comes from `0x1047FE94` (SaveGameManager helper: if `0x108373B0(2)==5`
then `0x10838B80(2)` + `0x10838B40(2,0,0)`); `0x1047FE40` is the sibling helper. Both are
reached indirectly (caller `0x1047FE40` = thunk `0x10040089`), i.e. via the script/reflection
binding (`sgm_LoadGame`), so the exact save-file read + `sgm_LoadGame` C++ method still needs a
dedicated pass.

**Bootstrap candidate:** after the frontend is up, request the InGameState with
`0x10838B40(2, 0, 0)` (the same call the load helper makes). Open question: whether the save
data (level + spawn) is loaded separately before that request (likely via `sgm_LoadGame`); if
so, the bootstrap must invoke that too (or use a dedicated passthrough save that is the
default). Next: implement the `prototype_bootstrap.txt`-gated guarded call and test.

### Script bindings + sgm_LoadGame handler (2026-10-04)

The SaveGameManager script bindings are registered by `0x10487380` (a block of
`push <name-string>; push context; call 0x10801d50` / `call 0x10043cf2`). Mapping:
- `sgm_LoadGame` (str `0x10E099A8`) -> handler thunk `0x1001C792` -> **`0x1047FD20`**.
- `sgm_RestartGame` (`0x10E09920`) -> `0x10040089` -> `0x1047FE40` (the state-2 helper).
- `sgm_NewGameFromExistingSlot` (`0x10E09984`) -> constructed Method (func `0x1001721F`).
- `sgm_SaveGame` -> `0x100355E4`; `sgm_AutoSave` -> `0x10029D89`;
  `sgm_LoadCheckpoint` -> `0x1003BCAF`; `sgm_QuerySaveData` -> `0x10018575`.
`0x1047FD20` (`__thiscall`, `this`=SaveGameManager) is small: it checks `this+4`, reads a
value from the player context (`0x108441E0()+0x78 -> +0x14`) into `this+0x18`, sets
`this+4=1`, `this+0x1C=2`, else clears `this+8` - i.e. it starts an (async, multi-step) load;
it is NOT the whole file read.

Bootstrap status: requesting state 2 alone (via the guarded `0x10838B40(2,0,0)`) did not spawn
Mercer - the engine itself also requests state 2 on boot (`+0x47FEBC`) and ends at `pos=0`
(state 1) without a save selection. So the save-load must run first. NEXT: confirm/hook
`0x1047FD20` (and the save read) during a manual load, then drive it from the bootstrap.

### DEV MENU / free-roam direct-level path recon (2026-10-04, session 4)

External lead (community, Steam guide "PROTOTYPE DEBUG MENU"): hex-edit `prototypeenginef.dll`
and replace the bytes `RAD_FINAL` (`52 41 44 5F 46 49 4E 41 4C`) with `RAD_RELEASE`
(`52 41 44 5F 52 45 4C 45 41 53 45`). Afterwards the main menu gains a `DEV MENU` item
(mission select + free-roam modes: no-military / empty map / zombies) and tilde opens a debug
menu while paused. Verified against the pinned build:

- `RAD_FINAL` string at VA **0x10E0F3AC**; returned by the build-type getter
  `mov eax,0x10E0F3AC; ret` at **0x104B0930** (called via thunk `0x10012EB8`) and
  **0x108E1C90**.
- `RAD_RELEASE`/`RAD_TUNE`/`RAD_DEBUG` strings at 0x10E2E1E0/0x10E2E1EC/0x10E2E1F8; registered
  as `core::Name`s in `0x10D66400`. `RAD_WIN32` at 0x10E6B02C is used by the platform init
  `0x10803F60`. => the hex patch changes the detected build type, enabling dev features.
- args.txt options are a *different* mechanism: `FrontEndState::Enter` **0x104DD060** reads
  `HasOption` (`0x10848E70`) for `DEVMENU`, `MissionSelect`, `NoMovie`, `NoBootup`, `START`,
  `Demo`, `LEGAL`, `FETransient`, `FERenderTest` and sets `FrontEndState+0x5C/0x5D/0x5E`.
  `DEVMENU` in args.txt changed the boot state chain (5->4->2->1) but showed **no** main-menu dev
  menu (so `DEVMENU` != the build-type gate).

Save-free level launcher:
- **0x104E2540** (thunk `0x10044B84`; called at `0x104E3A78` by the FE play handler, which
  builds a UI then calls it): `0x10848EE0("Level")`; if a `Level` config exists it calls
  `0x1004CA19(level, 1, "DevSelect")` and then **`0x10838B40(2,0,0)`** -> InGame state 2,
  with NO `sgm_LoadGame`. If no `Level`, it checks `"Replay"` else requests state 3.
  This is the direct gameplay entry the bootstrap wants.
- Mission/level registry: **128 * 0x60 bytes at 0x1109D158** (end 0x110A0158), runtime-populated.
  **0x104E04C0(index)** (table at 0x1109D158, stride 0x60) sets `"DevSelect"`=1 on entry
  `index`; the index is the dev/mission-select. Entry layout observed live: `+0x00` name string,
  `+0x20` world string. Live names: Infected_Test, Millitary_Test, MissionPackage_Test, NIS_Test,
  PropTest_1..10, Specialist, Test_Matt, Test_Props1..3, autotester, brian_test, c18m01, c50m03,
  empty_e3, manhattanTest, manhattanTest_mini, test_cwinder, test_dennis, test_oa,
  e01m00..e11m00; worlds `manhattan`, `manhattan_mini`, `minimal`, `loco_test_bed`.
- Free-roam "modes" are debug console ops (`ai_SetEnable/DisableMilitaryAmbientsDelay`,
  `amb_RemoveMilitaryVolume`, ...) layered on a free-roam level, not table entries.
- `GAMEFLOW_QuitToFreeRoam` (0x10E0F4EC), `fe_PostFreeRoam` (0x10E0FB10), `FRE_enterFreeRoam`
  (0x10E293D8), `FRE_enterMission` (0x10E293C4), `fre_SetFreeRoamState` (0x10E29FA0) are the
  free-roam scripting commands (registered near 0x1058D200 / 0x1058AEE0).

STATUS: recon only - nothing patched. Runtime `DEVMENU` test done (no menu). NEXT: enable via an
in-memory build-type patch from the injected DLL, capture the dev-menu free-roam launch chain
with the existing GameFlow/SaveGameManager hooks, and compare against manual `Load Game -> Game 2`.

### RESULT: save-free bootstrap via args.txt `Level=` + `NoFELoadingPrompt` (2026-10-04, session 4)

The DEV MENU is not needed. Two args.txt options give a fully automatic, save-free gameplay
start:
- **`Level=<name>`**: `0x10848EE0("Level")` (GetOption) returns the value text from args.txt;
  the FE start handler **`0x104E3840`** (thunk `0x10036813`, vtable ptr `.rdata:0x10E19CD4`)
  calls **`0x104E2540`** which validates `<name>` against the mission table via
  **`0x104DF950`** (strcmp against entries at `0x1109D158`, stride `0x60`, count from
  `0x110A0158`; returns 1 on match) and, on success, sets `"DevSelect"` (via `0x104DEEC0`) and
  requests **`0x10838B40(2,0,0)`** (InGameState 2) directly - with NO `sgm_LoadGame` /
  SaveGameManager. (Absent `Level`, `0x104E2540` falls back to `"Replay"`/state 3.)
- **`NoFELoadingPrompt`**: HasOption-checked at `0x104AA7B0` (with `Autotester`) in the
  loading-screen helper; suppresses the loading screen's "Continue" button so the level starts
  with no input.

Live-verified boot chain with `Level=` set: `state 5 -> 4 -> 2 -> 1 -> 0`, `playerGo` valid,
Mercer at `(0,25,0)`, mesh/draw counters running, **no `[boot] sgm_LoadGame`**. `NoFELoadingPrompt`
removes the Continue prompt. Entry comparison:
- `manhattanTest` -> Manhattan, normal NPCs/traffic.
- `empty_e3` -> Manhattan, NO traffic/NPCs (recommended passthrough canvas).
- `Test_Props1` (world `minimal`) -> not usable (stuck loading).
Chosen bootstrap: `nofocus` / `NoSleepOnLostFocus` / `Level=empty_e3` / `NoFELoadingPrompt`.

DEV MENU enablement note: the in-memory `RAD_FINAL`->`RAD_RELEASE` patch (`prototype_devmenu.txt`)
applied successfully (verified `RAD_RELEASE` at `0x10E0F3AC`) but is ineffective post-launch -
the engine reads/caches the build type at init. Menu item + tilde hotkey did not appear.
Not used; superseded by the `Level=` option above.













