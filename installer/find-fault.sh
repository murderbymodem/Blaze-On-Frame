#!/usr/bin/env bash
# Blaze on Frame: finds what causes the graphics chip's errors.
# Plays the start of the training mission again and again, without a picture, and looks
# into the system's log each time: with a small program that keeps the chip from
# sleeping between pictures, with settings of the driver, and with parts of the drawing
# left out (tests/gpu/pick_layer.cpp), halving what is left until one step remains.
# Changes nothing in the game.
# usage: bash find-fault.sh        (about 10 minutes, at most 15; close the game first)
game="${GAME:-$HOME/.local/share/blaze-on-frame}"
[ -e "$game" ] || game="$HOME/.local/share/gungriffon-blaze-vr"  # its name until December 2026
result="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/find-fault.txt"
window="${WINDOW:-11}" limit="${LIMIT:-720}"  # seconds: of one test, until no new test starts
cd "$game" 2> /dev/null && [ -x ps2run ] || { echo "The game was not found in $game"; exit 1; }
# an invisible game that an earlier check could not stop
pkill -KILL -f '^[^ ]*ps2run .*--(load|save)-state [^ ]*/tmp[./]' && sleep 1
if pgrep -f '^[^ ]*ps2run ' > /dev/null; then echo "Please close the game first."; exit 1; fi
journalctl -k -q -n 1 > /dev/null 2>&1 || { echo "The system's log cannot be read."; exit 1; }
work="$(mktemp -d)"
player= helper= watchdog=
stop() {  # the game and the helper; one that does not listen is made to stop
  local p i
  for p in $player $helper; do
    kill "$p" 2> /dev/null
    for i in $(seq 30); do kill -0 "$p" 2> /dev/null || break; sleep .1; done
    kill -KILL "$p" 2> /dev/null; wait "$p" 2> /dev/null
  done
  player= helper=
}
# never leave a game without a picture running, however this script ends
trap 'stop; [ -z "$watchdog" ] || kill "$watchdog" 2> /dev/null; rm -rf "$work"' EXIT
trap 'exit 1' INT TERM HUP PIPE
exec > >(tee "$result") 2>&1
echo "find fault 2, $(date), $(uname -srm), game $(cat version.txt 2> /dev/null)"
echo "About 10 minutes, at most 15. A new line comes at least every minute; Ctrl+C stops it."
(trap - EXIT; for i in $(seq $((limit + 180))); do sleep 1; done; echo "Taking too long: stopped. Please send this file anyway: $result"; kill $$) &
watchdog=$!
[ ! -f libraries.sh ] || { . ./libraries.sh; use_libraries "$PWD/lib" "$PWD/lib/in-use" > /dev/null 2>&1; }

mkdir "$work/layer"
base64 -d > "$work/layer.xz" <<'END'
@PROGRAM@
END
base64 -d > "$work/helper.xz" <<'END'
@HELPER@
END
xz -dc "$work/helper.xz" > "$work/helper" && chmod +x "$work/helper"
xz -dc "$work/layer.xz" > "$work/layer/libpick.so" || { echo "xz is missing"; exit 1; }
cat > "$work/layer/pick.json" <<'END'
{ "file_format_version": "1.1.2",
  "layer": { "name": "VK_LAYER_GGB_pick", "type": "GLOBAL", "library_path": "./libpick.so", "api_version": "1.4.0",
             "implementation_version": "1", "description": "leaves out drawing steps" } }
END
wish="$work/wish"; said="$wish.log"; : > "$work/made"

player_args=(--disc disc/disc.iso --memcard "$work/run/card.ps2" --game-dir "$work/run" --misses "$work/run/misses.txt")
plain=(env -u TU_DEBUG -u IR3_SHADER_DEBUG PS2_GS=pcsx2 PS2_THREADS=1 PS2_NO_LOG_COPY=1 MESA_SHADER_CACHE_DISABLE=true)
mkdir -p "$work/run"
echo "Going into the mission ..."
timeout -k 3 200 "${plain[@]}" PS2_SCALE=1 ./ps2run disc/SLUS_200.80 "${player_args[@]}" \
  --press 600:start:5 --press 900:start:5 --press 1200:cross:5 --press 1330:up:5 --press 1350:cross:5 --press 1460:cross:5 \
  --press 1560:cross:5 --press 1620:cross:5 --press 1850:down:5 --press 2000:cross:5 --save-state "2740:$work/mission.state" --frames 2745 > "$work/start.txt" 2>&1
