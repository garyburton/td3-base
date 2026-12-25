# td3-base — current status

Clean-room C port of the Behringer TD-3 1.3.7 firmware, plus a browser build and a GD32 custom-firmware target.

## Ready now

- **`td3-base` core + tests** — full host parity with stock firmware: `tools/parity.sh` → **45/45 MATCH** (40 golden traces, boot EEPROM init, web smoke, engine smoke, ARM smoke, SysEx round-trip).
- **Browser emulator** — live at <https://garyburton.github.io/td3-re/emu/>; default page runs the `td3-base` C port compiled to WASM with the front panel + AudioWorklet voice. Stock Unicorn fallback: `/emu/?stock=1`.
- **Custom firmware target** — `./build.sh --arm` produces `build/td3-firmware.elf`, `.bin` and loader-ready `.syx`. Includes GD32 HAL (EEPROM, keys, LED, ADC/DMA, SysTick, CV/gate/accent/slide, MIDI, USB) and a minimal firmware loop; verified in the Unicorn board model.
- **Docs** — `README.md`, `docs/MAP.md` (RE map), `traces/README.md`, `docs/DEVICE_BRINGUP.md`.

## Parked for real hardware

Physical-board validation/calibration and real USB host enumeration — see `docs/DEVICE_BRINGUP.md`. TD-3-MO descriptor selection is also deferred.

## Quick commands

```sh
./build.sh --host && sh tools/parity.sh
./build.sh --web
./build.sh --arm
```
