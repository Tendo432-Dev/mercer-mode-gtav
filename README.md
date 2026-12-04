# Mercer Mode

**Alex Mercer from Prototype (2009) in GTA V's Los Santos.**

![Alex Mercer standing on the roller coaster at the Del Perro Pier, Los Santos](docs/images/mercer-pier.jpg)

Play as Alex Mercer from **Prototype (2009)** inside **GTA V's Los Santos**.

The real Prototype runs alongside GTA V and stays in charge of Mercer: his movement, wall running, gliding,
powers, Devastators, grabs, throws, consumes, disguises and health all come from Prototype itself. GTA V is the
world. Its streets and buildings are what he runs on, its people, cars and helicopters are what he fights, grabs
and consumes, and the picture you see is GTA's with Mercer drawn in.

More of a Research project really its still a bit buggy with the parkour but I cant really keep working on it so I might aswell post it, Enjoy!


**Single player only**

- [What you need](#what-you-need)
- [Before you install](#before-you-install)
- [Install](#install)
- [Play](#play)
- [Screen resolution](#screen-resolution)
- [If something goes wrong](#if-something-goes-wrong)
- [Uninstall](#uninstall)
- [Credits and license](#credits-and-license)

## What you need

| | |
|---|---|
| **Windows** | Windows 10 or 11, 64-bit. |
| **GTA V Legacy** (Steam) | The original PC version, not *GTA V Enhanced*. Story mode has to work. |
| **ScriptHookV** | The version made for your GTA build: <http://www.dev-c.com/gtav/scripthookv/> |
| **ReShade 6.8 or newer, "with full add-on support"** | <https://reshade.me>. The plain download does not work: get the one labelled *with full add-on support*. |
| **Prototype** (2009, Steam) | The current Steam build. On any other build the bridge stays off and says so in its log. |
| **A controller** | Xbox-style. Mercer is played on the pad. |
| **A PC that runs both games at once** | Both games run the whole time. |

## Before you install

Do these once, in this order. Close each game when you're done with it.

1. **Start Prototype on its own once.** Get past its first-run screens, then go to its options and set the
   resolution (see [Screen resolution](#screen-resolution)). Quit Prototype.
   - If Prototype crashes at start on your PC, install the community **PrototypeFix** first. It was installed on
     the PC this mod was tested on, and the bridge works with it.
2. **Start GTA V on its own once** and load Story Mode, so its settings file exists. In *Settings → Graphics*,
   *Windowed Borderless* is what this mod was tested with. Quit GTA.
3. **Install ScriptHookV.** From its zip's `bin` folder, copy `ScriptHookV.dll` and `dinput8.dll` into GTA V's
   folder (the one with `GTA5.exe`). You don't need `NativeTrainer.asi`.
4. **Install ReShade (the "with full add-on support" version).**
   1. Run the installer and pick `GTA5.exe` in GTA V's folder.
   2. Pick **Microsoft DirectX 10/11/12** as the rendering API.
   3. When it offers effect packages, you can skip them all: the bridge brings its own effect.
   4. Finish. You'll see ReShade's banner at the top of the screen the next time GTA starts.

Not sure where a game's folder is? In Steam, right-click the game → *Manage* → *Browse local files*.

## Install

1. **Download** `MercerMode-GTAV-<version>.zip` from this repository's *Releases* page. You don't need
   anything else from this repository.
2. **Unzip it somewhere permanent**, for example `C:\Games\MercerMode`. GTA starts Prototype from this
   folder every time you play, so don't run it from inside the zip or from your Downloads folder.
3. **Close both games**, then double-click **`Install.cmd`** in the unzipped folder.
   - It finds both games through Steam. If yours are somewhere else, run it from PowerShell with
     `-GtaPath "D:\...\Grand Theft Auto V" -PrototypePath "D:\...\Prototype"`.
   - It checks that ScriptHookV and ReShade are there and tells you what's missing.
   - Windows may ask whether to run it, because it came from the internet: allow it.
4. When it says it's done, you're ready to play.

What the install adds or changes. Every change is recorded in `install-manifest.json` and undone by
`Uninstall.cmd`:

| Where | What |
|---|---|
| GTA V folder | `gta_bridge.asi`, `ProtoCompositor.asi`, `reshade-shaders\Shaders\ProtoPassthrough.fx`, the bridge's effect added to your ReShade preset, a few `gta_*.txt` / `proto_compositor.txt` settings, `gta_autostart.txt`, and `-nobattleye` in `commandline.txt` |
| `Documents\Rockstar Games\GTA V\settings.xml` | *Pause Game On Focus Loss* turned off (backed up first) |
| Prototype folder | A few `prototype_*.txt` settings. Each time you play: `prototype_headless.asi`, plus `winmm.dll` (Ultimate ASI Loader) only if Prototype has no ASI loader yet. A `winmm.dll` of yours is backed up first and put back by `Uninstall.cmd`. |

Started on its own, Prototype plays exactly as before. The bridge only switches on when GTA starts it, and your
own `args.txt` is put back right after.

### Manual install

For a PC that won't run `Install.cmd`, or to make each change yourself. Paths are relative to the unzipped
folder. Skip a file that's already there, and back up anything you edit. `Uninstall.cmd` doesn't know about changes
made by hand: undo them with [Manual uninstall](#manual-uninstall).

Both games need to be in a Steam library: the launcher finds them through Steam.

**GTA V's folder** (the one with `GTA5.exe`):

1. Copy `dist\gta_bridge.asi` and `dist\ProtoCompositor.asi` into it.
2. Copy `gta_compositor\shaders\ProtoPassthrough.fx` into its `reshade-shaders\Shaders` folder (make the folder
   if it isn't there). If that folder has no `ReShade.fxh`, copy `third_party\ReShade.fxh` there too.
3. Copy the `.txt` files from `release\baseline\GTA` into it.
4. Switch the effect on in ReShade:
   - With no `ReShadePreset.ini` yet, copy `release\baseline\GTA\ReShadePreset.ini` into it.
   - Otherwise start GTA, open ReShade's overlay (**Home**) and tick `ProtoPassthrough`. To edit the preset
     instead, add `ProtoPassthrough@ProtoPassthrough.fx` to its `Techniques=` and `TechniqueSorting=` lines,
     comma-separated. Your preset is the file `PresetPath=` names in `ReShade.ini`.
5. Add a line `-nobattleye` to `commandline.txt`. Make the file if it isn't there.
6. Make `gta_autostart.txt` holding one line: the full path of `scripts\Start-Bridge.ps1` in the unzipped folder,
   for example `C:\Games\MercerMode\scripts\Start-Bridge.ps1`. Save it as UTF-8.

**GTA's settings:** turn *Pause Game On Focus Loss* off, in GTA's *Settings*, or in
`Documents\Rockstar Games\GTA V\settings.xml` set `<PauseOnFocusLoss value="0"`.

**Prototype's folder:** copy every file from `release\baseline\Prototype` into it. Nothing more:
`prototype_headless.asi`, and `winmm.dll` (Ultimate ASI Loader) when Prototype has no ASI loader, are copied there
each time GTA starts Prototype.

## Play

1. **Start GTA V** from Steam as usual and pick **Story Mode** yourself.
2. **Wait.** Prototype and the bridge start by themselves. Prototype's window may come up behind GTA's: leave it
   running. Within about a minute Mercer takes over your character.
3. **Play on the controller** with GTA's window in front.

| Key | What it does |
|---|---|
| **F7** | Turns the bridge off and on |
| **F5** | Opens Prototype's own pause menu, and GTA pauses with it. **F5** again, or the pad's **Start**, closes it. Don't load a checkpoint or quit from that menu: the bridge's empty Prototype world doesn't survive it. |
| **Esc / pad's Start** | GTA's pause menu, as usual. Prototype pauses with it and Mercer is hidden until you unpause. |

- Mercer can die. When Los Santos takes the last of his health, GTA's *wasted* screen comes up and he's back with
  a full bar where GTA respawns you.
- GTA's police follow his disguise. His blows and kills get him wanted. A disguise they didn't see him take fools
  them, and they search his last known spot until that runs out. Changing in their sight doesn't work.

**To stop:** quit GTA, then close Prototype.

**Not in this version:** Prototype's vehicles (tanks, helicopters) and strike teams, the thermal and infected
vision modes, the upgrade menu (Select is disabled while playing), and Prototype's own death and checkpoints
(GTA's wasted screen and respawn stand in for them). Walls inside interiors don't stop him.

**Known issue:** attacking civilians while disguised as one doesn't give you wanted stars yet.

## Screen resolution

The bridge adapts to your screen. It renders Prototype's view of Mercer from GTA's camera, with GTA's field of
view and aspect ratio, and places that picture over GTA's frame by screen position. So GTA can run at any
resolution, and Prototype doesn't have to match it.

- **GTA V:** use your monitor's normal resolution.
- **Prototype:** set it in Prototype's own options. Its window is in the background, but Mercer is drawn from
  it at **half Prototype's resolution**, so a higher setting makes him sharper and costs more GPU.
  1920×1080 or higher is a good choice. The limit is 5120×2880: above that, Mercer doesn't show and
  `prototype_headless.log` says why.

Tested with GTA at 2560×1440 (16:9) and Prototype at 1920×1200 (16:10). Ultrawide (21:9, 32:9) and 16:10
monitors for GTA haven't been tested yet. If Mercer looks stretched or sits off his spot on yours, please open an
issue with your resolutions and both logs.

## If something goes wrong

**The logs** are the first place to look:
- `gta_bridge.log` in GTA V's folder.
- `prototype_headless.log` in Prototype's folder.
- `gta_autostart.log` in GTA V's folder says how Prototype was started.
- The previous session's logs are kept as `.log.old`.

| What you see | What to check |
|---|---|
| `Install.cmd` says something is missing | Install what it names (see [Before you install](#before-you-install)), then run it again. |
| Prototype never starts | Did you unzip somewhere permanent and run `Install.cmd` from there? Read `gta_autostart.log`. To see the error yourself: with GTA in story mode, open PowerShell in the unzipped folder and run `powershell -ExecutionPolicy Bypass -File scripts\Start-Bridge.ps1 -SkipGtaLaunch -NoStoryModeWait`. |
| Prototype starts but Mercer never appears | Is your ReShade 6.8 or newer *with full add-on support*? `ReShade.log` in GTA's folder says `ProtoCompositor: registered with ReShade` when it is. Open ReShade's overlay (**Home** key) and check that `ProtoPassthrough` is ticked. |
| `prototype_headless.log` says the build is not supported | Your Prototype is not the Steam build the bridge knows. Verify it in Steam (*Properties → Installed Files → Verify integrity*). |
| GTA pauses when you click away | *Pause Game On Focus Loss* is back on: turn it off in GTA's settings. |
| GTA crashes at start after a GTA update | ScriptHookV needs updating for the new GTA build. Wait for its update. |

Still stuck? Open an issue and attach both logs.

## Uninstall

Close both games and double-click **`Uninstall.cmd`** in the folder you installed from.

Everything the bridge added is removed, and every setting it changed is put back. ScriptHookV and ReShade stay:
remove them yourself if you installed them only for this.

**Before you play GTA Online**, uninstall, or at least make sure `-nobattleye` is gone from GTA's
`commandline.txt` and the `.asi` files are out of GTA's folder.

To update to a new version: run `Uninstall.cmd` from the old folder, then install the new one.

### Manual uninstall

Close both games, then remove or undo each of these:

- **GTA V's folder:**
  - `gta_bridge.asi` and `ProtoCompositor.asi`.
  - `reshade-shaders\Shaders\ProtoPassthrough.fx`, and `ReShade.fxh` if you copied it.
  - `gta_hide_player.txt`, `gta_walls.txt`, `proto_compositor.txt` and `gta_autostart.txt`.
  - `ProtoPassthrough@ProtoPassthrough.fx` in your ReShade preset.
  - `-nobattleye` in `commandline.txt`.
- **GTA's settings:** *Pause Game On Focus Loss*, back on if you had it on.
- **Prototype's folder:**
  - `prototype_headless.asi` and `prototype_headless.ini`.
  - The `prototype_*.txt` files from `release\baseline\Prototype`.
  - `winmm.dll`, if you had none before. If there is a `winmm.dll.bridge-backup`, rename it back to `winmm.dll`.
  - If there is an `args.txt.bridge-backup`, rename it back to `args.txt`.

## Credits and license

- ScriptHookV and its ASI loader by Alexander Blade. ReShade and its add-on API by crosire. Ultimate ASI Loader by
  ThirteenAG. nlohmann/json by Niels Lohmann.
- The passthrough pattern follows [universal-modder](https://github.com/rehan-remade/universal-modder)'s
  Minecraft × GTA V example.
- Built with AI coding agents (opencode, then Claude Code by Anthropic), directed and play-tested by a human.

No game files, extracted assets or decompiled code are included. Everything runs against your own copies of both
games. Not affiliated with Rockstar Games, Take-Two, Activision or Radical Entertainment.

MIT License (see `LICENSE`). Third-party notices are in `THIRD_PARTY_NOTICES.md`.

Building it yourself, or working on it: [`docs/DEVELOPING.md`](docs/DEVELOPING.md).
