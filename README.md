# Lunar: Eternal Blue: Widescreen, Easy on the Eyes

**The Sega CD's Lunar: Eternal Blue, rebuilt as a native Linux program for people whose eyes notice everything.**

Hiro, Ruby and a girl from the Blue Star, as Working Designs brought them over in 1995. Now in widescreen, gliding at 240 pictures a second. Towns reach out to the edges of your screen with their people in them, the camera walks without hiccups, and the disc drive has learned to hurry.

It started with one question: *why does this game hurt my eyes?* The answer is a chain of small things: whole-pixel jumps, a camera that stumbles, floors full of tiny dots, a flash every time you stop. Each one was measured in the running game first, then fixed. This page shows how.

**Linux only, released as an AppImage. You need your own copy of the game (disc) and your own Sega CD BIOS.**

| | |
|---|---|
| **240** | pictures a second, from a game that draws 60 |
| **16:9** | towns, dungeons, the world map and battles: 398 game pixels across instead of 256, and nothing is stretched |
| **0** | times the wide sides went missing in the latest play session: 25,067 frames of maps and 48,339 frames of battles |
| **15,624 : 0** | pictures shown on a plasma TV in two test runs, and how many of them had to be repeated |
| **3.4 → 2.3 s** | going into a battle, with fast disc loading |
| **0** | changes to the story, the enemies or the music. Battle speed, Random battles and the world map dash change how it plays, and only if you use them |

> **Still being played!** So far I've played up to **Taben's Peak**, and I'm still going. Nobody has played what comes after it in this version. [What that means for you](#how-far-has-it-been-played)

