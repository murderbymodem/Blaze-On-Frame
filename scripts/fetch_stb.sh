#!/usr/bin/env bash
# Downloads the small public-domain picture library that installer/pictures.cpp uses.
set -euo pipefail
commit="21866938dc8288aec83f31bb02e655a0d3847cd7"
target="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)/third_party/stb"
mkdir -p "$target"
while read -r sum file; do
  [ -f "$target/${file##*/}" ] || curl -sSfL --retry 4 -o "$target/${file##*/}" "https://raw.githubusercontent.com/nothings/stb/$commit/$file"
  echo "$sum  $target/${file##*/}" | sha256sum --check --quiet
done << 'EOF'
dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020 stb_image.h
5d89edc8bffd848f3e138b2a1dbec67aadbed591894bde16ade7c83dc233af9b stb_image_write.h
6a0e75adbabb48df9031c2e39ccd97437bb226fe31e7d4a01c7bf70a18d32ec6 deprecated/stb_image_resize.h
EOF
