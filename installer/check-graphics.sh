#!/usr/bin/env bash
# Blaze on Frame: finds out what causes the graphics chip's errors. Plays the
# training mission by itself, without a picture, with different settings of the
# graphics driver, and counts the errors the system notes each time.
# Changes nothing: every setting lasts only for its own run.
# usage: bash check-graphics.sh        (about four minutes; close the game first)
game="${GAME:-$HOME/.local/share/blaze-on-frame}"
[ -e "$game" ] || game="$HOME/.local/share/gungriffon-blaze-vr"  # its name until December 2026
result="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/graphics-check.txt"
rounds="${ROUNDS:-2}"
cd "$game" 2> /dev/null && [ -x ps2run ] || { echo "The game was not found in $game"; exit 1; }
if pgrep -f '^[^ ]*ps2run ' > /dev/null; then echo "Please close the game first."; exit 1; fi
journalctl -k -q -n 1 > /dev/null 2>&1 || { echo "The system's log cannot be read."; exit 1; }
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
exec > >(tee "$result") 2>&1
echo "graphics check 3, $(date), $(uname -srm), game $(cat version.txt 2> /dev/null)"
[ ! -f libraries.sh ] || { . ./libraries.sh; use_libraries "$PWD/lib" "$PWD/lib/in-use" > /dev/null 2>&1; }

# tests/gpu/small_work.cpp, built for the headset: simple work without the game
base64 -d > "$work/small.xz" <<'END'
@PROGRAM@
END
xz -dc "$work/small.xz" > "$work/small_work" && chmod +x "$work/small_work" || { echo "xz is missing"; exit 1; }

play() {  # <log> <arguments...>: with a cache of its own, so every shader is made anew
  local log="$1"; shift
  rm -rf "$work/run"; mkdir -p "$work/run"
  env -u TU_DEBUG PS2_GS=pcsx2 PS2_SCALE="${PS2_SCALE:-4}" PS2_THREADS=1 PS2_NO_LOG_COPY=1 MESA_SHADER_CACHE_DISABLE=true "${with[@]}" timeout 120 ./ps2run disc/SLUS_200.80 \
    --disc disc/disc.iso --memcard "$work/run/card.ps2" --game-dir "$work/run" --misses "$work/run/misses.txt" "$@" > "$log" 2>&1
}

echo "Going into the mission ..."
with=(PS2_SCALE=1)
play "$work/start.txt" --press 600:start:5 --press 900:start:5 --press 1200:cross:5 --press 1330:up:5 --press 1350:cross:5 --press 1460:cross:5 \
  --press 1560:cross:5 --press 1620:cross:5 --press 1850:down:5 --press 2000:cross:5 --save-state "2740:$work/mission.state" --frames 2745
[ -s "$work/mission.state" ] || { echo "That did not work:"; tail -5 "$work/start.txt"; exit 1; }
grep -a -m1 "Turnip" "$work/start.txt"; grep -a -m1 "Mesa" "$work/start.txt"

try() {  # <name> <settings...>: a line with the number of errors
  local name="$1" since code lines; shift
  with=("${base[@]}" "$@")
  sleep 3; since="$(date '+%Y-%m-%d %H:%M:%S')"
  local took=$SECONDS
  play "$work/log.txt" --load-state "$work/mission.state" --axis 2750:ry:0:300 --axis 3050:rx:255:300 --axis 3350:ry:0:400 --press 2800:r1:900 --frames 3750; code=$?
  took=$((SECONDS - took))
  sleep 1
  journalctl -k -q --no-pager --since "$since" 2> /dev/null | grep -iE "gpu fault|gpu hang|hangcheck|recover" > "$work/faults.txt"
  lines=$(wc -l < "$work/faults.txt")
  printf '%-22s %3s errors, ended with %s after %s s, %s\n' "$name" "$lines" "$code" "$took" "$since"
  sed -n 's/.*\(iova=[0-9a-f]*\) \(dir=[A-Z]*\).*/      \1 \2/p' "$work/faults.txt" | sort | uniq -c | head -4
  grep -vi "gpu fault" "$work/faults.txt" | head -3
  echo "$name $lines" >> "$work/sums.txt"
}

vr=(GGB_CLOCK=72 GGB_LENS=60,60,59,59 GGB_STEREO=.3)
base=("${vr[@]}")
try normal; try normal
if ! awk '$2 > 0 { found = 1 } END { exit !found }' "$work/sums.txt"; then
  echo "No errors with the headset's pictures, now the flat ones"
  base=(GGB_RATE=60)
fi
for round in $(seq "$rounds"); do
  echo "--- round $round of $rounds"
  try no-depth-map TU_DEBUG=nolrz
  try normal
  try no-depth-map TU_DEBUG=nolrz
  try no-quick-clear TU_DEBUG=nolrzfc
done
# in case the depth map has nothing to do with it
echo "--- other settings"
try one-by-one TU_DEBUG=syncdraw,flushall
try simple-resolves TU_DEBUG=noconcurrentresolves,noconcurrentunresolves,nobinmerging
echo "--- without the game (the kernel's log shows at most 10 errors in 5 seconds)"
for setting in none nolrz; do
  for kind in draw depth depth-clear; do
    sleep 5; since="$(date '+%Y-%m-%d %H:%M:%S')"
    said="$(TU_DEBUG=$setting timeout 30 "$work/small_work" $kind 5 4 2>&1 | tail -1)"; sleep 1
    printf '%-22s %3s errors, %s\n' "$kind, $setting" "$(journalctl -k -q --no-pager --since "$since" 2> /dev/null | grep -c "gpu fault")" "$said"
  done
done
echo "--- errors in all rounds"
awk '{ sum[$1] += $2; runs[$1]++; hit[$1] += $2 > 0 } END { for (n in sum) printf "%-22s %3d errors, in %d of %d runs\n", n, sum[n], hit[n], runs[n] }' "$work/sums.txt" | sort
echo "Done. Please send this file: $result"
