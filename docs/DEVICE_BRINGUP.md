# Hardware bring-up checklist (GD32 firmware)

Build: `./build.sh --arm` -> `build/td3-firmware.elf`, `.bin`, and `build/td3-firmware.syx`.

Firmware loop:
- SysTick 1 ms (RVR 167999) advances the core 168000 cycles per tick.
- Key matrix (PA6 clock, PB0..2 columns) scans continuously.
- ADC IN0..2 continuous scan + DMA ch0 circular 24-halfword ring.
- LED shift (PB14 data/PB12 clk/PB13 latch), CV TIMER1 CH0, gate PB5, accent PB3 (active low), slide PA3.
- I2C EEPROM PB10/PB11 bit-bang, USART0 MIDI OUT, USBFS DWC2-style device HAL.

On-hardware checks:
1. Flash via the loader path and confirm boot; blank EEPROM gets `0x3080 = A5 ...` defaults.
2. Scope CV at TIMER1 CH0 and gate/accent/slide pins during playback; compare against stock timing.
3. Verify TEMPO/GROUP/MODE ADC readings and debounce margins at knob extremes.
4. Verify LED word levels/scan order and key matrix row mapping on all 24 keys.
5. Verify I2C EEPROM read/write timing and write-cycle delays (24C512-style).
6. Verify USART0 MIDI OUT baud/polarity and all MIDI message types.
7. Verify USB host enumeration (EP0 descriptors, SET_ADDRESS/SET_CONFIGURATION), EP1 IN MIDI,
   EP2 OUT USB-MIDI packets; tune FIFO sizing/interrupt masks if needed.
8. Calibrate pitch CV output against the analog voice and check glide timing.
