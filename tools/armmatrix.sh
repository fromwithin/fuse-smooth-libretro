#!/bin/bash
# Run the test cases on x86-64 (reference), arm64 and armv7 (under QEMU) and
# compare the output, to check that the core behaves identically on ARM.
# The ARM cores are Linux builds of the same code, which share the Android
# cores' compiler and code generation.
#
# usage: tools/armmatrix.sh [X86-CORE.so]
#   Needs tools/build-core.sh linux qemu-arm64 qemu-armv7 first.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${WORK:-$HOME/fuse-smooth-work}
DATA=$HERE/testdata; RUN=$WORK/run; mkdir -p "$RUN"
REF=$(realpath "${1:-$WORK/linux/fuse_smooth_libretro.so}")
TESTFE=$WORK/testfe
[ -x "$TESTFE" ] && [ "$TESTFE" -nt "$HERE/testfe.c" ] ||
  gcc -O2 -I"$HERE/../src" "$HERE/testfe.c" -o "$TESTFE" -ldl -lm
. "$HERE/cases.sh"
set +e
pass=0; fail=0
for c in "${cases[@]}"; do
  case_args "$c"
  ref=$(run_testfe "$TESTFE" "$REF" "${args[@]}")
  a64=$(run_testfe qemu-aarch64 -L /usr/aarch64-linux-gnu "$WORK/qemu-arm64/testfe" \
        "$WORK/qemu-arm64/fuse_smooth_libretro.so" "${args[@]}")
  a32=$(run_testfe qemu-arm -L /usr/arm-linux-gnueabihf "$WORK/qemu-armv7/testfe" \
        "$WORK/qemu-armv7/fuse_smooth_libretro.so" "${args[@]}")
  r64=same; [ "$ref" == "$a64" ] || r64=DIFF
  r32=same; [ "$ref" == "$a32" ] || r32=DIFF
  if [ $r64 = same ] && [ $r32 = same ] && [ -n "$ref" ]; then pass=$((pass+1)); else fail=$((fail+1)); fi
  echo "[arm64 $r64] [armv7 $r32] $c"
  [ $r64 = DIFF ] && diff <(echo "$ref") <(echo "$a64") | head -6
  [ $r32 = DIFF ] && diff <(echo "$ref") <(echo "$a32") | head -6
done
echo "PASS $pass FAIL $fail"
