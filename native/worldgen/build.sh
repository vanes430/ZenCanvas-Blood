#!/usr/bin/env bash
# Builds the native worldgen kernels for the current OS/arch into <output-dir>.
# Each kernel is a separate Calx module producing its own shared library:
#   calx/noise.calx  -> <out>/<os>-<arch>/libcanvas_wg_noise.so
#
# If the Calx compiler is unavailable, a committed Calx-generated static archive under
# prebuilt/<os>-<arch>/ is linked instead, so normal CI builds need only a C compiler.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")" && pwd)
OUT=${1:?usage: native/worldgen/build.sh <output-dir>}
mkdir -p "$OUT"

uname_s=$(uname -s)
uname_m=$(uname -m)
case "$uname_s" in
  Linux)  os=linux ;;
  Darwin) os=macos ;;
  MINGW*|MSYS*|CYGWIN*) os=windows ;;
  *) echo "native/worldgen/build.sh: unsupported OS: $uname_s" >&2; exit 1 ;;
esac
case "$uname_m" in
  x86_64|amd64) arch=x64 ;;
  aarch64|arm64) arch=arm64 ;;
  *) echo "native/worldgen/build.sh: unsupported arch: $uname_m" >&2; exit 1 ;;
esac

PLATFORM="$os-$arch"
DEST="$OUT/$PLATFORM"
mkdir -p "$DEST"
WORK=$(mktemp -d "${TMPDIR:-/tmp}/canvas-wg-build.XXXXXX")
trap 'rm -rf "$WORK"' EXIT

CALX=${CALX:-$(command -v calx || true)}
if [ -n "$CALX" ] && [ -x "$CALX" ]; then
  echo "Building Calx worldgen kernels with $CALX"
  "$CALX" build --release --staticlib "$ROOT/calx/noise.calx" -o "$WORK/libwg_noise_calx"
elif [ -f "$ROOT/prebuilt/$PLATFORM/libwg_noise_calx.a" ] && [ -f "$ROOT/prebuilt/$PLATFORM/libwg_noise_calx.h" ]; then
  echo "Using prebuilt Calx worldgen kernel archive for $PLATFORM"
  cp "$ROOT/prebuilt/$PLATFORM/libwg_noise_calx.a" "$WORK/libwg_noise_calx"
  cp "$ROOT/prebuilt/$PLATFORM/libwg_noise_calx.h" "$WORK/libwg_noise_calx.h"
else
  echo "native/worldgen/build.sh: calx compiler not found and no prebuilt archive for $PLATFORM" >&2
  exit 1
fi

CC=${CC:-cc}
if [ "$os" = "windows" ]; then
  LIB=canvas_wg_noise.dll
  FLAGS=(-O3 -fPIC -shared -I"$ROOT/include" -I"$WORK")
else
  LIB=libcanvas_wg_noise.so
  FLAGS=(-O3 -fPIC -shared -Wno-attributes -I"$ROOT/include" -I"$WORK" -pthread)
  if [ "$os" = "macos" ]; then
    LIB=libcanvas_wg_noise.dylib
    FLAGS+=(-dynamiclib -install_name @rpath/libcanvas_wg_noise.dylib)
  fi
fi

TMP="$DEST/.$LIB.tmp.$$"
trap 'rm -rf "$WORK"; rm -f "$TMP"' EXIT
"$CC" "${FLAGS[@]}" \
  -o "$TMP" \
  "$ROOT/src/canvas_wg_noise.c" \
  -Wl,--whole-archive "$WORK/libwg_noise_calx" -Wl,--no-whole-archive \
  -lm -lpthread -ldl
mv -f "$TMP" "$DEST/$LIB"
echo "Built $DEST/$LIB"
