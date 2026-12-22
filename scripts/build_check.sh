#!/usr/bin/env bash
# Puts the programs a check needs, built for the headset, into the check itself.
# usage: build_check.sh check-graphics|check-chip|find-fault <result.sh>
set -euo pipefail
out="$(realpath -m "$2")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
pack() {  # small|layer <name>
  tests/gpu/build.sh "$1" "$work/built" "${GGB_CHECK_ARCH-arm64}"
  xz -9 -c "$work/built" | base64 > "$work/$2"
}
if [ "$1" = find-fault ]; then pack layer program; pack small helper; else pack small program; : > "$work/helper"; fi
sed -e "/^@PROGRAM@\$/{r $work/program" -e 'd}' -e "/^@HELPER@\$/{r $work/helper" -e 'd}' "installer/$1.sh" > "$out"
chmod +x "$out"
