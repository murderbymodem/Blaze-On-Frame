#!/usr/bin/env bash
# Makes the source package that has to be published together with the AppImage.
# usage: scripts/build_source_package.sh   (right after scripts/build_appimage.sh, about 500 MB)
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
version="$(git -C "$root" describe --always --dirty)"
mkdir -p "$root/dist"
python3 -I "$root/scripts/collect_sources.py" "$root" "$version" "$root/dist/BlazeOnFrame-source-$version.tar"
