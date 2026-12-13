#!/bin/bash
# Link compiled core objects into an Android core with the kit from setup.sh.
# usage: linkandroid.sh arm64|arm OBJDIR OUT.so
set -e
ARCH=$1; OBJS=$2; OUTSO=$3
HERE=$(cd "$(dirname "$0")" && pwd)
CORE=${CORE:-$(cd "$HERE/../.." && pwd)}
WORK=${WORK:-$HOME/fuse-smooth-work}
K=$WORK/android/kit/$ARCH
case $ARCH in
  arm64) T=aarch64-linux-android21; F="";;
  arm)   T=armv7a-linux-androideabi21; F="-mthumb";;
  *) echo "usage: $0 arm64|arm OBJDIR OUT.so" >&2; exit 1;;
esac
mkdir -p "$(dirname "$OUTSO")"
# 16 KB pages for Android 15+ devices, both hash styles for old and new
# loaders, BIND_NOW and no text relocations (both required since Android 6)
clang --target=$T $F -nostdlib -shared -fuse-ld=lld \
  -Wl,-soname,$(basename "$OUTSO") \
  $K/crtbegin_so.o $(find "$OBJS" -name '*.o' | sort) \
  $K/libclang_rt.builtins.a -L$K -lm -lc -ldl $K/crtend_so.o \
  -Wl,--version-script="$CORE/build/link.T" \
  -Wl,--no-undefined -Wl,--exclude-libs,ALL \
  -Wl,-z,max-page-size=16384 -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack \
  -Wl,--hash-style=both -Wl,--build-id=sha1 -Wl,--gc-sections \
  -o "$OUTSO"
