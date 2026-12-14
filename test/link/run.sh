#!/bin/sh
# Runs the link proofs in this folder on RetroArch's link harness:
#   test/link/run.sh <RetroArch checkout> <core .so> [make arguments...]
# e.g. SANITIZER=address,undefined BUILD_DIR=build-san as make arguments.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
ra=$(cd "$1" && pwd)
core=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
shift 2
roms=$(mktemp -d)
trap 'rm -rf "$roms"' EXIT
python3 "$here/mkrom.py" "$roms/link.gb"
python3 "$here/mkrom.py" "$roms/tight.gb" --delay 1
python3 "$here/mkrom.py" "$roms/tight_fast.gb" --fast --delay 1
for scn in "$here"/*.scn; do
   make -C "$ra/samples/link/harness" --no-print-directory proof PROOF="$scn" \
      BIND="gambatte=$core link=$roms/link.gb tight=$roms/tight.gb tight_fast=$roms/tight_fast.gb" "$@"
done
