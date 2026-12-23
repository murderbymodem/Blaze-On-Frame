# Research notes

The way from the disc to the headset, in order, is in [PS2toFrame.md](../PS2toFrame.md).

Each item says where it came from. "Unknown" means nobody has checked yet.

## The game

| | |
| --- | --- |
| Target | USA, `SLUS-20080` (executable `SLUS_200.80`) |
| Developer | Game Arts, 2000 |
| Media | CD, raw image 484,051,008 bytes, SHA-1 `a8efa49b3f0e40d89387e5a0e6e46bbf4571e8e7` |
| Frame rate | 60 fps in the training mission (a new picture on every refresh) |
| Built with | Sony libraries version 1.6.2 (`PsII...1620` strings) |
| PCSX2 CRC (USA) | `D1E24531` |
| PCSX2 rating | 5, with no game-specific fixes listed |

No earlier recompilation, decompilation or VR project was found (December 2026).

## Code overlays

`SLUS_200.80` holds only about half of the game's code. The rest is in five raw
files that are loaded over each other at **`0x003FD700`** and entered at their
first instruction:

| File | Bytes | Contents |
| --- | --- | --- |
| `GRIFFON.BIN` | 583,440 | Missions (gameplay) |
| `TITLE.BIN` | 507,984 | Probably the title and menus (from its name) |
| `DATABASE.BIN` | 109,224 | Probably the weapon database (from its name) |
| `OPEN.BIN` | 20,096 | Probably the opening (from its name) |
| `MCCHECK.BIN` | 6,924 | Memory card check at boot (confirmed in memory) |

The executable describes them as empty segments of size zero, so the recompiler
does not notice them and stops with `missing code at 0x003FD700`.
`scripts/prepare_overlays.py` passes them in directly.

Many of their functions are named only in tables. The recompiler used to look for
those no further than the last code that calls reach, and left out an eighth of
`GRIFFON.BIN` (60 targets of `switch` tables, such as `0x00432294`). The runtime then
translated the whole file again while the game ran, stored the result in the game's
folder (`ee-live`), and used it from then on, in every later version too. That copy has
none of our hooks: missions stayed on the flat screen and the mech barely moved.
Now, through `patches/3-headset.patch`, the search goes on to the last return of the
file, the runtime no longer translates anything while the game runs, and its
interpreter runs what may still be missing. The log then says `code at 0x… is not
translated`; every such line is worth a look. Test with an old `ee-live` folder in place.

## Camera

All of this was confirmed in the running game.

| Address | What it is |
| --- | --- |
| `0x00451A40` | View matrices, 64 bytes per camera. The player's view is camera 0 |
| `0x003B9180` | Copies used for drawing (three, 64 bytes apart) |
| `0x0042DD30` | Just after the view matrix is stored; `s4` is the camera object, with its number at `+180`. **Our free look hook** |
| `0x00209490`, `0x002094D8`, `0x00209520` | Rotate a matrix about X, Y, Z |
| `0x00209130` | Multiply two matrices |
| `0x00489640` | The player's field of view in degrees; 55 without zoom |

The view is `translate(-camera) * rotate Y * rotate X * rotate Z`, written once
per frame, for row vectors: X right, Y up, Z forward.

From reading the code, not yet tested:

| Address | What it seems to be |
| --- | --- |
| `0x002119E8` | Set the field of view in degrees: `focal = 320 / tan(fov / 2)` |
| `0x002095E8` | Builds the projection and culling limits from the viewport |
| `0x00211684` | Horizontal scale of the projection. Together with `0x00212168`, this is what the community widescreen patch changes (1.0 to 0.75) |

## Cockpit and HUD

`0x0022FB68` draws the cockpit (`a0` is its data), `0x0022FA38` draws the 2D
lists on top. Confirmed in the running game:

| Address | What it is |
| --- | --- |
| Cockpit data `+4` | Heading in radians. Turns the compass |
| `0x003C7E80` | 2D list with only the crosshair. 64 bytes per sprite, corners at `+24`, `+36`, `+48`, `+60` |
| `0x003C9E80` | 2D list with the range beside the crosshair (the row at y = 218) and the weapon readouts. Opposite corners at `+24`, `+36` |
| `0x003C6E80` | 2D list with the thin frame lines |

## How free look behaves

