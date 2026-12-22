#!/usr/bin/env bash
# Plays the game in Monado's simulated headset with a list of button presses in
# place of the Steam Frame's controllers, and checks what reaches the game.
# Needs monado-service and a running X server (DISPLAY), after scripts/build_game.sh.
# usage: scripts/test_controllers.sh [name of the translated game]
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
recompiler="$root/third_party/ps2-native-recomp"
name="${1:-ggblaze}"
program="$recompiler/build/native-$name/ps2run"
disc="$recompiler/games/$name"
[ -x "$program" ] || { echo "run scripts/build_game.sh first" >&2; exit 1; }
command -v monado-service > /dev/null || { echo "monado-service is not installed" >&2; exit 1; }

work="$(mktemp -d)"
service=""
trap '[ -z "$service" ] || kill "$service" 2> /dev/null; rm -rf "$work"' EXIT
clang++ -std=c++20 -O1 -shared -fPIC -I "$root/third_party/openxr-sdk/include" -I "$root/third_party/ps2-native-recomp/pcsx2-gs/3rdparty/vulkan/include" -o "$work/libframe.so" "$root/tests/frame_controllers_layer.cpp"
cat > "$work/frame.json" << JSON
{"file_format_version": "1.0.0", "api_layer": {"name": "XR_APILAYER_GGB_frame_controllers", "library_path": "$work/libframe.so",
 "api_version": "1.0", "implementation_version": "1", "description": "test",
 "instance_extensions": [{"name": "XR_VALVE_frame_controller_interaction", "extension_version": 1}]}}
JSON
cat > "$work/presses" << 'LIST'
3 3.4 right/input/a/click 1
4 4.4 right/input/b/click 1
5 5.4 right/input/x/click 1
6 6.4 right/input/y/click 1
7 7.4 left/input/dpad_up/click 1
8 8.4 left/input/dpad_right/click 1
9 9.4 left/input/view/click 1
10 10.4 right/input/menu/click 1
11 11.4 left/input/trigger/value 0.9
12 12.4 left/input/bumper/click 1
13 13.4 right/input/bumper/click 1
14 14.4 left/input/thumbstick/click 1
15 15.4 left/input/thumbstick/click 1
15 15.4 right/input/thumbstick/click 1
16 20 right/input/trigger/value 1
LIST

export XDG_RUNTIME_DIR="$work/run" SDL_AUDIODRIVER=dummy
mkdir -m 700 "$XDG_RUNTIME_DIR"
runtime="$(ls /usr/share/openxr/1/openxr_monado.json /usr/local/share/openxr/1/openxr_monado.json 2> /dev/null | head -1 || true)"
[ -z "$runtime" ] || export XR_RUNTIME_JSON="$runtime"
XRT_COMPOSITOR_FORCE_XCB=1 XRT_COMPOSITOR_XCB_FULLSCREEN=0 IPC_EXIT_ON_DISCONNECT=0 SIMULATED_ENABLE=1 monado-service < <(sleep 100) > "$work/service" 2>&1 &
service=$!
sleep 5
PS2_GS=pcsx2 PS2_PAD_LOG=1 GGB_XR=1 GGB_XR_LOG=1 XR_API_LAYER_PATH="$work" XR_ENABLE_API_LAYERS=XR_APILAYER_GGB_frame_controllers \
  FAKE_CONTROLLERS="$work/presses" timeout 24 "$program" "$disc/disc/SLUS_200.80" --disc "$disc/disc.iso" --window \
  --memcard "$work/card.ps2" --game-dir "$work" > "$work/log" 2>&1 || true

failed=0
expect() {  # <what> <text in the log>
  if grep -qE "$2" "$work/log"; then echo "ok    $1"; else echo "FAIL  $1"; failed=1; fi
}
expect "inputs known to Valve's list" '^\[test\] 20 inputs'
for button in cross circle square triangle up right select start l1 l2 r2 l3 r1; do
  expect "$button" "^\[pad\] .*port 1 buttons [0-9A-F]+ $button,"
done
if grep -qE '^\[pad\] .*buttons [0-9A-F]+ (l3\+r3|r3)' "$work/log"; then echo "FAIL  both sticks reached the game"; failed=1; else echo "ok    both sticks stay out of the game"; fi
[ "$failed" = 0 ] || { grep -E '^\[(xr|test)\]' "$work/log" | head -20; tail -5 "$work/service"; }
exit "$failed"
