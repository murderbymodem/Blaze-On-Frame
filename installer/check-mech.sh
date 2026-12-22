#!/usr/bin/env bash
# Blaze on Frame: the headset walks the mech by itself, without controllers
# and without a picture, and packs the result with the last recording of your game.
# usage: bash check-mech.sh        (two or three minutes; close the game first)
game="${GAME:-$HOME/.local/share/blaze-on-frame}"
[ -e "$game" ] || game="$HOME/.local/share/gungriffon-blaze-vr"  # its name until December 2026
result="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/mech-check.tar.gz"
cd "$game" 2> /dev/null && [ -x ps2run ] || { echo "The game was not found in $game"; exit 1; }
if pgrep -f '^[^ ]*ps2run ' > /dev/null; then echo "Please close the game first."; exit 1; fi
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
cp logs/game.txt logs/game-before.txt "$work/" 2> /dev/null
newest="$(ls -t states/run_*.inputs 2> /dev/null | head -1)"
if [ -n "$newest" ]; then cp "$newest" "$newest.ps2" "$work/" 2> /dev/null; else echo "(no recording found)"; fi

if [ -f libraries.sh ]; then . ./libraries.sh; use_libraries "$PWD/lib" "$PWD/lib/in-use" > "$work/libraries.txt" 2>&1; fi
menus=(--press 600:start:5 --press 900:start:5 --press 1200:cross:5 --press 1330:up:5 --press 1350:cross:5 --press 1460:cross:5
       --press 1560:cross:5 --press 1620:cross:5 --press 1850:down:5 --press 2000:cross:5)
walk() {  # <name> <last frame> <settings...>: the right stick is pushed forward for ten seconds
  local name="$1" last="$2"; shift 2
  mkdir -p "$work/run-$name"
  echo "Walking ($name) ..."
  env "$@" PS2_GS=pcsx2 PS2_SCALE=1 GGB_RATE_LOG=1 PS2_NO_LOG_COPY=1 timeout 240 ./ps2run disc/SLUS_200.80 --disc disc/disc.iso --memcard "$work/run-$name/card.ps2" \
    --game-dir "$work/run-$name" --misses "$work/run-$name/misses.txt" "${menus[@]}" --axis 2750:ry:0:720 --frames "$last" > "$work/$name.txt" 2>&1
  echo "ended with $?" >> "$work/$name.txt"
  grep '^\[mech\]' "$work/$name.txt" | awk 'NR == 1 || NR % 72 == 0' | tail -4
  rm -rf "$work/run-$name"
}
walk like-the-headset 3480 GGB_CLOCK=72 GGB_LENS=60,60,59,59 GGB_STEREO=.3
walk with-threads 3480 GGB_CLOCK=72 GGB_LENS=60,60,59,59 GGB_STEREO=.3 PS2_THREADS=1
walk snapshot 2850 GGB_CLOCK=72 GGB_LENS=60,60,59,59 GGB_STEREO=.3 PS2_DUMP="$work/memory.bin"
tar -czf "$result" -C "$work" . && echo "Done. Please send this file: $result"