[ -s "$work/mission.state" ] || { echo "That did not work:"; tail -5 "$work/start.txt"; exit 1; }
grep -a -m1 "Mesa" "$work/start.txt"

setting=() helping=() tests=0 errors=0
faulty() {  # <wish...>: are there errors in the mission's first seconds? Every test is a new run of the game.
  local since end
  tests=$((tests + 1))
  rm -rf "$work/run" "$wish" "$said"; mkdir -p "$work/run"
  echo "1 $*" > "$wish"
  sleep 1.1; since="$(date '+%Y-%m-%d %H:%M:%S')"  # the log's times are whole seconds
  if [ ${#helping[@]} -gt 0 ]; then "$work/helper" "${helping[@]}" 60 > "$work/helper.txt" 2>&1 & helper=$!; sleep .5; fi
  "${plain[@]}" PS2_SCALE="${PS2_SCALE:-2}" GGB_CLOCK=72 GGB_LENS=60,60,59,59 GGB_STEREO=.3 VK_ADD_LAYER_PATH="$work/layer" VK_LAYER_PATH="$work/layer" \
    VK_INSTANCE_LAYERS=VK_LAYER_GGB_pick GGB_PICK="$wish" "${setting[@]}" ./ps2run disc/SLUS_200.80 "${player_args[@]}" --load-state "$work/mission.state" \
    --axis 2750:ry:0:300 --axis 3050:rx:255:300 --axis 3350:ry:0:100000 --press 2800:r1:100000 --frames 20000 > "$work/log.txt" 2>&1 &
  player=$!
  end=$((SECONDS + window))
  while :; do
    sleep 1
    errors=$(timeout 10 journalctl -k -q --no-pager --since "$since" 2> /dev/null | grep -c "gpu fault")
    { [ "$errors" = 0 ] || [ -n "$count_steps" ]; } && [ $SECONDS -lt $end ] && kill -0 "$player" 2> /dev/null || break
  done
  note=  # (it is stopped at the first error, only the one that lists the steps goes on)
  kill -0 "$player" 2> /dev/null || note=", the game ended by itself: $(tail -1 "$work/log.txt" | cut -c1-120)"
  if [ ${#helping[@]} -gt 0 ] && ! kill -0 "$helper" 2> /dev/null; then note="$note, the helper ended by itself: $(tail -1 "$work/helper.txt")"; fi
  grep -q "^ack 1\$" "$said" 2> /dev/null || note="$note, NOTHING WAS DRAWN"
  if [ -n "$count_steps" ]; then  # the layer tells what it drew when the wish changes
    echo "2" > "$wish.new" && mv "$wish.new" "$wish"
    for _ in $(seq 50); do grep -q "^ack 2\$" "$said" && break; sleep .1; done
    awk '$1 == "used" { print $2, $3 }' "$said" | sort -k2 -rn > "$work/used"
  fi
  stop
  grep "^made" "$said" >> "$work/made" 2> /dev/null
  [ "$errors" -gt 0 ]
}
count_steps=
line() {  # <name> <answer>
  printf '%2d:%02d  %-36s errors: %s\n' $((SECONDS / 60)) $((SECONDS % 60)) "$1" "$2$note"
}
tell() {  # <name> <wish...>: a "no" needs a second look
  local name="$1"; shift
  if faulty "$@" || faulty "$@"; then line "$name" "YES, $errors"; else line "$name" no; return 1; fi
}

echo "--- does it come from the chip's sleep between pictures?"
declare -A yes=()
once() { if faulty; then yes[$1]=$((${yes[$1]:-0} + 1)); line "$1" "YES, $errors"; else line "$1" no; fi; }
rounds=4
for round in $(seq $rounds); do
  helping=(); [ "$round" != 1 ] || count_steps=1
  once "the game as it is"; count_steps=
  helping=(empty 0); once "the chip kept awake"
  helping=(empty 5); once "the same helper, chip may sleep"
done
helping=()
for name in "the game as it is" "the chip kept awake" "the same helper, chip may sleep"; do echo "      $name: errors in ${yes[$name]:-0} of $rounds runs"; done
all=($(cut -d' ' -f1 "$work/used"))
echo "${#all[@]} drawing steps in use:"; awk '{ printf "%s:%s ", $1, $2 } END { print "" }' "$work/used"

echo "--- which kind of work"
tell "without any drawing" without draws; no_draws=$?
tell "without copies" without copies
tell "without clears" without clears
tell "without computing" without dispatches
tell "waiting after every submission" wait

echo "--- settings of the driver, with all drawing"
good=()
compare() {  # <name> <setting...>
  local name="$1"; shift
  setting=("$@"); tell "$name" || good+=("$name: $*"); setting=()
}
compare "all of the next five" IR3_SHADER_DEBUG=nopreamble,noaliastex,noaliasrt,fullsync,nouboopt,nodescprefetch
if [ ${#good[@]} -gt 0 ]; then
  compare "no preamble" IR3_SHADER_DEBUG=nopreamble
  compare "no aliases" IR3_SHADER_DEBUG=noaliastex,noaliasrt
  compare "waiting inside shaders" IR3_SHADER_DEBUG=fullsync
  compare "constants not moved" IR3_SHADER_DEBUG=nouboopt
  compare "nothing fetched early" IR3_SHADER_DEBUG=nodescprefetch
fi
compare "small groups" IR3_SHADER_DEBUG=thread64
compare "constants per stage" TU_DEBUG=push_consts_per_stage
[ ${#good[@]} = 0 ] || printf 'NO ERRORS WITH %s\n' "${good[@]}"

left=()
if [ $no_draws != 0 ] && [ ${#all[@]} -gt 0 ]; then
  echo "--- halving"
  left=("${all[@]}")
  parts=2
  while [ ${#left[@]} -gt 1 ] && [ $SECONDS -lt "$limit" ]; do
    count=${#left[@]}; [ $parts -le $count ] || parts=$count
    found=
    for part in $(seq 0 $((parts - 1))); do
      from=$((count * part / parts)) to=$((count * (part + 1) / parts))
      # two halves: each alone. Smaller parts, as it takes steps of both: all but this part.
      if [ $parts = 2 ]; then try=("${left[@]:from:to-from}"); else try=("${left[@]:0:from}" "${left[@]:to}"); fi
      [ $SECONDS -lt "$limit" ] || break
      if tell "only ${#try[@]} of $count" only "${try[@]}"; then
        left=("${try[@]}"); found=yes; parts=$((parts > 2 ? parts - 1 : 2)); break
      fi
    done
    if [ -z "$found" ]; then
      if [ $parts -ge $count ]; then echo "It takes all of these together."; break; fi
      [ $parts != 2 ] || echo "Neither half has errors: it takes steps of both."
      parts=$((parts * 2))
    fi
  done
  echo "--- left: ${left[*]}"
  for step in "${left[@]:0:12}"; do grep -m1 "^made $step" "$work/made"; done
  if [ ${#left[@]} = 1 ]; then
    tell "only this step" only "${left[@]}"
    rest=(); for step in "${all[@]}"; do [ "$step" = "${left[0]}" ] || rest+=("$step"); done
    if tell "everything but this step" only "${rest[@]}"; then
      echo "Others have errors too. Each of the most used ones alone:"
      while read -r step count; do
        [ $SECONDS -lt "$limit" ] || break
        if tell "only $step ($count draws)" only "$step"; then grep -m1 "^made $step" "$work/made"; left+=("$step"); fi
      done < <(grep -v "^${left[0]} " "$work/used" | head -20)
    fi
    tell "only this step, waiting" only "${left[0]}" wait
    tell "only this step, no copies" only "${left[0]}" without copies
  fi
fi
echo "$tests tests, $SECONDS s"
echo "--- the steps' programs, for looking them up"
for step in "${left[@]}"; do grep -m1 "^made $step" "$work/made" | grep -oE "stage[0-9]+=[0-9a-f]+" | cut -d= -f2; done | sort -u | head -16 | while read -r shader; do
  echo "shader $shader"; xz -9 -c "$wish.$shader.spv" 2> /dev/null | base64
done
echo "Done. Please send this file: $result"
