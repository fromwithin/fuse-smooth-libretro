#!/bin/bash
# Build release cores and their download zips.
#
# usage: tools/build-core.sh [TARGET...]
#   linux           x86-64 Linux             (gcc)
#   windows         x86-64 Windows           (apt install gcc-mingw-w64-x86-64)
#   android-arm64   Android arm64-v8a        (needs android/setup.sh first)
#   android-armv7   Android armeabi-v7a      (needs android/setup.sh first)
#   qemu-arm64      Linux arm64 core and testfe, for armmatrix.sh
#   qemu-armv7      Linux armv7 core and testfe, for armmatrix.sh
#                   (both: apt install clang qemu-user libc6-dev-arm64-cross
#                    libc6-dev-armhf-cross gcc-aarch64-linux-gnu
#                    gcc-arm-linux-gnueabihf)
#   all             the four release targets (the default)
#
# Release zips go in $WORK/pkg, named with display_version from
# fuse_smooth_libretro.info: fuse-smooth-libretro-VERSION-TARGET.zip, each
# holding the core, the .info file and package/INSTALL.txt.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
export CORE=${CORE:-$(cd "$HERE/.." && pwd)}
export WORK=${WORK:-$HOME/fuse-smooth-work}
VERSION=$(sed -n 's/^display_version = "\(.*\)"/\1/p' "$CORE/fuse_smooth_libretro.info")
PKG=$WORK/pkg
targets=("$@"); [ ${#targets[@]} -eq 0 ] && targets=(all)
[ "${targets[*]}" = all ] && targets=(linux windows android-arm64 android-armv7)

package() {   # package NAME CORE-FILE
  local d=$PKG/$1
  rm -rf "$d" "$PKG/fuse-smooth-libretro-$VERSION-$1.zip"; mkdir -p "$d"
  cp "$2" "$CORE/fuse_smooth_libretro.info" "$HERE/package/INSTALL.txt" "$d/"
  (cd "$d" && zip -q -X "$PKG/fuse-smooth-libretro-$VERSION-$1.zip" *)
  echo "packaged $PKG/fuse-smooth-libretro-$VERSION-$1.zip"
}

for t in "${targets[@]}"; do
  echo "=== $t"
  case $t in
  linux)
    OBJ=$WORK/obj-linux OUT=$WORK/linux/fuse_smooth_libretro.so \
      python3 "$HERE/build.py" --link
    strip --strip-unneeded "$WORK/linux/fuse_smooth_libretro.so"
    package linux-x86_64 "$WORK/linux/fuse_smooth_libretro.so" ;;
  windows)
    CC=x86_64-w64-mingw32-gcc OBJ=$WORK/obj-win OUT=$WORK/win/fuse_smooth_libretro.dll \
      LDEXTRA="-static-libgcc" python3 "$HERE/build.py" --link
    x86_64-w64-mingw32-strip --strip-unneeded "$WORK/win/fuse_smooth_libretro.dll"
    # Only system DLLs: anything else would have to be shipped with the core
    deps=$(x86_64-w64-mingw32-objdump -p "$WORK/win/fuse_smooth_libretro.dll" |
           sed -n 's/.*DLL Name: //p' | tr '\n' ' ')
    echo "DLL imports: $deps"
    for d in $deps; do
      case ${d,,} in kernel32.dll|msvcrt.dll|user32.dll|advapi32.dll) ;;
      *) echo "unexpected DLL dependency $d" >&2; exit 1;; esac
    done
    package windows-x86_64 "$WORK/win/fuse_smooth_libretro.dll" ;;
  android-arm64|android-armv7)
    if [ $t = android-arm64 ]; then
      arch=arm64; abi=arm64-v8a; tgt="--target=aarch64-linux-android21"
    else
      arch=arm; abi=armeabi-v7a
      tgt="--target=armv7a-linux-androideabi21 -mfloat-abi=softfp -mfpu=neon -mthumb"
    fi
    [ -d "$WORK/android/kit/$arch" ] || { echo "run tools/android/setup.sh first" >&2; exit 1; }
    CC="clang $tgt --sysroot=$WORK/android/sysroot" OBJ=$WORK/obj-$t \
      EXTRA="-DANDROID -funwind-tables -fstack-protector-strong -Wno-unused-command-line-argument" \
      python3 "$HERE/build.py"
    out=$WORK/$t/fuse_smooth_libretro_android.so
    "$HERE/android/linkandroid.sh" $arch "$WORK/obj-$t" "$out"
    llvm-strip --strip-unneeded "$out"
    if readelf -d "$out" | grep -q TEXTREL; then echo "text relocations in $out" >&2; exit 1; fi
    package android-$abi "$out" ;;
  qemu-arm64|qemu-armv7)
    if [ $t = qemu-arm64 ]; then tgt=aarch64-linux-gnu; else tgt=arm-linux-gnueabihf; fi
    CC="clang --target=$tgt" OBJ=$WORK/obj-$t OUT=$WORK/$t/fuse_smooth_libretro.so \
      LDEXTRA="-fuse-ld=lld" python3 "$HERE/build.py" --link
    clang --target=$tgt -O2 -I"$CORE/src" "$HERE/testfe.c" -o "$WORK/$t/testfe" -ldl -lm
    echo "built $WORK/$t/fuse_smooth_libretro.so and $WORK/$t/testfe" ;;
  *) echo "unknown target $t" >&2; exit 1 ;;
  esac
done
