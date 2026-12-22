#!/usr/bin/env bash
# Runs on the Steam Frame: checks that the game starts and measures its speed.
# usage: ./frame_test.sh <your disc image: .iso, .bin or .cue> [play|vr]
#   (nothing)  measures the speed, about a minute and a half
#   play       plays the game in a window
#   vr         shows a mission in the headset for about a minute: look around
# To use the HD texture pack, put its .zip next to this script first.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
[ $# -ge 1 ] || { echo "usage: $0 <disc image: .iso, .bin or .cue> [play|vr]" >&2; exit 2; }
[ -f "$1" ] || { echo "$1: no such file" >&2; exit 1; }
image="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
data="$here/data"
log="$here/results.txt"
program="$data/SLUS_200.80"
mkdir -p "$data"

if [ "$(uname -m)" != aarch64 ] && [ -z "${GGB_ANY_CPU:-}" ]; then
  echo "this test is for the Steam Frame (ARM64); this computer is $(uname -m)" >&2; exit 1
fi
if command -v ldd > /dev/null && ldd "$here/ps2run" 2> /dev/null | grep "not found"; then
  echo "the libraries above are missing" >&2; exit 1
fi

# a different disc image starts over
if [ "$(cat "$data/source" 2> /dev/null || true)" != "$image" ]; then
  rm -f "$data/disc.iso" "$program"
  echo "$image" > "$data/source"
fi

case "${image,,}" in
  *.iso) disc="$image" ;;
  *)
    disc="$data/disc.iso"
    if [ ! -f "$disc" ]; then
      echo "Preparing your disc image ..."
      python3 -I "$here/disc.py" iso "$image" "$disc.part" || { echo "this file could not be read as a disc image" >&2; exit 1; }
      mv "$disc.part" "$disc"
    fi ;;
esac
[ -f "$program" ] || python3 -I "$here/disc.py" extract "$disc" "$data" SLUS_200.80 > /dev/null 2>&1 || true
echo "516add5b61a7f86199a5db9f920633267e9fbc36  $program" | sha1sum --check --quiet 2> /dev/null ||
  { echo "this is not the USA release of Gungriffon Blaze (SLUS-20080)" >&2; exit 1; }

# PCSX2's renderer loads libshaderc: the system's, else the one next to this script
if PATH="$PATH:/usr/sbin:/sbin" ldconfig -p 2> /dev/null | grep libshaderc | grep -q "$(uname -m | tr _ -)\|AArch64"; then
  shaderc="the system's"
else
  shaderc=ours
  export LD_LIBRARY_PATH="${LD_LIBRARY_PATH:+$LD_LIBRARY_PATH:}$here/lib"
fi

# a texture pack for PCSX2: a .zip next to this script, unpacked once
textures="$data/textures"
for pack in "$here"/*SLUS-20080*.zip; do
  [ -f "$pack" ] || continue
  if [ ! -f "$textures/.complete" ]; then
    echo "Unpacking the texture pack (2 GB, once) ..."
    rm -rf "$textures.part" "$textures"
    mkdir -p "$textures.part"
    if python3 -I -m zipfile -e "$pack" "$textures.part" && [ -d "$textures.part/SLUS-20080/replacements" ]; then
      touch "$textures.part/.complete"
      mv "$textures.part" "$textures"
    else
      echo "the texture pack could not be unpacked; going on without it" >&2
      rm -rf "$textures.part"
    fi
  fi
  break
done
[ ! -f "$textures/.complete" ] || pack_folder="$textures"
[ "${GGB_TEXTURES:-1}" != 0 ] || pack_folder=

if [ "${2:-}" = vr ]; then
  echo "Put the headset on and look around. This ends by itself after about a minute."
  {
    echo "=== test version 9, in the headset, resolution x${PS2_SCALE:-3}, texture pack: $([ -n "${pack_folder:-}" ] && echo yes || echo no)"
    date
    PS2_GS=pcsx2 PS2_THREADS=1 PS2_SCALE="${PS2_SCALE:-3}" PS2_GS_TEXTURES="${pack_folder:-}" GGB_XR=1 GGB_XR_LOG=1 GGB_TIME=1 PS2_GS_STATS=1 \
      timeout "${GGB_LIMIT:-150}" "$here/ps2run" "$program" --disc "$disc" --memcard "$data/test.ps2" --misses "$data/misses.txt" \
      --load-state "$here/mission.state" --frames "${GGB_FRAMES:-10800}" --frame-every 1000000 --frames-dir "$data" > "$data/vr.log" 2>&1 ||
      echo "it stopped with error $?"
    grep -E '^\[(xr|gs|ggb-time)\]' "$data/vr.log" | cut -c1-250 | tail -40 || true
    grep '^\[gs-stats\]' "$data/vr.log" | tail -2 || true
    echo "=== finished"
  } 2>&1 | tee -a "$log"
  exit
fi

if [ "${2:-}" = play ]; then
  PS2_GS="${PS2_GS:-pcsx2}" PS2_GS_TEXTURES="${pack_folder:-}" exec "$here/ps2run" "$program" --disc "$disc" --window --game-dir "$data" --memcard "$data/card.ps2"
fi

# one line per thread: id, processor time used so far, name
thread_times() {
  local task stat name
  for task in /proc/"$1"/task/*; do
    stat=$(cat "$task/stat" 2> /dev/null) || continue
    name=${stat#*(}; name=${name%)*}
    set -- "$1" ${stat##*) }
    echo "$((${task##*/} - $1)) $((${13} + ${14})) $name"
  done
}

