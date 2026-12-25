#!/bin/sh
# td3-base build script.
#   build.sh --host    build host-native parity tests (default)
#   (--arm and --web targets arrive with the device HAL / web platform slice)
set -eu
ROOT="$(cd "$(dirname "$0")" && pwd)"
CC="${CC:-cc}"
CFLAGS="${CFLAGS:--std=c11 -O2 -Wall -Wextra -ffp-contract=off}"
mkdir -p "$ROOT/build"

case "${1:---host}" in
  --host|"")
    $CC $CFLAGS -I"$ROOT/base/include" -I"$ROOT/tests" \
      "$ROOT/base/app/knobs.c" "$ROOT/base/app/pitch.c" "$ROOT/base/app/td3.c" "$ROOT/base/app/usb.c" "$ROOT/base/app/boot.c" \
      "$ROOT/tests/sha256.c" "$ROOT/tests/panel_pitch.c" \
      -o "$ROOT/build/panel_pitch"
    $CC $CFLAGS -I"$ROOT/base/include" -I"$ROOT/tests" \
      "$ROOT/base/app/knobs.c" "$ROOT/base/app/pitch.c" "$ROOT/base/app/td3.c" "$ROOT/base/app/usb.c" "$ROOT/base/app/boot.c" \
      "$ROOT/tests/sha256.c" "$ROOT/tests/play_pattern.c" \
      -o "$ROOT/build/play_pattern"
    $CC $CFLAGS -I"$ROOT/base/include" -I"$ROOT/tests" \
      "$ROOT/base/app/knobs.c" "$ROOT/base/app/pitch.c" "$ROOT/base/app/td3.c" "$ROOT/base/app/usb.c" "$ROOT/base/app/boot.c" \
      "$ROOT/tests/sha256.c" "$ROOT/tests/play_long.c" \
      -o "$ROOT/build/play_long"
    $CC $CFLAGS -I"$ROOT/base/include" -I"$ROOT/tests" \
      "$ROOT/base/app/knobs.c" "$ROOT/base/app/pitch.c" "$ROOT/base/app/td3.c" "$ROOT/base/app/usb.c" "$ROOT/base/app/boot.c" \
      "$ROOT/tests/sha256.c" "$ROOT/tests/edit_run.c" \
      -o "$ROOT/build/edit_run"
    $CC $CFLAGS -I"$ROOT/base/include" -I"$ROOT/tests" \
      "$ROOT/base/app/boot.c" "$ROOT/tests/boot_init.c" \
      -o "$ROOT/build/boot_init"
    echo "built $ROOT/build/panel_pitch $ROOT/build/play_pattern $ROOT/build/play_long $ROOT/build/edit_run $ROOT/build/boot_init"
    ;;
  *)
    echo "usage: build.sh [--host]" >&2
    exit 1
    ;;
esac
