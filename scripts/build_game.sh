#!/usr/bin/env bash
# Builds the game from your own disc image, with this project's changes.
# usage: scripts/build_game.sh <image.iso | .bin | .cue> [name]
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
recomp="$root/third_party/ps2-native-recomp"
[ $# -ge 1 ] || { echo "usage: $0 <image.iso | .bin | .cue> [name]" >&2; exit 2; }
[ -f "$1" ] || { echo "$1: no such file" >&2; exit 1; }
image="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
name="${2:-ggblaze}"
program="SLUS_200.80"
sha1="516add5b61a7f86199a5db9f920633267e9fbc36"

"$root/scripts/setup.sh"
game="$recomp/games/$name"
generated="$recomp/generated/$name"

# the main program, the translator and the runtime
bash "$recomp/scripts/port.sh" "$name" "$image" --native-only --no-explore
[ -f "$game/disc/$program" ] || { echo "this is not the USA release ($program is missing)" >&2; exit 1; }
echo "$sha1  $game/disc/$program" | sha1sum --check --quiet || { echo "$program is a different version" >&2; exit 1; }

# the five code overlays, which hold most of the game
python3 -I "$recomp/scripts/disc.py" extract "$game/disc.iso" "$game/disc" \
  GRIFFON.BIN TITLE.BIN DATABASE.BIN MCCHECK.BIN OPEN.BIN > /dev/null
python3 -I "$root/scripts/prepare_overlays.py" "$game/disc" "$game/overlays" "$game/entries.txt"
"$recomp/build/tools/eerecomp" "$game/disc/$program" --entries "$game/entries.txt" \
  --overlays "$game/overlays" --out "$generated"
python3 -I "$root/scripts/apply_hooks.py" "$generated"

# the vector programs that only appear once the game runs
"${CXX:-clang++}" -std=c++20 -O1 -I "$recomp/runtime/include" -o "$recomp/build/tools/vu0_programs" "$root/tools/vu0_programs.cpp"
mkdir -p "$game/vu0"
"$recomp/build/tools/vu0_programs" "$game/disc/$program" "$game/vu0"
"$recomp/build/tools/vurecomp" "$game/vu1" "$generated" --vu0-dir "$game/vu0" --elf "$game/disc/$program" | tail -1
ninja -C "$recomp/build/native-$name" ps2run

echo
echo "Done. To play:"
printf '  %q %q --disc %q --window --game-dir %q --memcard %q\n' "$recomp/build/native-$name/ps2run" \
  "$game/disc/$program" "$game/disc.iso" "$game" "$game/card.ps2"
