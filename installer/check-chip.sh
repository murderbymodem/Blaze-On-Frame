#!/usr/bin/env bash
# Do the graphics chip's errors need our game at all? Gives the chip small pieces of
# work with a program that has nothing to do with the game (tests/gpu), counts the
# errors the system notes, and looks for older ones in the system's log.
# usage: bash check-chip.sh        (about four minutes; close the game and others first)
result="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/chip-check.txt"
game="${GAME:-$HOME/.local/share/blaze-on-frame}"
[ -e "$game" ] || game="$HOME/.local/share/gungriffon-blaze-vr"  # its name until December 2026
if pgrep -f '^[^ ]*ps2run ' > /dev/null; then echo "Please close the game first."; exit 1; fi
journalctl -k -q -n 1 > /dev/null 2>&1 || { echo "The system's log cannot be read."; exit 1; }
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
exec > >(tee "$result") 2>&1
echo "chip check 1, $(date), $(uname -srm)"
base64 -d > "$work/small.xz" <<'END'
@PROGRAM@
END
xz -dc "$work/small.xz" > "$work/small_work" && chmod +x "$work/small_work" || { echo "xz is missing"; exit 1; }

echo "--- older errors: how many, which program's memory (ttbr0), first and last time"
journalctl -q --no-pager -o short-iso _TRANSPORT=kernel 2> /dev/null | grep "gpu fault" | awk '{
  match($0, /ttbr0=[0-9a-f]+/); who = substr($0, RSTART + 6, RLENGTH - 6)
  if (!(who in n)) { first[who] = $1; order[++count] = who } n[who]++; last[who] = $1 }
  END { print count + 0, "programs"; for (i = count > 60 ? count - 59 : 1; i <= count; ++i) print "      " n[order[i]], order[i], first[order[i]], last[order[i]] }'
echo "the game was put in place: $(stat -c %w "$game" 2> /dev/null)"

errors() {  # <name> <since> <what it said>
  journalctl -k -q --no-pager --since "$2" 2> /dev/null | grep -iE "gpu fault|gpu hang|hangcheck|recover" > "$work/faults.txt"
  printf '%-24s %3s errors, %s\n' "$1" "$(wc -l < "$work/faults.txt")" "$3"
  sed -n 's/.* \(ttbr0=[0-9a-f]*\).*\(iova=[0-9a-f]*\) \(dir=[A-Z]*\).*/      \1 \2 \3/p' "$work/faults.txt" | sort | uniq -c | sort -rn | head -5
}
try() {  # <kind> <pause in ms>
  sleep 3
  local since said; since="$(date '+%Y-%m-%d %H:%M:%S')"
  said="$(timeout 30 "$work/small_work" "$1" "$2" 4 2>&1 | tail -1)"; sleep 1
  errors "$1, pause $2 ms" "$since" "$said"
}
for pause in 30 0; do
  echo "--- small pieces of work, $([ $pause = 0 ] && echo "one after the other" || echo "with pauses in which the chip may sleep")"
  for kind in nothing empty fill copy clear draw uniform texture compute storage; do try $kind $pause; done
done

if [ -x "$game/ps2run" ] && cd "$game"; then
  echo "--- the game itself, to compare"
  [ ! -f libraries.sh ] || { . ./libraries.sh; use_libraries "$PWD/lib" "$PWD/lib/in-use" > /dev/null 2>&1; }
  sleep 3; since="$(date '+%Y-%m-%d %H:%M:%S')"
  PS2_GS=pcsx2 PS2_SCALE=4 PS2_THREADS=1 PS2_NO_LOG_COPY=1 timeout 120 ./ps2run disc/SLUS_200.80 --disc disc/disc.iso --memcard "$work/card.ps2" --game-dir "$work" --misses "$work/misses.txt" \
    --press 600:start:5 --press 900:start:5 --press 1200:cross:5 --press 1330:up:5 --press 1350:cross:5 --press 1460:cross:5 --press 1560:cross:5 --press 1620:cross:5 \
    --press 1850:down:5 --press 2000:cross:5 --press 2800:r1:700 --axis 2750:ry:0:800 --frames 3600 > "$work/log.txt" 2>&1
  code=$?; sleep 1; errors "the game" "$since" "ended with $code"
fi
echo "Done. Please send this file: $result"
