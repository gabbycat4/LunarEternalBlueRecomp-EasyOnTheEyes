# Lunar: Eternal Blue - Easy on the Eyes

An unofficial **native Linux** version of **Lunar: Eternal Blue** (Sega CD, Working Designs
1995), made with static recompilation: the game's own 68000 code is translated to native
code, so there is no emulator interpreting it. On top of that it adds **240 Hz smooth
scrolling**, a set of **Easy on the Eyes** options for modern LCD/OLED screens, a **TV mode**
for 60 Hz TVs (plasma), **faster disc loading**, **faster battles** and **save states**.

**Two ways to get it:** download the AppImage from Releases, or build it yourself (below).
Linux x86_64. There is no ready-made Windows version, but you can try building one yourself: see
[Building on Windows (untested)](#building-on-windows-untested).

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
| **Widescreen** | Off or 16:9 (F1 > Video). Towns, dungeons and the world map show more of the game's own map at both sides; nothing is stretched and the picture keeps its size. In battles the background continues mirrored at the sides. Movies, the title and the first load screen stay in the middle. People at the sides are drawn too. Off by default. High refresh rate only. |
| **Still softening** | Off, Light, Medium or Strong. A monitor shows the map a little soft while it moves and razor sharp the moment it stops; that change looks like a flash at every start and stop. This makes the whole picture a touch softer while it stands still and fades that away as you start to walk. High refresh rate only. |
| **Smooth fine patterns** | Fine checker patterns (shading, and the see-through checker shadows of houses) are shown as their average colour so they don't flash while scrolling, like a CRT blended them. |
| **Smooth scaling** | On by default. The map is drawn at a whole-number size and then smoothly stretched to fill the screen, so fine lines (bricks, roof tiles) keep the same thickness while the map moves instead of rippling. Slightly softer edges; not used with Pixel-perfect size. |
| **Smooth character motion** | People and objects glide with the map between pictures, and your party moves together with the ground when you start, stop or turn. |
| **Pixel-perfect size** | Every game pixel gets the same whole number of screen pixels (black borders where the screen isn't a multiple). |
| **Screen: Monitor / TV** | TV 60 Hz for a 60 Hz TV such as a plasma: exactly one picture per refresh, the TV paces the game, sharp whole-number size (or "fill" to fill the screen). |
| **Fast disc loading** | Fast seek, or fast seek + 4x reads on loading screens (going into battle, doors, menus). While you walk the drive stays at its original speed, so scrolling stays smooth. |
| **Random battles** | Normal, Half, Quarter or Eighth as often in dungeons. It slows the game's own step counter, so every battle is still a normal battle. |
| **World map dash** | Hold B (Cross on a PlayStation pad, X on the keyboard) on the world map to walk at town speed. Towns and dungeons are unchanged. |
| **Battle speed** | Normal, 2x, 3x or 4x: battles run faster (with sped-up sound); walking, towns and cutscenes stay normal. |
| **Save states** | 9 slots with their date and time: Save State / Load State any time, **F5** saves at once into the chosen slot. The slot **undo** holds the game as it was before the last load. States keep loading after an update of the game; if a version ever can't read an old one, it says so and changes nothing, so keep using in-game saves too. Loading a state never changes your in-game saves. In the menu green means the usual value, yellow a changed one. |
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

## Building on Windows (untested)

**Nobody has built or played this on Windows yet.** The engine underneath (segacdrecomp)
supports Windows (Sonic CD ships for it), graphics/sound/controllers go through SDL2, and
the Lunar code has small Windows shims (`game/lunar_compat.h`). It *should* work, but expect
to fix things on the way. If you get it running (or stuck), please open an issue with what
happened - that helps everyone.

**You need**
- Windows 10/11, 64-bit, and roughly 5 GB of free space.
- [MSYS2](https://www.msys2.org/) (free). Use its **UCRT64** terminal for every step below.
  GCC is recommended over Visual Studio: the battle fast-forward sound uses a GCC linker
  feature (`--wrap`) that Visual Studio does not have.
- Your own **Sega CD (USA) Model 1 BIOS v1.10** and **Lunar: Eternal Blue (USA)** cue/bin.

**Steps** (in the MSYS2 UCRT64 terminal)
```sh
# 1. Tools
pacman -Syu        # MSYS2 may ask you to close the terminal and run it again
pacman -S --needed git mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-SDL2 mingw-w64-ucrt-x86_64-python

# 2. The source (with the engine) and its patches
git clone --recursive https://github.com/gabbycat4/LunarEternalBlueRecomp-EasyOnTheEyes.git
cd LunarEternalBlueRecomp-EasyOnTheEyes
bash tools/lunar_engine_patches.sh

# 3. Your files: copy your BIOS into this folder with exactly this name:
#      "Sega CD (U) - Model 1 v1.10 (1992).bin"
#    and convert your disc (use your .cue file's real path; C:\Games is /c/Games here):
mkdir -p work
python external/segacdrecomp/tools/segacd/disc_image.py "/c/Games/Lunar Eternal Blue.cue" work/lunar.sgcd

# 4. Recompile the game from your disc and build it (capture plays the game unseen to find
#    its code; it takes a while)
python tools/lunar_generate.py capture
python tools/lunar_generate.py generate
python tools/lunar_generate.py build

# 5. An empty save memory, then play
python tools/segacd_blank_bram.py build/native/runtime/lunar.brm
./build/native/runtime/LunarRecomp.exe --bios "Sega CD (U) - Model 1 v1.10 (1992).bin" --disc work/lunar.sgcd
```
Run it from the MSYS2 terminal as above (it finds SDL2 and the other DLLs there). The
Linux launcher (file pickers, `userdata/` folder) is not used on Windows: settings,
saves and save states are kept next to the program in `build/native/runtime/`.

**Playing outside MSYS2 / giving it to someone:** copy `LunarRecomp.exe` into a folder together
with the DLLs it uses from MSYS2 (`ldd build/native/runtime/LunarRecomp.exe | grep ucrt64`
lists them, e.g. `SDL2.dll`). Never include the BIOS, the disc or `work/`.

**If a step fails:** the generator prints the command that failed; open an issue with that
output. Likely spots: a Linux-only call in the engine's tools (step 4) or in the game code
(the compiler names the file and line).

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
