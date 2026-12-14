#!/bin/bash
# Build and run the joystick detector's tests: made-up port reads replayed
# through fuse/input_detect.c (see the top of fuse/unittests/inputdetecttest.c
# for the trace format).
#
# usage: tools/inputdetect.sh [-v] [TRACE-FILE...]
#   with no files, runs the traces built into the test; -v shows each
#   window's result
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
CORE=$(cd "$HERE/.." && pwd)
WORK=${WORK:-$HOME/fuse-smooth-work}
mkdir -p "$WORK"
cp "$CORE/src/config_fuse.h" "$CORE/fuse/config.h"
gcc -O2 -Wall -I"$CORE/src" -I"$CORE/fuse" -I"$CORE/libspectrum" \
  "$CORE/fuse/unittests/inputdetecttest.c" "$CORE/fuse/input_detect.c" \
  -o "$WORK/inputdetecttest"
exec "$WORK/inputdetecttest" "$@"
