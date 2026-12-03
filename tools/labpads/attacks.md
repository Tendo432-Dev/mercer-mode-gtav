# Prototype's attacks: move list, Xbox 360 inputs and lab pad scripts

A checklist of every attack Alex Mercer has in Prototype (2009, PC, Xbox 360 pad), the input for each,
and a short `tools/labtest.py pad -` script per move, so a tester can go through the lot in one session
with both games up and nobody at the controller. It goes with `docs/FEATURES.md` section 2 (combat) and 4
(grabbing): a row there moves to "done" only after a move here was seen in both logs.

Written 2026-11-26 from the web, the Xbox 360 manual, `MODLOG.md` and the source. **Nothing in this file
was run.** Evidence words: **[manual]** the game's own Xbox 360 manual; **[web]** a guide or forum
(URL in the source list, the short name in the row); **[web, snippet]** read from a search engine's copy of a
page that refuses automated fetches, so check it; **[seen]** a MODLOG run (date given); **[guess]** an
input or timing nobody wrote down, to be confirmed or corrected here when it is run.

## Pad and input facts (read these first)

- Script line: `<start ms> <length ms> <buttons> [<lx> <ly> [<rx> <ry>]]`, buttons `A B X Y LB RB LT RT LS
  RS UP DOWN LEFT RIGHT START BACK` joined by `+`, or `-` for none. Lines may overlap: buttons add up; the
  last overlapping line that gives a stick sets it. The sticks go from -1 to 1; `ly 1` is forward,
  `ry 1` is the right stick up. The guest reads `prototype_labpad.txt` once a second, so a script starts
  up to 1 s after it is written (`[labpad] script of N steps over M ms`), and the pad stays the script's,
  all buttons up, for 200 ms after its last step (`[labpad] script over`). At most 64 lines.
- Default Xbox 360 layout [manual p.2, p.6-8]: **X** attack, **Y** special, **B** grab / throw, **A** jump,
  **RT** sprint (held: parkour; held + A twice in the air = glide), **LT** hold to lock on (right stick
  flick = next target), **LB** hold = Power Select wheel, the **right stick** picks on it; release LB to
  switch that power on or off. **RB** hold = Disguise Actions (stealth consume, Patsy, artillery strike).
  **D-pad** = quick toggle of the most recent power of a kind: up = attack power, down = defensive power,
  left = disguise, right = vision [manual p.8; GameFAQs board 49968314]. Start = pause, Back = swallowed
  by the bridge (`prototype_disable_select.txt`).
- On this save: d-pad up = claws, d-pad down = armour [seen, MODLOG Session 30, 10-12]; the wheel's right
  stick **up** = claws (`0 1400 LB` + `400 1000 LB 0 0 0 1`) [seen, MODLOG 10-25a]. Where the other powers
  sit on the wheel is **not known**: the survey in section P finds it.
- Attack, defensive and vision powers can be on together; only one attack power at a time [manual p.8].
  Picking the power that is already on switches it off.
- Area attacks are two-button presses: **X+B** Palm Slam, **X+Y** Groundshatter, **Y+B** Knuckle
  Shockwave (tap, or hold to charge). The same pairs **held in critical mass** (health over 100%) are the
  Devastators: **X+Y** Groundspike Graveyard, **Y+B** Tendril Barrage, **X+B** Critical Pain; in the air,
  the air versions [manual p.2; Supercheats and PSNProfiles, snippets]. So test the area attacks at 100%
  health or less, and the Devastators only in critical mass (consume people; `heal` stops at 100).
- The guest tells a blow from his body by the buttons: a hit sphere that starts with no X, Y or B down in
  the 2.5 s before goes to GTA as `body` (people only); otherwise `limb` (a `CollisionHitAction`, fists and
  feet) or `weapon` (a `HitWeaponAction`; [guess] the powers' blades and fists) [source:
  `prototype_hook.cpp` noteHitVolume].
- A GTA person within 25 m of him has a stand-in in Prototype (the people mirror). For those, the hit,
  the reaction and the death are **Prototype's**, and GTA follows (`[people] ped N: killed by Mercer`).
  Cars and people outside the mirror take GTA's damage from the `MELEE_VOLUME` spheres
  (`[combat] swing #N ... P ped(s), V vehicle(s)`) [FEATURES rows 2 and 4].

## Upgrades on this save

