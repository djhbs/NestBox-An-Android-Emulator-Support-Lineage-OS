#!/bin/bash
# Builds Wayondroid's vine_kumquat (host GPU server) with NestBox's
# connection-teardown resource reclamation and stages it as
# app/src/main/jniLibs/arm64-v8a/libvine_kumquat.so, overriding the prebuilt
# extracted by scripts/fetch_engines.py.
#
# Fix: upstream kumquat frees a resource only when the guest sends
# CTX_DETACH_RESOURCE. A guest process killed with SIGKILL never sends it, so its
# color buffers / blob dmabufs / gfxstream context leak in the host forever.
# vine_lmkd kills guest apps continuously, so the leak ends in vkAllocateMemory
# failure -> "Failed to create ColorBuffer" -> GFXSTREAM_FATAL -> the whole VM
# dies with SIGABRT after a while ("GPU SERVER error").
#
# The follow-up AHB fix releases the references returned by gfxstream for guest
# Vulkan memory blobs while preserving the ColorBuffer-owned references.
#
# Usage: scripts/build_vine_kumquat.sh <rutabaga-checkout> <ndk-dir> <gfxstream-lib-dir>
#   rutabaga: https://github.com/magma-gpu/rutabaga_gfx at 2f0c6a5 (deps.list pin)
#   gfxstream-lib-dir: directory holding libgfxstream_backend.so to link against
#                      (take it from the engine archive; the ABI must match)
set -euo pipefail

RUTABAGA="$1"
NDK="$2"
GFXSTREAM="$3"
HERE="$(cd "$(dirname "$0")" && pwd)"
JNI="$HERE/../app/src/main/jniLibs/arm64-v8a"

BIN="$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin"
[ -d "$BIN" ] || BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"

WORK="$HERE/../build/vine_kumquat-src"
PIN=2f0c6a55fd36e61b22a1b3679f69d4273c056602
mkdir -p "$(dirname "$WORK")"
if [ ! -e "$WORK/.git" ]; then
  git -C "$RUTABAGA" worktree add --detach "$WORK" "$PIN"
else
  git -C "$WORK" checkout --detach --force "$PIN"
  git -C "$WORK" clean -fdx
fi

# Wayondroid's own patches first (order matters: 07 depends on 01-06), then ours.
for patch in "$RUTABAGA"/../rutabaga-patches/rutabaga_gfx/*.patch; do
  git -C "$WORK" apply "$patch"
done
git -C "$WORK" apply "$HERE/gpu/reclaim-on-disconnect.patch"
git -C "$WORK" apply "$HERE/gpu/wayondroid-kumquat-main.patch"
git -C "$WORK" apply "$HERE/gpu/release-exported-ahb.patch"

# Upstream builds kumquat as a workspace binary; the shipped engine is a PIE
# executable named libvine_kumquat.so. Build it through a standalone crate that
# depends on the patched server library (patch 03 exposes it as a lib).
CRATE="$HERE/../build/vine_kumquat-crate"
mkdir -p "$CRATE/src"
cp -f "$WORK/kumquat/server/src/main.rs" "$CRATE/src/main.rs"
cat > "$CRATE/Cargo.toml" <<EOF
[package]
name = "vine_kumquat"
version = "0.1.0"
edition = "2021"

[[bin]]
name = "vine_kumquat"
path = "src/main.rs"

[dependencies]
kumquat_virtio = { path = "$WORK/kumquat/server", features = ["gfxstream"] }
libc = "0.2"
log = "0.4"

[profile.release]
panic = "abort"
lto = true
EOF

rustup target add aarch64-linux-android
export GFXSTREAM_PATH="$GFXSTREAM"
export CARGO_TARGET_DIR="$HERE/../build/vine_kumquat-target"
export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$BIN/aarch64-linux-android28-clang"
export CC_aarch64_linux_android="$BIN/aarch64-linux-android28-clang"
export CXX_aarch64_linux_android="$BIN/aarch64-linux-android28-clang++"
export AR_aarch64_linux_android="$BIN/llvm-ar"
export RUSTFLAGS='-C link-arg=-Wl,-rpath,$ORIGIN -C link-arg=-Wl,-z,max-page-size=16384 --cfg gfxstream_unstable'

(cd "$CRATE" && cargo build --release --target aarch64-linux-android)

mkdir -p "$JNI"
"$BIN/llvm-strip" --strip-all \
  -o "$JNI/libvine_kumquat.so" \
  "$CARGO_TARGET_DIR/aarch64-linux-android/release/vine_kumquat"
echo "staged $(stat -c %s "$JNI/libvine_kumquat.so") bytes at jniLibs/arm64-v8a/libvine_kumquat.so"
