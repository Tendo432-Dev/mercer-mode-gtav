# Prototype × GTA V passthrough — agent guide

A universal-modder mashup mod (`mashup-mods` Pattern 2): real Prototype 2009 runs alongside GTA V Legacy
and stays the authority for Alex Mercer; GTA is the host that composites him into Los Santos. Read
`docs/DEVELOPING.md` for the architecture, then follow the loop below.

## Start here

1. Read `MODLOG.md` — newest session at the bottom, "Dead ends (do not repeat)" near the top. The long-form
   handoff is `notes/CHECKPOINT.md`. The last verified baseline is the newest `baseline-*` git tag
   (`notes/baseline-8j/` is an older file snapshot, kept for history).
2. Read `docs/CONTRACT.md` (ownership, units/axes, channels, protocol, lifecycle). Any change to what
   crosses the bridge updates it in the same commit.
3. Follow `.claude/skills/mod-any-game/SKILL.md` (intake → recon → route → lab → source of truth →
   vertical slice → verify in the real game → showcase → publish). For this project the relevant companions
   are `mashup-mods` (do its "Before picking a pattern" steps), `reverse-engineering`, `game-automation`,
   `game-research-websearch` and `share-field-notes`, all in `.claude/skills/`.
4. Prior art: `.claude/knowledge/games/gta-v/minecraft-passthrough.md` (same host, same pattern),
   `.claude/examples/minecraft-gta5-passthrough/`, `.claude/skills/mashup-mods/references/mashup-cases.md`,
   and the mashup notes in `.claude/knowledge/techniques/` (`collision-and-combat-bridging`,
   `bridge-contracts-ownership-units-and-lifecycle`, `evidence-levels-for-mashup-claims`,
   `static-address-native-hooks-ini-dll`).

## Tools

- `um` (universal-modder CLI 0.2.0) is installed via uv (`%USERPROFILE%\.local\bin`). The KB lives in
  `.claude/knowledge`, so pass `--root .claude\knowledge` to `um kb check` / `um kb index`.
  Lint the staged release, not the repo: `um publish check release\out\PrototypeGTA-Bridge-<ver> --game "<install>"`, once per
  game folder. On 2026-12-02 its only FAILs were our own shipped files matching their installed copies (`gta_bridge.asi`,
  `ProtoCompositor.asi`, `ProtoPassthrough.fx`, ReShade's CC0 headers, `prototype_headless`, Ultimate ASI Loader's `winmm.dll`)
  and 0 WARN. `um publish check .` (the repo) warns only about `\Users\<name>` placeholders and the untracked `build/` and `out/`.
- `.claude/skills`, `.claude/knowledge` and `.claude/examples` are a local copy of
  github.com/rehan-remade/universal-modder (MIT; last synced from `main` @ `8370faa`, 2026-10-08). Since 2026-12-03
  they are git-ignored: someone else's work (including their Minecraft x GTA V mod), not part of this mod and not
  published with it. To resync, copy upstream's `.claude/skills`, `knowledge/` and the example over them, copy our
  `docs/FIELD-NOTE.md` to `knowledge/games/gta-v/prototype-passthrough.md`, then run `um kb index --root .claude\knowledge`.
- Git: commit each verified step; tag verified baselines (`git tag baseline-<session>`) instead of copying
  files into `notes/baseline-*`.
- Build: `scripts\build.ps1 [-Component GTA|Prototype]` → `dist\`. Run: `scripts\Start-Bridge.ps1`.
- Logs are shared-read, so read them while the games run: `prototype_headless.log` (Prototype folder),
  `gta_bridge.log` and `ReShade.log` (GTA folder).
- Reverse engineering of the engine lives in the decomp project (`%USERPROFILE%\Documents\prototype-decomp-master`):
  names and notes in its `annotations/` (applied with `ApplyAnnotations.java`), `notes/bridge-findings.md`, the Ghidra
  query scripts in `ghidra_scripts/bridge/`, and `tools/static_re.py` (static reads without Ghidra). The mod's source
  names engine functions by address; new findings go there, not here.

## Rules (full reasoning in `.claude/skills/mod-any-game/references/safety.md`)

- Single-player only. GTA runs story mode with `-nobattleye`; never let anything reach GTA Online, and
  never automate GTA's landing page.
- Never bypass anti-cheat, DRM or ownership checks.
- Never commit or publish game files, extracted assets or decompiled code. The decomp lives outside the
  repo (`%USERPROFILE%\Documents\prototype-decomp-master`); keep it there.
- Back up saves and `settings.xml` before changing them (`um backup create`), and write the restore path in
  `MODLOG.md`.
- Kill processes by exact PID, never by name.
- Ask the human before driving mouse/keyboard, changing game folders or the registry, or publishing
  (PRs included).
- The bridge binds `127.0.0.1` only and refuses browser (`Origin`) handshakes; keep it that way.
- Circuit breaker: if the same failure repeats 3 times, stop, write it down and change approach.

## Project gotchas

- Engine addresses are pinned to one `prototypeenginef.dll` build (sha256 in `MODLOG.md`). Resolve as
  `engineBase + (ghidraAddr - 0x10000000)`.
- Close Prototype before rebuilding `prototype_headless.dll`.
- Windows Defender quarantines `dist\injector32.exe` without the repo exclusion; a "successful" run may then
  be using a stale, uninjected game.
- Runtime toggles are `prototype_*.txt` (Prototype folder) and `proto_compositor.txt` / `gta_*.txt`
  (GTA folder). Baseline values are in `docs/DEVELOPING.md`'s "Runtime toggles" table; restore them after
  experiments.
- Source names engine functions by retail address (no `FUN_...` names left in code; `notes/prototype-recon.md` still has some).

## Journal

Append every session to `MODLOG.md`: what changed, what was verified (log line or screenshot) and what's
next. Every commit gets a MODLOG line in the same session, and each claim says whether it was seen in
the real games, read from source, or only planned. At the end, update the field note `docs/FIELD-NOTE.md` (see `share-field-notes`).
