#!/usr/bin/env bash
# Builds the Blood-native libcanvas_stream for the current OS/arch into <output-dir>/<os>-<arch>/.
# Usage: native/build.sh <output-dir>
set -euo pipefail

ROOT=$(cd "$(dirname "$0")" && pwd)
OUT=${1:?usage: native/build.sh <output-dir>}
mkdir -p "$OUT"

if [ -n "${BLOOD_BIN:-}" ]; then
  BLOOD=$BLOOD_BIN
elif command -v blood >/dev/null 2>&1; then
  BLOOD=$(command -v blood)
elif [ -x "$HOME/.blood/bin/blood" ]; then
  BLOOD="$HOME/.blood/bin/blood"
else
  echo "native/build.sh: blood not found (install Blood or set BLOOD_BIN)" >&2
  exit 1
fi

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

if [ "$os" = "windows" ]; then
  LIB=canvas_stream.dll
elif [ "$os" = "macos" ]; then
  LIB=libcanvas_stream.dylib
else
  LIB=libcanvas_stream.so
fi

DEST="$OUT/$os-$arch"
mkdir -p "$DEST"
TMP="$DEST/.$LIB.tmp.$$"
trap 'rm -f "$TMP"' EXIT

cd "$ROOT"
"$BLOOD" build zencanvas.blood.native --emit cdylib --release -o "$TMP"
mv -f "$TMP" "$DEST/$LIB"
echo "Built $DEST/$LIB (Blood)"
