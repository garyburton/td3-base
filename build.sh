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
  --web)
    EMCC="${EMCC:-}"
    if [ -z "$EMCC" ]; then
      if command -v emcc >/dev/null 2>&1; then EMCC=emcc
      elif [ -x /opt/data/emsdk/upstream/emscripten/emcc ]; then EMCC=/opt/data/emsdk/upstream/emscripten/emcc
      elif [ -x /workspace/opt/data/emsdk/upstream/emscripten/emcc ]; then EMCC=/workspace/opt/data/emsdk/upstream/emscripten/emcc
      else echo "emcc not found (set EMCC or source emsdk_env.sh)" >&2; exit 1; fi
    fi
    "$EMCC" -std=c11 -O2 -I"$ROOT/base/include" \
      "$ROOT/base/app/knobs.c" "$ROOT/base/app/pitch.c" "$ROOT/base/app/td3.c" \
      "$ROOT/base/app/usb.c" "$ROOT/base/app/boot.c" "$ROOT/web/td3_web.c" \
      -o "$ROOT/build/td3-web.mjs" \
      -sMODULARIZE=1 -sEXPORT_ES6=1 -sENVIRONMENT=node,web -sALLOW_MEMORY_GROWTH=1 \
      -sEXPORTED_FUNCTIONS='["_td3_web_init","_td3_web_set_adc","_td3_web_key","_td3_web_run_units","_td3_web_run_cycles","_td3_web_midi_rx_byte","_td3_web_usb_attach","_td3_web_usb_rx_packet","_td3_web_service_start","_td3_web_trig_input","_td3_web_trig_clock","_td3_web_led","_td3_web_cv","_td3_web_gate","_td3_web_accent","_td3_web_slide","_td3_web_now_units","_td3_web_midi_len","_td3_web_midi_at","_td3_web_midi_clear","_td3_web_usb_len","_td3_web_usb_at","_td3_web_usb_clear","_td3_web_eeprom_at","_td3_web_eeprom_set"]'
    echo "built $ROOT/build/td3-web.mjs"
    ;;
  --arm)
    GCC="${ARM_GCC:-}"
    if [ -z "$GCC" ]; then
      if command -v arm-none-eabi-gcc >/dev/null 2>&1; then GCC=arm-none-eabi-gcc
      else
        for d in /opt/data/tools/xpack-arm-none-eabi-gcc-*/bin; do
          [ -x "$d/arm-none-eabi-gcc" ] && { GCC="$d/arm-none-eabi-gcc"; break; }
        done
      fi
    fi
    [ -n "$GCC" ] || { echo "arm-none-eabi-gcc not found" >&2; exit 1; }
    BIN="$(dirname "$GCC")"
    "$GCC" -mcpu=cortex-m4 -mthumb -Os -ffreestanding -fno-builtin -nostdlib \
      -I"$ROOT/base/include" -I"$ROOT/base/device" \
      -T "$ROOT/firmware/linker.ld" "$ROOT/firmware/startup.S" \
      "$ROOT/firmware/main.c" "$ROOT/base/device/gd32.c" "$ROOT/base/device/gd32_usb.c" \
      "$ROOT/base/app/knobs.c" "$ROOT/base/app/pitch.c" "$ROOT/base/app/boot.c" \
      "$ROOT/base/app/usb.c" "$ROOT/base/app/td3.c" \
      -lgcc -o "$ROOT/build/td3-firmware.elf"
    "$BIN/arm-none-eabi-objcopy" -O binary "$ROOT/build/td3-firmware.elf" "$ROOT/build/td3-firmware.bin"
    TPL="${SYX_TEMPLATE:-/workspace/td3-re/fw/td3_1.3.7_official.syx}"
    if [ -f "$TPL" ]; then
      python3 "$ROOT/tools/td3fw.py" encode "$TPL" "$ROOT/build/td3-firmware.bin" "$ROOT/build/td3-firmware.syx" >/dev/null
    fi
    echo "built $ROOT/build/td3-firmware.elf ($(wc -c < "$ROOT/build/td3-firmware.bin") bytes)"
    ;;
  *)
    echo "usage: build.sh [--host|--web|--arm]" >&2
    exit 1
    ;;
esac