**Jump to:** [Features](#features) · [Download and play](#download-and-play) · [Monitor or TV?](#monitor-or-tv) · [What computer you need](#what-computer-you-need) · [How the tricks work](#how-the-tricks-work) · [Troubleshooting](#troubleshooting) · [Building it yourself](#building-it-yourself)

---

## Features

Everything in these tables is a row in the menu: press **F1** or **Esc**, or **Back/Select** or the **PS/Guide** button on a controller. Don't like something? Turn it off. In the menu, green means the usual value and yellow means you changed it. Changes are saved.

### Easy on the eyes

| Row | Choices (**default**) | What it does |
|---|---|---|
| **High refresh rate** | **On** / Off | Four even pictures per game frame at 240 Hz, instead of one picture held four times. |
| **Steady camera** | **On** / Off | The original camera stops for a frame now and then while you walk. Here the map glides through. |
| **Gentle start** | **On** / Off | The map picks up speed over a sixth of a second instead of jumping to full speed. |
| **Still softening** | Off / Light / **Medium** / Strong | For monitors. No sudden snap to razor sharpness when the picture stops. |
| **Soften busy floors** | Off / **Light** / Medium / Strong | Cobblestones, caves and sand lose a little of their harsh dots, the way a tube TV blended them. People and text stay sharp. |
| **Calm healing statues** | **On** / Off | No white flash over the whole screen when a statue heals you. Sound and healing stay the same. |
| **Smooth fine patterns** | **On** / Off | Checkerboard shadows are shown as the colour they were meant to be, so they don't flash while scrolling. |
| **Smooth character motion** | **On** / Off | People glide along with the map instead of hopping. |

### Widescreen and size *(new)*

| Row | Choices (**default**) | What it does |
|---|---|---|
| **Widescreen** | Off / **16:9** | More of the map at both sides, with its people. In battles the background goes on. |
| **Smooth scaling** | **On** / Off | Fine lines keep their thickness while the map moves, instead of pulsing. |
| **Pixel-perfect size** | On / **Off** | Every game pixel exactly the same size, with black borders. |

### Gameplay

| Row | Choices (**default**) | What it does |
|---|---|---|
| **Battle speed** | **Normal** / 2x / 3x / 4x | Battles run faster, sound included. Walking and story scenes stay as they are. |
| **Random battles** | **Normal** / Half / Quarter / Eighth | Fewer battles in dungeons. |
| **World map dash** | **On** / Off | Hold **B** on the world map to walk at town speed, twice as fast. |
| **Fast disc loading** | Off / Fast seek / **Fast seek + read** | Shorter waits at battles, doors and menus. |

### And also

**Save states** with nine slots, their date and time, one key to save (**F5**) and an **undo** for the last load. A **TV mode** for plasma TVs ([below](#monitor-or-tv)). Controllers just work, PlayStation 3 pads too: the one you press a button on is the one that plays.

> **If you are sensitive to flashing lights:** the options above calm the picture while you walk, and the healing statues. They do **not** remove the other flashes the game makes on purpose. Magic in battle and story scenes can still flash.

---

## Download and play

1. Download the `.AppImage` from the [Releases](../../releases/latest) page and put it in a folder of its own.
2. Make it executable: right-click it, open **Properties → Permissions**, and tick **Allow executing as program**. Or run `chmod +x` on the file in a terminal.
3. Double-click it. The first time, it asks for two files of yours:
   - your **Sega CD BIOS**
   - the **`.cue` file** of your *Lunar: Eternal Blue* disc

It checks the BIOS, converts the disc once, and remembers both.

**Which BIOS and disc?** The disc is the USA release, as cue/bin. The BIOS is the USA **Model 1, version 1.10**, CRC32 `C6D10268`, SHA-256 `807384678ef259494d943eddb6954dfc7069693d0dde0c424e2028488d88e81a`. Nothing from the game or the BIOS is included in the download.

| Key | Controller (PlayStation names) | What it does |
|---|---|---|
| **Arrows** | D-pad | Walk |
| **Z / X / C** | **Square / Cross / Circle** | The game's A / B / C buttons |
| **Enter** | **Start** | Start |
| **X** (hold) | **Cross** (hold) | Dash on the world map |
| **F1** or **Esc** | **Select** or **PS** | Menu |
| **F5** | | Save a state into the chosen slot |
| **F3** | | Chart of the picture timing |

Settings, in-game saves, save states and a log are kept in the folder `userdata`, next to the AppImage. **To update, replace the AppImage and keep `userdata`.** Your in-game saves stay as they are.

**Save states** keep working after an update. Should a future version ever be unable to read an old one, it says so and changes nothing. Loading a state never touches your in-game saves. Use both: the in-game save is the one that counts.

### How far has it been played?

**From a new game up to Taben's Peak**, on a 240 Hz monitor, with parts of it on a plasma TV, and many battles at every speed. **Everything after that is untested.** I'm still playing, and this page will move along with me.

That matters more here than in an emulator. The game's code was translated ahead of time, and the port never guesses: if it reaches a piece of code that wasn't translated, it **stops with a message**. So save often. If it happens to you, please open an Issue with the last lines of `userdata/logs/Lunar.log`, and keep your save. That is how the missing piece gets added.

---

## Monitor or TV?

One row decides: **Screen**, under *Video*. Change it, then restart the game.

| Screen | What it does | For |
|---|---|---|
| **Monitor** | As many pictures a second as your screen can show, widescreen, still softening | An LCD, LED or OLED monitor, best at 120 Hz or more |
| **TV 60 Hz** | 60 pictures a second paced by the TV itself, whole-pixel scaling, the original shape | A plasma TV, or any 60 Hz TV |
| **TV 60 Hz, fill** | The same, but as big as the screen allows | A TV where you'd rather have the size |

**Why a plasma TV wants 60, not 240.** It lights each picture for a moment, then goes dark, so motion stays sharp to your eye. A monitor holds each picture until the next one comes, and your eye smears it. The 240 pictures a second are there to fight *that*. A plasma doesn't have the problem. What it needs is perfect timing: never a picture skipped, never one shown twice.

**On the PC:** switch off a desktop compositor that also waits for the screen. On XFCE that's *Window Manager Tweaks → Compositor → Enable display compositing*. On the plasma it made this difference: 37 repeated pictures in 3 minutes with it on, and 1 in nearly 4 minutes with it off, right at the start. Also make sure that the desktop itself is set to 60 Hz.

**On the TV:** use *Game* mode, turn motion smoothing off, and set the picture size to *Just Scan* or *Screen Fit*. Plasma screens can keep a faint image of things that never move, so take breaks.

---

## What computer you need

| | 240 Hz monitor, widescreen | Plasma TV, 60 Hz |
|---|---|---|
| **Processor** | AMD Ryzen 7 2700 | Intel Core i5-4670K (2013) |
| **Graphics card** | AMD Radeon RX 6600 | AMD Radeon HD 7800 |
| **Screen** | 1920 × 1080 at 240 Hz | 1024 × 768 at 60 Hz |
| **System** | CachyOS, KDE Plasma, Wayland | CachyOS, XFCE, X11 |

These two computers are what was really tested. Anything similar or newer should be fine, but that's my guess. If you try something else, I'd love to hear how it went.

**About the Linux version.** The AppImage uses a few things from your system: **SDL2**, **Python 3**, **Zenity or KDialog** (for choosing files), and the basic library **glibc 2.38 or newer**. That should cover Ubuntu 24.04, Fedora 39, Debian 13, Arch, CachyOS and anything newer, but only CachyOS was tried. To see your glibc, run `ldd --version`.

**Windows:** there is no build, because I couldn't test one. There are [untested steps](#windows-not-tested) for building it.

---

## How the tricks work

The game's own Sega CD code was translated to C with [segacdrecomp](https://github.com/mstan/segacdrecomp), so it runs as a PC program rather than in an ordinary emulator. It still thinks it's on a Sega CD: 60 frames a second, one picture each. The port looks at how every one of those pictures is built, and **makes a better one from the same parts.** The game itself never notices.

**In this section:** [240 pictures](#240-pictures-out-of-60) · [Steady camera](#steady-camera-walking-without-hiccups) · [Still softening](#still-softening-blurring-the-picture-so-it-looks-sharper) · [Dots and fine lines](#dots-checkerboards-and-fine-lines) · [Widescreen](#widescreen-looking-over-the-edge) · [Fast disc](#a-disc-drive-that-hurries) · [Gameplay](#battle-speed-random-battles-and-dash) · [Save states](#save-states-that-survive) · [TV mode](#tv-mode-the-tv-is-the-clock)

### 240 pictures out of 60

Walking moves the map 2 game pixels per frame. A 240 Hz monitor shows each of those frames four times, and then the whole map jumps. Eyes that follow the map see that as judder and smear.

![The game moves the map every fourth picture, the port moves it a little in every picture](docs/images/240-pictures.svg)

**Taking the picture apart.** A Sega CD picture is made of layers: two maps lying on top of each other, a window for text, and up to 64 little sprites on screen. After every frame, a second processor core rebuilds each layer as its own picture. The graphics card then stacks them up four times, each time slid along by another quarter of the way. Your party moves with the ground, and every other person glides from their old spot to their new one.

**Trust, but check.** The Sega CD's own picture is still made for every frame, and the rebuilt layers are compared with it. If they don't match, that one frame shows the game's picture instead.

**The screen is the clock.** The game follows the refresh of your monitor, not the other way round. In the last long session 107,588 pictures were made at 240 Hz, and not one was dropped. The few that came late were nearly all around loading and the start of a battle.

### Steady camera: walking without hiccups

This one is Lunar's own. While you walk, the game now and then needs a moment to load more map, and the camera **stands still for a single frame**. On an old TV nobody noticed. On a sharp monitor it's a stumble, again and again.

![The game's camera drops to zero for single frames, the port keeps an even speed](docs/images/steady-camera.svg)

- **It glides through.** The port keeps the map about five frames behind the real camera. When the game stops for a frame, there's still some way left to glide.
- **It starts gently.** The first steps of a walk speed up over nine frames, so your eyes can lock on before a busy floor starts to slide.
- **It eases out.** When you stop, the map comes to rest softly instead of hitting a wall.

Only the picture trails, by about 10 game pixels at most in the walk above. Your real position, walls, doors and battles are exactly where they always were.

The party needed care of its own. At first it was fixed to the screen while the map glided under it, and it bounced a little whenever you walked into a wall. Now party and ground move as one.

### Still softening: blurring the picture so it looks sharper

This is the strangest trick here, and the one you'll miss most when it's off.

On an LCD or OLED monitor, every picture stays lit until the next one arrives. While your eyes follow a moving map, each held picture smears a tiny bit across your retina. Even at 240 Hz a scrolling map looks *slightly* soft. The moment you stop walking, the smear is gone and the picture snaps to razor sharp. That snap happens every time you stop, hundreds of times an hour, and sensitive eyes read it as a small flash.

The usual cures work on the moving side: black pictures in between, a flickering backlight, more pictures per second. This one goes the other way: **it softens the still picture to match the moving one.**

![Softening fades out when a walk starts and comes back after it stops](docs/images/still-softening.svg)

- The softening is a very light 3 × 3 blur, mixed in at **40 %** (*Medium*). *Light* is 30 %, *Strong* 50 %.
- **It's tiny.** It reaches exactly one pixel of your screen, not one pixel of the game. Pixel art stays crisp, and text stays easy to read.
- **It's tied to the speed of the map.** At walking speed it's gone, because your eyes are already doing the job. It fades in about a tenth of a second and never switches.

It was first made for [Final Fantasy Mystic Quest](https://github.com/gabbycat4/FinalFantasyMysticQuestWidescreenEasyOnTheEyes). TV mode leaves it off: a plasma TV has almost no smear to match.

### Dots, checkerboards and fine lines

The artists of 1994 painted for tube TVs, and they counted on the blur. On a sharp monitor their tricks fall apart into dots.

**Checkerboards.** The see-through shadow of a house is really a checkerboard: one dark pixel, one clear pixel. While the map moves, that flashes. *Smooth fine patterns* finds these spots and shows the average, which is the shadow the artist wanted.

**Busy floors.** Cobblestones have mortar lines that are almost black beside almost white stones. *Soften busy floors* takes the edge off, on floors and backgrounds only.

**Fine lines.** 224 lines of game on 1080 lines of screen is 4.82 screen pixels per game pixel. There's no such thing as 0.82 of a pixel, so some lines get 5 and some get 4. While the map moves, a brick wall seems to pulse.

![With plain scaling a mortar line is 5 or 4 pixels wide, with smooth scaling the width stays nearly the same](docs/images/smooth-scaling.svg)

*Smooth scaling* draws the map at a whole-number size first, then stretches that the last little bit. The edges get a touch softer, and the pulsing is gone.

### Widescreen: looking over the edge

The lazy way to widescreen is to stretch the picture. This one shows **398 game pixels across instead of 256**, more than half as much again, and the picture stays exactly as tall as it was.

**Towns, dungeons and the world map.** The whole map lies in the game's memory, ready to be read. The port takes the two sides straight from there.

![The original picture shows 256 pixels of the map in memory, the wide picture 398, with people at the sides](docs/images/widescreen-map.svg)

Before a single one was drawn, a robot walked around for 48,000 frames and wrote down what the map in memory promised for the sides. Then it waited until those places really scrolled into view. Of 1.86 million pixels, 99.8 % were right. The rest was most likely water, which had moved on in the meantime.

But a map alone isn't a world.

- **People.** The game already keeps track of people well outside its own picture. The old screen simply cut them off. So they were there all along, and now you see them come.
- **The end of the map.** Walk to the edge of a town, and there's nothing left to show beyond it. Instead of a black bar sliding in, the view slows down over the last bit and comes to rest, while you walk on toward the edge.
- **Menus and shops** are boxes on top of the map in this game. So the map simply stays where it is, all the way across.
- **Three little blinks.** Closing a menu could make the sides go black for a sixtieth of a second, and loading a game for three whole seconds. All three were found by watching every single frame, and now the sides stay until the picture itself goes dark.

**Battles.** We looked at every battle background on the disc, about a hundred of them. All are 272 pixels wide, and the screen only ever showed 256. So 16 real pixels were waiting there since 1994. After those, the picture goes on as its own mirror image:

![The battle background is 272 pixels wide, the rest of the wide picture is mirrored](docs/images/widescreen-battle.svg)

A hill that was cut off at the edge now meets its own other half, and there is no seam.

**What still has black sides:** the title screen, the movies and the story pictures. Those were painted for the old shape, and there is nothing more to show.

### A disc drive that hurries

A Sega CD drive reads 75 blocks a second, and takes its time to find them. Making it faster sounds easy. One early try froze at the Sega logo.

![Waiting times around battles, with the original drive speed and with fast loading](docs/images/fast-disc.svg)

The console expects certain blocks to pass by at a certain pace. So now the drive only hands over an extra block when the game has **picked up the last one**. Finding a place on the disc takes a single frame, and loading runs up to four times as fast.

Then towns stuttered: with a faster drive, the game loaded too much at once while you walked. So the drive hurries only while the picture **stands still**. The moment anything moves, it's back at its original speed. Battle music comes from the disc too, and plays as it always did.

### Battle speed, random battles and dash

**Smooth busy areas.** Places with many people, like the carnival, were too much for the original console: the whole game skipped moments while you walked. While you walk, the game now gets twice the computing speed. Battles, story scenes and movies keep their original timing. You can switch it off in F1 > Gameplay.

**Quick talk taps.** The game used to miss a quick press of the talk or menu button while you were walking, so it could seem like somebody didn't answer. Now most of those presses count.

**Battle speed.** At 2x, 3x or 4x, more game frames are played for every one you see, with the sound sped up to match. It starts and ends with the battle.

**Random battles.** The game counts your steps in a dungeon. The port slows that counter down, so battles come later, and every one of them is a normal battle.

**Dash.** On the world map you walk at half the speed of a town. Hold B, and you walk at town speed there too.

### Save states that survive

A save state is a snapshot of the whole console. Usually it only fits the exact version of the program that made it. Here it carries a format number instead, so your states keep loading after an update.

**Fixed in 0.2.2:** if you loaded a state in the middle of a sped-up battle (2x to 4x), the map came back with black sides, and without the 240 Hz smoothness. Sped-up battles are drawn in a simpler way, and after the load the picture didn't notice that the battle was gone. It only recovered when the next battle ended. Now a load tells it right away.

And because everybody loads the wrong slot sooner or later: before every load, the game you were playing is put into the slot called **undo**.

### TV mode: the TV is the clock

A Sega CD makes 59.92 pictures a second, a TV shows 60. The difference sounds like nothing, but about every twelve seconds it costs a picture, and you see a hitch. In TV mode **the TV sets the pace**, and the game runs a tiny bit faster to keep up.

In two test runs on the plasma, 15,624 pictures were shown, and not one was repeated. The time between them was 16.7 milliseconds. For 99 of every 100 it was 17.1 or less.

### Want even more detail?

[`notes.txt`](notes.txt) is the diary of this port, with every measurement, wrong turn and fix. The changes to the engine are in [`patches/`](patches). The figures on this page are drawn by [`docs/readme_figures.py`](docs/readme_figures.py): the curves come from the port's own formulas, the loading times were measured, and the map and the landscape are sketches.

---

## Troubleshooting

- **It stops with a message about code that wasn't recompiled:** you've found a new place! See [How far has it been played?](#how-far-has-it-been-played)
- **It stutters at 240:** press **F3** for the chart. Green bars are smooth, orange is a repeated picture, red a missed one. Close busy programs, or try 120 Hz.
- **Taking a screenshot makes it hitch:** that's normal, and it passes.
- **The flash at starts and stops is still there:** check that Still softening is *Medium*, then try *Strong*.
- **It stutters on a TV:** a desktop compositor is probably waiting for the screen a second time. See [Monitor or TV?](#monitor-or-tv)
- **Black bars at the sides:** Widescreen needs Screen on *Monitor* and High refresh rate *On*. The title, the movies and the story pictures always have them. If they appeared after loading a save state, you have 0.2.1 or older: get the newest version.
- **The AppImage won't start:** start it from a terminal to see why. If FUSE is missing, run it with `--appimage-extract-and-run`. If it asks for `libcrypto.so.4`, you have version 0.1.0: get the newest one.
- **No window for choosing files:** install Zenity or KDialog, or start the AppImage with `--bios PATH --disc PATH`.

---

## Building it yourself

Only needed if you want to change the code, or if the AppImage does not run on your system. **The game's code is not in this repository.** Your own disc is translated on your own computer, so you need the disc and the BIOS for this as well.

### Linux

You need Git, CMake, Ninja, GCC, Python 3 and SDL2.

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

The engine patches in `patches/` are applied in `external/segacdrecomp`'s working tree, never committed there.

### Windows (not tested)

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

---

## Legal

You must own *Lunar: Eternal Blue* and a Sega CD. No disc, no BIOS and no translated game code are included here or in the download.

*Lunar: Eternal Blue* © 1994 Game Arts / 1995 Working Designs. This is an unofficial fan project, not affiliated with or endorsed by them or Sega.

This project is licensed under the PolyForm Noncommercial License 1.0.0 ([`LICENSE`](LICENSE)): free to use, share and change, not to be sold. The engine (segacdrecomp, segagenesisrecomp) is under its own PolyForm Noncommercial terms, recomp-ui is MIT, the parts from ares are ISC, and libchdr is BSD. The AppImage carries all of these texts in `usr/share/doc/lunar/licenses/`.

## Credits

- **Matthew Stanley (mstan)**: [segacdrecomp](https://github.com/mstan/segacdrecomp) and segagenesisrecomp, the recompiler and engine this is built on, and SonicCDRecomp, whose front end and launcher this started from.
- The **ares** team (parts of the Sega CD hardware model), **libchdr** and **SDL2**.
- Easy-on-the-Eyes work by gabbycat4, with Claude (Anthropic).
