#!/bin/bash
# Builds Wayondroid's vine_pulse audio bridge with NestBox's patch and stages it as
# app/src/main/jniLibs/arm64-v8a/libvine_pulse.so, overriding the prebuilt that
# scripts/fetch_engines.py extracts from the wayondroid APK.
#
# The patch (scripts/pulse/aaudio_backend.patch) adds:
#   * playback-path WAV recording (system audio only, never the microphone)
#   * host-mic capture as S16 + conversion to the guest's requested format (fixes
#     silent uplink when the guest asks for S32LE)
#
# Usage: scripts/build_vine_pulse.sh <wayondroid-source-dir> <ndk-dir>
#   source: https://codeload.github.com/yoro1836/wayondroid/tar.gz/a45f80b
#   Run scripts/fetch_engines.py first so the other engine libs are present.
set -euo pipefail

SRC="$1/app/src/main/cpp/audio/pulse"
NDK="$2"
HERE="$(cd "$(dirname "$0")" && pwd)"
JNI="$HERE/../app/src/main/jniLibs/arm64-v8a"

BIN="$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin"
[ -d "$BIN" ] || BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
CXX="$BIN/clang++"

# Copy the engine audio sources to a scratch dir, then overlay NestBox's patched
# aaudio_backend.cpp (scripts/pulse/). The .patch next to it documents the delta
# against wayondroid a45f80b for review.
WORK="$HERE/../build/vine_pulse-src"
mkdir -p "$WORK"
cp -f "$SRC/aaudio_backend.cpp" "$SRC/aaudio_backend.h" "$SRC/pa_server.cpp" \
      "$SRC/pa_server.h" "$SRC/pa_wire.cpp" "$SRC/pa_wire.h" "$SRC/vine_pulse_main.cpp" "$WORK/"
cp -f "$HERE/pulse/aaudio_backend.cpp" "$WORK/aaudio_backend.cpp"

"$CXX" --target=aarch64-linux-android28 -std=c++17 -O2 -fstack-protector-strong \
  -D_FILE_OFFSET_BITS=64 -I"$WORK" \
  "$WORK/vine_pulse_main.cpp" "$WORK/pa_server.cpp" "$WORK/pa_wire.cpp" "$WORK/aaudio_backend.cpp" \
  -o "$WORK/libvine_pulse.so" -laaudio -llog -pie -static-libstdc++ \
  -Wl,-z,max-page-size=16384

mkdir -p "$JNI"
cp -f "$WORK/libvine_pulse.so" "$JNI/libvine_pulse.so"
echo "staged $(stat -c %s "$JNI/libvine_pulse.so") bytes at jniLibs/arm64-v8a/libvine_pulse.so"
