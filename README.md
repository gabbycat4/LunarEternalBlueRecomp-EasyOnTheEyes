# Lunar: Eternal Blue - Easy on the Eyes

An unofficial **native Linux** version of **Lunar: Eternal Blue** (Sega CD, Working Designs
1995), made with static recompilation: the game's own 68000 code is translated to native
code, so there is no emulator interpreting it. On top of that it adds **240 Hz smooth
scrolling**, a set of **Easy on the Eyes** options for modern LCD/OLED screens, a **TV mode**
for 60 Hz TVs (plasma), **faster disc loading**, **faster battles** and **save states**.

**Two ways to get it:** download the AppImage from Releases, or build it yourself (below).
Linux x86_64 only; there is no Windows version.

**Tested up to the town of Takkar** (see [Tested](#tested)); everything after that is
untested so far.

**Bring your own game:** you need your own **Lunar: Eternal Blue (USA)** disc rip (cue/bin)
and your own **Sega CD (USA) Model 1 BIOS v1.10**. Nothing from the game or the BIOS is
included.

## Features

| | |
|---|---|
| **240 Hz** | Towns, dungeons, the world map and battles move at your display's refresh rate (4 pictures per game frame at 240 Hz), with the display as the clock: the game runs at exactly 60 frames per second and every refresh gets a new picture. Movies and menus show the game's own pictures. |
| **Steady camera** | The original camera stops for a frame now and then while you walk (when it loads more map), which looks like a stutter on a sharp screen. The picture glides through those stops at an even speed. |
| **Gentle start** | When you start walking the screen speeds up over a sixth of a second instead of jumping to full speed, so your eyes can lock on before busy floors start to slide. |
| **Soften busy floors** | Off, Light (default), Medium or Strong. Tiny high-contrast dots on floors (cobblestones, caves, sand) are softened a little, the way a CRT blended them. Floors and backgrounds only: characters and text stay sharp. |
| **Smooth fine patterns** | Fine checker patterns (shading, and the see-through checker shadows of houses) are shown as their average colour so they don't flash while scrolling, like a CRT blended them. |
| **Smooth scaling** | On by default. The map is drawn at a whole-number size and then smoothly stretched to fill the screen, so fine lines (bricks, roof tiles) keep the same thickness while the map moves instead of rippling. Slightly softer edges; not used with Pixel-perfect size. |
| **Smooth character motion** | People and objects glide with the map between pictures, and your party moves together with the ground when you start, stop or turn. |
| **Pixel-perfect size** | Every game pixel gets the same whole number of screen pixels (black borders where the screen isn't a multiple). |
| **Screen: Monitor / TV** | TV 60 Hz for a 60 Hz TV such as a plasma: exactly one picture per refresh, the TV paces the game, sharp whole-number size (or "fill" to fill the screen). |
| **Fast disc loading** | Fast seek, or fast seek + 4x reads on loading screens (going into battle, doors, menus). While you walk the drive stays at its original speed, so scrolling stays smooth. |
| **Random battles** | Normal, Half, Quarter or Eighth as often in dungeons. It slows the game's own step counter, so every battle is still a normal battle. |
| **World map dash** | Hold B (Cross on a PlayStation pad, X on the keyboard) on the world map to walk at town speed. Towns and dungeons are unchanged. |
| **Battle speed** | Normal, 2x, 3x or 4x: battles run faster (with sped-up sound); walking, towns and cutscenes stay normal. |
| **Save states** | 9 slots: Save State / Load State any time. Loading a state never changes your in-game saves. |
| **Controllers** | Every controller is opened; the one you press a button on plays. PlayStation 3 pads (USB or Bluetooth) work, the PS button opens the menu. |

Every option is in the in-game menu (**F1** or **Esc**, or the controller's Back/Select or
PS/Guide button) and is saved. In-game saves are never touched by any option.

## Playing

1. Download `LunarEternalBlue-EasyOnTheEyes-<version>-x86_64.AppImage` from Releases, put it
   in its own folder and make it executable (`chmod +x`).
2. Start it. The first time it asks for your **Sega CD BIOS** and your **Lunar: Eternal Blue
   disc's `.cue` file**, checks the BIOS, and converts the disc once (it is remembered).
3. Your settings, saves, save states, the converted disc and a log live in `userdata/` next
   to the AppImage. To update, replace the AppImage and keep `userdata/`.

Needs on your system: **SDL2**, **python3**, and **Zenity or KDialog** (the file picker).
Keyboard: arrows, Z/X/C = A/B/C, Enter = Start. Controllers: Square = A, Cross = B,
Circle = C, Start = Start.

### Monitor or TV?

| Your screen | F1 > Video > Screen |
|---|---|
| A high refresh monitor (120/144/240 Hz) or any desktop monitor | **Monitor** (default) |
| A 60 Hz TV (plasma, older LCD TV), sharp picture with borders | **TV 60 Hz** |
| The same, picture filling the screen | **TV 60 Hz, fill** |

The Screen choice takes effect the next time you start the game. A plasma TV draws each
picture with its own short light pulses, so it gains nothing from 240 Hz; what it needs is
exactly one new picture on every refresh, which TV mode gives it.

**Small hitches every few seconds on a TV?** Turn off your desktop's compositor while you
play (XFCE: Settings > Window Manager Tweaks > Compositor > untick "Enable display
compositing"). Tested on a plasma: 37 repeated pictures in 3 minutes with it on, 1 (at
start-up) in nearly 4 minutes with it off. The display must also really run at 60 Hz: set
it in the desktop's display settings, not only in the TV's or monitor's own menu.

## How the 240 Hz works

The Sega CD draws 60 pictures a second. After each game frame the video chip's state is
rebuilt as layers (the two map planes, the window, sprites) on a worker thread. The graphics
card then draws in-between pictures: the map shifted by a quarter, half and three quarters
of that frame's camera step, each sprite sliding from its old screen position to its new
one. Every frame the layers are checked against the real picture; a frame that doesn't
match is shown as the game drew it. The monitor's refresh (VSync) is the clock, so every
refresh gets exactly one picture.

## Tested

Played natively from boot through the opening, Lucia's tower, the Destiny, the forest after
it and the world map up to the **town of Takkar**, with many battles at every battle speed,
on a 240 Hz monitor and on a 60 Hz plasma TV (TV mode). **Everything after Takkar is
untested.** This is a strict recompiler: if
the game reaches code that wasn't recompiled, it stops with a message instead of guessing.
If that happens, please open an issue with the last lines of `userdata/logs/Lunar.log`
(and keep your save).

## Building from source

```sh
git clone --recursive https://github.com/gabbycat4/LunarEternalBlueRecomp-EasyOnTheEyes.git
cd LunarEternalBlueRecomp-EasyOnTheEyes
bash tools/lunar_engine_patches.sh      # engine patches (save states, word RAM, probe, fast disc)
# your BIOS as "Sega CD (U) - Model 1 v1.10 (1992).bin" and your disc as work/lunar.sgcd
# (external/segacdrecomp/tools/segacd/disc_image.py your.cue work/lunar.sgcd)
python3 tools/lunar_generate.py capture # runs the game interpreted to find its code
python3 tools/lunar_generate.py generate
python3 tools/lunar_generate.py build
bash tools/release/make_appimage.sh
```

The engine patches in `patches/` are applied in `external/segacdrecomp`'s working tree,
never committed there. `notes.txt` is the full development diary.

## Credits

- **Matthew Stanley (mstan)**: segacdrecomp and segagenesisrecomp (the recompiler and
  runtime this is built on) and SonicCDRecomp (the front end and launcher this started from).
- The ares team (parts of the Sega CD hardware model), libchdr, SDL2.
- Built by gabbycat4 with Claude (Anthropic).

Lunar: Eternal Blue © 1994 Game Arts / 1995 Working Designs. This project is not
affiliated with them or with Sega.

## Licenses

LunarEternalBlueRecomp is licensed under the **PolyForm Noncommercial License 1.0.0**
(`LICENSE`): free to use, share and change for noncommercial purposes. The engine
(segacdrecomp, segagenesisrecomp) is under its own PolyForm Noncommercial terms; recomp-ui
is MIT; the ares-derived parts are ISC; libchdr is BSD. The AppImage carries all of these
texts in `usr/share/doc/lunar/licenses/`.
