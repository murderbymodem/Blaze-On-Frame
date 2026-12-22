#!/usr/bin/env bash
# Downloads the pinned recompiler and OpenXR loader into third_party/. Safe to run again.
set -euo pipefail

REPO="https://github.com/exoteric33/ps2-native-recomp.git"
COMMIT="265be956a342a7da756eff627d2e4d972e4cf1ad"  # 2026-12-20
OPENXR_REPO="https://github.com/KhronosGroup/OpenXR-SDK.git"
OPENXR_COMMIT="977f6675bc0057d5a54ed290cb5c71c699b1c0ab"  # release 1.1.49

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
target="$root/third_party/ps2-native-recomp"

die() { echo "error: $*" >&2; exit 1; }

command -v git > /dev/null || die "git is not installed"

# the source package brings both, with the patches applied (scripts/collect_sources.py)
packed() { [ ! -e "$1/.git" ] && [ "$(cat "$1/.changed-copy" 2> /dev/null || true)" = "$2" ]; }

if ! packed "$target" "$COMMIT"; then
if [ -e "$target" ] && [ ! -e "$target/.git" ]; then
  die "$target exists but is not a git checkout; move it away and run this again"
fi

if [ ! -e "$target" ]; then
  mkdir -p "$target"
  git -C "$target" init --quiet
fi

if [ "$(git -C "$target" rev-parse --verify --quiet HEAD || true)" != "$COMMIT" ]; then
  # never throw away someone's local edits
  [ -z "$(git -C "$target" status --porcelain)" ] ||
    die "$target has local changes; commit or remove them first"
  echo "Downloading ps2-native-recomp ${COMMIT:0:12} ..."
  git -C "$target" fetch --quiet --depth 1 "$REPO" "$COMMIT"
  git -C "$target" -c advice.detachedHead=false checkout --quiet "$COMMIT"
fi

# our changes to the runtime and its renderer, in order of their names
patches="$(cat "$root"/patches/*.patch | sha256sum | cut -d' ' -f1)"
if [ "$(cat "$target/.git/ggb-patches" 2> /dev/null || true)" != "$patches" ]; then
  [ -z "$(git -C "$target" status --porcelain)" ] ||
    die "$target has other changes than patches/ holds; save what you need of them, delete the folder and run this again"
  for patch in "$root"/patches/*.patch; do
    git -C "$target" apply "$patch" || die "$(basename "$patch") does not fit the recompiler"
  done
  echo "$patches" > "$target/.git/ggb-patches"
fi

[ "$(git -C "$target" rev-parse HEAD)" = "$COMMIT" ] || die "wrong version checked out in $target"
fi
echo "ps2-native-recomp ${COMMIT:0:12} is ready in third_party/"

# Khronos' OpenXR loader, which connects the game to the headset
openxr="$root/third_party/openxr-sdk"
if ! packed "$openxr" "$OPENXR_COMMIT" &&
  { [ "$(git -C "$openxr" rev-parse --verify --quiet HEAD 2> /dev/null || true)" != "$OPENXR_COMMIT" ] || [ ! -e "$openxr/.git" ]; }; then
  mkdir -p "$openxr"
  [ -e "$openxr/.git" ] || git -C "$openxr" init --quiet
  git -C "$openxr" fetch --quiet --depth 1 "$OPENXR_REPO" "$OPENXR_COMMIT"
  git -C "$openxr" -c advice.detachedHead=false checkout --quiet "$OPENXR_COMMIT"
fi
echo "OpenXR SDK ${OPENXR_COMMIT:0:12} is ready in third_party/"

missing=()
for tool in clang cmake ninja python3 sdl2-config; do
  command -v "$tool" > /dev/null || missing+=("$tool")
done
if [ ${#missing[@]} -gt 0 ]; then
  echo "Still needed to build a game: ${missing[*]}"
fi
