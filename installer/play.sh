#!/usr/bin/env bash
# Starts the game. Steam runs this from the library.
# usage: play.sh          in the headset (in a window if there is none)
#        play.sh --flat   in a window
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$here" || exit 1
mkdir -p logs
[ ! -f logs/game.txt ] || mv -f logs/game.txt logs/game-before.txt

setting() {  # <name> <default>: a line "name = value" of settings.txt
  local value
  value="$(sed -n "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*\([^#[:space:]]*\).*/\1/p" settings.txt 2> /dev/null | tail -1)"
  echo "${value:-$2}"
}

{
  echo "Blaze on Frame $(cat version.txt 2> /dev/null), $(date)"
  echo "$(uname -srm), started by ${SteamAppId:+Steam (}${SteamAppId:-hand}${SteamAppId:+)}"
  echo "LD_LIBRARY_PATH=${LD_LIBRARY_PATH:-} LD_PRELOAD=${LD_PRELOAD:-} DISPLAY=${DISPLAY:-} WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-} XR_RUNTIME_JSON=${XR_RUNTIME_JSON:-}"
} > logs/game.txt

# Steam's own libraries are for its other programs. Ours only fill gaps.
unset LD_LIBRARY_PATH LD_PRELOAD
. ./libraries.sh
use_libraries "$here/lib" "$here/lib/in-use" >> logs/game.txt

# SteamVR normally names itself as the headset's runtime. Help if it has not.
if [ -z "${XR_RUNTIME_JSON:-}" ] && [ ! -e "${XDG_CONFIG_HOME:-$HOME/.config}/openxr/1/active_runtime.json" ] && [ ! -e /etc/xdg/openxr/1/active_runtime.json ]; then
  for runtime in /opt/steamvr/steamxr_linuxarm64.json "$HOME"/.local/share/Steam/steamapps/common/SteamVR/steamxr_linux*.json; do
    if [ -f "$runtime" ]; then export XR_RUNTIME_JSON="$runtime"; break; fi
  done
fi

export PS2_GS=pcsx2 PS2_NO_LOG_COPY=1
PS2_SCALE="$(setting resolution 3)"; export PS2_SCALE
if [ "$(setting textures yes)" = yes ] && [ -f textures/.complete ]; then export PS2_GS_TEXTURES="$here/textures"; fi
GGB_MOVE="$(setting move_stick right)"; export GGB_MOVE
if [ "$(setting controllers yes)" = yes ]; then export GGB_CONTROLLERS=1; fi
if [ "${1:-}" != --flat ]; then export GGB_XR=1 GGB_XR_LOG=1; fi

# For trying: "sysmem" keeps the headset's graphics driver (Mesa's Turnip) from drawing
# in small tiles. Slower, and it does not stop the kernel's "gpu fault" lines.
if [ "$(setting graphics auto)" = careful ]; then export TU_DEBUG=sysmem; echo "careful graphics are on" >> logs/game.txt; fi
rm -f careful-graphics  # earlier versions kept this setting after a crash

again=
while :; do
  started="$(date '+%Y-%m-%d %H:%M:%S')"
  ./ps2run disc/SLUS_200.80 --disc disc/disc.iso --window --game-dir "$here" --memcard "$here/card.ps2" >> logs/game.txt 2>&1
  code=$?
  echo "ended with $code, $(date)" >> logs/game.txt
  journalctl -k -q --no-pager --since "$started" 2> /dev/null | grep -iE "gpu fault|gpu hang|hangcheck|recover|out of memory|oom-kill" > logs/kernel.txt
  echo "$(grep -c "gpu fault" logs/kernel.txt) graphics faults in the system's log (it keeps at most 10 in 5 seconds)" >> logs/game.txt
  { grep "gpu fault" logs/kernel.txt | head -20; grep -v "gpu fault" logs/kernel.txt | tail -20; } >> logs/game.txt
  # 75: the graphics driver stopped working. Once more.
  [ "$code" = 75 ] && [ -z "$again" ] || break
  again=yes
done
exit "$code"
