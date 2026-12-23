# Blaze on Frame

An unofficial way to play your own copy of **Gungriffon Blaze** (PS2, USA,
`SLUS-20080`) on the **Steam Frame**: recompiled into a native ARM64 program, with free
look and proper VR support.

**For the Steam Frame only.** Other headsets are not supported and support for them is
not planned. Forks that add it are welcome.

A fan project, not affiliated with or endorsed by Valve or the game's owners, and not
part of Valve's Verified program.

> **Status: playable on a real Steam Frame.** The game installs from the AppImage,
> starts from the Steam library in VR, and the training mission plays at 72 pairs of
> pictures per second with head tracking, sound and the headset's controllers. The
> later missions have not been tested yet. Known problems are [below](#known-problems).

![Firing at an enemy: the right lever's trigger is lit](docs/pictures/firing.jpg)

| Walking past an enemy | Free look: the head turned to the right, the gun still aims ahead |
| --- | --- |
| ![Walking past an enemy](docs/pictures/walking.jpg) | ![Free look](docs/pictures/free-look.jpg) |

*The Steam Frame's full view from side to side, about 120 degrees, cut to 16:9 at the top and
bottom. The red levers in the cockpit are your controllers. Made on a PC with the same code,
with the [HD textures](#hd-textures) by callofcthuloo.*

**Contents:** [How it runs](#how-the-game-runs) · [Your own disc](#bring-your-own-disc) ·
[Controls](#controls) · [Known problems](#known-problems) · [For developers](#for-developers) ·
[How it was made](PS2toFrame.md)

## Goals

- Runs natively on the Steam Frame, with no PC and no streaming.
- Stereo 3D with full head tracking.
- 72 new pictures per second, the headset's lowest refresh rate, at the game's
  original speed.
- Free look: turning your head does not move the mech or its guns. The whole cockpit
  and HUD stay with the mech, as in the original.
- A cockpit HUD and menus that are readable in the headset.
- Simple to install: one AppImage, your own disc image, and a Steam library entry.

## How the game runs

**Short answer: it is a mix.** The game's own code is recompiled into a real ARM64
program. The rest of the PlayStation 2, which that code expects around it, is emulated
or rebuilt. No PS2 emulator is running the game, but parts of one are inside: the
graphics code comes from PCSX2.

```mermaid
flowchart LR
    subgraph setup["Once, on your headset"]
        disc["Your disc image"] --> tr["Translator: PS2 code to C++"]
        tr --> cc["Clang: C++ to ARM64"]
    end
    subgraph play["While you play"]
        game["Recompiled game<br/>+ our VR hooks"] --> vu["Vector programs<br/>(recompiled)"]
        vu --> gs["Graphics chip<br/>(emulated by PCSX2's renderer)"]
        game <--> iop["Sound, pads, memory card<br/>(emulated)"]
        gs --> xr["OpenXR: both eyes"]
        xr -->|"head and controllers"| game
    end
    cc --> game
```

### Part by part

| Part of the PS2 | What it does in the game | How it runs here |
| --- | --- | --- |
| **Main processor** (Emotion Engine) | All game logic: mechs, enemies, physics, menus | **Recompiled** ahead of time: PS2 code to C++ to ARM64. That includes the five code files the game swaps in and out of memory |
| **Vector unit 0** | Small 3D maths jobs, about 4,000 per picture | **Recompiled** (25 programs) |
| **Vector unit 1** | Turns 3D models into shapes to draw | **Recompiled** (119 programs). They are read from your disc at setup. One that was not found then is interpreted, and compiled in the background if the headset has a compiler |
| **Graphics chip** (GS) | Draws every picture | **Emulated** by PCSX2's hardware renderer, which redraws the PS2's commands with Vulkan on the headset's graphics chip, at a higher resolution |
| **Second processor** (IOP) | Runs the drivers for sound, pads and memory card | **Emulated**, one instruction at a time. The drivers themselves come from your disc; the system they expect around them is rebuilt in C++ |
| **Sound chip** (SPU2) | 48 voices, reverb | **Emulated**: rebuilt in C++ |
| **Film decoder** (IPU) | MPEG-2 films | **Emulated**: rebuilt in C++ |
| **System software** (BIOS, kernel) | Threads, interrupts, starting programs | **Replaced** by C++ code. No BIOS file is needed or used |
| **Disc drive, memory card, pads** | | **Replaced**: the disc is a file, the memory card is a file, the pad is the headset's controllers |

*Recompiled* means translated once, before you play, into code the headset runs
directly. *Emulated* means a program imitates the part while you play. *Replaced* means
the game asks for something and our side answers in its own way.

Most of this is the work of others:
[ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp) (translator and
console) and [PCSX2](https://github.com/PCSX2/pcsx2) (graphics).

### What this project adds

None of this exists in the original. It is new code in `src/`, called from 23 places in
the recompiled game, and changes to the recompiler in `patches/`:

- **VR:** each picture is sent by the game once and drawn twice, once per eye. The
  distance the game stores for every point gives the real depth.
- **Free look:** the head only turns the camera. The mech, its aim and the enemies never
  notice, so the game plays as it always did.
- **Zoom:** the original's zoom works in the headset too, together with free look.
- **72 pictures per second:** the world still moves 60 steps per second, as on the PS2.
  Camera and objects are blended in between.
- **The wide view:** the headset shows about 120 degrees, the original 55. The gun and
  the cockpit are placed so that they frame the wide view like the original did.
- **Your controllers in the cockpit:** two levers in the red of the original's display, on
  which everything you press lights up. `controllers = no` in `settings.txt` hides them.
- **Steam Frame controllers, HD textures** (a texture pack by callofcthuloo, optional) **and the
  installer.**

Menus and films are flat in the original, and hang on a virtual screen in front of you.

### Why not just an emulator?

Because the game's code is ordinary C++ here, new code can go right into it: "after the
camera is set, turn it with the head". That is what makes free look, 72 pictures per
second and stereo possible without changing how the game plays. It also saves the
headset from translating the main processor's code during play.

## Bring your own disc

This project contains no game files and never will. You need a disc image made
from your own copy of the USA release.

One **AppImage** sets the game up on the Steam Frame. It:

1. **Asks for your disc image**, an `.iso` or `.bin`, and lists
   the ones it finds.
2. **Checks it** is the supported release, and says what is wrong if not.
3. **Builds the game on your headset** from your own disc, once: it translates and
   compiles the code there, so the AppImage holds none of it. It can also download
   the HD texture pack.
4. **Adds the game to your Steam library** as a VR title, with the original cover.

After that you start it from Steam like any other game. More in
[docs/APPIMAGE.md](docs/APPIMAGE.md).

## HD textures

The HD textures are the work of [callofcthuloo](https://gbatemp.net/members/callofcthuloo.718224/),
not of this project: the
[Gungriffon Blaze HD texture pack](https://gbatemp.net/threads/gungriffon-blaze-slus-20080-hd-texture-pack-upscale.668367/)
on GBAtemp. All credit for them goes to callofcthuloo, and this project uses them with
their permission.

The pack is optional and not part of the AppImage. The installer downloads it from the
author's own link and checks that it is the known file. If you already have the .zip, the
installer finds it in your folders, or takes it with *I already have the texture pack…*.
Keep a copy of it, in case the link stops working some day.

The pack is not under this project's license. Please ask callofcthuloo before you use it for
something else.

## Controls

| Steam Frame controllers | In the game |
| --- | --- |
| Left stick, right stick | Aim, walk (as on the PS2; `move_stick = left` in `settings.txt` swaps them) |
| Right trigger, left trigger | R1 (fire), L1 |
| Right bumper, left bumper | R2, L2 |
| A, B, X, Y | Cross, circle, square, triangle |
| D-pad, View, Menu | D-pad, Select, Start |
| Press one stick | L3, R3 |
| Press both sticks | Where you look becomes straight ahead |

In a mission, triangle (Y) zooms. `settings.txt` is in `~/.local/share/blaze-on-frame` on the
headset, or in `~/.local/share/gungriffon-blaze-vr` if an early version set the game up there.

## Known problems

- **Only the training mission has been played** for longer on the headset.
- **Smoke, fire and shots** move 60 times per second, not 72.
- **Friend and enemy boxes** can take a moment to appear on distant units. That is how the
  original works: beyond 250 to 300 m, the gun has to point straight at a unit first.
- The left cockpit gauge is orange, but yellow with a second, independent renderer. Which
  is right on a real PS2 is not known.

What comes next is in [docs/TODO.md](docs/TODO.md).

## For developers

```bash
./scripts/build_game.sh "/path/to/your disc.cue"
```

This builds the game from your own disc image and prints the command to play it.
It needs clang, cmake, ninja, python3 and SDL2's development files. Set
`GGB_LOOK="25,0"` to try free look (degrees right, degrees up), or
`GGB_RATE=60` for the original picture rate.

`scripts/setup.sh` runs first and downloads the pinned version of
[ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp) into
`third_party/`.

- [PS2toFrame.md](PS2toFrame.md): the whole way from the disc to the headset, step by step
- [docs/NOTES.md](docs/NOTES.md): addresses, measurements and research
- [docs/APPIMAGE.md](docs/APPIMAGE.md): the installer

For the Steam Frame, `scripts/build_arm64.sh` then builds the ARM64 version on the
same computer. It also needs lld and curl, and downloads Valve's ARM64 SDK (about
700 MB). `scripts/package_frame_test.sh` packs it with a speed test for your own
headset; that package contains game code, so never share it.
`scripts/build_appimage.sh` makes the AppImage, which contains none.

**Never commit or attach** disc images, `SLUS_200.80`, extracted files or
recompiled game code. `.gitignore` blocks the usual names, but check
`git status` before each commit.

## License

[GPL-3.0](LICENSE). Two projects do most of the work here, and both are changed copies:

- [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp) by exoteric33 and
  contributors, which grew out of ps2-web-recomp by Samir Nuri. GPL-3.0, its older
  versions MIT.
- The graphics part of [PCSX2](https://github.com/PCSX2/pcsx2) by the PCSX2 Dev Team. GPL-3.0.

MIT code may become part of a GPL program as long as its notice stays; the whole is then
under the GPL. What we changed is in `patches/`. [NOTICE.txt](NOTICE.txt) names everyone,
and the AppImage shows every license under *About and licenses*. Each published AppImage
comes with a source package (`scripts/build_source_package.sh`).

The licenses cover the programs, not the [HD textures](#hd-textures), not the game and not
what the screenshots show of it:
never share the game made from your disc.
This project is not affiliated with or endorsed by Game Arts, Capcom, Working Designs,
Valve, Sony, the PCSX2 team or the authors of ps2-native-recomp.
