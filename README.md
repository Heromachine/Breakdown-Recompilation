# Breakdown Recompilation

**Version 0.3.2** — early, incomplete release. Windows only.

A launcher that turns **your own copy** of the original Xbox game *Breakdown* (Namco, 2004) into a
native Windows build, using a fork of [xboxrecomp](https://github.com/Heromachine/xboxrecomp) to
statically recompile the game's code into C rather than emulating it instruction by instruction.

**No game data is included.** The first time you start it, it asks for your Breakdown (USA) disc
image and builds the game from it, on your computer.

## New in 0.3.2

### 60 frames a second

A new **Frame rate** setting plays the game at **30** frames a second, the original, or **60**.
The game's own timing follows the frame rate, so everything moves at the right speed, only
smoother. It is in the Display group on the launcher's Mods page and on the game's own Mods page,
from the title screen or the pause menu, and it changes straight away, so you can compare in game.
The menus already ran at 60. 60 needs a faster PC, more so at a higher Resolution.

### No more black bars

Breakdown draws its picture 448 lines tall inside a 480-line frame. The TVs of the time hid the
gap at the top and bottom; a PC screen shows it as two black bars. 0.3.2 enlarges gameplay,
cutscenes and movies by about 7% to fill the frame, keeping their shape, so a sliver (about 3%)
is trimmed at each side. With Widescreen on it works the same way.

### Choose where the game goes, and play without the disc image

- The first build now asks **where the recompiled game goes** (about 3 GB), on any drive. The
  default is the usual place in `%LOCALAPPDATA%`.
- **Options** has a new **Recompiled game folder** setting to move it later. Breakdown restarts and
  either copies the game there, then offers to remove the old copy, or builds it there again from
  your disc. A folder that already holds the built game is used as it is.
- **The disc image is needed only to build.** Once the game is built, it starts even if the image
  has been moved or deleted.

### Fixes

- **Choose folder...** for the saved games folder no longer freezes the launcher.
- **Shadow quality** moved to the Effects group, to make room for Frame rate.
- Only the newest 10 build logs and 10 game logs are kept.

<details>
<summary><b>New in 0.3.1</b></summary>

- **Mouse and keyboard**: full mouse and keyboard play, built on the game's own controls. On by
  default; a controller works at the same time. See [Mouse and keyboard](#mouse-and-keyboard).
- **Every mod, before you start**: the launcher's Mods page has every setting from the game's own
  Mods page, and the title screen's Options has a Mods row too.
- **Sharper shadows**: Shadow quality draws the shadows under characters in up to four times the
  detail.
- **Full screen** fills the screen when Resolution is above 1x, **a crash** in the sound code is
  fixed, and **Esc** goes back in Options and on the Mods page.

</details>

> ### ⚠️ This is early and incomplete
>
> It is playable, but it is not finished. Known issues in 0.3.2:
>
> - In some rooms the background music plays a short repeating fragment instead of the music.
>   Turning the BGM slider down in the game's sound settings silences it.
> - Loading after dying and choosing Retry can take a long time.
> - Some textures appear a moment late.

## What you need

- Windows 10 or 11, 64-bit
- A graphics card with Direct3D 11
- Your own Breakdown (USA) Xbox disc image (`.iso`)
- About 3 GB of free disk space for the recompiled game, on any drive you choose
- An Xbox-style controller, or a mouse and keyboard

## Running it

1. Download `Breakdown-Recompilation-v0.3.2-windows-x64.zip` from
   [Releases](../../releases) and extract it. Keep the whole folder together — `Breakdown.exe`
   needs the `tools` folder beside it. The one-time build is faster from a local disk than from a
   network share.
2. Run `Breakdown.exe`. Windows may warn that it is from an unknown publisher: choose
   **More info**, then **Run anyway**.
3. First time only: choose your disc image and press **Continue**.
4. First time only: choose where the recompiled game goes (about 3 GB; the default is in
   `%LOCALAPPDATA%`, any other drive works too) and press **Continue**. The game is built there;
   this takes a few minutes and happens once (and once more after updating to a new release).
5. Press **Play**.

Later launches go straight to the menu, even if the disc image has been moved or deleted.

Updating from 0.3.1 or earlier: extract 0.3.2 anywhere and run it. It asks once where the game
goes (**Continue** keeps the usual place), then rebuilds it once. Your saves, Options and mods
carry over.

### Options

- **Brightness** — *Original*, in the middle, matches the original game. Left is darker, right
  lightens the dark parts. It is the same setting as Brightness on the game's Mods page; the one
  you changed last applies.
- **Full screen** — borderless, with black bars on a widescreen monitor (unless Widescreen is on)
  so the picture keeps its shape. F11 or Alt+Enter switches at any time, in game as well.
- **Saved games folder** — where saves are kept. Choosing a new folder does not move existing saves.
- **Recompiled game folder** — where the built game lives, about 3 GB. Choose a folder on another
  drive to free space; Breakdown restarts and copies the game there (then offers to remove the old
  copy) or builds it there again from your disc.

Menus work with mouse, keyboard or controller (D-pad/left stick to move, A to choose, B to go back).

### Mods

In the game, choose **Options**, then **Mods**, on the title screen or in the pause menu. A opens a
group, B goes back, and **Set to Defaults** puts everything back. The launcher's **Mods** page,
beside Options, has every setting too, except Brightness, which is under Options there. Both pages
change the same settings; the launcher's apply when you press Play.

| Group | Settings |
|---|---|
| Display | Resolution (1x to 4x; applies at the next start), Frame rate (30, the original, or 60; changes straight away), Widescreen (16:9 in gameplay, movies and menus stay 4:3; next start), Field of view (65° to 100°), Brightness, Generated mipmaps, Anisotropic filter |
| Effects | Bloom (off to twice the original), fog intensity, fog distance, fog brightness, Shadow quality (Low is the original; Medium and High draw shadows in two and four times the detail) |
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
    work\          the extracted game and the build (delete it to rebuild), unless you chose
                   another folder: a chosen folder gets a BreakdownRecomp folder inside it
    logs\          the launcher log and the newest 10 build and game logs -- include the
                   newest with any bug report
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
