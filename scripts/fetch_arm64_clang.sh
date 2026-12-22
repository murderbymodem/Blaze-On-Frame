#!/usr/bin/env bash
# Downloads what goes into the AppImage ready made: Ubuntu 24.04's ARM64 Clang 18
# with every library it needs, its C library included, so that it runs on any ARM64
# Linux, and libshaderc for PCSX2's renderer. About 60 MB to download, in third_party/arm64-clang. Safe to run again.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
target="$root/third_party/arm64-clang"
mirror="http://ports.ubuntu.com/ubuntu-ports/"  # the checksums below protect the download
packages="
ba8baed3519a5287c22494d061d727a100f1865ab3b128cdab561d3f868d1303 pool/universe/l/llvm-toolchain-18/clang-18_18.1.3-1_arm64.deb
f853f34a9aec5fc0733797167c1992de1c34b73698b50f41937742f75beed62c pool/universe/l/llvm-toolchain-18/lld-18_18.1.3-1_arm64.deb
bb7ce96d9cf0bc2108bcb4daa4026c90fc3c3d9138e5fd3e68fa2b6085198ebf pool/universe/l/llvm-toolchain-18/libclang-common-18-dev_18.1.3-1_arm64.deb
04d7cb73e608b41713b63ef915577f7f5d75e95b1b33174e82e05687fdb6cfaf pool/main/g/glibc/libc6_2.39-0ubuntu8_arm64.deb
654e5442b784924325236af37e5ea9d8d088ea94728c8b025392fb5df2406bbb pool/main/l/llvm-toolchain-18/libclang-cpp18_18.1.3-1_arm64.deb
cd47613b05f693784243c9b0cf33bfcb3091a5f024adba26ab98c4e54d04ff52 pool/main/l/llvm-toolchain-18/libllvm18_18.1.3-1_arm64.deb
cd9ad360c8eee25e1fd9869303f4782eeaa47723594e85631c3def7ec42c3b08 pool/main/g/gcc-14/libstdc++6_14-20240412-0ubuntu1_arm64.deb
98568129024af1a71702d5a13f2e01c53afd5e2c3f71b2ee97fdd9a19cd97eda pool/main/libz/libzstd/libzstd1_1.5.5+dfsg2-2build1_arm64.deb
66aaebb68401a88b4f70a5f48e1a516b611fdcaae15208d8aee677c556d2cf01 pool/main/z/zlib/zlib1g_1.3.dfsg-3.1ubuntu2_arm64.deb
bb1c262f2ac9aeb357d3344a06f22f1057306694f6200896775a03ecced08b13 pool/main/g/gcc-14/libgcc-s1_14-20240412-0ubuntu1_arm64.deb
cf642fec16d86517e0e715520c3a7cdaee650e7ae8a4993f82d0e1e7a5883efb pool/main/libe/libedit/libedit2_3.1-20230828-1build1_arm64.deb
a4d4607144bc599328a913d7312761fd8f4a650d67c7d5058f1f3667d771d37c pool/main/libf/libffi/libffi8_3.4.6-1build1_arm64.deb
e8d06277be81d0f6e7d49ce796a477a9fc88e755bf3048e0afe44fc14a310b72 pool/main/n/ncurses/libtinfo6_6.4+20240113-1ubuntu2_arm64.deb
6045818c821a498cfa2b9c93deeac87db5d0d6bd07f160176f1073af0c2858e4 pool/main/libx/libxml2/libxml2_2.9.14+dfsg-1.3ubuntu3_arm64.deb
6200ae28cdd976f9bf98571e4f7d49f9c632cfbc7eba241a3fed0f21ec8fe3ca pool/main/libb/libbsd/libbsd0_0.12.1-1build1_arm64.deb
041df33ab32c57287a62ba141890a82512bf092854be455259c8034ab7ae9fbc pool/main/i/icu/libicu74_74.2-1ubuntu3_arm64.deb
649856baf5e43a011c46b0fd3a2a1bad574f4663e0b90c39a3ac609f297d60b7 pool/main/x/xz-utils/liblzma5_5.6.1+really5.4.5-1_arm64.deb
9d957330c83693dfd870a56794317395b9519b385a69933828ff8e8e14829aa0 pool/main/libm/libmd/libmd0_1.1.0-2build1_arm64.deb
b55e50139a5b541e71596edbf2ad585597de33ee1ee336a16f5f79797769f309 pool/universe/s/shaderc/libshaderc1_2023.8-1build1_arm64.deb
"
wanted="$(printf '%s' "$packages" | sha256sum | cut -d' ' -f1)"
if [ "$(cat "$target/.version" 2> /dev/null || true)" = "$wanted" ]; then exit 0; fi

command -v dpkg-deb > /dev/null || { echo "dpkg-deb is not installed" >&2; exit 1; }
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
echo "Downloading the ARM64 compiler ..."
while read -r sum file; do
  [ -n "$sum" ] || continue
  deb="$work/$(basename "$file")"
  curl -sSfL --retry 4 -o "$deb" "$mirror$file"
  echo "$sum  $deb" | sha256sum --check --quiet
  dpkg-deb -x "$deb" "$work/root"
  rm "$deb"
done <<< "$packages"

rm -rf "$target"
mkdir -p "$target/bin" "$target/lib" "$target/licenses" "$target/shaderc"
lib="$work/root/usr/lib"
cp -L "$lib/llvm-18/bin/clang" "$lib/llvm-18/bin/lld" "$target/bin/"
cp -rL "$lib/llvm-18/lib/clang/18" "$target/resource"
rm -rf "$target/resource/lib" "$target/resource/share"
find "$lib/aarch64-linux-gnu" "$lib/llvm-18/lib" -maxdepth 1 -name '*.so*' -exec cp -L {} "$target/lib/" \;
mv "$target"/lib/libshaderc.so.1 "$target/shaderc/"
rm -f "$target"/lib/libshaderc* "$target"/lib/libicu{io,test,tu}.so* "$target"/lib/libtic.so*
for doc in "$work"/root/usr/share/doc/*/copyright; do
  cp -L "$doc" "$target/licenses/$(basename "$(dirname "$doc")").txt" 2> /dev/null || true
done
echo "$wanted" > "$target/.version"
echo "ARM64 compiler ready in third_party/arm64-clang"
