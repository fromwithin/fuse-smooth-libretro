#!/bin/bash
# Build and run the loop detector's tests: made-up CPU traces replayed
# through fuse/loop_detect.c (see the top of fuse/unittests/loopdetecttest.c
# for the trace format).
#
# usage: tools/loopdetect.sh [-v] [TRACE-FILE...]
#   with no files, runs the traces built into the test; -v shows each
#   window's result
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
CORE=$(cd "$HERE/.." && pwd)
WORK=${WORK:-$HOME/fuse-smooth-work}
mkdir -p "$WORK"
cp "$CORE/src/config_fuse.h" "$CORE/fuse/config.h"
gcc -O2 -Wall -I"$CORE/src" -I"$CORE/fuse" -I"$CORE/libspectrum" \
  "$CORE/fuse/unittests/loopdetecttest.c" "$CORE/fuse/loop_detect.c" \
  -o "$WORK/loopdetecttest"
exec "$WORK/loopdetecttest" "$@"
