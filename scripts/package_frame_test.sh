#!/usr/bin/env bash
# Packs the ARM64 build and a speed test for your own Steam Frame.
# usage: scripts/package_frame_test.sh <mission save state> <output.tar.gz> [name]
#
# The package holds recompiled game code and a snapshot of the game's memory.
# It is for your own headset only: never share or upload it publicly.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
[ $# -ge 2 ] || { echo "usage: $0 <mission save state> <output.tar.gz> [name]" >&2; exit 2; }
build="$root/build/arm64-${3:-ggblaze}"
[ -f "$build/ps2run" ] || { echo "run scripts/build_arm64.sh first" >&2; exit 1; }
folder="$(mktemp -d)"
trap 'rm -rf "$folder"' EXIT
mkdir "$folder/ggblaze-frame-test"
cp "$root/tools/frame_test.sh" "$root/third_party/ps2-native-recomp/scripts/disc.py" "$folder/ggblaze-frame-test/"
cp "$1" "$folder/ggblaze-frame-test/mission.state"
# the shader compiler that PCSX2's renderer needs, if there is a copy to add
if [ -n "${GGB_SHADERC:-}" ]; then
  mkdir "$folder/ggblaze-frame-test/lib"
  cp -L "$GGB_SHADERC" "$folder/ggblaze-frame-test/lib/libshaderc.so.1"
fi
aarch64-linux-gnu-strip -o "$folder/ggblaze-frame-test/ps2run" "$build/ps2run"
tar -czf "$2" -C "$folder" ggblaze-frame-test
echo "$2: $(du -h "$2" | cut -f1). For your own headset only."
