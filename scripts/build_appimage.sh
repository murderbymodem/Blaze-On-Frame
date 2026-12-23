#!/usr/bin/env bash
# Builds the AppImage for the Steam Frame, after scripts/build_arm64.sh.
# usage: scripts/build_appimage.sh [name of the translated game]
#
# Nothing from the game goes in: no code, no pictures, no textures. The player's
# headset makes the game from their own disc image (docs/APPIMAGE.md).
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="$root/build/arm64-${1:-ggblaze}"
sdk="$root/third_party/steamrt-arm64"
RUNTIME_SHA256="9a72a744d221576c9347ec074243acc5c3c7568896b12714e0e82e9f0bf47900"
FONT_SHA256="bd886bd6f632b4906a4f469c81ccb37b1f0d68d4c175bef7277c8addb86cff2d"
FONT_LICENSE_SHA256="0e2ccc5da1dd979f08ba82bca2fb61592506a1e58d3cbfc26d904f0db71bd812"
[ -f "$build/ps2run" ] || { echo "run scripts/build_arm64.sh first" >&2; exit 1; }
for tool in clang++ ld.lld ninja mksquashfs dpkg-deb aarch64-linux-gnu-strip python3; do
  command -v "$tool" > /dev/null || { echo "$tool is not installed" >&2; exit 1; }
done
python3 -c 'import PIL' 2> /dev/null || { echo "Python's Pillow is not installed" >&2; exit 1; }
version="$(git -C "$root" describe --always --dirty 2> /dev/null || echo unknown)"

fetch() {  # <url> <sha256> <file>
  [ -f "$3" ] || { curl -sSfL --retry 4 -o "$3.part" "$1"; mv "$3.part" "$3"; }
  echo "$2  $3" | sha256sum --check --quiet || { echo "$3 is not the expected file" >&2; exit 1; }
}
"$root/scripts/fetch_arm64_clang.sh"
"$root/scripts/fetch_stb.sh"
downloads="$root/third_party/appimage"
mkdir -p "$downloads" "$root/dist"
fetch https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-aarch64 "$RUNTIME_SHA256" "$downloads/runtime-aarch64"
fonts=https://raw.githubusercontent.com/google/fonts/main/ofl
fetch "$fonts/sairasemicondensed/SairaSemiCondensed-Medium.ttf" "$FONT_SHA256" "$downloads/SairaSemiCondensed-Medium.ttf"
fetch "$fonts/sairasemicondensed/OFL.txt" "$FONT_LICENSE_SHA256" "$downloads/OFL.txt"

folder="$(mktemp -d)"
trap 'rm -rf "$folder"' EXIT
app="$folder/app"
mkdir "$app"
python3 -I "$root/installer/make_kit.py" "$root" "$build" "$app/kit" "$version"
gcc="$sdk/usr/lib/gcc-14/lib/gcc/aarch64-linux-gnu/14"
clang++ --target=aarch64-linux-gnu --sysroot="$sdk" --gcc-install-dir="$gcc" -march=armv8.2-a -std=c++20 -O2 -Wall -Wextra \
  -isystem "$sdk/usr/include/SDL2" -o "$app/gui" "$root/installer/gui.cpp" -fuse-ld=lld -static-libstdc++ -lSDL2-2.0
aarch64-linux-gnu-strip "$app/gui"
python3 "$root/installer/make_font.py" "$downloads/SairaSemiCondensed-Medium.ttf" "$app/font.bin"
python3 "$root/installer/make_icon.py" "$downloads/SairaSemiCondensed-Medium.ttf" "$app/blaze-on-frame.png"
ln -s blaze-on-frame.png "$app/.DirIcon"
install -m 755 "$root/installer/AppRun" "$app/AppRun"
cp "$root/installer/blaze-on-frame.desktop" "$app/"

# whose work is in here, and where its source is
python3 -I "$root/scripts/collect_licenses.py" "$root" "$app/licenses"
sed "s/@VERSION@/$version/" "$root/installer/SOURCE.txt" > "$app/licenses/SOURCE.txt"

# nothing of the game may slip in
if find "$app" -iname '*slus*' -o -iname '*.iso' -o -iname '*.state' -o -iname 'libps2game*' -o -iname 'unit_*' -o -iname '*.ps2' | grep .; then
  echo "the files above come from the game; stopping" >&2; exit 1
fi

out="$root/dist/BlazeOnFrame-$version-aarch64.AppImage"
rm -f "$folder/squashfs"
mksquashfs "$app" "$folder/squashfs" -root-owned -noappend -comp zstd -Xcompression-level 15 -b 1M -quiet -no-progress
cat "$downloads/runtime-aarch64" "$folder/squashfs" > "$out.part"
chmod 755 "$out.part"
mv "$out.part" "$out"
echo "$out: $(du -h "$out" | cut -f1), version $version"
case "$version" in
  *dirty*) echo "Not for others: it was built from changes that are not committed, so no source package can match it." ;;
  *) echo "Before you give it to anyone: scripts/build_source_package.sh, and publish both together." ;;
esac
