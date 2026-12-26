#!/usr/bin/env bash
# Builds libcanvas_stream for the current OS/arch into the given output directory.
# Usage: native/build.sh <output-dir>
set -euo pipefail

ROOT=$(cd "$(dirname "$0")" && pwd)
OUT=${1:?usage: native/build.sh <output-dir>}
mkdir -p "$OUT"

uname_s=$(uname -s)
uname_m=$(uname -m)
case "$uname_s" in
  Linux)  os=linux ;;
  Darwin) os=macos ;;
  MINGW*|MSYS*|CYGWIN*) os=windows ;;
  *) echo "native/build.sh: unsupported OS: $uname_s" >&2; exit 1 ;;
esac
case "$uname_m" in
  x86_64|amd64) arch=x64 ;;
  aarch64|arm64) arch=arm64 ;;
  *) echo "native/build.sh: unsupported arch: $uname_m" >&2; exit 1 ;;
esac

CC=${CC:-cc}
if [ "$os" = "windows" ]; then
  LIB=canvas_stream.dll
  FLAGS=(-O3 -fPIC -shared -I"$ROOT/include" -I"$ROOT/vendor")
else
  FLAGS=(-O3 -fPIC -shared -Wno-attributes -I"$ROOT/include" -I"$ROOT/vendor" -pthread)
  if [ "$os" = "macos" ]; then
    LIB=libcanvas_stream.dylib
    FLAGS+=(-dynamiclib -install_name @rpath/libcanvas_stream.dylib)
  else
    LIB=libcanvas_stream.so
    FLAGS+=(-Wl,-z,defs)
  fi
fi

DEST="$OUT/$os-$arch"
mkdir -p "$DEST"
TMP="$DEST/.$LIB.tmp.$$"
trap 'rm -f "$TMP"' EXIT

REGION_SRC=()
if [ "$os" != "windows" ]; then
  REGION_SRC=("$ROOT/src/canvas_stream_region.c")
fi
"$CC" "${FLAGS[@]}" \
  -o "$TMP" \
  "$ROOT/vendor/calx_zlib.c" \
  "$ROOT/src/canvas_stream_zlib.c" \
  "${REGION_SRC[@]}"
mv -f "$TMP" "$DEST/$LIB"
echo "Built $DEST/$LIB"