Seen owned: every power (claws, hammerfist, whipfist, blade, musclemass, shield, armour - "every power is
acquired on this save", Prototype's own menus, MODLOG 10-18b), Groundspike (works, 10-19), Tendril Barrage
Devastator and critical mass (10-19), adrenaline surge (`unlockable 0x15` owned, 10-19f/j), stealth
consume (`0x1D`), Patsy (`0x7E`) and the air strike (`0x31`) (10-19j: `unlockable 1D 15 7E 31 1C 1E 1 2 ->
all owned`), the charged throw (B held 2 s threw 154 m against 92 m, 10-18b), air dash, double air dash and
glide (FEATURES 1). **Every other upgrade below is "unknown"**: the ids of the rest are not mapped to
names. To see what the save owns, sweep the ids (appendix U) and note which moves below fail; Prototype's
pause menu (Start, Upgrades tab) would say directly but needs the human (the bridge hides Mercer behind it).

EP costs and unlock missions: Altered Gamer's two upgrade pages; where Supercheats disagrees it is said.

## Checklist

ID = section below. Input = Xbox 360. "Target": `ped` / `car` = `gta_spawn.txt` (6 m in front of him),
`none` = nothing needed, `wall` = a building face. "In GTA (MODLOG)" = already seen with both games up.

| ID | Move | Power | Input | Input source | Upgrade (EP, unlocked after) | Save | Target | In GTA (MODLOG) |
|---|---|---|---|---|---|---|---|---|
| B1 | Punch | none | X | manual | default | yes | ped | **yes, 10-17**: a punch killed a civilian, knocked 6 m |
| B2 | Punch combo | none | X X X X | web (Xbox Addict review) | default | yes | ped | no (blows yes, the combo not named) |
| B3 | Breakdown Smash | none | X, X, hold X | web, snippet (PSNProfiles, Supercheats) | 45,000, Errand Boy | unknown | ped | no |
| B4 | Kick | none | Y | seen | default | yes | ped | Prototype alone (10-19j, 10-20a: "Y = a kick") |
| B5 | Charged kick | none | hold Y | guess | unknown | unknown | ped | no |
| B6 | Mixed combo | none | X X Y | guess | default | yes | ped | no |
| B7 | Uppercut Launcher | none | LT, left stick away, hold X | web, snippet (PSNProfiles) | 35,000, Errand Boy | unknown | ped | no |
| B8 | Snapkick Launcher | none | LT, left stick away, hold Y | web, snippet (Supercheats) | 900,000, Shock and Awe (needs Palm Slam) | unknown | ped | no |
| B9 | Air Combo | none | after B7: A, X X X on the airborne enemy | web, snippet (PSNProfiles) | 135,000, Errand Boy | unknown | ped | no |
| B10 | Spike Driver | none | X after the Air Combo | web, snippet (PSNProfiles) | 550,000, Children of Blacklight (needs Air Combo) | unknown | ped | no |
| B11 | Curb Stomp | none | X by a downed enemy | web, snippet (PSNProfiles) | 120,000, Errand Boy | unknown | ped | no |
| B12 | Palm Slam | none | X+B | web, snippet (PSNProfiles) | 75,000, Errand Boy | unknown | ped | no |
| B13 | Groundshatter (+ charged) | none | X+Y, hold to charge | web, snippet (Supercheats) | 40,000, Behind the Glass | unknown | ped, car | no |
| B14 | Knuckle Shockwave (+ charged) | none | Y+B, hold to charge | web, snippet (Supercheats, PSNProfiles) | 24,000, Behind the Glass | unknown | ped | Prototype alone (10-19j: B+Y killed a soldier stand-in; move not named) |
| B15 | Sprint attack | none | RT + stick, X | guess | default | yes | ped | no |
| B16 | Sprint special | none | RT + stick, Y | guess | default | yes | ped | no |
| A1 | Air attack (flying kick) | none | in the air: X | web (Altered Gamer: Flying Kick Boost) | default; Flying Kick Boost 10,000, Past and Present | unknown | ped | FEATURES "air attacks done [run]", no MODLOG entry names one |
| A2 | Flipkick Launcher | none | in the air: X, X at once | web, snippet (Supercheats) | 75,000, A New Order | unknown | ped | no |
| A3 | Body Surf | none | in the air: X on a person, hold X | web, snippet (Supercheats) | 120,000, Errand Boy (also a cheat code) | unknown | ped | no |
| A4 | Air Stomp | none | in the air: Y | web, snippet (PSNProfiles) | 50,000, Errand Boy | unknown | ped | no |
| A5 | Groundshatter Drop | none | in the air: X+Y (hold to charge) | web, snippet (PSNProfiles) | 110,000, A New Order | unknown | ped, car | no |
| A6 | Air Knuckle Shockwave | none | in the air: Y+B | web, snippet (PSNProfiles) | 380,000, Biological Imperative | unknown | ped | no |
| A7 | Cannonball | none | in the air: hold X+B | web, snippet (search summary of PSNProfiles; a GameFAQs post says hold X + grab) | 80,000, Errand Boy (needs Palm Slam) | unknown | ped | no |
| A8 | Flying Elbow Drop | none | while wall-running: Y | web, snippet (PSNProfiles) | 100,000, Errand Boy | unknown | wall, ped | no |
| A9 | Bulletdrive Drop | none | while gliding: **unknown** (try Y, then X+Y) | none found | 1,500,000, Children of Blacklight (needs Glide) | unknown | ped | no |
| G1 | Grab a person | none | B | manual, seen | default | yes | ped | **yes, 10-17** (`free -> held`) |
| G2 | Throw | none | B again | manual, seen | default | yes | ped | **yes, 10-17** (~26 m, dead); at the stand-in's speed **10-19** |
| G3 | Charged throw / Long Range Throw | none | hold B | web (Altered Gamer), seen | 30,000, Behind the Glass; Long Range 50,000, A New Order | charged: yes | ped | Prototype alone (10-18b: ~35 m/s, 154 m) |
| G4 | Strike the held person / Grapple Slam | none | B, then X | seen; web, snippet (PSNProfiles: Grapple Slam) | strike default; Grapple Slam 195,000, A New Order | strike: yes | ped | **yes, 10-19** (claws on, `dead (held)`) |
| G5 | Consume | none | B, then Y | manual, seen | default | yes | ped | **yes, 10-17** (`held -> consumed`) |
| G6 | Sprinting Grab | none | RT + stick, B | web (Altered Gamer) | 5,000, Past and Present | unknown | ped | no |
| G7 | Sprinting Throw | none | holding someone: RT + stick, B | web (Altered Gamer) | 25,000, Behind the Glass | unknown | ped | no |
| G8 | Powerbomb | none | after B7, in the air: B on him, then Y | web, snippet (PSNProfiles) | 500,000, Children of Blacklight / Shock and Awe (sources differ; needs Air Combo) | unknown | ped | no |
| G9 | Stealth consume | disguise | disguised, behind a soldier: hold RB, then B | seen; web (GameSpot, GameFAQs, Steam per MODLOG) | 3,000, Behind the Glass | yes (`0x1D`) | ped `s_m_y_cop_01 back` | **yes, 10-25a** |
| G10 | Grab and throw a car | none | B, B | seen | default | yes | car | **yes, 10-17** (Blista lifted, thrown, blew up) |
| G11 | Hunter Dirtnap | none | (hunters only) | web (Altered Gamer) | 250,000, A New Order | unknown | **not testable**: no hunters in Los Santos | no |
| C1 | Claws slash | claws | X | seen | power (owned) | yes | ped | **yes, 10-17** (claw swings, damage 52/32/38); claws + X killed an officer **10-25a** |
| C2 | Claws combo | claws | X X X X | guess | power | yes | ped | no |
| C3 | Claws charged slash | claws | hold X | guess | unknown | unknown | ped | no |
| C4 | Groundspike | claws | hold Y aimed at someone (LT) | seen; web, snippet (PSNProfiles) | 50,000, Behind the Glass; Upgrade 1 80,000; Max 500,000 (Supercheats: 80,000) | yes | ped | **yes, 10-19** (3 presses, 2 killed) |
| C5 | Claws air attack | claws | in the air: X | guess | unknown | unknown | ped | no |
| C6 | Claws air special | claws | in the air: Y | guess | unknown | unknown | ped | no |
| C7 | Dashing Slice | claws | sprint, hold Y, release | web, snippet (search summary of a GameFAQs board) | 65,000, A New Order | unknown | ped | no |
| C8 | Claws sprint attack | claws | RT + stick, X | guess | power | yes | ped | no |
| C9 | Claws strike the held person | claws | B, then X | seen | power | yes | ped | **yes, 10-19** (cut in two, both halves in GTA's frame) |
| H1 | Hammerfist blow | hammerfist | X | guess | power (owned) | yes | ped, car | no (FEATURES: the powers "run and hit through the same spheres", not by name) |
| H2 | Hammerfist combo / Smackdown | hammerfist | X X X X; Smackdown [guess] X X hold X | web, snippet (PSNProfiles: "the Hammerfist combo") | Smackdown 48,000, Behind the Glass | unknown | ped, car | no |
| H3 | Hammerfist special | hammerfist | Y / hold Y | guess | power | yes | ped, car | no |
| H4 | Hammerfist Elbow Slam | hammerfist | in the air: Y | web, snippet (GameFAQs FAQ) | 675,000, Biological Imperative | unknown | ped, car | no |
| H5 | Hammertoss | hammerfist | sprint (RT + stick), hold Y, release | web, snippet (GameFAQs FAQ; a second source says hold Y and release) | 900,000, Making the Future | unknown | ped | no |
| W1 | Whipfist lash | whipfist | X | seen (blows 24 m out) | 55,000, A New Order (owned) | yes | ped at 6-20 m | **yes, 10-10/11** (MODLOG SESSION 28: `r=0.75 dmg=75 ... 24.38 m from Mercer`; the cord in GTA's frame, "whip cord is now visible") |
| W2 | Whipfist combo | whipfist | X X X | guess | power | yes | ped | no |
| W3 | Street Sweeper | whipfist | X, then Y | web, snippet (GameFAQs board 50043313, Supercheats) | 57,500, after Whipfist | unknown | 2 peds | no |
| W4 | Longshot Grab | whipfist | B (hold to charge range) | web, snippet (GameFAQs FAQ) | 250,000, Biological Imperative | unknown | ped at 10-20 m | no |
| W5 | Whipfist special | whipfist | Y / hold Y | guess | power | yes | ped | no |
| W6 | Whipfist air attacks | whipfist | in the air: X, Y | guess | unknown | unknown | ped | no |
| L1 | Blade slash | blade | X | guess | power (owned) | yes | ped, car | no |
| L2 | Blade combo | blade | X X X | guess | power | yes | ped | no |
| L3 | Blade special / Blade Frenzy | blade | Y (Frenzy: Y, per the web) | web, snippet (GameFAQs FAQ) | Frenzy 700,000, Children of Blacklight | unknown | ped | no |
| L4 | Blade charged special | blade | hold Y | guess | unknown | unknown | ped | no |
| L5 | Blade Air Slice | blade | in the air: Y | web, snippet (GameFAQs FAQ) | 1,000,000, Children of Blacklight | unknown | ped, car | no |
| L6 | Blade Sprint Frenzy | blade | sprint (RT + stick), Y | web, snippet (GameFAQs FAQ) | 1,200,000, Shock and Awe | unknown | ped | no |
| L7 | Blade air attack | blade | in the air: X | guess | unknown | unknown | ped | no |
| M1 | Musclemass blows | musclemass | X X X (harder than bare hands) | web (Altered Gamer: "doubles strength") | 80,000, A New Order (owned); Boost 1,000,000 | yes | ped, car | no |
| M2 | Musclemass special | musclemass | Y / hold Y | guess | power | yes | ped | no |
| M3 | Musclemass Throw | musclemass | B, B (farther) | web (Altered Gamer, Supercheats) | 250,000, Biological Imperative | unknown | car, ped | no |
| D1 | Groundspike Graveyard Devastator | any [seen with claws] | critical mass: hold X+Y | manual p.2 | 60,000, Behind the Glass (needs Groundshatter) | unknown | 3 peds | no |
| D2 | Tendril Barrage Devastator | any [seen with claws] | critical mass: hold Y+B | manual p.2, seen | 54,000, Behind the Glass | yes | 3 peds | **yes, 10-19** (3 GTA people killed up to 16.5 m, 66 EP) |
| D3 | Critical Pain Devastator | any | critical mass: hold X+B (aimed) | manual p.2 | 475,000, Biological Imperative (needs Palm Slam) | unknown | ped, car | no |
| D4 | Air Groundspike Graveyard | any | critical mass, in the air: X+Y | manual p.2 | 540,000, Biological Imperative | unknown | 3 peds | no |
| D5 | Air Tendril Barrage | any | critical mass, in the air: Y+B | manual p.2 | 450,000, Biological Imperative | unknown | 3 peds | no |
| D6 | Air Critical Pain | any | critical mass, in the air: X+B | manual p.2 | 200,000, Biological Imperative (needs Cannonball) | unknown | ped | no |
| S1 | Shield | shield | wheel (position from section P) | manual p.6, p.8 | 10,000, Past and Present | yes | none (`boom`) | no (Prototype alone: "switch on") |
| S2 | Armour | armour | d-pad down (this save) or the wheel | seen | free, Biological Imperative | yes | none (`boom`) | **switched on and drawn in GTA, 10-17**; its damage cut not measured |
| S3 | Shield / armour run-through | shield or armour | RT + stick into people and cars | manual p.7 ("you will run through objects") | with S1/S2 | yes | ped, car | no |
| S4 | Attacks with shield / armour on | shield or armour | X, Y | guess | with S1/S2 | yes | ped | no |

Left out by the human, so no section: Patsy and the artillery / air strike (10-19j), guns and vehicles
(10-20a). Not attacks: dive roll (LT + A + stick, seen in GTA 10-19e), air dash, glide, wall run (FEATURES 1).

**76 moves** listed (B1-B16, A1-A9, G1-G11, C1-C9, H1-H5, W1-W6, L1-L7, M1-M3, D1-D6, S1-S4); G11 cannot be
tested in Los Santos, so 75 have scripts.

## Proof: what to look for in the logs

`prototype_headless.log` (Prototype folder), shortened **P-** below:

- **P-run** `[labpad] script of N steps over M ms`, then `[labpad] script over` - the script played. Before
  the first script also check `[people] the mirror is on`.
- **P-swing** `[fight] swing #N: sphere radius R m, D m from Mercer (dx, dy, dz), damage DMG (track 0x...: a
  to b); asks ...` and `[fight] swing #N over: T ms, K spheres sent` - one hit volume of the move.
  `, no attack button: his body` = a body volume, not a blow; `- feels only, not sent` = damage 0. The
  radius, distance and damage tell moves apart (whipfist: 20-30 m out; sprint body volume: r 1.00, 100).
- **P-action** `[fight] <kind> this=0x... a=(...) +1C: ...` with kind one of `WorldDamage`, `WorldConeDamage`,
  `CauseDamage`, `FootstepDamage`, `FlyingAttack`, `FlyingGroundAttack`, `DevastatorTargetHit`,
  `GroundSpikeSpawnCluster`, `Spawn` - the engine's other damage actions, at most 6 lines a second. Area
  attacks, slams and Devastators show here. Groundspike also: `[fight] Groundspike master ... put 4.5 m
  under it` and `[fight] GroundSpikeSpawnCluster ... +28 <master> ...; +2C <target> ...`.
- **P-ray** `[fight] world ray: from (...) of Mercer, (...) long, W m wide, strength S / F, owner Mercer | n rays
  since the last line, m sent` - world-damage rays (slams, landings) sent to GTA as `WORLD_DAMAGE`.
- **P-hurt** `[people] person N (handle H): hurt, health h of f, D m from Mercer (...); in the last 0.5 s:
  <kind> T ms ago ...` (names the damage action that hurt it) and `[people] person N: dead (<state>)`.
- **P-state** `[people] person N: free -> held`, `held -> flung (dead)`, `held -> consumed`, `free -> flung`.
  Thrown: `[people] person N thrown, M ms on: ... m/s along ...`.
- **P-target** `[people] his target: person N; his auto target: ...` - the lock-on (LT) took someone.
- **P-health** `[hurt] Mercer's health: h of m (p%)` (every 2% move); `[hurt] prototype_heal.txt 120%: his
  health a -> b of m (ok)`; `[hurt] GTA took N points off the ped: X off Mercer's health ...`.
- **P-disguise** `[people] he passes for ... (himself)` / `[people] he is himself again` (a power picked
  while disguised).

`gta_bridge.log` (GTA folder), shortened **G-**:

- **G-spawn** `[spawn] a pedestrian (model 0x..., ped type t) at GTA (...)`, `[spawn] a car (model 0x...) at
  GTA (...)`, `[spawn] an explosion (type t) at GTA (...)`.
- **G-kill** `[people] ped N: free -> flung (dead) at gta (...)` and `[people] ped N: killed by Mercer
  (<state>)` - Prototype's hit on a mirrored person, followed by GTA.
- **G-held** `[people] ped N: free -> held at gta (...)`, `held -> consumed`, `held -> flung`.
- **G-thrown** `[people] ped N thrown, M ms on: at the stand-in's own speed, (...) m/s`, then `... hit
  something of Los Santos ...` or `... the stand-in came down ...`.
- **G-swing** `[combat] swing #N (limb|weapon|body, r=R, damage D) at gta (...), M m from the ped: P ped(s),
  V vehicle(s)` - the sphere hit GTA's cars (or people outside the mirror). The `#N` is the same number as
  Prototype's `[fight] swing #N`. A miss: `[combat] swing #N (...): sphere at gta (...), ped at (...)`.
- **G-dent** `[combat] world damage (strength S / F, W m wide) from gta (...) down to z Z: N dent(s) in the last
  second` - `WORLD_DAMAGE` rays denting a car.
- **G-ran** `[combat] ran through N ped(s) at S m/s`; **G-land** `[combat] landing at S m/s: radius R m, N
  peds thrown`.

A move **counts as seen** when its script ran (P-run), Prototype played it (P-swing / P-action, or the
person's state) and GTA followed (G-kill, G-swing or G-dent), with a `shot` taken during it.

## Setup (once)

Both games up, Story Mode, the takeover on (`gta_bridge.log` has `[align]` lines). Git Bash, repo root:

```bash
cd "~/Documents/IPC Bridging Projects/Prototype + GTA V Bridge"
GTA="/c/Program Files (x86)/Steam/steamapps/common/Grand Theft Auto V"
PROTO="/c/Program Files (x86)/Steam/steamapps/common/Prototype"
RX='\[(labpad|fight|people|combat|hurt|surge|spawn|standin)\]'
spawn() { printf '%s\n' "$*" > "$GTA/gta_spawn.txt"; sleep 2; }       # spawn ped | spawn car | spawn ped s_m_y_cop_01 back | spawn boom
heal()  { printf '%s\n' "$1" > "$PROTO/prototype_heal.txt"; sleep 2; } # 1-100 only (heal 100 = full); critical mass = consume people
near()  { python tools/labtest.py go person "${1:-3}" walk; }          # walk to 1.4 m of the nearest person
try()   { python tools/labtest.py logs "$1" "$RX" & python tools/labtest.py pad -; wait; }   # try <s> <<'EOF' ... EOF
shot()  { python tools/labtest.py shot "atk_$1"; }                     # %LOCALAPPDATA%\umlab\atk_<name>.png
python tools/labtest.py goto 195 -934 30.7                             # Legion Square, used for every run since 10-19
```

`try <seconds>` logs both games for that long while the script plays; give it the script's length plus 4 s
(the "Wait" in each section). For a picture of a move, run `try` in the background and `shot` at the
time given: `try 6 <<'EOF' ... EOF` then, in a second terminal, `sleep 2; shot b1`. Spawned people walk
off: spawn right before each move, and if `near` says nobody is there, spawn again. After a kill, the next
`spawn ped` gives the next target. Check the pad before anything else:

```
0 300 -
```

Wait 5 s; P-run.

## P. Power wheel survey (do first)

Finds which right-stick direction is which power (only claws, up, is known). The wheel is HUD, so it is in
GTA's frame. Open it and take a picture of its icons:

```
0 4000 LB
```

`try 8` and `sleep 2.5; shot wheel_open`. Then pick each direction in turn, swing once (X at 2.4 s), and
take `shot wheel_<dir>` at 2.6 s; compare the arms in the picture and the P-swing numbers. Picking the
power that is on switches it off, so if a picture shows bare hands, that direction was the power already
on. Each script (wait 7 s):

| Direction | Script |
|---|---|
| up (claws, seen) | `0 1400 LB` / `400 1000 LB 0 0 0 1` / `2400 120 X` |
| up-right | `0 1400 LB` / `400 1000 LB 0 0 0.7 0.7` / `2400 120 X` |
| right | `0 1400 LB` / `400 1000 LB 0 0 1 0` / `2400 120 X` |
| down-right | `0 1400 LB` / `400 1000 LB 0 0 0.7 -0.7` / `2400 120 X` |
| down | `0 1400 LB` / `400 1000 LB 0 0 0 -1` / `2400 120 X` |
| down-left | `0 1400 LB` / `400 1000 LB 0 0 -0.7 -0.7` / `2400 120 X` |
| left | `0 1400 LB` / `400 1000 LB 0 0 -1 0` / `2400 120 X` |
| up-left | `0 1400 LB` / `400 1000 LB 0 0 -0.7 0.7` / `2400 120 X` |

(`/` = new line.) The up-right one as pasted:

```
0 1400 LB
400 1000 LB 0 0 0.7 0.7
2400 120 X
```

If the wheel has an inner ring (more than eight powers with the vision ones), also try half deflections
(`0.35`). Write what you found here:

| Power | Wheel direction (fill in) |
|---|---|
| claws | up (seen 10-25a) |
| hammerfist | |
| whipfist | |
| blade | |
| musclemass | |
| shield | |
| armour | |
| thermal / infected | |

In the sections below, **"select <power>"** = the two LB lines of that power's row, alone, wait 5 s; and
**"bare hands"** = make sure no attack power is on: after a selection, d-pad up toggles it off:

```
0 150 UP
```

Wait 4 s; `shot bare` must show his own arms (press again if it switched claws on).

## B. Bare hands, on the ground

Bare hands, health 100% or less (no critical mass, or B12-B14 turn into Devastators).

### B1. Punch - X
Target: `spawn ped; near`.
```
0 1500 LT
300 120 X
```
Wait 6 s (`try 6`). P-target, P-swing (r ~0.5, damage 25-75), P-hurt / dead; G-kill. Seen 10-17.

### B2. Punch combo - X X X X
Target: `spawn ped; near`. [guess] 350 ms between presses; if only one blow plays, try 250 or 500.
```
0 2200 LT
300 120 X
650 120 X
1000 120 X
1350 120 X
```
Wait 7 s. Four P-swing numbers in a row (different tracks); P-hurt; G-kill.

### B3. Breakdown Smash - X, X, hold X
Target: `spawn ped; near`. Upgrade unknown: without it the third press is a plain blow.
```
0 2600 LT
300 120 X
650 120 X
1000 1000 X
```
Wait 7 s. A third P-swing that starts late (the slow third strike) with more damage than the first two.

### B4. Kick - Y
Target: `spawn ped; near`.
```
0 1500 LT
300 120 Y
```
Wait 6 s. P-swing (a foot, `limb`); P-hurt. Seen Prototype alone 10-19j.

### B5. Charged kick - hold Y
Target: `spawn ped; near`. [guess] input.
```
0 2200 LT
300 1200 Y
```
Wait 6 s. Note what plays: P-swing damage compared with B4.

### B6. Mixed combo - X X Y
Target: `spawn ped; near`.
```
0 2000 LT
300 120 X
650 120 X
1000 120 Y
```
Wait 6 s. Three P-swing lines, the last a kick.

### B7. Uppercut Launcher - LT, left stick away, hold X
Target: `spawn ped; near`. "Away" is read as forward (towards the target) first; if nothing launches, run
the second script (stick back).
```
0 2000 LT
200 1000 X 0 1
```
```
0 2000 LT
200 1000 X 0 -1
```
Wait 6 s each. P-swing, then the person goes up: P-hurt with the person well above his feet, or `free ->
flung`; GTA's ped airborne in `shot b7` at ~1.5 s; G-kill if it dies.

### B8. Snapkick Launcher - LT, left stick away, hold Y
Target: `spawn ped; near`. Needs Palm Slam (B12) bought first. Same two stick variants as B7.
```
0 2000 LT
200 1000 Y 0 1
```
Wait 6 s. P-swing (foot), the person flung high ("into the atmosphere"); G-kill.

### B9. Air Combo - after the launcher, A, then X X X
Target: `spawn ped; near`.
```
0 3400 LT
200 1000 X 0 1
1300 150 A
1700 120 X
2000 120 X
2300 120 X
```
Wait 8 s. B7's lines, then three P-swing lines with Mercer in the air (dy of the sphere above his start);
the person stays up between them.

### B10. Spike Driver - X after the Air Combo
Target: `spawn ped; near`.
```
0 3800 LT
200 1000 X 0 1
1300 150 A
1700 120 X
2000 120 X
2300 120 X
2600 120 X
```
Wait 8 s. After the air combo a P-action / P-ray on landing (driven into the ground), P-hurt dead; G-kill.

### B11. Curb Stomp - X by a downed enemy
Target: `spawn ped; near`. The kick puts him down; the stomp comes 1.4 s later.
```
0 2600 LT
300 120 Y
1700 120 X
```
Wait 7 s. Two P-swing lines; the second low (dy near his feet); P-hurt / dead.

### B12. Palm Slam - X+B
Target: `spawn ped; near`. Health must be 100% or less.
```
0 1500 LT
300 200 X+B
```
Wait 6 s. P-swing or P-action (a directed push), the person `free -> flung`; G-kill.

### B13. Groundshatter - X+Y (tap; then held = charged)
Target: `spawn ped; near` (and a `spawn car` beside him for the dents).
```
0 300 X+Y
```
```
0 1500 X+Y
```
Wait 6 s each. P-action `WorldDamage` / `WorldConeDamage`, P-ray (strength ~4 for a slam), P-hurt on the
people around; G-kill, G-dent on the car. The charged one: larger damage / reach.

### B14. Knuckle Shockwave - Y+B (tap; then held = charged)
Target: `spawn ped; near` (two peds better: `spawn ped; spawn ped; near`).
```
0 300 Y+B
```
```
0 1500 Y+B
```
Wait 6 s each. P-action (shove), `free -> flung` for everyone close; G-kill. Seen Prototype alone 10-19j.

### B15. Sprint attack - RT + stick, X
Target: `spawn ped` (do not walk up: he needs the run-up; the ped stands 6 m ahead).
```
0 1200 RT 0 1
600 120 X
```
Wait 6 s. A P-swing with a blow (not `his body`) while his speed is high. If he runs past, press at 400.

### B16. Sprint special - RT + stick, Y
Target: `spawn ped`.
```
0 1200 RT 0 1
600 120 Y
```
Wait 6 s. As B15.

## A. Bare hands, in the air

Same rules as B. Jump = `0 150 A`; a charged jump (higher, for drops) = `0 700 A`.

### A1. Air attack (flying kick) - X in the air
Target: `spawn ped; near`.
```
0 2000 LT
0 150 A
450 120 X
```
Wait 6 s. P-swing with the sphere above his start height, or P-action `FlyingAttack`; P-hurt.

### A2. Flipkick Launcher - in the air X, X at once
Target: `spawn ped; near`.
```
0 2200 LT
0 150 A
450 120 X
650 120 X
```
Wait 6 s. Two P-swing / `FlyingAttack` lines; the person launched (P-hurt high, `free -> flung`).

### A3. Body Surf - flying kick on a person, hold X
Target: `spawn ped` (6 m ahead; run at him).
```
0 900 RT 0 1
400 150 A
700 1800 X 0 1
```
Wait 7 s. A `FlyingAttack` on the person, then he and the person travel together: in `shot a3` at ~1.5 s
Mercer rides the GTA ped; `[people] person N ... thrown` speeds while held under him; G-kill.

### A4. Air Stomp - Y in the air
Target: `spawn ped; near`.
```
0 700 A
1100 150 Y
```
Wait 6 s. P-action `FlyingGroundAttack` or `WorldDamage` on landing, P-ray, `free -> flung` around him;
G-land / G-kill.

### A5. Groundshatter Drop - X+Y in the air (hold to charge)
Target: `spawn ped; spawn car; near`.
```
0 700 A
1100 300 X+Y
```
```
0 700 A
1100 1200 X+Y
```
Wait 7 s each. P-action `WorldDamage` / `WorldConeDamage` at landing, P-ray strength high, G-dent, G-kill.

### A6. Air Knuckle Shockwave - Y+B in the air
Target: `spawn ped; spawn ped; near`.
```
0 700 A
1100 300 Y+B
```
Wait 6 s. As B14, from the air.

### A7. Cannonball - hold X+B in the air
Target: `spawn ped` (6 m ahead). Needs Palm Slam. If X+B gives nothing, a GameFAQs post says hold X with
grab: try `1100 1200 X` + `1100 1200 B` (the same thing for the pad) and then hold X alone.
```
0 1500 LT
0 700 A
1100 1200 X+B
```
Wait 7 s. P-action `FlyingAttack` / `FlyingGroundAttack`, his body flying at the target (shot at ~1.6 s), a
splash on impact (P-ray, `free -> flung`); G-kill / G-land.

### A8. Flying Elbow Drop - Y while wall-running
Target: a building face; a `spawn ped` at its foot helps. Legion Square's scaffolded front at GTA (178,
-1046) is the wall-run seen on 10-17. Steering only (`walk` = no sprint script from `go`), the pad gives
sprint and three Y presses to catch the wall-run:
```bash
python tools/labtest.py go at 178 -1046 7 walk &
try 10 <<'EOF'
0 6500 RT
3500 150 Y
4500 150 Y
5500 150 Y
EOF
```
Wait: as written (10 s). P-action `FlyingAttack` / `FlyingGroundAttack` off the wall, then a landing
P-ray; with a ped below: P-hurt / G-kill. `shot a8` at ~4 s to see him on the wall.

### A9. Bulletdrive Drop - while gliding (input unknown)
Target: `spawn ped` in an open place. Glide = RT held + A twice [manual p.7]. First try Y, then X+Y.
```
0 4000 RT 0 1
200 700 A
1300 150 A
2300 150 Y
```
```
0 4000 RT 0 1
200 700 A
1300 150 A
2300 300 X+Y
```
Wait 8 s each. A plunge from the glide, then a shockwave on landing: P-action `FlyingGroundAttack` /
`WorldDamage`, P-ray, G-land. Write the input that worked into the checklist.

## G. Grab moves

Bare hands (claws on changes the strike: see C9). Every grab first needs B on a person 1.4 m away.

### G1. Grab - B
Target: `spawn ped; near`.
```
0 150 B
```
Wait 5 s. P-state `free -> held`; G-held. Seen 10-17. (He is now holding the person: G2-G5 follow on.)

### G2. Throw - B, B
Target: `spawn ped; near`.
```
0 150 B
2500 150 B 0 1
```
Wait 8 s. P-state `held -> flung`, `[people] person N thrown, ...`; G-thrown, G-kill. Seen 10-17, 10-19.

### G3. Charged throw / Long Range Throw - B, hold B
Target: `spawn ped; near`.
```
0 150 B
2500 2000 B 0 1
```
Wait 9 s. As G2 with a faster throw: Prototype alone gave ~30 m/s (92 m) plain and ~35 m/s (154 m)
charged (10-18b); G-thrown speed near 35 m/s.

### G4. Strike the held person / Grapple Slam - B, X
Target: `spawn ped; near`.
```
0 150 B
2500 120 X
```
Wait 7 s. P-state `held` -> `dead (held)`, then flung; with Grapple Slam bought, a shockwave as well
(P-action `WorldDamage`, others knocked). G-kill. Seen 10-19 (with claws).

### G5. Consume - B, Y
Target: `spawn ped; near`.
```
0 150 B
2500 150 Y
```
Wait 8 s. P-state `held -> consumed`, P-health up (e.g. 2700 -> 3022); G-held `held -> consumed`.
Seen 10-17. Note: two consumes put him into critical mass - set `heal 100` before going on with B or A.

### G6. Sprinting Grab - RT + stick, B
Target: `spawn ped` (6 m ahead).
```
0 1200 RT 0 1
600 150 B
```
Wait 6 s. `free -> held` while his speed is high (no stop first); G-held.

### G7. Sprinting Throw - holding someone, RT + stick, B
Target: `spawn ped; near`.
```
0 150 B
2000 1600 RT 0 1
3000 150 B
```
Wait 8 s. `held -> flung` while running; G-thrown.

### G8. Powerbomb - launch him, jump, B on him in the air, Y
Target: `spawn ped; near`. Needs Air Combo.
```
0 3200 LT
200 1000 X 0 1
1300 150 A
1700 150 B
2100 150 Y
```
Wait 8 s. `free -> flung` (launched), `flung -> held` in the air, then a slam on landing (P-ray, P-action
`WorldDamage`) and dead; G-kill.

### G9. Stealth consume - disguised, behind a soldier: hold RB, then B
Target: first be disguised as a soldier (consume an officer: `spawn ped s_m_y_cop_01; near`, G5's script,
then `0 150 LEFT` for the disguise), then `spawn ped s_m_y_cop_01 back` (an officer 1.6 m ahead, facing
away, standing still 30 s).
```
0 1600 RB
500 300 RB+B
```
Wait 7 s. `[people] person N: held -> consumed (the engine took its stand-in out of his hand: a stealth
consume)`; `[disguise] ped N (a man) kept as the body of his disguise` in GTA's log. Seen 10-25a.

### G10. Grab and throw a car - B, B
Target: `spawn car`, then `python tools/labtest.py go car 4 walk`.
```
0 150 B
3000 150 B 0 1
```
Wait 9 s. `[people] car N: free -> held`, then `held -> flung`, `car N: thrown, so a wreck`; GTA `[people] car
N: ...` and the car blows up where it lands. Seen 10-17.

## C. Claws

Select claws (wheel up, or `0 150 UP` on this save). Wait 5 s; `shot claws_on`.

```
0 1400 LB
400 1000 LB 0 0 0 1
```

### C1. Claws slash - X
Target: `spawn ped; near`.
```
0 1500 LT
300 120 X
```
Wait 6 s. P-swing (claw damage 52/32/38 seen 10-17); dead; G-kill. Seen 10-17, 10-25a.

### C2. Claws combo - X X X X
Target: `spawn ped; near`. Same timing as B2.
```
0 2200 LT
300 120 X
650 120 X
1000 120 X
1350 120 X
```
Wait 7 s. Several P-swing lines; the person cut (halves in GTA's frame, as in C9).

### C3. Claws charged slash - hold X
Target: `spawn ped; near`.
```
0 2200 LT
300 1200 X
```
Wait 6 s. What plays; P-swing damage against C1.

### C4. Groundspike - hold Y, locked on
Target: `spawn ped; near` (within 2 m: the spike goes on the target; farther it comes up ~3 m ahead).
```
0 2500 LT
400 1000 Y
```
Wait 7 s. `[fight] Groundspike master ... put 4.5 m under it`, `[fight] GroundSpikeSpawnCluster ... +2C
<target>`, P-action `WorldConeDamage`, P-hurt / dead; G-kill; spikes in `shot c4` at ~2 s. Seen 10-19.
Also run it once with the ped 6 m off (`spawn ped`, no `near`): the spikes pull people in (seen 10-19).

### C5. Claws air attack - X in the air
Target: `spawn ped; near`.
```
0 2000 LT
0 150 A
450 120 X
```
Wait 6 s. P-swing / `FlyingAttack` in the air.

### C6. Claws air special - Y in the air
Target: `spawn ped; near`.
```
0 700 A
1100 150 Y
```
Wait 6 s. Note what plays (a dive, an air groundspike?): P-action, P-ray, G-land.

### C7. Dashing Slice - sprint, hold Y, release
Target: `spawn ped` (6 m ahead).
```
0 1500 RT 0 1
300 900 Y
```
Wait 6 s. A dash and a heavy slice on release (P-swing at ~1.2 s, big damage); G-kill.

### C8. Claws sprint attack - RT + stick, X
Target: `spawn ped`.
```
0 1200 RT 0 1
600 120 X
```
Wait 6 s. As B15, with claws.

### C9. Claws strike the held person - B, X
Target: `spawn ped; near`.
```
0 150 B
2500 120 X
```
Wait 7 s. `dead (held)`, then flung; two halves in `shot c9` at ~4 s; G-kill. Seen 10-19.

## H. Hammerfist

Select hammerfist (direction from P), wait 5 s, `shot hammer_on`. A parked car is a good second target
(`spawn car`): hammer blows on it give G-swing / G-dent.

### H1. Hammerfist blow - X
Target: `spawn ped; near`.
```
0 1500 LT
300 120 X
```
Wait 6 s. P-swing (`weapon` [guess]), heavy damage; G-kill. On a car (`spawn car`, `go car 4 walk`): G-swing
`... 0 ped(s), 1 vehicle(s)`.

### H2. Hammerfist combo / Smackdown - X X X X, then X X hold X
Target: `spawn ped; near`. Smackdown's exact input is not written anywhere found; both are tried.
```
0 2400 LT
300 120 X
700 120 X
1100 120 X
1500 120 X
```
```
0 2800 LT
300 120 X
700 120 X
1100 1200 X
```
Wait 7 s each. A slow slam at the end (P-action `WorldDamage`, P-ray) = Smackdown.

### H3. Hammerfist special - Y, then hold Y
Target: `spawn ped; spawn car; near`.
```
0 1500 LT
300 150 Y
```
```
0 2500 LT
300 1500 Y
```
Wait 6 s each. Note what plays (a ground pound / shockwave would be P-action `WorldDamage`, P-ray, G-dent).

### H4. Hammerfist Elbow Slam - Y in the air
Target: `spawn ped; spawn car; near`.
```
0 1800 LT
0 700 A
1100 150 Y
```
Wait 7 s. A dive onto the target: P-action `FlyingGroundAttack` / `WorldDamage`, P-ray, G-dent / G-kill.

### H5. Hammertoss - sprint, hold Y, release
Target: `spawn ped` (6 m ahead).
```
0 1600 RT 0 1
300 1000 Y
```
Wait 7 s. A fist thrown with him on it (shot at ~1.5 s), P-swing far ahead, G-kill.

## W. Whipfist

Select whipfist (direction from P), wait 5 s, `shot whip_on` (the cord shows in GTA since 10-11).

### W1. Whipfist lash - X
Target: `spawn ped` (6 m ahead; do not walk up - it reaches 20-30 m).
```
0 1500 LT
300 120 X
```
Wait 6 s. P-swing with the sphere far out (`r=0.75`, 6+ m from Mercer); P-hurt; G-kill. Seen 10-10/11.

### W2. Whipfist combo - X X X
Target: `spawn ped`.
```
0 2000 LT
300 120 X
800 120 X
1300 120 X
```
Wait 7 s. Three far P-swing lines.

### W3. Street Sweeper - X, then Y
Target: `spawn ped; spawn ped` (two, side by side ahead).
```
0 2000 LT
300 120 X
600 120 Y
```
Wait 7 s. A wide sweep: P-swing spheres moving sideways far out, both people hurt; G-kill x2.

### W4. Longshot Grab - B, hold to reach farther
Target: `spawn ped`, then wait 4 s so the person walks off a few metres (10-20 m is the point).
```
0 2500 LT
300 150 B
```
```
0 2500 LT
300 1500 B
```
Wait 7 s each. The person pulled in: `[people] person N: free -> held` at a distance > 2 m, then G-held.

### W5. Whipfist special - Y, then hold Y
Target: `spawn ped`.
```
0 1500 LT
300 150 Y
```
```
0 2500 LT
300 1500 Y
```
Wait 6 s each. Note what plays; P-swing.

### W6. Whipfist air attacks - X, then Y in the air
Target: `spawn ped`.
```
0 2000 LT
0 150 A
450 120 X
```
```
0 2000 LT
0 700 A
1100 150 Y
```
Wait 6 s each. P-swing from the air.

## L. Blade

Select blade (direction from P), wait 5 s, `shot blade_on`.

### L1. Blade slash - X
Target: `spawn ped; near`.
```
0 1500 LT
300 120 X
```
Wait 6 s. P-swing (`weapon` [guess]); cut person; G-kill. On a car: G-swing.

### L2. Blade combo - X X X
Target: `spawn ped; near`.
```
0 2000 LT
300 120 X
650 120 X
1000 120 X
```
Wait 6 s. Three P-swing lines.

### L3. Blade special / Blade Frenzy - Y
Target: `spawn ped; near`.
```
0 1500 LT
300 150 Y
```
Wait 6 s. Frenzy (bought) = a run of slices: many P-swing lines in one second.

### L4. Blade charged special - hold Y
Target: `spawn ped; near`.
```
0 2500 LT
300 1500 Y
```
Wait 6 s. Note what plays.

### L5. Blade Air Slice - Y in the air
Target: `spawn ped; spawn car; near`.
```
0 1800 LT
0 700 A
1100 150 Y
```
Wait 7 s. A drop and a slice: P-swing low, P-ray on landing; G-kill / G-swing on the car.

### L6. Blade Sprint Frenzy - sprint, Y
Target: `spawn ped` (6 m ahead).
```
0 1400 RT 0 1
600 150 Y
```
Wait 6 s. A lunge then stabs: several P-swing lines; G-kill.

### L7. Blade air attack - X in the air
Target: `spawn ped; near`.
```
0 2000 LT
0 150 A
450 120 X
```
Wait 6 s. P-swing in the air.

## M. Musclemass

Select musclemass (direction from P), wait 5 s, `shot muscle_on`. Compare its numbers with bare hands
(B1 and G2 above): that is the proof it is on.

### M1. Musclemass blows - X X X
Target: `spawn ped; near`, then a car (`spawn car; python tools/labtest.py go car 4 walk`).
```
0 2000 LT
300 120 X
650 120 X
1000 120 X
```
Wait 6 s. P-swing damage about twice B1/B2's (Altered Gamer: "doubles strength"); G-swing on the car.

### M2. Musclemass special - Y, then hold Y
Target: `spawn ped; near`.
```
0 1500 LT
300 150 Y
```
```
0 2500 LT
300 1500 Y
```
Wait 6 s each. Note what plays.

### M3. Musclemass Throw - B, B
Target: `spawn ped; near` (then a car with `go car`).
```
0 150 B
2500 150 B 0 1
```
Wait 8 s. G-thrown speed above G2's (~30 m/s) when Musclemass Throw is owned; the car thrown farther.

## D. Devastators (critical mass)

Before each one: fill critical mass by consuming GTA's people (G5, `B` then `Y` 2.5 s later, one spawned ped
walked up to each time) until P-health says over ~110% (4 - 8 consumes; 11-27b). **`heal 120` does nothing**:
`prototype_heal.txt` takes 1 - 100 only and SetHealth's handler stops at the maximum (read 11-27b; the old
"3240 of 2700" line is from an older build). Then `spawn ped; spawn ped; spawn ped` (three people 6 m ahead; stay
put). Claws were on for both earlier Devastators; run D1-D3 with claws on, then D2 once more bare-handed
to learn whether a power is needed. After the last one: `heal 100`.

### D1. Groundspike Graveyard - hold X+Y
```
0 1800 X+Y
```
Wait 7 s. Several `[fight] GroundSpikeSpawnCluster` lines, P-action `WorldConeDamage`, P-hurt / dead for
each person in reach, P-health falls out of critical mass; G-kill per person; spikes in `shot d1` at ~2 s.

### D2. Tendril Barrage - hold Y+B
```
0 1800 Y+B
```
Wait 7 s. P-action `DevastatorTargetHit` / `WorldDamage` / `WorldConeDamage`, the people dead, health e.g.
3234 -> 2834; G-kill per person (10-19: 3 killed up to 16.5 m, 66 EP, tendrils in the frame). Seen 10-19.

### D3. Critical Pain - hold X+B, locked on
Target: one ped is enough (or a car).
```
0 2500 LT
300 1800 X+B
```
Wait 7 s. A beam in his facing: P-action / P-swing far along one line, the target dead; G-kill or G-swing
on the car.

### D4. Air Groundspike Graveyard - X+Y in the air
A held A only charges the jump (he leaves the ground on release), so tap it and press the pair once he is up
(`0 700 A` / `1100 300 X+Y` gave ordinary air attacks, 11-27b).
```
0 150 A
450 1500 X+Y
```
Wait 8 s. As D1, from the air (the clusters start on landing).

### D5. Air Tendril Barrage - Y+B in the air
```
0 150 A
450 1500 Y+B
```
Wait 8 s. As D2.

### D6. Air Critical Pain - X+B in the air
Target: one ped.
```
0 2200 LT
0 700 A
1100 300 X+B
```
Wait 8 s. As D3. Needs Cannonball bought. Not triggered 11-27b: this script, `0 150 A` / `450 1500 X+B`, and
`0 2600 LT` / `300 150 A` / `750 1600 X+B` all gave ordinary air attacks.

### Results 2026-11-27b (both real games, Legion Square; videos %LOCALAPPDATA%\umlab\D*.mkv, sheets D*.sheet.png)

| Move | Fired | Cost | In GTA |
|---|---|---|---|
| D1 Groundspike Graveyard | yes (5 m sphere, damage 250; 7 - 9 spike clusters) | -400 / -600 | spikes over the pergola, hidden by pillars in front; 1 - 2 people killed per run, a car thrown |
| D2 Tendril Barrage | yes | -400 | tendrils across the street, 2 people killed |
| D3 Critical Pain | yes | -400 / -600 | GTA's lock-on brackets on a GTA person, the beam, 3 killed, 299 EP (needs a live person close; a body or nobody: no hit) |
| D4 Air Groundspike | yes (clusters) | -600 | nobody in reach that run |
| D5 Air Tendril Barrage | yes (25 m sphere) | -400 | 2 people killed |
| D6 Air Critical Pain | **no** (3 scripts) | - | - |

The Devastators' smoke used to end in a line at his feet (GTA's ground hid it); fixed 11-27b (guest, the ground
plane's depth for blended effects). Open: a pale slab under his feet in some frames on steps.

## S. Shield and armour

Defensive powers stay on together with an attack power. Proof is his damage taken: with nothing on,
`spawn boom` (a grenade 3 m ahead) gives `[hurt] GTA took N points off the ped: X off Mercer's health ...`;
note X, `heal 100`, then compare with the power on. Keep people away from the explosion.

### S1. Shield
Select shield on the wheel (direction from P), wait 5 s, `shot shield_on`. Then `spawn boom` and read
P-health. Expected: almost nothing taken while it lasts ("absorbs all damage for a time").

### S2. Armour - d-pad down
```
0 150 DOWN
```
Wait 4 s, `shot armour_on` (seen drawn in GTA 10-17). `spawn boom`: less taken than with nothing on.
Also: with armour on, glide should not work (A9's glide script: no glide) [Altered Gamer].

### S3. Shield / armour run-through - sprint into people and a car
Target: `spawn ped; spawn car` with S1 or S2 on.
```
0 2500 RT 0 1
```
Wait 6 s. G-ran `[combat] ran through N ped(s) at S m/s`, the body volume (`no attack button: his body`) on
the car: G-swing on the car, P-swing `r=1.00`.

### S4. Attacks with shield / armour on - X, Y
Target: `spawn ped; near`, armour on.
```
0 2000 LT
300 120 X
1000 150 Y
```
Wait 6 s. Note whether X / Y play something of the shield or armour, or the attack power's moves.

Then switch the defensive power off again (`0 150 DOWN`, wait 4 s).

## Cleanup (end of the session)

Put the baseline back: `heal 100` while the game runs, then remove the lab files:
`prototype_labpad.txt`, `prototype_labgo.txt`, `prototype_heal.txt`, `prototype_standin.txt` (Prototype
folder) and `gta_spawn.txt`, `gta_goto.txt` (GTA folder). Close games by PID only. Write the results into
`MODLOG.md` (one line per move seen, with the log lines and the shots), fill in the wheel table and the
"Save" column here, and move the FEATURES rows.

## Appendix U. Which upgrades the save owns

`prototype_standin.txt` = `unlockable <id> ...` (hex, up to eight per write) logs `[standin] unlockable
0xNN: owned` / `NOT owned` for each [source: `prototype_hook.cpp`, runLabExtras]. Known ids: 0x15
adrenaline surge, 0x1D stealth consume, 0x7E Patsy, 0x31 air strike; the rest are not mapped to names. A
sweep of 0x01-0x7F (the game has 113 upgrades, Supercheats) gives the owned set; a move above that fails
while its neighbours work, plus the sweep, narrows down which id is which.

```bash
for start in $(seq 1 8 127); do
  ids=$(for i in $(seq $start $((start+7))); do printf '%X ' $i; done)
  printf 'unlockable %s\n' "$ids" > "$PROTO/prototype_standin.txt"; sleep 2
done
grep -a "\[standin\] unlockable" "$PROTO/prototype_headless.log" | tail -128
```

## Sources

- Prototype Xbox 360 manual, pp. 2 (Devastator inputs), 6-8 (Power Select, Disguise Actions, d-pad, lock-on,
  glide, run-through with shield/armour): https://www.videogamemanual.com/xbox360/Prototype.pdf (its button
  glyphs read from the PDF's font codes; the key - X, Y, B, A, LT, LB, RB, right stick, d-pad, Start - fits
  every input MODLOG has seen).
- Altered Gamer, combat / disguise upgrades (EP, unlocks, what each does):
  https://www.alteredgamer.com/prototype/39800-combat-disguise-vehicles-and-weaponry-guide/
- Altered Gamer, powers / movement / survivability upgrades:
  https://www.alteredgamer.com/prototype/39802-powers-movement-and-survivability-guide/
- Gamepressure, upgrades (critical mass, Critical Pain needs Palm Slap/Slam, air Devastators):
  https://www.gamepressure.com/prototype/upgrades/z11e8c
- Supercheats, upgrades and controls (inputs, from search snippets; the pages refuse automated fetches):
  https://www.supercheats.com/guides/prototype/upgrades , https://www.supercheats.com/guides/prototype/controls
- PSNProfiles trophy guide and "Unnatural Selection" (upgrade table with PS3 inputs; snippets):
  https://psnprofiles.com/guide/2357-prototype-trophy-guide ,
  https://psnprofiles.com/trophy/125-prototype/34-unnatural-selection
- GameFAQs Xbox 360 guide by Dragon ("Perform:" lines for Blade Air Slice, Longshot Grab, Hammertoss,
  Blade Frenzy / Sprint Frenzy, Elbow Slam; snippets): https://gamefaqs.gamespot.com/xbox360/942351-prototype/faqs/56800
- GameFAQs boards: Street Sweeper https://gamefaqs.gamespot.com/boards/942350-prototype/50043313 , Dashing
  Slice https://gamefaqs.gamespot.com/boards/942351-prototype/50056257 , d-pad on the 360 layout
  https://gamefaqs.gamespot.com/boards/942352-prototype-2009/49968314
- LB wheel + right stick: https://www.yetanotherreviewsite.co.uk/2009/06/15/prototype/ ,
  https://steamcommunity.com/app/10150/discussions/0/6516193260180363791/
- Combos with X and Y: https://xboxaddict.com/Staff-Review/13153/Prototype.html
- Not readable by the agent (403 / 402 to automated fetches): StrategyWiki's Prototype pages, the Prototype
  fandom wiki, GameFAQs FAQs.