- The mech, its aim and the gun do not move with the head.
- Everything that belongs to the cockpit stays with the mech, as in the original:
  compass, ladders, texts, crosshair, readouts, instruments and the marks on enemies.
  An earlier version moved the texts and the compass with the head; in the headset
  that was not pleasant.

## Controls

Left stick aims (turn and pitch). Right stick moves (walk and strafe). This is
the opposite of most modern games. R1 fires.

## Free look test

Turning the view by 25, 60, 90 and 180 degrees in the training mission showed no
missing scenery, so the game's culling follows the changed view matrix. The mech
and its aim angles did not change. The gun stays attached to the mech.

The cockpit and HUD are drawn separately and stay fixed to the screen. For VR the
cockpit has to stay with the mech instead, so it needs its own hook.

## Recompiler

`ps2-native-recomp`, pinned in `scripts/setup.sh`.

- Its x86-64 build boots this game and runs the training mission.
- Reads `.iso`, `.bin`, `.cue`, `.zip`, `.7z` and `.chd`.
- Its automatic tests run on Linux x86-64 and macOS ARM64, not Linux ARM64. We
  checked that ourselves, see below.
- Its pinned graphics library, wgpu-native, has a Linux ARM64 build.
- Can apply PCSX2 patches while translating.
- Its list of tested games does not include this one.

## ARM64 build

`scripts/build_arm64.sh` cross-compiles with clang against Valve's Steam Runtime 3
ARM64 SDK (`steamrt3c`, glibc 2.31). No source changes were needed.

Tested on x86-64 under QEMU, with the runtime's processor renderer (`PS2_GS=cpu`):

- Training mission, ahead and 90 degrees right: six frames are identical to the
  x86-64 build, pixel for pixel. The console's memory is identical too, apart
  from four clock bytes that also change between two x86-64 runs.
- The same view through a software Vulkan driver: four frames identical as well.
- The recompiler's own tests for the vector units, video decoder, unpacker and
  thread queue pass there (the decoder with about 550,000 blocks, not the usual 4 million).

Things to know:

- Never allow fused multiply-add (`-ffp-contract=off`). It changes results.
- The float clean-up in `vu_ops.hpp` has a fast form for x86-64 only. ARM64 uses
  the plain form, so writing a NEON one is the first thing to try if the vector
  units turn out too slow.
- PCSX2's renderer needs `libshaderc`, which Valve's SDK does not have. Set
  `GGB_SHADERC` to an ARM64 copy when packing the speed test. The AppImage will
  have to include one.
- Speed under QEMU says nothing about the headset.
  `scripts/package_frame_test.sh` packs a speed test to run there.

## Steam Frame

From Valve's Steamworks documentation:

- Snapdragon 8 Gen 3 (ARM64), running SteamOS.
- Runs native Linux ARM64 programs. Development uploads use the
  "Steam Linux Runtime 3.0 ARM64 (Sniper)" runtime.
- OpenXR is recommended, and Vulkan is the native graphics API.
- Controllers use `XR_VALVE_frame_controller_interaction`.
- SteamVR always reprojects for head rotation. `XR_EXT_frame_synthesis` can fill
  in frames, which may help if the game runs slower than the display.

## Speed on the Steam Frame

Measured 2026-12-21 on the headset's Adreno 750 with Mesa's Turnip driver, in the
training mission: one flat view, three threads, as fast as it can go. "Firing"
also walks and turns.

| Renderer | Scene | Resolution | Pictures per second | Graphics chip |
| --- | --- | --- | --- | --- |
| PCSX2 | still | x1 | 117 | 0.2 ms |
| PCSX2 | firing | x1 | 110 | 0.4 ms |
| PCSX2 | firing | x2 | 113 | 1.3 ms |
| PCSX2 | firing | x4 | 107 | 4.6 ms |
| classic | still | x1 | 113 | not measured |
| classic | firing | x1 | 109 | not measured |

The limit was one thread, the translated game code, at about 9 ms per picture. Two
large parts of that were not real work, and are gone since:

- **25 small VU0 programs were interpreted**, about 4,000 calls per picture. They
  sit in the main program at file offset `0x848A8` (`0x850B0` from byte `0x800` on), and one at `0x892D8`.
  `tools/vu0_programs.cpp` now takes them from the player's disc, and they are
  compiled. `PS2_VU0_VERIFY=1` compared 7 million calls: no difference.
