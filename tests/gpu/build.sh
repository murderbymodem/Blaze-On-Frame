#!/usr/bin/env bash
# Builds the programs for checking the graphics chip.
# usage: build.sh small|layer <result> [arm64]
set -euo pipefail
out="$(realpath -m "$2")"
cd "$(dirname "${BASH_SOURCE[0]}")"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
root="$PWD/../../third_party"
mkdir "$work/vulkan" && cp "$root/steamrt-arm64/usr/include/vulkan/vk_layer.h" "$work/vulkan/"
flags=(-std=c++20 -O2 -Wall -I "$work" -I "$root/ps2-native-recomp/pcsx2-gs/3rdparty/vulkan/include" -I "$root/ps2-native-recomp/pcsx2-gs/3rdparty/vulkan/include/vulkan")
vulkan=(/usr/lib/x86_64-linux-gnu/libvulkan.so.1)
if [ "${3:-}" = arm64 ]; then
  sys="$root/steamrt-arm64"
  flags+=(--target=aarch64-linux-gnu "--sysroot=$sys" "--gcc-install-dir=$sys/usr/lib/gcc-14/lib/gcc/aarch64-linux-gnu/14" -fuse-ld=lld -s)
  vulkan=(-L "$sys/usr/lib/aarch64-linux-gnu" -lvulkan)
fi
if [ "$1" = layer ]; then
  clang++ "${flags[@]}" -shared -fPIC -fvisibility=hidden -o "$out" pick_layer.cpp
  exit
fi
for f in all.vert plain.frag uniform.frag texture.frag plain.comp storage.comp; do
  glslangValidator -V --target-env vulkan1.3 --quiet --vn "${f/./_}" -o "$work/$f.h" "$f"
  cat "$work/$f.h" >> "$work/shaders.h"
done
clang++ "${flags[@]}" -o "$out" small_work.cpp "${vulkan[@]}"