# <frames> <renderer> <threads> <still|fight> <scale>: plays the training mission
# for that long, as fast as it can, and sets `seconds`. Fails if the game does.
run() {
  local start pid moves=()
  [ "$4" = still ] || moves=(--axis 2205:lx:190:100000 --axis 2205:ry:40:100000 --press 2210:r1:100000)
  # with threads, --frames-dir would read every picture back and wait for it
  [ "$3" = 1 ] || moves+=(--frame-every 100000 --frames-dir "$data")
  output="$data/run_$1_$2_$3_$4_x$5.log"
  start=$(date +%s.%N)
  PS2_GS=$2 PS2_THREADS=$3 PS2_SCALE=$5 GGB_TIME=1 PS2_WAIT_STATS=1 PS2_GS_STATS=1 timeout "${GGB_LIMIT:-60}" \
    "$here/ps2run" "$program" --disc "$disc" --memcard "$data/test.ps2" --misses "$data/misses.txt" \
    --load-state "$here/mission.state" --frames $((2200 + $1)) \
    ${moves[@]+"${moves[@]}"} > "$output" 2>&1 &
  pid=$!
  if [ "$1" = "$long" ]; then
    sleep "${GGB_SETTLE:-3}"
    pid_game=$(cat /proc/"$pid"/task/"$pid"/children 2> /dev/null || true); pid_game=${pid_game%% *}
    thread_times "${pid_game:-$pid}" > "$data/threads_a"
    sleep 2
    thread_times "${pid_game:-$pid}" > "$data/threads_b"
  fi
  wait "$pid" || { failed=$?; return 1; }
  seconds=$(awk "BEGIN { print $(date +%s.%N) - $start }")
}

# <renderer> <threads> <still|fight> <scale>, with the texture pack if PS2_GS_TEXTURES has it
measure() {
  local a
  sync  # keeps the results so far, should the headset stop
  echo "--- $1, $([ "$2" = 1 ] && echo "three threads" || echo "one thread"), $3, resolution x$4$([ -z "${PS2_GS_TEXTURES:-}" ] || echo ", texture pack"), $(date +%T)"
  # the first run fills the shader caches
  if run "$short" "$@" && run "$short" "$@" && a=$seconds && run "$long" "$@"; then
    awk "BEGIN { n = $long - $short; t = $seconds - $a; printf \"%.0f frames per second, %.1f ms each\n\", n / t, 1000 * t / n }"
    awk -v hz="$(getconf CLK_TCK)" 'NR == FNR { before[$1] = $2; next }
      $1 in before { busy = ($2 - before[$1]) / hz / 2 * 100; id = $1; $1 = $2 = ""; if (busy >= 3) printf "%6.0f%% thread %s:%s\n", busy, id, $0 }' \
      "$data/threads_a" "$data/threads_b" | sort -rn | head -5
    grep -h '^\[gs-stats\]' "$output" | tail -1 || true
    grep -h '^\[ggb-time\]' "$output" | tail -1 || true
  else
    [ "$failed" = 124 ] && echo "stopped: took longer than ${GGB_LIMIT:-60} seconds" || echo "the game stopped with error $failed"
    grep -vE '^\[(wait-stats|gs-stats|iop|thread)\]' "$output" | tail -12
  fi
}

started=$(date +%s)
short=${GGB_SHORT:-120}
long=${GGB_LONG:-1320}
echo "Measuring; this takes about a minute. Please let it finish ..."
{
  echo "=== test version 9"
  date
  uname -srm
  echo "running since $(uptime -s 2> /dev/null || echo unknown)"
  echo "libshaderc: $shaderc"
  if [ -n "${GGB_CASES:-}" ]; then
    while read -r line; do measure $line; done <<< "$GGB_CASES"
  else
    measure pcsx2 1 still 1
    measure pcsx2 1 fight 1
    measure pcsx2 1 fight 4
    [ -z "${pack_folder:-}" ] || PS2_GS_TEXTURES="$pack_folder" measure pcsx2 1 fight 4
  fi
  # did the graphics chip report a fault meanwhile?
  journalctl -k --since "@$started" --no-pager -o short 2> /dev/null | grep -iE "gpu|adreno|kgsl|out of memory" |
    grep -iE "fault|hang|lockup|reset|recover|timeout|killed|out of memory" | cut -c1-200 | tail -4 || true
  echo "=== finished"
} 2>&1 | tee -a "$log"
