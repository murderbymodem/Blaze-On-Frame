# Sourced by AppRun and play.sh: use_libraries <folder with libraries> <folder for links>
# The system's own libraries come first. Bundled ones only stand in for those it does not have.
use_libraries() {
  local known file name
  known="$(PATH="$PATH:/usr/sbin:/sbin" ldconfig -p 2> /dev/null | grep AArch64)"
  rm -rf "$2"
  mkdir -p "$2"
  for file in "$1"/*.so*; do
    name="${file##*/}"
    grep -qF "	$name (" <<< "$known" || ln -s "$file" "$2/$name"
  done
  export LD_LIBRARY_PATH="$2"
  echo "bundled libraries in use: $(ls "$2" | tr '\n' ' ')"
}
