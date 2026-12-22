#!/usr/bin/env bash
# Downloads what is needed to build for the Steam Frame on another computer:
# Valve's ARM64 Steam Runtime 3 SDK and the ARM64 wgpu-native library.
# About 700 MB to download and 3 GB on disk, in third_party/. Safe to run again.
set -euo pipefail

SDK_VERSION="3c.0.20261110.268876"
SDK_SHA256="41dff8e8432edda223c6bcba2d53e59787e22efa2d5896299be5b04d758c2715"
WGPU_VERSION="v29.0.1.1"
WGPU_SHA256="015fcdf1dbae82e614a783cc38017e5399ae0927a889fe9b69c9b664bc61b47a"

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
sdk="$root/third_party/steamrt-arm64"
wgpu="$root/third_party/wgpu-arm64"

fetch() {  # <url> <sha256> <file>
  if [ ! -f "$3" ]; then
    curl -sSfL --retry 4 -o "$3.part" "$1"
    mv "$3.part" "$3"
  fi
  echo "$2  $3" | sha256sum --check --quiet || { echo "$3 is damaged; delete it and run this again" >&2; exit 1; }
}

mkdir -p "$root/third_party"

if [ "$(cat "$sdk/.version" 2> /dev/null || true)" != "$SDK_VERSION" ]; then
  echo "Downloading Valve's ARM64 SDK $SDK_VERSION ..."
  fetch "https://repo.steampowered.com/steamrt3c/images/$SDK_VERSION/com.valvesoftware.SteamRuntime.Sdk-arm64-steamrt3c-sysroot.tar.gz" \
    "$SDK_SHA256" "$root/third_party/steamrt-arm64.tar.gz"
  rm -rf "$sdk"
  python3 -I "$root/scripts/unpack_sysroot.py" "$root/third_party/steamrt-arm64.tar.gz" "$sdk"
  # GCC 14's folder relies on Valve's own compiler wrapper to find this library
  ln -s ../../../../../../../lib/aarch64-linux-gnu/libgcc_s.so.1 "$sdk/usr/lib/gcc-14/lib/gcc/aarch64-linux-gnu/14/libgcc_s.so"
  echo "$SDK_VERSION" > "$sdk/.version"
  rm "$root/third_party/steamrt-arm64.tar.gz"
fi

if [ "$(cat "$wgpu/.version" 2> /dev/null || true)" != "$WGPU_VERSION" ]; then
  echo "Downloading wgpu-native $WGPU_VERSION for ARM64 ..."
  fetch "https://github.com/gfx-rs/wgpu-native/releases/download/$WGPU_VERSION/wgpu-linux-aarch64-release.zip" \
    "$WGPU_SHA256" "$root/third_party/wgpu-arm64.zip"
  rm -rf "$wgpu"
  python3 -I -m zipfile -e "$root/third_party/wgpu-arm64.zip" "$wgpu"
  echo "$WGPU_VERSION" > "$wgpu/.version"
  rm "$root/third_party/wgpu-arm64.zip"
fi
echo "ARM64 SDK and wgpu-native are ready in third_party/"