- **The wait for the next refresh** (`0x00209F70`) was run turn by turn. It is now
  skipped in one go, with the same cycle count.

The headset then ran at 187 (still, x1), 180 (firing, x1) and 166 (firing, x4)
pictures per second. The thread needs 5.3 to 6.4 ms per picture there, of which
drawing the scene is 2.4 to 2.9 ms. `GGB_TIME=1` prints these numbers. The next largest
item is the interpreted sound processor (`iop::execute`).

Two traps when measuring:

- A threaded run with `--frames-dir` reads every picture back and is much slower.
- `PS2_VU0_VERIFY=1` slows everything down; never measure with it.

### Graphics faults on the headset (repaired)

The headset's kernel logged `gpu fault` (reads from invalid addresses) in the speed
tests, from our own process. The tests went on, but in VR the same may end the game.

- With PCSX2's renderer the logs with times (test version 7) show one burst in each
  of three runs, always in the test at x4 and never at x1. The addresses are no
  addresses at all, not freed memory.
- The classic renderer had them too (19:35:09), and stopped without a message.
- Vulkan's validation layer finds nothing in our commands, also with its checks inside
  the shaders and of synchronisation. (An unsafe index copy it found earlier is fixed by
  `patches/2-index-buffer-barrier.patch`; the faults came back after that.)

- The 64 addresses of six logs are only five numbers with a few bits changed (one more
  came once), the same in both renderers and after every start. Memory of ours does not
  look like that; parts of the chip that nobody has written since it woke up may.
- Mesa can play an Adreno 750 without one (`src/freedreno/drm-shim`,
  `FD_CHIP_ID=0x43051401`), and `FD_RD_DUMP` with `cffdump` shows what goes to the chip.
  The game never sets the bases of descriptor sets 2 to 6, but its shaders read only 0,
  1 and 7, which are set. So that alone does not explain it.
- `installer/check-graphics.sh` tries settings of the driver on the headset and counts.
  `TU_DEBUG_STALE_REGS_RANGE` writes ones into registers: if the addresses turn into
  ones, the register is found. The driver also knows a fault of the chip in which a
  shader's early preamble runs when it should not.

- First results (2026-12-22, resolution x4, no headset picture): faults in 17 of 17
  runs. Without early preambles, without prefetching, with ones in the sets' bases and
  with `TU_DEBUG=sysmem` they came just the same, so none of these is the cause, and
  "careful graphics" does not help. There are six numbers, not five. Runs with other
  addresses show a fixed upper part and offsets within about a megabyte: a buffer read
  through a wrong base.
- Second check, the same day: faults in 20 of 20 runs. Not the cause either: the kernel
  letting others interrupt our drawing (tried with
  `MSM_SUBMITQUEUE_ALLOW_PREEMPT` cleared; the kernel accepted it), the queue's priority,
  overlapping work (`nocb`), compression (`noubwc`). They also come at resolution x1,
  so the earlier "only at high resolutions" was wrong.
- A run shows a few addresses many times each, then new variations of the same
  numbers. Idea, not proven: the chip sleeps between pictures and wakes up with new
  noise in a memory that something reads before it is written.
- Third check (`installer/check-chip.sh`): 194,000 pieces of simple work without the
  game (`tests/gpu/small_work.cpp`: filling, copying, clearing, drawing, uniforms,
  textures, compute), no fault. So something in the game's drawing causes them. All
  programs with faults shown in the system's log fit our own runs.
- The kernel's log shows at most 10 faults in 5 seconds, so the counts say nothing
  about how many there are.
