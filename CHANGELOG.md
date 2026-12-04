# Changelog

## 0.1.0 — first public build (Mercer Mode)

Supported: GTA V Legacy (Steam) with ScriptHookV, ReShade 6.8 or newer with full add-on support; Prototype (Steam,
`prototypeenginef.dll` sha256 `d331be20…537071`).

- Alex Mercer from the real Prototype in Los Santos: movement, wall running, gliding, air dash, powers and
  Devastators, grab / carry / throw of people, cars, helicopters and loose objects, consume, disguise
  (as the GTA person consumed), stealth consume, alert and soldier hostility, adrenaline surge, critical mass.
- GTA's world fed to Prototype as colliders; GTA's people, cars, props and helicopters mirrored as Prototype
  stand-ins, what Prototype does to them carried back to GTA.
- Dissection: Prototype's cut-in-half kills drawn as real halves of the GTA person, with gore.
- GTA guns picked up and fired by Mercer (aimed by Prototype, fired by GTA).
- Lighting passthrough: Prototype's clock on GTA's, Mercer graded to GTA's scene, his shadow on GTA's ground.
- Mercer can die: at the bottom of his health with Los Santos still hurting him, GTA's wasted screen and respawn;
  he comes back with a full bar where GTA puts you.
- F5 opens Prototype's own pause menu (GTA pauses meanwhile; F5 again or the pad's Start closes it). Loading a
  checkpoint or quitting from it is not supported: the bridge's empty Prototype world does not survive it.
- GTA's police follow his disguise: wanted for his blows and kills, fooled by a disguise they did not see him
  take, searching his last known spot; Prototype's strike-team calls are refused.
- Install / uninstall scripts; Prototype loads the bridge through an ASI loader (no injector); logs capped.
- GTA's pause menu pauses Prototype with it (no Prototype menu), hides Mercer on the pause screen and keeps the
  pad's input out of Prototype until you unpause; the pad's Start belongs to GTA (F5 for Prototype's menu).
- The camera starts on Mercer; the disguise transformation (into and out of it) stays on screen without
  Prototype's stand-in showing through; disguise bodies are posed whichever skeleton layout GTA uses.
- Any monitor shape: Mercer is projected with GTA's real aspect ratio (it was always 16:9, from GTA's
  1280x720 virtual screen); a Prototype set above 5120x2880 is named in the log instead of Mercer silently missing.
- Fixed: the air dash and glide stopping "at random" after travelling a long way. Prototype's own map edge (Manhattan's
  boundary) took the air moves away once his Prototype position drifted past it; that check now always says inside.
- Fixed: the camera sometimes having to "find" Mercer at the start (its catch-up gave up while the camera was moving),
  including after a hospital respawn and after a Prototype-only restart (the camera's own distance behind him was left
  hundreds of metres long).
- Fixed: GTA's person vanishing in the middle of some executions. A body that dies in his grip now stays until
  Prototype's absorb ends (his heal), a cut ends it at once, and at his health cap (no heal) it goes after 3 s.
- Released as Mercer Mode (`MercerMode-GTAV-<version>.zip`). ReShadeUI.fxh is no longer shipped (unused, no stated licence).

Known issue: attacking civilians while disguised as one gives no wanted stars yet.
