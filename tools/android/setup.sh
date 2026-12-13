#!/bin/bash
# Build an Android "link kit" for the core without the Android NDK: C headers
# and stub libraries from bionic (Android's C library), crt objects, and the
# compiler-rt builtins, for API level 21 (Android 5.0), arm64 and armv7.
# Only clang, lld and llvm-ar are needed (apt install clang lld llvm).
#
# usage: android/setup.sh      (puts everything in $WORK/android)
#
# The sources are only compiled, never run.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${WORK:-$HOME/fuse-smooth-work}
A=$WORK/android
API=21
BIONIC_COMMIT=731631f300090436d7f5df80d50b6275c8c60a93   # aosp-mirror main, 2025-03-26
LLVM_TAG=llvmorg-18.1.8
mkdir -p "$A"

# 1. Sources
if [ ! -d "$A/bionic" ]; then
  git init -q "$A/bionic"
  git -C "$A/bionic" remote add origin https://github.com/aosp-mirror/platform_bionic
  git -C "$A/bionic" fetch -q --depth 1 --filter=blob:none origin $BIONIC_COMMIT
  git -C "$A/bionic" checkout -q FETCH_HEAD
fi
if [ ! -d "$A/llvm" ]; then
  git clone -q --depth 1 --branch $LLVM_TAG --filter=blob:none --sparse \
      https://github.com/llvm/llvm-project "$A/llvm"
  git -C "$A/llvm" sparse-checkout set compiler-rt/lib/builtins
fi

# 2. Sysroot headers: bionic's C headers plus the kernel's user-space headers,
#    with each architecture's asm/ headers under its target triple
S=$A/sysroot/usr/include
B=$A/bionic/libc
rm -rf "$A/sysroot"
mkdir -p "$S/aarch64-linux-android/asm" "$S/arm-linux-androideabi/asm"
cp -r "$B/include/." "$S/"
cp -r "$B/kernel/uapi/." "$S/"
cp -r "$B/kernel/android/uapi/." "$S/"
rm -rf "$S"/asm-arm "$S"/asm-arm64 "$S"/asm-riscv "$S"/asm-x86
cp -r "$B/kernel/uapi/asm-arm64/asm/." "$S/aarch64-linux-android/asm/"
cp -r "$B/kernel/uapi/asm-arm/asm/." "$S/arm-linux-androideabi/asm/"

# 3. bionic's crt .S files include <features.h> via its C headers, which
#    don't assemble; an empty one in front of them is enough
mkdir -p "$A/asmshim"
: > "$A/asmshim/features.h"

# 4. Stub libraries, crt objects and builtins for each ABI
"$HERE/mklinkkit.sh" arm64 $API
"$HERE/mklinkkit.sh" arm $API
echo "Android link kit ready in $A/kit"