- Fourth check: not the quick depth map either (`nolrz`, `nolrzfc`), nor missing waits
  (`syncdraw,flushall`), nor concurrent resolves and merged bins. The simple work gives
  no faults with a depth buffer. (The six numbers' alignment had pointed to the map.)
- What the 798 addresses of eleven logs have in common: 758 are one of six numbers with 3
  to 4 bits changed on average, and the Adreno 750 is known to have six shader
  processors. The largest has 49 bits, the width of the address in a texture's
  description (`BASE_LO`, `BASE_HI`). So probably each processor uses a texture
  description that it never loaded: the noise of its own memory. Not proven.
- In one recorded submission of the game all 41 lists of textures the draws point to
  hold a valid texture in the slot that is read. The garbage is not in our data.
- `installer/find-fault.sh` (built with `scripts/build_check.sh find-fault <result>`)
  searches by itself: `tests/gpu/pick_layer.cpp`, a Vulkan layer, leaves out drawing
  steps while the game runs, and the script halves them until the ones that cause
  faults remain. It also tries settings of the shader compiler (`IR3_SHADER_DEBUG`).
  Tested on the simulated chip with one and with two hidden culprits.
- Its first version told nothing on the headset (22 December): errors with everything,
  then "no" for every other test, and it hung. The errors come in bursts, nearly always
  in a run's first 10 seconds, later now and then (361 lines in 10 minutes, at most 10
  per 5 seconds). It tested one long run, and waited without limit for the game to end.
  Version 2 starts the game anew for every test and limits every wait.
- Second version, on the headset (22 December): the chip's sleep between pictures (IFPC)
  is not it, errors also with the chip kept awake (3 of 4 runs). **One drawing step alone
  gives errors**, 18 others alone do not. It blends in the shader and reads the picture
  it draws into.
- **Cause: a mistake in PCSX2**, not in the headset. With framebuffer fetch
  (`VK_EXT_rasterization_order_attachment_access`) `DetermineBarriers` takes back the
  request for barriers, and `UpdateHWPipelineSelector` in `GSDeviceVK.cpp` named the
  target as an input attachment only if barriers were asked for. So the shader read an
  input attachment that the render pass did not have: on the headset an empty slot in
  each shader processor (six processors, six numbers), on a software renderer black. It
  was in every such draw (over 200 of 200 in 15 seconds of the mission), and the picture
  was wrong too: a black wedge on the water after a shot. PCSX2 has rewritten this since.
- **Repair** (patch 3): name it with framebuffer fetch as well. 156 pictures are the same
  as with PCSX2's other way (normal texture and barriers, `GGB_FETCH=0`), and the three
  looked at are like the exact renderer's. Before, 5 were wrong. On the simulated chip
  the driver now loads the description for the 14 draws in a recording, before never.

PCSX2 notices a lost driver only when it shows a picture in a window, so in the headset
the game would just freeze. Now it says so in the log and ends with code 75, and
`play.sh` starts it once more. `GGB_LOSE=<n>` plays a lost driver at the nth picture.
`play.sh` adds the kernel's lines to `logs/game.txt`.

### PCSX2's renderer

It draws with the chip's normal drawing hardware (`PS2_GS=pcsx2`). It is already in
both builds and only needs `libshaderc.so.1` at run time. With a software graphics
driver on desktop, the same scene took about 50 ms per picture instead of about
250 (a rough comparison).

- The picture is close but not identical: small rounding differences, and the left
  cockpit gauge is orange instead of yellow. Which one is right is not known.
- Pictures with one and three threads were identical in the three checked.
- The ARM64 build draws with it too, under emulation. Two pictures differed from
  desktop by at most 8 of 255 levels.
- `PS2_GPU_HW=1`, the classic renderer's own hardware mode, does not help: it hands
  everything back because of this game's depth format.

## 72 pictures per second

The headset's lowest refresh rate is 72 Hz. The original runs at 60 and moves its
world one step per picture, with many whole-number counters, so the step itself
cannot simply be changed. `src/high_rate.hpp` keeps 60 steps and draws 72
pictures. `GGB_RATE` sets the rate; 60 gives the original behaviour.

The mission loop is in `GRIFFON.BIN`:

| Address | What it is |
| --- | --- |
| `0x003FD870` | Top of the loop: read the pads, then draw the world |
| `0x003FDD20` | The world is drawn; from here the game moves it, then draws the cockpit |
| `0x003FE128` | The mission ends |
| `0x0043A290` | Number of views. The loop draws each one, probably for split screen. Could help with stereo |
| `0x004885C0` | Pause flag: draw, but do not move the world |
| `0x004886F4` | Step counter. Counts even while paused, and effects depend on it |
| `0x00482C30` | Pads, 50 bytes each: held `+0`, pressed `+4`, repeat `+6`, previous `+8` |
| `0x0020FD58` | Every object is drawn from here. Its 64-byte matrix is in camera space |

- One loop run in six is extra: the pause flag is set, without the menu, and the
  step counter and pads are put back so that the game never notices.
