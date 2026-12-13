#!/bin/bash
# Run the test cases on two x86-64 Linux cores and compare their output, to
# check that a change hasn't altered behaviour (game speed timing, sound
# amounts, video hashes, savestates).
#
# usage: tools/regress.sh OLD.so NEW.so [extra testfe options for every case]
# e.g.   tools/regress.sh release.so ~/fuse-smooth-work/linux/fuse_smooth_libretro.so
#
# Cases that are meant to change will show DIFF; look at those by hand.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${WORK:-$HOME/fuse-smooth-work}
DATA=$HERE/testdata; RUN=$WORK/run; mkdir -p "$RUN"
OLD=$(realpath "$1"); NEW=$(realpath "$2"); shift 2
TESTFE=$WORK/testfe
[ -x "$TESTFE" ] && [ "$TESTFE" -nt "$HERE/testfe.c" ] ||
  gcc -O2 -I"$HERE/../src" "$HERE/testfe.c" -o "$TESTFE" -ldl -lm
. "$HERE/cases.sh"
set +e
p=0; f=0
for c in "${cases[@]}"; do
  case_args "$c"
  a=$(run_testfe "$TESTFE" "$OLD" "${args[@]}" "$@")
  b=$(run_testfe "$TESTFE" "$NEW" "${args[@]}" "$@")
  if [ "$a" == "$b" ] && [ -n "$a" ]; then p=$((p+1)); r=same; else f=$((f+1)); r=DIFF; fi
  echo "[$r] $c $*"
  echo "       $(echo "$b" | tail -1 | cut -c1-150)"
  [ $r = DIFF ] && diff <(echo "$a") <(echo "$b") | head -6
done
echo "PASS $p FAIL $f"
