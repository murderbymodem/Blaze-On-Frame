# PS2toFrame

How Gungriffon Blaze (PS2, USA, `SLUS-20080`) became a native VR game on the Steam
Frame: every step, what went wrong, and what fixed it. Written so that somebody else
could repeat it, or try it with another game.

What runs how is explained in the [README](README.md#how-the-game-runs). Addresses and
measurements are in [docs/NOTES.md](docs/NOTES.md). This file contains no game code.

**Contents**

1. [Overview](#1-overview)
2. [Getting the game to boot](#2-getting-the-game-to-boot)
3. [Hooks: putting new code into the game](#3-hooks-putting-new-code-into-the-game)
4. [Free look](#4-free-look)
5. [72 pictures per second](#5-72-pictures-per-second)
6. [ARM64](#6-arm64)
7. [Making it fast enough](#7-making-it-fast-enough)
8. [VR](#8-vr)
9. [The cockpit in a wide view](#9-the-cockpit-in-a-wide-view)
10. [HD textures](#10-hd-textures)
11. [The AppImage](#11-the-appimage)
12. [What broke on the real headset](#12-what-broke-on-the-real-headset)
13. [The graphics faults](#13-the-graphics-faults)
14. [How changes were tested](#14-how-changes-were-tested)
15. [Doing this with another game](#15-doing-this-with-another-game)

## 1. Overview

| | |
| --- | --- |
| From | PlayStation 2: a 295 MHz MIPS processor, two vector units, its own graphics chip |
| To | Steam Frame: Snapdragon 8 Gen 3 (ARM64), Adreno 750, SteamOS, OpenXR, Vulkan |
| Recompiler | [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp), pinned to `265be956` in `scripts/setup.sh` |
| Renderer | PCSX2's hardware renderer, which the recompiler includes |
| Our part | 23 hooks in the game, the code in `src/`, three patches in `patches/`, the installer |

The way of one picture:

```text
your disc ─ translator ─ C++ ─ our hooks ─ clang ─ ARM64 program     (once, at setup)

game step ─ camera + head ─ vector programs ─ drawing commands       (while playing)
          ─ PCSX2's renderer: left eye, then right eye ─ OpenXR ─ headset
```

## 2. Getting the game to boot

**Read the disc.** The main program is `SLUS_200.80`. Its checksum is compared first
(SHA-1 `516add5b61a7f86199a5db9f920633267e9fbc36`), because every address below is only
right for this release.

**Find the hidden half of the code.** The first translation stopped with
`missing code at 0x003FD700`. The main program holds only about half of the game. The
rest is in five raw files, called overlays, which the game loads over each other at that
one address:

| File | Contents |
| --- | --- |
| `GRIFFON.BIN` | The missions |
| `TITLE.BIN` | Title and menus |
| `DATABASE.BIN` | Weapon database |
| `OPEN.BIN` | Opening |
| `MCCHECK.BIN` | Memory card check |

The program lists them as empty, so a recompiler cannot notice them.
`scripts/prepare_overlays.py` hands them over directly, with their first instruction as
the entry point. After that the game booted on desktop Linux and played the training
mission.

**Translate all of it.** Many functions are named only in tables, and the translator
stopped looking too early: an eighth of `GRIFFON.BIN` was missing. This hid well,
because the console part translated the missing code while playing. See
[section 12](#12-what-broke-on-the-real-headset) for the damage it did. Patch 3 makes the
search go on to the end of the file.

## 3. Hooks: putting new code into the game

This is the real advantage of recompiling. The translated game is C++ with a label for
each address, so a call can be added at an exact instruction. `scripts/apply_hooks.py`
does it after every translation, and stops if an address is not found exactly once.

| Hooks | Purpose |
| --- | --- |
| 1 | The camera's matrix was just stored: add the head's turn and place |
| 1 | The lens was just set: widen it to what the headset shows |
| 7 | The mission loop: extra pictures between two steps |
| 3 | Cockpit and objects are about to be drawn: blend them, place the cockpit |
| 2 | Marks on enemies: draw them at the right place for a turned head |
| 1 | The wait for the next refresh: skip it in one go |

To find such places we compared the console's memory between two runs that differed in
one thing (a turned mech, a pressed stick), and then read the code that writes there.

## 4. Free look

The view is one 64-byte matrix per camera, written once per picture (`0x00451A40`, hook
at `0x0042DD30`). The head's turn is multiplied in just after the game has stored it, and
only for drawing.

- The game's own world never sees the head. Aim, enemies and random numbers stay the same.
- Turning the view by 25, 60, 90 and 180 degrees showed no missing scenery: what the game
  skips depends on the same matrix.
- The first version turned the compass and texts with the head. In the headset that was
  unpleasant. Now the whole cockpit and HUD stay with the mech, as in the original.

## 5. 72 pictures per second

The headset shows at least 72 pictures per second; the game makes 60 and moves its world
one step per picture, with many whole-number counters. Changing the step would have
changed the game.

So the world keeps its 60 steps, and `src/high_rate.hpp` draws 72 pictures:

1. One run of the mission loop in six is extra. It uses the game's own pause flag, so
   everything is drawn and nothing moves.
2. Step counter and pads are put back afterwards, so the game never notices.
3. Camera, objects and cockpit are blended between the last two steps. The world is shown
   up to 17 ms late, the head is not.

Smoke, fire and shots are not blended. Checked against the original rate at 20 moments:
19 pictures identical, one with a small difference near a distant enemy.

## 6. ARM64

`scripts/build_arm64.sh` builds with clang against Valve's Steam Runtime 3 SDK for ARM64.
The recompiler's source needed no changes for this.

- **Never allow fused multiply-add** (`-ffp-contract=off`). ARM64 compilers like to join a
  multiplication and an addition; the result differs in the last bit, and the game's
  world with it.
- The build was run on a normal computer with QEMU. With the plain software renderer the
  pictures were identical to the x86-64 build, pixel for pixel, and the console's memory
  was too, except for four clock bytes.
- The SDK lacks `libshaderc`, which PCSX2's renderer needs, so we bring it along.

## 7. Making it fast enough

There are 13.9 ms per pair of pictures. The first test on the headset gave about 110
pictures per second for *one* flat view. The graphics chip was hardly busy; the limit was
the one thread that runs the game. Two big parts of its work were not real work:

| Problem | Fix |
| --- | --- |
| 25 small programs for vector unit 0 were interpreted, 4,000 times per picture | `tools/vu0_programs.cpp` takes them from the player's disc and they are compiled. 7 million calls were compared with the interpreter: no difference |
| The game's wait for the next refresh was run turn by turn | A hook skips all turns at once, with the same count of cycles |

After that: 166 to 187 pictures per second.

PCSX2's renderer was chosen over the recompiler's own one. Both were about as fast here at
the original resolution, but PCSX2's uses the chip's normal drawing hardware and allows
higher resolutions (3 times is the default) and texture packs.

## 8. VR

`src/xr.cpp` connects to the headset through OpenXR.

**Two eyes from one picture.** The first version ran the mission loop twice, once per
eye. That was too slow on the headset: world, sticks and sound all became slow. Now the
game sends each picture once. The renderer keeps the commands, shows the left eye, moves
every point sideways by its distance, and draws again for the right eye. The game sends
that distance as depth, exactly 2^24 / distance.

**Scale.** 10 game units are one metre, read off the range display: an enemy 970 units away
shows 97.

**Time.** The headset's clock sets the pace. If pictures come late, the world catches up
with steps that are not shown (at most 3), and the console's clock and the sound follow
the same time. Tested at 72, 50, 36 and 24 pictures per second: always 60 steps per
second, and sound at normal speed within 0.4 %.

**Flat things.** Menus and films hang on a virtual screen. Texts, crosshair and marks have
no distance in the original, so the renderer places them in front of the mech.

**Controllers.** `XR_VALVE_frame_controller_interaction`, with Touch and Index as
fallbacks. Valve's OpenXR on ARM64 Linux accepts only programs that ask for version 1.0.

## 9. The cockpit in a wide view

The original shows 55 degrees, and the edges of the television cut off the gun and the
instruments. The headset shows about 120 degrees per eye. At their old places they would
float, small and cut off, in the middle.

First we drew missing parts of the cockpit ourselves. That was thrown away: it did not
look like the original. Now nothing is added:

- The instruments grow and move outward by the ratio of the two views.
- The gun moves back beside the pilot until its muzzle appears as far out as it should.
- Texts, crosshair and compass grow by at most 1.4 times, to stay easy to read.

## 10. HD textures

PCSX2 can replace textures with a pack. The one used here is by
[callofcthuloo](https://gbatemp.net/members/callofcthuloo.718224/). The installer gets it from its author's link;
it is not in the AppImage. Three repairs were needed (patch 3):

- Enlarging a texture pushed its transparency slightly above what the PS2 calls opaque,
  and black boxes appeared behind the readouts. The value is now limited.
- Replaced textures flickered in the distance. They now get smaller copies when loaded.
- Unpacked textures stayed in memory for good, up to 40 GB. Now they do not.

## 11. The AppImage

Recompiled code is made from the game, so it must not be shared. The AppImage therefore
brings a **compiler**, not the game: the translator, clang for ARM64, the finished console
part and our hooks. On the headset it

1. checks the player's disc image,
2. reads the code from it, translates it and adds the hooks,
3. compiles and links it,
4. downloads the texture pack and a scan of the original cover from where they were
   published, if wanted, and uses them only if their checksums are the known ones,
5. adds the game to the Steam library as a VR title, while Steam is closed.

`scripts/build_appimage.sh` stops if a file from the game got into it. More in
[docs/APPIMAGE.md](docs/APPIMAGE.md).

## 12. What broke on the real headset

Everything above worked on a computer with a simulated headset. The real one found this:

| What the player saw | Cause | Fix |
| --- | --- | --- |
| Missions stayed on a flat screen | An early version had translated missing code while playing and stored it on the headset. That copy has none of our hooks, and every later version used it again | Translate everything at setup, never while playing; delete the old copy |
| VR did not start when the headset lost track of the head's place | We waited 100 ms for each pair of pictures, and none came. The world ran at an eighth of its speed | Go on with the last known place |
| No sound effects | The extra pictures use the pause flag, and the game's mixer stops all effects while paused | Leave the mixer out of extra pictures |
| World at the wrong speed | The headset sometimes tells an earlier time than before, and our clock started anew each time | A clock that runs evenly and is only drawn towards the headset's |
| **The mech barely moved** (7 m/s in place of 66) | Steam adds an ordinary second gamepad. A time in milliseconds lay in the future half of the time, a subtraction wrapped around, and the resting second pad won every other picture | The stick that is pushed further counts |
| VR stopped at the end of a mission | The game leaves the loop past the address we had hooked | Hook the place that every way out passes |

Two lessons. **Test with old files in place**, not only with a clean folder. And **let the
program write down what the game does**: the log's `[mission]` lines (steps, seconds,
metres walked, stick position) showed that the sticks were lost on the way, after several
wrong guesses.

## 13. The graphics faults

The headset's system log filled with `gpu fault`: the graphics chip read from random
addresses. Nobody saw anything wrong in the picture. This took the longest, and most
ideas were wrong.

**Ruled out by tests on the headset:** resolution, drawing in tiles, compression, the
quick depth map, missing waits, early shader start, prefetching, other programs
interrupting, priority, and the chip's sleep between pictures. 194,000 pieces of simple
drawing without the game gave no fault, so the game's drawing had to be involved.

**What found it:** `installer/find-fault.sh`. A small Vulkan layer
(`tests/gpu/pick_layer.cpp`) leaves out drawing steps while the game runs. The script
starts the mission again and again, halves the list of steps, and ends with the guilty
one. It needed 12 minutes on the headset. (Its first version kept one run going and looked
too late, since the faults come in bursts at the start. All its answers were wrong.)

**The cause** is a mistake in the PCSX2 code used here:

- The step blends by itself, so its shader reads the picture it draws into.
- If the driver can do that without waiting ("framebuffer fetch"), PCSX2 takes back its
  request for a wait. But the render pass named the picture as readable only if a wait was
  requested.
- So the shader read something that was never set up. The Adreno 750 then uses whatever
  lies in the memory of each of its shader processors.

A software renderer read black in the same place: a black wedge on the water after a shot.
So the picture had been wrong too, briefly.

**The repair** is one condition in `GSDeviceVK.cpp` (patch 3). 156 pictures match those of
PCSX2's other way of drawing that step, and on a simulated Adreno 750 the driver now sets
up what it did not before. On the headset a session of almost 7
minutes, most of it in a mission, then had no fault at all.

Useful for others with this chip: Mesa can pretend to be an Adreno 750 on any computer
(`src/freedreno/drm-shim`, `FD_CHIP_ID=0x43051401`), and `FD_RD_DUMP` with `cffdump` shows
exactly what would go to the chip.

## 14. How changes were tested

- **Same input, same game.** The recompiled game always runs the same way with the same
  input. Saved states and scripted presses make two versions comparable, picture by picture
  and byte by byte.
- **An independent judge.** When two ways of drawing differ, the recompiler's own exact
  renderer decides, not the eye.
- **A headset without a headset.** `GGB_CLOCK`, `GGB_LENS` and `GGB_STEREO` play one, and
  `tests/frame_controllers_layer.cpp` stands in for controllers, lost tracking and uneven
  times.
- **Make sure a test can fail.** One comparison said "identical" only because the scene
  did not contain what was changed. Now the uses are counted along.
- **Check scripts for the headset** (`installer/check-*.sh`, `find-fault.sh`): the player
  starts one command and sends one text file back.

## 15. Doing this with another game

What carries over: the recompiler, the ARM64 build, the two eyes from one picture, OpenXR
and controllers, the installer. What is new work for each game:

1. **Boot it** with ps2-native-recomp on a desktop computer. If it stops with "missing
   code", look for overlays.
2. **Compile everything ahead of time**, and check the log for code that is still
   interpreted.
3. **Find the camera's matrix** and the lens, and hook just after they are written.
4. **Find the main loop**: where it draws, where it moves the world, how it pauses.
5. **Find out what the depth values mean**, and how long a metre is.
6. **Separate world and HUD**, and decide what should stay with the player.
7. **Measure on the headset early.** Its limits are not those of a desktop computer.
8. **Keep the game's own rules untouched.** Add around them; the moment the head or the
   picture rate changes the game's world, everything becomes hard to test.

Use only your own disc, and never share recompiled code, disc images or files taken from
them.