- Each picture shows a moment between the last two steps. The camera, the objects
  and the cockpit's heading, pitch and roll are blended. This shows the world up to
  one step (17 ms) late; head movement will not have that delay.
- Smoke, fire and shots are not blended. They still move 60 times a second.
- The runtime's refresh rate changes only during missions
  (`patches/1-refresh-rate.patch`). Menus stay at 60.

Tested in the training mission against the 60 version, walking, turning and
firing: at 20 moments where both show the same step, 19 pictures are identical and
one differs in 457 pixels near a distant enemy. Scenery moves evenly, without
pauses. Short button presses are not lost, and pausing and leaving the mission work.

At 72 Hz there are 13.9 ms per picture, for both eyes.

### Boxes around units

Read in the game's code and compared with memory snapshots of our version, December 2026.

- `0x00428428` fills the list of boxes (`0x00482430`, 32 bytes each, count `0x00488668`). `0x0042D6FC` calls it once
  every 13 steps, so 4.6 times a second.
- `0x00428380` decides who gets one: some types within 300 m, most others within 250 m, and at any distance the unit the
  gun points at (`+0x670` of the player). Never closer than 10 m or more than 60 degrees off the aim.
- `0x0040ADFC` finds that unit with a ray of 80 pieces of 10 m, one piece per step, so one sweep takes up to 1.3 s.
- Units outside the picture get no box. The wide view therefore shows more boxes than the original, not fewer.

### Units and the enemy counter

| Address | What it is |
| --- | --- |
| `0x00488540` | State of the mission: `+440` time, `+452` enemies left (zero wins), `+460` number of unit slots (512) |
| `0x002C3C8C` | Pointer to the units, 2240 bytes each: position `+48`, state `+676` (1 player, 2 enemy in play), armour full `+1080`, now `+1084` |

A player finished the training mission with one enemy left on the counter
(2026-12-22). Compared with the original settings at the same step: after 10 s all 512
units are the same, after 113 s all 30 enemies stand at the same places (some patrol),
and with the armour of all 30 set to 0 the counter reaches 0 in both. So nothing points
to our changes. The easiest to miss stands alone: slot 219, armour 1600, almost due
west of the start, 1.3 km away on a mountain 169 m high. The list of visible enemies
(`0x00487250`) is longer with the wide view.

## VR

`GGB_XR=1` shows the game in an OpenXR headset (`src/xr.cpp`). Menus and films hang on a
flat screen in front of the player.

