# Breakdown Recompilation

**Version 0.3.1** — early, incomplete release. Windows only.

A launcher that turns **your own copy** of the original Xbox game *Breakdown* (Namco, 2004) into a
native Windows build, using a fork of [xboxrecomp](https://github.com/Heromachine/xboxrecomp) to
statically recompile the game's code into C rather than emulating it instruction by instruction.

**No game data is included.** The first time you start it, it asks for your Breakdown (USA) disc
image and builds the game from it, on your computer.

## New in 0.3.1

### Play with mouse and keyboard

Breakdown was made for a controller. 0.3.1 adds full **mouse and keyboard** play, built on the
game's own controls: **W A S D** to move, the **mouse** to look, the **left button** to punch and
fire, **Q** to lock on, **Space** to jump. Each key sends the game the same input a controller
would, so the game's moves work just as they do on a pad: S and the left button is the Kick,
Space twice with S held is a backflip.

- On by default. A controller works at the same time, so you can switch whenever you like.
- Click in the game to take the mouse; it is let go in menus, movies and loads, and when you
  switch windows.
- Mouse sensitivity and Invert mouse are on the Mods page.
- Menus work from the keyboard too: arrow keys to move, Enter or Space to choose, Backspace to
  go back.

Every key is in the [Mouse and keyboard](#mouse-and-keyboard) table below.

### Every mod, before you start

The launcher's **Mods** page now has every setting from the game's own Mods page, in Display,
Effects and Gameplay groups: resolution, widescreen, field of view, shadows, mipmaps, filtering,
bloom, fog, fast pickups, button layouts, god mode and the mouse (Brightness sits under Options).
Set everything up before you press Play.

The **title screen's Options** has a **Mods** row too, drawn in the title menu's own style, so you
no longer have to start a game and pause it to reach the mods.

### Sharper shadows

A new **Shadow quality** setting draws the shadows under Alex and everyone else in more detail:

| Setting | Shadows |
|---|---|
| Low | the original: stair-stepped edges |
| Medium | twice the detail |
| High | four times the detail, clean edges; needs a faster graphics card |

It changes straight away, so you can compare in game.

### Fixes

- **Full screen** now fills the screen when Resolution is above 1x. Before, it needed F11 after
  pressing Play.
- **A crash** in the sound code during play is fixed.
- **Esc** goes back in Options and on the Mods page, like Backspace.

<details>
<summary><b>New in 0.3.0</b></summary>

- **Mods**: a new page in the game's own menus with picture, effect and gameplay options, and a
  Mods page in the launcher for the display ones. Everything starts at the original game's
  setting. See [Mods](#mods).
- **Smoother play**: the stutter in busy scenes and in-game cinematics is gone, and the game sends
  its graphics work to the GPU faster.
- **Sharper textures**: the game's own smaller texture versions are now used, so distant surfaces
  shimmer less. Generated mipmaps and anisotropic filtering on the Mods page go further.
- **Picture fixes**: Alex's hair no longer turns pink near fire, and no longer vanishes after a kill.
- **Saves**: saving to one slot could replace a different save. That is fixed, and save folders
  written under the wrong name by earlier builds are renamed when the game starts, so those saves
  are kept.
- **Laptops** with two graphics chips now use the faster one.
- **A freeze is fixed**: after a while in play, often in a cutscene, the music could stop, then
  voices, then the picture.

</details>

> ### ⚠️ This is early and incomplete
>
> It is playable, but it is not finished. Known issues in 0.3.1:
>
> - In some rooms the background music plays a short repeating fragment instead of the music.
>   Turning the BGM slider down in the game's sound settings silences it.
> - Loading after dying and choosing Retry can take a long time.
> - Some textures appear a moment late.

## What you need

- Windows 10 or 11, 64-bit
- A graphics card with Direct3D 11
- Your own Breakdown (USA) Xbox disc image (`.iso`)
- About 6 GB of free disk space for the one-time build
- An Xbox-style controller, or a mouse and keyboard

## Running it

1. Download `Breakdown-Recompilation-v0.3.1-windows-x64.zip` from
   [Releases](../../releases) and extract it. Keep the whole folder together — `Breakdown.exe`
   needs the `tools` folder beside it. The one-time build is faster from a local disk than from a
   network share.
2. Run `Breakdown.exe`. Windows may warn that it is from an unknown publisher: choose
   **More info**, then **Run anyway**.
3. First time only: choose your disc image and press **Continue**. The game is built from it; this
   takes a few minutes and happens once (and once more after updating to a new release).
4. Press **Play**.

Updating from 0.3.0 or 0.2.2: extract 0.3.1 anywhere and run it. The game is rebuilt once, and
your saves, Options and mods carry over.

### Options

- **Brightness** — *Original*, in the middle, matches the original game. Left is darker, right
  lightens the dark parts. It is the same setting as Brightness on the game's Mods page; the one
  you changed last applies.
- **Full screen** — borderless, with black bars on a widescreen monitor (unless Widescreen is on)
  so the picture keeps its shape. F11 or Alt+Enter switches at any time, in game as well.
- **Saved games folder** — where saves are kept. Choosing a new folder does not move existing saves.

Menus work with mouse, keyboard or controller (D-pad/left stick to move, A to choose, B to go back).

### Mods

In the game, choose **Options**, then **Mods**, on the title screen or in the pause menu. A opens a
group, B goes back, and **Set to Defaults** puts everything back. The launcher's **Mods** page,
beside Options, has every setting too, except Brightness, which is under Options there. Both pages
change the same settings; the launcher's apply when you press Play.

| Group | Settings |
|---|---|
| Display | Resolution (1x to 4x; applies at the next start), Widescreen (16:9 in gameplay, movies and menus stay 4:3; next start), Field of view (65° to 100°), Brightness, Generated mipmaps, Anisotropic filter, Shadow quality (Low is the original; Medium and High draw shadows in two and four times the detail) |
| Effects | Bloom (off to twice the original), fog intensity, fog distance, fog brightness |
| Gameplay | Fast pickups (up to four times faster), six alternative button layouts for gameplay, God mode (meant for testing; a hit that empties the bar in one go still kills), Mouse and keyboard (on by default), Mouse sensitivity, Invert mouse |

Mods are saved in `mods.ini` in your saved games folder.

### Mouse and keyboard

Click in the game to take the mouse; that click doesn't shoot. The mouse is let go in menus,
movies and loads, and when you switch to another window. A controller works at the same time.

| Key | Action | Key | Action |
|---|---|---|---|
| W A S D | move | Mouse | look |
| Shift (hold) | walk | Left button | punch, fire |
| Space | jump | Right button | left punch, reload |
| F (hold) | block | Both buttons | Shockwave, slide, grab |
| C or Ctrl | crouch | R | reload |
| V | Boost | Mouse wheel | switch weapon |
| Q | lock on | 1 2 3 4 | D-pad weapons |
| E | pick up, use | G | throw a grenade |
| Z | center camera | Esc | pause |

In menus, GAME OVER included: arrow keys to move, Enter or Space to choose, Backspace to go back
(Esc too, in Options and on the Mods page). The game's moves work as on a controller: S and left
button is the Kick, Space twice with S held is a backflip.

The game turns at a few set speeds, so very slow mouse moves turn in small steps, and the fastest
turn is about 250 degrees a second; a quicker flick finishes a moment after the mouse stops.

### Where things are kept

```
%LOCALAPPDATA%\BreakdownRecomp\
    settings.ini   the disc image you chose, and your Options
    work\          the extracted game and the build (delete it to rebuild)
    logs\          launcher, build and game logs -- include the newest with any bug report
%LOCALAPPDATA%\xboxrecomp\    saved games and mods.ini (unless you choose another folder)
```

## Building from source

The release is assembled on Linux and cross-compiled for Windows with Zig.

- `launcher-win/` — the Windows launcher (Dear ImGui on Direct3D 11). `fetch_toolchain.sh`
  downloads the embeddable Python, Zig, CMake/Ninja and Capstone; `build.sh` builds
  `Breakdown.exe`; `make_release.sh` assembles the release folder
  (`OUT=... XBOXRECOMP=/path/to/xboxrecomp ./launcher-win/make_release.sh`).
- `xboxrecomp.pin` — the xboxrecomp commit this release was tested with. `make_release.sh`,
  `tools/regenerate.py` and every CMake build warn (without stopping) when your xboxrecomp
  checkout is at a different commit.
- `tools/regenerate.py` — the recompile pipeline the launcher runs on the user's machine (extract
  the ISO, lift the XBE with xboxrecomp, apply the seed list). `regenerate.sh` is the Linux wrapper.
  After regenerating, run `apply_spin_fixes.py`.
- `src/` — the host entry point, and manual overrides that take precedence over the generated
  code for specific functions.
- `launcher/` — a Linux launcher (C#); not released yet.

Nothing game-derived belongs in this repository; see `.gitignore`.

## Credits and licences

- [xboxrecomp](https://github.com/sp00nznet/xboxrecomp) by sp00nznet — MIT
- [xemu](https://github.com/xemu-project/xemu) — GPL-2.0-or-later; xboxrecomp's APU and NV2A
  libraries are derived from it, and it was the ground truth for this work
- [Dear ImGui](https://github.com/ocornut/imgui) — MIT
- [Liberation fonts](https://github.com/liberationfonts/liberation-fonts) 2.1 (Serif Bold, Sans
  Regular) — SIL Open Font License 1.1; the in-game Mods page's lettering, embedded unmodified in
  xboxrecomp
- [stb_truetype](https://github.com/nothings/stb) by Sean Barrett — public domain
- [Capstone](https://www.capstone-engine.org/), [Python](https://www.python.org/),
  [Zig](https://ziglang.org/), [CMake](https://cmake.org/) and [Ninja](https://ninja-build.org/),
  bundled for the one-time build under their own licences

*Breakdown* is © Namco. This project is not affiliated with or endorsed by Namco or Microsoft.
