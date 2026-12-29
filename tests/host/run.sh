#!/usr/bin/env bash
# Builds and runs the host tests (needs g++ and git). DigitalDoorKey headers are fetched at the
# commit components/homekit/__init__.py uses, or taken from DDK_DIR if set.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
ddk_ref=$(grep -A3 'name="DigitalDoorKey"' "$repo/components/homekit/__init__.py" | sed -n 's/.*ref="\([0-9a-f]*\)".*/\1/p')
out="${TMPDIR:-/tmp}/hap-esphome-host-tests"
mkdir -p "$out"
if [[ -z "${DDK_DIR:-}" ]]; then
  DDK_DIR="$out/DigitalDoorKey-$ddk_ref"
  if [[ ! -d "$DDK_DIR" ]]; then
    git init -q "$DDK_DIR"
    git -C "$DDK_DIR" fetch -q --depth 1 https://github.com/rednblkx/DigitalDoorKey.git "$ddk_ref"
    git -C "$DDK_DIR" checkout -q FETCH_HEAD
  fi
fi
g++ -std=c++20 -Wall -Wextra -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
  -I "$here/stubs" -I "$repo/components/homekit" -I "$DDK_DIR/include" \
  "$here/test_hk_store.cpp" "$repo/components/homekit/hk_store.cpp" -o "$out/test_hk_store"
"$out/test_hk_store"
