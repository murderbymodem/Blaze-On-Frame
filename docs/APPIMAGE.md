# The AppImage

Status: works on a real Steam Frame. It sets the game up from the player's disc, adds
it to the Steam library with its cover, and Steam starts it in VR (December 2026).

## What the player does

1. Copies `BlazeOnFrame-<version>-aarch64.AppImage` to the headset and opens it in
   desktop mode.
2. Picks their own disc image: `.iso` or `.bin`.
3. Chooses whether to add the HD textures and the Steam entry, and presses Start.
4. Lets Steam restart. The game is then in the library as a VR game.

Opening the file again offers: play, renew the Steam entry, set up again, take
it out of Steam. If it does not start, FUSE may be missing:

```bash
./BlazeOnFrame-*-aarch64.AppImage --appimage-extract-and-run
```

## What is in it, and what is not

Recompiled code is derived from the game, so it is made on the headset, from the
player's own disc. The same goes for pictures.

| In the AppImage (97 MB) | Made or fetched on the headset |
| --- | --- |
| The window (`installer/gui.cpp`) | Game files read from the disc image |
| Translator, runtime, renderer, OpenXR part | Translated and compiled game |
| Clang and lld 18 for ARM64, from Ubuntu | HD textures, from their author's link |
| Our hooks and code *addresses* | Cover pictures, cut from a scan of the original sleeve |

`scripts/build_appimage.sh` stops if it finds a file from the game in it.

The HD textures and the cover are other people's work, made from the game's
art, and neither is under a free license. So they are downloaded from where they
were published, and only used if the checksum is the known one:

- [HD texture pack](https://gbatemp.net/threads/gungriffon-blaze-slus-20080-hd-texture-pack-upscale.668367/)
  by [callofcthuloo](https://gbatemp.net/members/callofcthuloo.718224/),
  1.9 GB, unpacked 2 GB. A copy that is already on the headset is used instead.
- [Scan of the USA sleeve](https://archive.org/details/GungriffonBlazeManual) at
  archive.org, and the logo from
  [libretro's thumbnails](https://github.com/libretro-thumbnails/Sony_-_PlayStation_2).

The game works without either; the window then says what is missing.

## Parts

| File | Work |
| --- | --- |
| `installer/AppRun` | Starts the window |
| `installer/gui.cpp` | The window; mouse, headset pointer, keyboard, game controller |
| `installer/build_game.py` | Check, extract, translate, compile, link, textures, pictures |
| `installer/pictures.cpp` | Cuts Steam's five pictures from the scan |
| `installer/steam_library.py` | Adds, renews and removes the Steam entry |
| `installer/play.sh` | What Steam starts |
| `installer/libraries.sh` | Bundled libraries stand in for those the headset lacks |
| `installer/make_kit.py` | Collects everything the build on the headset needs |

Everything lands in `~/.local/share/blaze-on-frame` (or stays in
`~/.local/share/gungriffon-blaze-vr`, if an earlier version set the game up there). `settings.txt` there
has the resolution and a switch for the textures; `logs/` has `setup.txt`,
`steam.txt` and `game.txt`. A stopped setup goes on where it was.

## Steam

Steam reads its list of non-Steam games only when it starts, and may write its
old list back when it ends. So the entry is written while Steam is closed: the
window offers to restart Steam, or a helper waits until it closes. Other entries
stay as they are, and the first change leaves a backup,
`shortcuts.vdf.before-blaze-on-frame`. `tests/test_steam_library.py` checks this.

## Licenses

The AppImage has parts under many licenses. The strictest is the GPL, version 3, so the
AppImage as a whole is shared under it. `scripts/collect_licenses.py` puts the text of
every part into its folder `licenses`; the window shows them, and the setup leaves a copy
beside the game. `scripts/collect_sources.py` makes the source package.

### Before a release

1. `installer/check-*.sh` and a played mission on the headset, with no graphics faults.
2. Commit everything, then `git tag -a v1.0.0 -m "..."`: the tag becomes the version.
3. `scripts/build_arm64.sh`, `scripts/build_appimage.sh`, `scripts/build_source_package.sh`.
4. Make the repository public, or put the source package somewhere else and correct
   `installer/SOURCE.txt` before step 2. The source must be open to everybody who can
   get the AppImage.
5. Publish both files in one release. Keep the source package there as long as the AppImage.

## Still to find out

- [ ] How long does the setup take on the headset? Compiling is about 10 minutes of work for one core of a desktop computer; the headset compiles 5 files at a time.
