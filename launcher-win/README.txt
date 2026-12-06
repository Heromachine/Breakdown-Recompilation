Breakdown Recompilation 0.3.1 for Windows
=========================================

A native PC build of Breakdown (Xbox, Namco, 2004), recompiled from your
own copy of the game. No game data is included: the first time you start
it, it asks for your Breakdown (USA) disc image and builds the game from
it, on your computer.

What you need
-------------
- Windows 10 or 11, 64-bit
- A graphics card with Direct3D 11
- Your own Breakdown (USA) Xbox disc image (.iso)
- About 6 GB of free disk space for the one-time build
- An Xbox-style controller is recommended

Starting
--------
Keep the whole folder together (Breakdown.exe needs the tools folder
beside it). It runs from anywhere, but the one-time build is faster from
a local disk than from a network share.

1. Run Breakdown.exe.
   (Windows may warn that it is from an unknown publisher: choose
   "More info", then "Run anyway".)
2. First time only: choose your disc image and press Continue. The game
   is built from it. This takes a few minutes and happens once.
3. Press Play.

Later launches go straight to the menu. Updating to a new release
rebuilds the game once, the same way.

What's new in 0.3.1
-------------------
- Mouse and keyboard: play with a mouse and keyboard, with the game's
  own moves and lock-on. It is on unless you turn it off, and a
  controller works at the same time. See "Mouse and keyboard" below.
- Every mod in the launcher: the launcher's Mods page now has every
  setting the game's page has (Brightness is under Options), and the
  title screen's Options has a Mods row too.
- Shadow quality: sharper shadows under people, from Low (the original)
  to High.
- Full screen now fills the screen when Resolution is above 1x. Before,
  it needed F11 after pressing Play.
- A crash in the sound code during play is fixed.
- Esc goes back in Options and on the Mods page, like Backspace.

What's new in 0.3.0
-------------------
- Mods: a new page in the game's own menus with picture, effect and
  gameplay options, and a Mods page in the launcher for the display
  ones. Everything starts at the original game's setting. See "Mods"
  below.
- Smoother play: the stutter in busy scenes and in-game cinematics is
  gone, and the game sends its graphics work to the GPU faster.
- Sharper textures: the game's own smaller texture versions are now
  used, so distant surfaces shimmer less. Generated mipmaps and
  anisotropic filtering on the Mods page go further.
- Picture fixes: Alex's hair no longer turns pink near fire, and no
  longer vanishes after a kill.
- Saves: saving to one slot could replace a different save. That is
  fixed, and save folders written under the wrong name by earlier
  builds are renamed when the game starts, so those saves are kept.
- Laptops with two graphics chips now use the faster one.
- A freeze is fixed: after a while in play, often in a cutscene, the
  music could stop, then voices, then the picture. The game's threads
  now wait their turn where the game expects them to.

Mods
----
In the game, choose Options, then Mods: on the title screen's Options it
is under Sound Settings, and in the pause menu's Options the same. The
page has three groups; A opens a group and B goes back. "Set to Defaults"
puts everything back.

The launcher's Mods page, beside Options, has every setting too, except
Brightness, which is under Options there. Both pages change the same
settings; the launcher's apply when you press Play.

Display
- Resolution: draws the game at 1x to 4x its original size. Applies the
  next time the game starts.
- Widescreen: a 16:9 picture in gameplay. Movies and menus stay 4:3.
  Applies the next time the game starts.
- Field of view: how wide the view is, from the original 65 degrees up
  to 100.
- Brightness: on top of the game's own Adjust Screen setting.
- Generated mipmaps: smooths textures that still shimmer.
- Anisotropic filter: keeps textures sharp at steep angles.
- Shadow quality: sharper shadows cast by people. Low is the original;
  Medium draws them in twice the detail, High in four times, which needs
  a faster graphics card. Changes straight away.

Effects
- Bloom: the glow around bright lights, from off to twice the original.
- Fog intensity, fog distance and fog brightness.

Gameplay
- Fast pickups: eating, drinking and picking up guns and ammo go up to
  four times faster. Everything speeds up while it happens, enemies too.
- Button layout: six alternative layouts for gameplay. Menus keep their
  usual buttons.
- God mode: your health goes back up after each hit. A hit big enough
  to empty the bar in one go still kills. Meant for testing.
- Mouse and keyboard: on unless you turn it off. Mouse sensitivity and
  Invert mouse set how the mouse looks. See "Mouse and keyboard" below.

Mods are saved in mods.ini in your saved games folder.

Mouse and keyboard
------------------
Click in the game to take the mouse; that click doesn't shoot. The
mouse is let go in menus, movies and loads, and when you switch to
another window. A controller works at the same time.

  W A S D       move               Mouse          look
  Shift (hold)  walk               Left button    punch, fire
  Space         jump               Right button   left punch, reload
  F (hold)      block              Both buttons   Shockwave, slide, grab
  C or Ctrl     crouch             R              reload
  V             Boost              Mouse wheel    switch weapon
  Q             lock on            1 2 3 4        D-pad weapons
  E             pick up, use       G              throw a grenade
  Z             center camera      Esc            pause

In menus, GAME OVER included: arrow keys to move, Enter or Space to
choose, Backspace to go back (Esc too, in Options and on the Mods page).
The game's moves work as on a controller: S and left button is the
Kick, Space twice with S held is a backflip.

The game turns at a few set speeds, so very slow mouse moves turn in
small steps, and the fastest turn is about 250 degrees a second; a
quicker flick finishes a moment after the mouse stops.

Options
-------
- Brightness: Original, in the middle, matches the original game. Move
  the slider left for a darker picture, right to lighten the dark parts.
  It is the same setting as Brightness on the game's Mods page; the one
  you changed last applies.
- Full screen: fills the screen, with black bars at the sides on a
  widescreen monitor (unless Widescreen is on) so the picture keeps its
  shape. F11 or Alt+Enter switches at any time, in the game as well.
- Saved games folder: where your saves are kept. Choosing a new folder
  does not move saves already made; copy them across yourself. "Open
  folder" shows the current one.

Known issues in 0.3.1
---------------------
- In some rooms the background music plays a short repeating fragment
  instead of the music. Turning the BGM slider down in the game's sound
  settings silences it.
- Loading after dying and choosing Retry can take a long time.
- Some textures appear a moment late.

Where things are kept
---------------------
%LOCALAPPDATA%\BreakdownRecomp\
    settings.ini   the disc image you chose, and your Options
    work\          the extracted game and the build (delete it to rebuild)
    logs\          launcher, build and game logs; please include the
                   newest ones with any bug report

Saved games, and mods.ini, are in %LOCALAPPDATA%\xboxrecomp\ unless you
choose another folder in Options (the default is where earlier builds
kept them, so existing saves carry over).

Close the game window to quit (Alt+F4 in full screen).

Controls in the menus: mouse, keyboard, or an Xbox-style controller
(D-pad or left stick to move, A to choose, B to go back).
