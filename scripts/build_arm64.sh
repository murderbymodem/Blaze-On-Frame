#!/usr/bin/env bash
# Builds the ARM64 (Steam Frame) version on another computer, from a game that
# scripts/build_game.sh has already translated.
# usage: scripts/build_arm64.sh [name]
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
recomp="$root/third_party/ps2-native-recomp"
name="${1:-ggblaze}"
generated="$recomp/generated/$name"
build="$root/build/arm64-$name"
compgen -G "$generated/*.cpp" > /dev/null ||
  { echo "no translated game called $name; run scripts/build_game.sh first" >&2; exit 1; }
for tool in clang++ ld.lld cmake ninja curl python3; do
  command -v "$tool" > /dev/null || { echo "$tool is not installed" >&2; exit 1; }
done

"$root/scripts/fetch_arm64_sdk.sh"
cmake -S "$recomp" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$root/cmake/arm64-toolchain.cmake" -DGGB_SYSROOT="$root/third_party/steamrt-arm64" \
  -DPS2_GENERATED="$generated" -DPS2_WGPU_DIR="$root/third_party/wgpu-arm64" \
  -DPS2_REQUIRE_SDL2=ON -DPS2_GS_PCSX2=ON > /dev/null
ninja -C "$build" ps2run
echo "ARM64 program: $build/ps2run"
