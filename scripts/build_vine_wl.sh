#!/bin/bash
# Builds Wayondroid's vine_wl (rootless guest display compositor) with NestBox's
# touch-timestamp fix and stages it as app/src/main/jniLibs/arm64-v8a/libvine_wl.so,
# overriding the prebuilt extracted by scripts/fetch_engines.py.
#
# Fix: the host forwards touches without timestamps; stamping socket-arrival time
# lets batching compress a gesture so the guest's fling velocity reads light
# swipes as fast flings ("one light swipe flies the whole page"). vine_wl now
# rebuilds a steady touch-sample cadence (down=0, +one refresh period per motion
# batch, up at last motion time), or uses host timestamps when present.
#
# Usage: scripts/build_vine_wl.sh <wayondroid-source-dir> <ndk-dir>
#   source: https://codeload.github.com/yoro1836/wayondroid/tar.gz/a45f80b
set -euo pipefail

SRC="$1/app/src/main/cpp"
NDK="$2"
HERE="$(cd "$(dirname "$0")" && pwd)"
JNI="$HERE/../app/src/main/jniLibs/arm64-v8a"

BIN="$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin"
[ -d "$BIN" ] || BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
CXX="$BIN/clang++"

WORK="$HERE/../build/vine_wl-src"
mkdir -p "$WORK/hwc"
cp -f "$SRC/display/wayland/"*.cpp "$SRC/display/wayland/"*.h "$WORK/"
cp -f "$SRC/display/vinefb.h" "$WORK/"
cp -f "$1/rom/hwc/vinefb_writer.h" "$WORK/hwc/"
# Overlay NestBox's patched wayland sources (scripts/wayland/).
cp -f "$HERE/wayland/input_lines.h" "$HERE/wayland/input_lines.cpp" \
      "$HERE/wayland/wl_server.h" "$HERE/wayland/wl_server.cpp" "$WORK/"

"$CXX" --target=aarch64-linux-android28 -std=c++17 -O2 -I"$WORK" -I"$WORK/hwc" \
  "$WORK/vine_wl_main.cpp" "$WORK/wl_server.cpp" "$WORK/vinefb_sink.cpp" "$WORK/input_lines.cpp" \
  -o "$WORK/libvine_wl.so" -llog -pie -static-libstdc++ -Wl,-z,max-page-size=16384

mkdir -p "$JNI"
cp -f "$WORK/libvine_wl.so" "$JNI/libvine_wl.so"
echo "staged $(stat -c %s "$JNI/libvine_wl.so") bytes at jniLibs/arm64-v8a/libvine_wl.so"