- **The game draws each picture once.** The renderer keeps what it sent, shows the
  result to the left eye, draws the same again for the right eye and shows that
  (`picture_begins`, `picture_ends` in the runtime's `gs/pcsx2/wire.cpp`). Each point of
  the scene is moved sideways by its distance, which the game sends as depth: exactly
  2^24 / distance in game units. Earlier the mission loop ran twice per pair, which
  took too long on the headset: world, sticks and sound all became slow.
- **The headset's clock sets the world's speed.** If pictures are late, the loop runs
  again without showing anything until the world has caught up (at most 3 steps per
  picture). The console's clock, and with it the sound, follows the same time. The
  console's processor counts as twice as fast during missions, so that a heavy scene
  does not miss a refresh. Tested with `GGB_CLOCK` at 72, 50, 36 and 24 pictures per
  second: 60 steps per second and sound at normal speed within 0.4 % in all of them.

- One metre is 10 game units: an enemy 970 units away reads 97 on the range display.
- Both eyes use one symmetric lens that covers what either eye needs, as the game
  cuts its scene off evenly on both sides (`src/projection.hpp`).
- The head's pose is added to the camera just before drawing. The game's own world
  never sees it, so aim, enemies and random numbers stay the same.
- The original's gun and instruments frame a view of 55 degrees, cut off by the edges
  of the television. At their original places they would be small and in the middle
  of the headset's wide view. So the instruments are enlarged and spread out by the
  ratio of the two views, with their cut-off ends at the bottom edge, and the gun moves
  back beside the pilot until its muzzle appears as far out as it should (found for the
  training mission's gun: muzzle 5.4 m ahead, moved back 3 m). `frame_scale()` in
  `src/projection.hpp`; `GGB_FRAME=1` gives the original places. All stay fixed to the
  mech when the head turns. Muzzle fire and shots start where the game has them.
- Texts, crosshair and compass are at most 1.4 times larger, to stay easy to read
  (`hud_scale()`, `GGB_HUD`). The two ladders need nothing: the original draws them with
  a lens of 105 degrees.
- Flat drawings (texts, crosshair, marks) hang in front of the mech without a distance.
  The renderer places each corner where the turned head sees it (`ggb_overlay.hpp`).
  The compass and the ladders are put 40 times further away and made as much larger, so
  that both eyes see them at the same depth as the texts.
- Parts of the cockpit that come close to the eye must be clipped, which the game
  never asked for: bits 42 to 46 of the draw list entry.

Without a headset: `GGB_STEREO=0.32` sets half the distance between the eyes,
`GGB_CLOCK=72` plays a headset that shows so many pictures per second,
`GGB_EYES=<folder>,<number>,<every>` writes both eyes' pictures, `GGB_LENS=50,50,50,50` sets the lens
(degrees left, right, up, down), `GGB_LOOK=yaw,pitch,roll` turns the head.

### The zoom (Triangle)

The game narrows its lens from 55 to 10 degrees within half a second (`0x00489640`), which
magnifies the world six times. The headset's lens cannot change, so:

- The world comes that much closer, along the aim only and before the head's turn
  (`closer()` in `src/free_look.hpp`). Straight ahead that gives the original's picture
  exactly, and looking around stays 1:1. Magnifying the head's movements would make people sick.
- Closer rather than larger, so that the game's own culling, smoke and marks still fit.
- An object has two matrix pointers: `+88` for its shape, `+92` for its light. The light keeps
  the matrix without zoom, else everything is lit wrongly. Only the path with clipping looks
  at the second one, so all objects take that path while zoomed.
- The haze is `8000 / distance` (lens table `+192`), so it is divided by the zoom.
- The gun slides out of view, as in the original. Marks more than 70 degrees off the aim are left out.
- The own gun's smoke and flash go aside with it and keep their size (`place_cloud()`), changing
  over to the full zoom between 10 and 30 metres. Magnified, they covered the wide view 10 to 13 times
  over in each picture, which cost the headset up to a third of its pictures; now it is 6 to 7, as
  without zoom. Effects are drawn by `0x0022C140` (45 slots of 64 bytes at `0x004879F0`, kind at
  `+0x2D`), and six routines after `0x0022A3A0` give each cloud its matrix.
- `0x002127B8` lays the last picture over the new one, as a blur while zooming. In a headset
  that is the other eye's picture, which shook the view; it is skipped there.

Without zoom, the pictures are the same to the last pixel as before this was added.

### The controllers in the cockpit

Not part of the original (`controllers` in `settings.txt`, `GGB_CONTROLLERS=1`).

- `src/controller_panel.hpp` draws both into a picture of 768 x 384, as light on
  top of the scene, like the game's own display. Only what changed is drawn again. `tests/test_controller_panel.cpp` tests it.
- `Panel` in `src/xr.cpp` hands it to the headset as two layers above the mission, fixed to
  the seat, 1.3 m away: before the gun, which they can cover. A thread of its own draws
  and copies. What is left for the drawing thread took 0.4 ms for each pair of pictures on
  a computer that was short of time.
- The game's colours, measured by drawing one picture with and without them (0 to 255 on
  the screen): the frame's thin lines are scene + (108, 18, 36), the ladders about
  0.8 x scene + (122, 21, 40), the compass scene + (125, 31, 24). The headset adds up light,
  not screen values, so the numbers in the code are the closest over sky, sand and metal.
- They are shown only in pictures in which the game draws its cockpit: the mission loop
  calls `0x0022FA38` when the view (`0x00489590`) has 1 at `+184` and 0 at `+192`. At game
  over `+192` becomes 2, and both disappear in the same picture.
- They stand on the middle instrument, between the gun and the left ladder. The ladders are
  far away and the levers are not, so they slide over each other when the head moves aside;
  at the first place (further out) 10 cm were enough for that, now it takes about 30. Their place is right for the Steam
  Frame's view, and moves with the size of other views.

### Controllers

`src/xr_input.cpp` asks OpenXR for the Steam Frame's controllers
(`XR_VALVE_frame_controller_interaction`), with Touch and Index layouts as
fallbacks. Valve's OpenXR on ARM64 Linux accepts only programs that ask for
OpenXR 1.0. The input goes to the game as the first controller. Desktop input
is ignored for 10 seconds after the headset's controllers were used, so that
nothing is pressed twice.

`scripts/test_controllers.sh` plays a list of presses through a test layer that
stands in for the controllers. The layer refuses inputs that Valve does not list.

A mission must not depend on what the headset knows about the head. It may know
only the direction (in the dark), nothing for a while, or nothing about moments
long past. `next_pair` would give up then: the mission stayed on the flat screen,
and as every run waited 100 ms for a pair that never came, the world ran at an
eighth of its speed. Now it goes on with the last known place, and waits only for
pairs that are really under way. The test layer plays such headsets: `FAKE_NO_PLACE`,
`FAKE_PLACE_AT`, `FAKE_NO_VIEWS`, `FAKE_BLIND`, `FAKE_MEMORY`. Test missions from the
hangar too, not only from a state inside a mission.

## Texture packs

`PS2_GS_TEXTURES=<folder>` loads PCSX2 texture packs: PNG or DDS files in
`<folder>/SLUS-20080/replacements`. Players bring their own; none is part of this
project. Three changes to PCSX2's code, in `patches/3-headset.patch`:

- Enlarging a texture pushes its transparency slightly above 128, which is opaque on
  the PS2. The renderer then blended the whole texture differently and showed black
  boxes behind the readouts. Such values are now limited to 128.
- Replaced textures get smaller copies (mipmaps) when they are loaded, so that they do
  not flicker far away.
- Unpacked textures no longer stay in memory for good; a whole pack can be 40 GB.

## Unknown

- [ ] Is the left cockpit gauge yellow or orange on a real PS2?
- [ ] Do all missions run, and does scenery stay complete in them?
- [ ] Does the crosshair stay right with the other weapons and while zoomed in?
- [ ] Is the zoom comfortable in the headset, and does it keep 72 pairs a second?
- [ ] Are night vision and explosions drawn correctly?
- [x] Does the headset keep 72 pairs a second with the drawn controllers? Yes (11 minutes, no
  graphics faults).
- [ ] Do they blend in with the cockpit in the headset since they were drawn as light?
- [x] Are the graphics faults gone on the headset with the repair? Yes: 0 in a session of
  almost 7 minutes with over 5 minutes of a mission (2026-12-22, version `46fda25`).
  Before it, all 37 runs of the checks with the game had some.

## Playing at the headset's real speed

A computer without a graphics chip shows about 8 pairs of pictures a second in
Monado, so extra pictures hardly ever come there. These faults only showed at 72:

- **Sound effects.** An extra picture sets the game's pause flag. The effects' mixer
  (`GRIFFON.BIN`, `0x004090D8`) then stops everything that plays; the music goes on. The
  mixer is now left out of extra pictures. Check with `PS2_DUMP_AUDIO` and shots, once
  with `GGB_RATE=60` and once with `GGB_CLOCK=72`: the loudness must be the same.
- **Uneven times.** A headset may tell an earlier time than before. The world's clock
  started anew each time and ran at the wrong rate. It now goes evenly and is only
  drawn towards what the headset tells.
- **The slow mech.** Steam adds an ordinary pad beside the headset's controllers, and
  its sticks rest at 0x7F, not 0x80. It is ignored while the headset's controllers are
  in use, but `SDL_GetTicks() | 1` lay a millisecond in the future half of the time, the
  unsigned difference wrapped, and the resting pad won: every other picture had the
  sticks in the middle, and the mech did 7 m/s in place of 66. Now the stick that is
  pushed further counts. `tests/second_pad.cpp` adds such a pad to a test.
- **The end of a mission.** The usual way out jumps to `0x003FE12C`, past the old hook
  at `0x003FE128`. The headset then still set the pace, but showed no pictures.

`tests/frame_controllers_layer.cpp` has `FAKE_HZ=72` (the headset's beat without its
cost) and `FAKE_JITTER=<ms>`. To reach 72 on a processor alone, `GSRendererHW::Draw`
must also skip nearly all drawing in a test build. The log's `[mission]` lines say what
the sticks and the mech did: 10 seconds must have 600 steps and 10 seconds of console
time. A full push walks 66 m/s and turns 90 degrees a second; below 0.4 nothing moves.
