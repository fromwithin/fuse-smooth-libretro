#!/bin/bash
# Build Android link-time files (stub libs, crt objects, compiler-rt
# builtins) for one ABI from bionic + compiler-rt sources.
# Usage: mklinkkit.sh arm64|arm API   (run by setup.sh)
set -e
ARCH=$1
API=$2
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${WORK:-$HOME/fuse-smooth-work}
A=$WORK/android
BIONIC=$A/bionic
CRT=$A/llvm/compiler-rt/lib/builtins
case $ARCH in
  arm64) TRIPLE=aarch64-linux-android$API; FLAGS="" ; CRTARCH=aarch64 ;;
  arm)   TRIPLE=armv7a-linux-androideabi$API; FLAGS="-mfloat-abi=softfp -mfpu=neon -mthumb"; CRTARCH=arm ;;
esac
OUT=$A/kit/$ARCH
rm -rf $OUT; mkdir -p $OUT/stubsrc $OUT/rt
CC="clang --target=$TRIPLE $FLAGS --sysroot=$A/sysroot"

# 1. stub shared libraries
for lib in libc libm libdl; do
  dir=libc; [ $lib = libm ] && dir=libm; [ $lib = libdl ] && dir=libdl
  python3 -I "$HERE/mkstubs.py" $BIONIC/$dir/$lib.map.txt $ARCH $API $OUT/stubsrc/$lib.c
  $CC -fno-builtin -w -fPIC -O0 -nostdlib -shared -fuse-ld=lld \
      -Wl,-soname,$lib.so -o $OUT/$lib.so $OUT/stubsrc/$lib.c
done

# 2. crt objects
INC="-I$BIONIC/libc -I$BIONIC/libc/arch-common/bionic"
$CC -O2 -fPIC $INC -c $BIONIC/libc/arch-common/bionic/crtbegin_so.c -o $OUT/crtbegin_so_c.o
$CC -fPIC $INC -DPLATFORM_SDK_VERSION=$API -c $BIONIC/libc/arch-common/bionic/crtbrand.S -I$A/asmshim -o $OUT/crtbrand.o
ld.lld -r -o $OUT/crtbegin_so.o $OUT/crtbegin_so_c.o $OUT/crtbrand.o
$CC -fPIC $INC -c $BIONIC/libc/arch-common/bionic/crtend_so.S -I$A/asmshim -o $OUT/crtend_so.o

# 3. compiler-rt builtins (generic C, replaced by arch-specific asm where present)
srcs=""
for s in $CRT/$CRTARCH/*.S $CRT/$CRTARCH/*.c; do [ -e "$s" ] && srcs="$srcs $s"; done
for c in $CRT/*.c; do
  b=$(basename $c .c)
  [ -e $CRT/$CRTARCH/$b.S ] || [ -e $CRT/$CRTARCH/$b.c ] || srcs="$srcs $c"
done
ok=0; bad=0
for s in $srcs; do
  b=$(basename $s); b=${b%.*}
  d=$(basename $(dirname $s))
  o=$OUT/rt/${d}_$b.o
  if $CC -O2 -fPIC -fvisibility=hidden -DVISIBILITY_HIDDEN -fno-builtin -w \
        -I$CRT -c $s -o $o 2>/dev/null; then ok=$((ok+1)); else bad=$((bad+1)); rm -f $o; fi
done
llvm-ar rcs $OUT/libclang_rt.builtins.a $OUT/rt/*.o
echo "$ARCH: builtins $ok compiled, $bad skipped (not applicable to target)"
