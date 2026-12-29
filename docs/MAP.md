# td3-base — map from firmware 1.3.7 to the clean-room port

Every item gets a base module + function name and a parity scenario before it is considered done.
Addresses are from the official 1.3.7 application image at `0x08002800` (see `td3-re/ghidra_out/`).

**Progress:** complete on host + web + ARM build; `tools/parity.sh` is 48/48 MATCH. The
clean-room port consolidates the UI/sequencer/storage/track/LED state machine in `base/app/td3.c`
(with `knobs.c`, `pitch.c`, `usb.c`, `boot.c`); device HAL is `base/device/gd32*.c`; the status
column below is the original slice-plan mapping and all rows are implemented (`done`).
- slice 1 (panel): knobs, pitch/CV, PITCH/TIME/FUNCTION, octave modifiers, section A/B, LED
  compose, 75 ms command timer — `traces/panel_pitch.json`.
- slice 2 (sequencer/MIDI out): TIMER13 24 ppqn tick wheel (CAR=(6000000/BPM+12)/24, PSC=0x68f),
  start/stop, step player, half-step gate/MIDI note-off, legato/slide path, rests/ties, MIDI
  FA/F8/note on/off, START LED — `traces/play_pattern.json`.
- slice 3 (extended playback): 5 ms scan-tick key state machine (press tick → state 2, next tick
  → state 4, delayed commands arm countdown 14 which decrements to 0 → fire; immediate keys act
  at state 4), TIMER14 glide (PSC 0 / CAR 0x419F = 16,800 cycles), accents, ties, rests, slides,
  pattern wrap — `traces/play_long.json` (block 0, 2 bars) and `traces/play_up.json` (block 16,
  ascending glide): 530/530 and 478/478 CV samples bit-exact, all events ≤1 unit off.

Sequencer struct (stock `0x20000418`): +0x08 step, +0x0c half toggle, +0x10 active, +0x14 note
cursor, +0x18/+0x1c TIMER13 CAR/PSC, +0x20/+0x24 blink counter/limit, +0x28 slide state,
+0x2c transpose, +0x4c/+0x50 sub-tick counter/limit (2/3 straight, 3/2 triplet), +0x54 MIDI clock
pending count. Step = two sub-tick wraps (6 ticks straight, 8 triplet). `FUN_08007E04` note-on /
`FUN_08007E58` legato note-on / `FUN_08007D90` note-off (80 note 40) / `FUN_08007DD0` legato
completion on the 5 ms scan tick; `FUN_080066F8` sends FA+F8; `FUN_08006664` sends pending F8s;
ISR `FUN_08008BC0`, step `FUN_08008004`, half-step `FUN_08007CA4`, step wrap `FUN_08007CE4`,
sub-wrap `FUN_08007FE4`, sub-tick limits `FUN_08008294`. GROUP knob → EEPROM pattern block:
<0x300→48, <0x700→32, <0xb00→16, else→0 (bank of 16).

Glide (CV portamento): `FUN_0800767C` takes the new CV target. If slide_state (+0x28) is clear:
PA3 low (GPIOA BC 8), glide off, CV written immediately. If set and slide-time setting
`*0x2000056C == 0`: state block `0x20000F6C` = { +0x00 coeff a (0.99568266f = 0x3F7EE50F, written
once at boot by 0x080082C4/0x08008350), +0x04 cur float, +0x08 target float, +0x0C active,
+0x10 dir }; cur=float(current CV), target=float(target CV); equal → no glide; dir = target>cur
? 1 : 0; active=1. TIMER14 ISR `FUN_08008C2C` (100 µs, 5 ticks per 0.5 ms trace unit):
`new = a*cur + (1-a)*target` in float32; dir 0 keeps while `new > target`, dir 1 keeps while
`target > new`; otherwise snap to target and clear active; CV = trunc(new). If `*0x2000056C != 0`
(instant slide mode): PA3 high (GPIOA BOP 8) and CV jumps. PA3 is never raised by glide mode.

Pattern end `FUN_080080CC` (patched slice 3 for the default PATTERN PLAY loop): reads track byte
`*(byte*)0x20000418` (position); when NOT (mode state *0x200003D4 == 0 and *0x20000384 == 0)
transpose = *0x200003CC; advances 0x20000BE4+4 if < +0xC else `FUN_080077D0` (with default
`*0x20000BF8 == 0` resets current to start); resets step (+0x08 dword) and note cursor
(+0x14 dword), then `FUN_08003920` computes EEPROM address = (be4+4 + groupIdx*16 +
byte(be4+0x10)*8)*0x40 and reloads the 0x38-byte working buffer if changed. For PATTERN PLAY
with default settings this is a same-pattern loop with step/noteIdx reset (port implements that
reset). Track-mode chaining and pattern advance/selection in TRACK PLAY/WRITE are implemented in
slice 5 below.

- slice 4 (pattern edit/storage): 5 ms scan key state machine extended for edit modes; pattern
  select white keys C..C' = slots 0..7 (`key_to_slot`), section A/B from ACCENT/SLIDE keys,
  EEPROM block = groupBank + section*8 + slot; `FUN_08006bb4` pitch entry (first note overwrites,
  later notes insert-shift active tail using flag `0x2000036c`, clears accent/slide, cursor++,
  auditions CV+gate+MIDI 90 vel 0x50 while key held, note off on release); WRITE/NEXT is a
  delayed key (75 ms hold fires `FUN_08008f8c` preview: CV+gate of cursor note, arms `0x2000037c`;
  release clears flag, gate off, advances cursor; short tap also advances on release); ACCENT/SLIDE
  in pitch toggle accent/slide of cursor note only while `0x2000037c` armed; TIME mode keys
  DOWN=note, UP=tie (step 0 forced note), ACCENT=rest, SLIDE inert, WN advances, all exit to
  normal at pattern end; FUNCTION+black keys: G#(12)=CPY to buffer `0x20000ec2` + valid `0x20000414`,
  A#(14)=PST (paste + immediate EEPROM save), F#(10)=CH chain toggle, C#(5)/D#(7)=track DEL/INS
  (later slice); hold white key + long CLEAR selects that slot, resets buffer (flag=1, pitches
  0x18, steps 16, rest 0xffff, mask 0) and writes EEPROM immediately; dirty flag `0x20000408` set
  by edits, saved on START/STOP in PATTERN WRITE and on MODE switch WRITE→PLAY (`FUN_080039fc` /
  `FUN_08003a84` → `FUN_08003b06` → EEPROM write); other mode switches/group or slot select do not
  save; FUNCTION page LED word depends on slot/section (not fully modelled; edit traces mask all
  LED bits); display LED refresh runs on its own cadence so edit traces verify EEPROM + music/IO
  events, not LED edge timing. `traces/edit_pitch.script`, `traces/edit_ops.script` drive both
  `emu/record_edit.mjs` and `tests/edit_run.c`; `tools/trace_diff.mjs` supports generic `events[]`.

- slice 5 (track modes/chaining): TRACK WRITE (ADC 0xc00) / TRACK PLAY (ADC 0x900); track index =
  6 − GROUP band, track EEPROM at 0x1000 + index*0x100, track buffer `0x20000D8C`, entry bytes
  `(block | transpose<<4)` with length at +0xfa; PLAY chains entries at pattern end (transpose +
  section/slot sync, pattern reload on wrap), WRITE appends the selected pattern range on
  WRITE/NEXT long-hold (`FUN_08008f8c`), DEL/INS (`FUN_080034e8` / `FUN_08004bac`) shift entries
  and rewrite EEPROM in 0x40-byte chunks; FUNCTION+white selects track position, PITCH-held keys
  transpose, FUNCTION+CH toggles flag 0x200004F4; CLEAR resets track position. START in track
  modes refreshes the track byte then `FUN_08003920` loads the pattern from EEPROM (bit-banged read
  ~3.59 units) before MIDI/CV/gate emit; STOP sends 80 note-off, B0 7B 00 (All Notes Off) and FC.
  `FUN_0800767c` CV table at `0x20000C94` covers notes 0x18..0x3C with no upper clamp (keyboard
  entry clamps to 0x30). Traces: `track_write` (293/293 event values exact, max Δu 6, EEPROM exact)
  and `track_play` (642/642 event values exact, max Δu 1, EEPROM exact). Trace phases: scan 677040
  cycles, timer14 0, `f8_delay_cycles 6720` (stock main-loop MIDI clock drain latency ~0.08 unit).

- slice 6 (settings / MIDI channel): EEPROM settings block `0x3080..0x308B` (magic byte 0 =
  `A5`): `[1]` MIDI in channel 0..16 (16 = omni), `[2]` MIDI out channel 0..15,
  `[10]` clock rate 0..3 (1PPs/2PPQ/24PPQ/48PPQ), `[11]` clock source 0..3
  (INT/MIDI/USB/TRIG); `FUN_0800acfc` loads/validates (`FUN_0800ac78` defaults
  `A5 00 00 0C 02 02 FF 00 01 60 02 00`). BACK+WRITE/NEXT opens the SYNC page while stopped
  (selectors 1..4 source, 5..8 rate write `0x308B`/`0x308A`, auto-close 3 s). FUNCTION+CH opens
  the channel pages (ACCENT = out, SLIDE = in; white keys 1..8, DOWN=9, UP=0; pressing 1 then
  0..6 makes 10..16, 1 then 7 = 17 omni in-channel; single digit 1 stores channel 1 immediately
  and still allows a second digit; write `0x3082` out / `0x3081` in; page closes after 3 s, or
  5 s after a digit; FUNCTION+CH or START/other keys close it). MIDI OUT note on/off status uses
  `0x90|out` / `0x80|out` (All Notes Off on STOP remains `B0 7B 00`); MIDI in channel and external
  clock source/rate are stored for the MIDI-IN slice (source != INT must wait for external clock,
  not yet modelled). Settings LEDs: number display reuses key LEDs (1..8 white, 9=DOWN, 0=UP) plus
  CH and ACCENT/SLIDE; SYNC shows selectors 1..8 with source/rate flashing (page LED blink timing
  approximated; settings traces mask LED events like edit traces). Traces: `settings_channel`
  (51/51 non-LED events exact incl. MIDI channel-15 notes/offs and EEPROM bytes),
  `settings_sync_select` (`0x308A/B` writes, EEPROM-exact),  `settings_sync` (48/48 non-LED events
  exact: sync page timeout close then pattern playback + EEPROM restored).

- slice 7 (DIN MIDI IN / external sync): stock uses USART0 RX into a 300-byte circular DMA ring at
  `0x20000F80` (DMA channel 2, paddr `0x40013824`); main loop `FUN_08009d80` drains by comparing
  `300 - DMA_CH2CNT` with read index at `0x2000049C`, feeding byte parser `FUN_08009b00` →
  `FUN_080061f0`; SysEx accumulates in `FUN_080085b4` to `FUN_0800a148`. The board model has
  `midiRx(bytes)` for this path. Parser features: running status, channel messages, realtime
  F8/FA/FB/FC, SysEx, soft-thru echo to DIN OUT (except SysEx echo suppressed after commands that
  set stock flag `0x20000504`, e.g. `0x0E`/`0x75`; `0x1B`/`0x1A` echo). Channel filter uses
  settings byte1 (0..15 channel, 16 = omni); ignored messages still echo. Live MIDI notes play
  CV/gate in all modes (note = MIDI−12; velocity > `0x60` → accent; repeated note-on within 22 ms
  of a note-off holds gate off until note-off+44 trace units; vel-0 Note On = note-off) and in
  PITCH MODE also edit the pattern. SysEx `0x1B` source, `0x1A` rate, `0x0E 00 <out> <in>`
  write EEPROM settings; DIN SysEx is dropped while sequencer runs or in TIME MODE/calibration;
  `0x75`/`0x77`/`0x78` responses/patterns are USB-only. External clock (source byte11 = 1 MIDI on
  DIN): FA arms; first F8 starts playback (initial step played, no FA/F8 transport output); each
  F8 advances the same tick wheel (3 ticks per straight sub-step) with stock F8 echo; FC stops
  and silences without CC123/FC output, preserving position; FB resumes; local START/STOP with
  external source lights LED and arms a 4-F8 pre-roll (first F8 half-step trigger, first note on
  4th F8). Port state lives in `td3_t` (`midi_*`, `ext_*`), parser `td3_midi_rx()`, external clock
  helpers after `seq_stop()`; `rx <hex bytes>` script lines drive both recorder and runner.
  Traces: `midi_notes`, `midi_sysex`, `midi_sync`, `midi_key_start` (non-LED events exact,
  EEPROM byte-exact). TRIG sync input is covered by `trig_gate`/`trig_clock`.

- slice 8 (USB MIDI class + USB-only SysEx): stock class RX path is a 1024-byte ring at
  `0x20000724` with u32 read/write indices at `0x20000324/0x20000328`; main loop `FUN_08009e1c`
  drains 4-byte USB-MIDI packets, `FUN_0800aa40` decodes CIN→raw MIDI into `0x200005CC+0xC`,
  `FUN_08009fa8` runs `FUN_080061f0(...,0)` (channel/notes) or `FUN_0800a148(...,0)` (SysEx).
  TX `FUN_080099c0` packetizes via `FUN_08006868` into `0x200006E4` and writes IN endpoint
  length to `0x50000930`; board model captures USB TX there. The emulator injects USB packets
  with `usbMidiRx()` and marks the USB middleware configured with `usbAttach()` (core state
  byte +0xd = 3) — controller hardware/enumeration is still bypassed. Port implements the
  USB-MIDI packet decoder, raw-MIDI handler (`td3_usb_midi_rx`, `td3_usb_attach`), USB→DIN
  forwarding (channel messages immediate; SysEx after 7-unit handler delay; suppressed once
  stock flag `0x20000504` is set), and USB-only SysEx:
  - `1B <src>` / `1A <rate>`: settings EEPROM write + USB ACK `F0 00 20 32 00 01 0A 01 00 00 F7`
    + raw SysEx forwarded to DIN.
  - `0E 00 <out> <in>`: channels EEPROM write + ACK, sets echo/forward block flag (no DIN).
  - `75`: reply `F0 00 20 32 00 01 0A 76 <out> <in> <s3> <s4> <s5> <s7> <s8> <rate> <src> 60 F7`
    (raw 19 bytes → 7 USB packets), suppresses forward.
  - `77 <section0..3> <pattern0..15>`: replies 123-byte raw `F0..0A 78 <sec> <pat> <112 nibble
    bytes> F7` from EEPROM block `section*16+pat` at stride 0x40; does not change working pattern.
  - `78 <section> <pat> <112 nibble bytes>`: decodes 56 bytes, applies `FUN_08006f10` sanity
    (triplet flag >1→0, steps 0 or >0x10→0x10, pitch outside 0x0C..0x30→0x18, accent/slide >1→0),
    writes EEPROM block, sends ACK.
  Traces `usb_notes` (20), `usb_sysex` (96), `usb_pattern` (508) are event-exact and EEPROM
  byte-exact. Realtime clock/transport and invalid-request stall/NACK details are covered by
  `usb_stall*`/`usb_ctrl` traces.

- slice 9 (USB DWC2-style device controller + enumeration): board model now drives the stock USB
  stack through real interrupt paths instead of the configured-state shortcut. Controller model
  covers GINTSTS device-mode bits (USBRST 0x800, ENUMDONE 0x1000, OEPINT 0x80000, IEPINT 0x40000),
  GINTMSK, DIEPMSK/DOEPMSK (`0xb`), DAINT/DAINTMSK (`0x818` mask / `0x81c` pending), endpoint
  IN/OUT regs (`0x900+ep*0x20` / `0xb00+ep*0x20`), DIEPEMPMSK (`0x834`) → TXFEMP (`DIEPINT bit7`)
  → `FUN_0800c610` fill from core buffer, EP0 FIFO push port (`0x50001000+ep*0x1000`), DTXFSTS
  space (`0x918+ep*0x20`, synthetic `0x40` so 64-byte packets pass the `> words` check), and
  GRSTCTL/GINTSTS write-1-to-clear handling. SETUP enters via core setup buffer `+0x24` +
  DOEPINT0 bit3/DAINT OUT ep0; `FUN_0800c8b0`/`c5e8`/`ca44`/`c5ac` drive EP0 IN/status; the
  ENUMDONE handler's `core+0x118` callback (`FUN_0800b09c`) busy-waits on TIMER16 mailbox
  `0x2000002c` inside the USB ISR, so the model completes it at wait loops `0x0800b0a8/b010`
  (Unicorn cannot nest TIMER16 there). Host sequence in `usbEnumerate()` / `usbenum` script op:
  reset → ENUMDONE → GET_DESCRIPTOR device (18), config (9, 101), strings 0–3 (4/20/10/24),
  SET_ADDRESS 5, SET_CONFIGURATION 1, GET_CONFIGURATION (1). Descriptors: device VID 0x1397/PID
  0x1226, composite AudioControl+MIDIStreaming config (0x65) with EP2 OUT / EP1 IN bulk 64; a
  second TD-3-MO descriptor/string set exists in flash (`0x800d72c`, strings at `0x2000006c…`)
  but variant selection is not yet probed. Port adds `base/app/usb.c`: exact device/config/string
  tables, `td3_usb_control()` standard EP0 requests, `td3_usb_enum()` scripted host sequence.
  Trace `usb_enum` (187 bytes) event-exact; EP1 IN/EP2 OUT configured after SET_CONFIGURATION.
  Deferred: alternate MO descriptor selection (not needed for this unit); USB clock/error cases
  covered by traces.

- slice 10 (USB endpoint MIDI through controller): host OUT packets on EP2 are queued as
  RX-FIFO descriptors (GRXSTSP `0x50000020` word = `(pktst<<17)|(len<<4)|ep`; pktst 2 OUT
  data) with data words readable at `0x50001000`; `FUN_0800cde8` copies them via `FUN_0800c428`
  into the core OUT buffer `core+ep*0x18+0xa4`/count `+0xac`. Then DOEPINT2 XFRC/`FUN_0800cfcc`
  calls class callback `core+0x114` (`FUN_0800602c`), which pushes the received bytes into the
  class MIDI ring via `FUN_0800aae8` (ring 0x20000724) and rearms EP2 OUT with `FUN_0800c7f0`
  (buffer `0x200006a4`, 64 bytes). EP1 IN output uses the standard `FUN_0800c8b0`/`c610` path:
  stock queues the USB-MIDI packet stream at `0x200006e4`, writes DIEPTSIZ1 `0x50000930` (length
  in low 19 bits) and sets DIEPEMPMSK bit1; the model's TXFEMP hook lets `c610` fill FIFO1
  (`0x50002000`), and host auto-drain reads the requested `xfersize` bytes, pushes them to
  `usbTx`, then raises DIEPINT1 XFRC (`0x50000928`) + DAINT IN ep1. Script action `uep <4-byte
  packet>` injects through EP2 OUT (port maps it to `td3_usb_midi_rx`). Test `usb_ep`: EP2 OUT
  note-on/off (voice + DIN soft-thru) then `0x1B` request (4 packets) → ACK 16 bytes on EP1 IN
  (`04 f0 00 20 04 32 00 01 04 0a 01 00 06 00 f7 00`) + raw SysEx echoed to DIN + EEPROM write;
  trace 224/224 events exact (some event timestamps differ by ≤5 units, within tolerance).
  Remaining: direct controller EP1 IN/EP2 OUT for the other USB-only requests, MO descriptor
  selection, USB realtime clock/transport, invalid-request NACKs.

- slice 11 (large EP1 IN replies + USB realtime probe): stock `FUN_080099c0` splits any reply
  over 64 bytes into successive 64-byte transfers: copies chunk to `0x200006e4`, calls
  `FUN_08009a3c` which waits while the class busy flag `*(0x200000b8) == 0`, calls
  `FUN_0800c8b0(core,0x81,0x200006e4,len<=64)`, then writes busy flag 0. Host IN completion
  (`DIEPINT1 XFRC` -> `ca44(ep1)` -> class callback `FUN_0800602c(param,1,1)`) sets busy flag 1,
  releasing the next chunk. Because stock reuses `0x200006e4` immediately after c8b0, the model
  snapshots the core EP1 buffer (`core+0x5c` ptr, `core+0x60` len) into FIFO1 at `DIEPEMPMSK`
  bit1 write; host drain then sends `min(64, xfersize)` and raises XFRC only when the chunk is
  fully consumed. Trace `usb_ep2`: EP2 OUT `0x77 sec0 pat1` → EP1 IN 164-byte reply; then `0x75`
  → 28-byte settings reply; 379/379 events exact. USB realtime probe: with clock source=MIDI
  (set via DIN or USB `1B`), USB CIN 0x0F FA/F8/FC are echoed to DIN (`midiTx` fa/f8/fc) but do
  NOT drive external clock transport — no CV/gate/LED/player changes; port's echo-only behaviour
  is correct. Remaining: MO descriptor selection, invalid-request NACK details, `0x78` write via
  real endpoint packets (class path already parity-tested via ring), then non-USB slices.

- slice 12 (USB class-control + endpoint pattern write): EP0 class callback (`core+0x110`,
  `FUN_080060b4`) handles interface-recipient GET_DESCRIPTOR: type `0x21` returns 58-byte blob
  at flash `0x800d750` (starts AC header, truncated config slice), any other type returns 58-byte
  blob at flash `0x800d747` (config slice from interface0 descriptor), both capped to wLength.
  GET_INTERFACE (`0x800ca3c`) and SET_INTERFACE (`0x800d16c`) tail-call the class callback:
  GET returns 1 byte alt state at `0x200000b4`, SET alt0 writes 0; SET alt!=0 calls
  `FUN_0800c68c` (stall both EP0 directions via `FUN_0800c870` STALL bit21 + reset EP0 TSIZ).
  Unsupported standard descriptor type (`>3`) also stalls both; vendor requests stall one
  direction via `d174`->`c870(bm&0x80)`. Port adds `usb_alt`/`usb_stalled` fields, class blobs,
  `td3_usb_control()` recipient handling; script action `uctrl <8 setup bytes>` in recorder and
  runner. Trace `usb_ctrl` (305 events): class 0x21 blob 58B, class non-0x21 blob 58B,
  GET_INTERFACE 00, SET_INTERFACE alt0, GET_INTERFACE 00 — exact. Trace `usb_ep3` (367 events):
  host sends 0x78 write in 64/64/36-byte OUT chunks on EP2 -> 16-byte ACK on EP1; then 0x77
  read-back -> 164-byte reply; EEPROM hash exact. TD-3-MO descriptor/string set: second device
  desc at flash `0x800d72c` (PID 0x1265) and second string set in RAM `0x200000d4`/strings at
  `0x2000006c..` exist, but no code reference in this image selects them (core+0xfc/+0x104 point
  normal set); selection mechanism unverified.
  USB STALL timing/trace validation is covered; only MO variant selection is deferred.

- slice 13 (MIDI gaps: CC/pitch bend, PITCH-mode MIDI, clock rate): DIN byte parser buffer at
  `0x200004xx` stores `[event nibble/CIN, status, d1, d2]`; channel echo `FUN_08006854` always
  sends 3 bytes from status/d1/d2, so 1-data messages `C0`/`D0` repeat the previous `d2`
  (initial 0; updated by any 3-byte channel message). USB path echoes actual 2 bytes. Pitch bend
  (`E0`): parser stores 14-bit `d1|d2<<7` at `0x200004cc` (+0x0c of struct `0x200004c0`), calls
  `FUN_080070ac`: base CV at struct+0x24 (set by MIDI note-on), up/down range at +0x2c/+0x30
  (0x1FE = 2 semitones), center deadband 0x1F80..0x2080, positive offset
  `(v-0x2080)*up/0x1F60` (full up when v>0x3FE0), negative offset `down*(0x1F80-v)/0x1F60`
  (full down when v<0x20), clamp CV to note range CVs `td3_note_to_cv(0x0c..0x3c)`. Port adds
  `midi_echo_d2`, `midi_pb/base/up/down/off`; note-on sets base and ranges then applies current
  bend. PITCH-mode MIDI note-on (`FUN_08006594`) sets live CV from unclamped MIDI pitch before
  editing, writes pattern note `0xb0` if internal pitch >=0x30 (playback masks &0x7f), sets
  accent byte when velocity >0x60, clears previous/current slide, advances cursor; does not
  re-publish CV from the clamped pattern note. Port `midi_pitch_edit()` implements this. Clock
  rate probe: source=MIDI + `1A 00..03` all give identical DIN F8 step timing (rate byte
  does not alter F8 stepping in stock). Traces: `midi_cc` (66 events, incl. bend extremes),
  `midi_pitch` (68 events, EEPROM exact); TRIG sync input parity covered by `trig_gate`/`trig_clock`.

- slice 14 (running tap-write): CLEAR held while PATTERN WRITE plays wipes the working pattern's
  timing (`mask=0`, `rest=0xffff`, pitches retained) and enters tap-write (`0x2000055c=1`,
  metronome stride 6 triplet / 4 straight, two subdivisions per step). The TIMER13 ISR routes
  to `FUN_08009180`: metronome CV low (`table+0x48`) at u=0 else high (`table+0x60`) on
  `u % stride == 0`; WRITE/NEXT is immediate in tap-write (`FUN_08004FD8` key-23 press):
  sets `edit_armed`, sets the current step's note-start bit / clears its rest bit, advances the
  pitch-sequence cursor (initial 0xffff -> first tap pitch[0]) and plays the stored pitch with
  gate on while the key is held; release gates off. Pattern wrap with tap state 2 auto-stores
  to EEPROM (`FUN_080039FC`), resets step/note cursor, and resumes pattern playback; START/STOP
  in tap-write stores timing as-is and stops (M16). Port fields `tap_mode/state/u/stride/note`;
  trace `tap_write` (143 events incl. metronome/taps/held gate/stop CC123/FC, EEPROM exact).
  Note: a long post-wrap auto-store probe can hit a stock/emulator F8 flood; the golden uses the
  clean START/STOP store path and keeps the stop mid clock-interval to avoid a boundary F8.

- slice 15 (EP0 STALL rules): `FUN_0800D174` dispatches on `bm & 0x60`: standard table requests
  (descriptor type >3 -> both-direction stall via `FUN_0800C68C`; desktop interface recipient 1
  called into class callback; endpoint/other recipient ignored; SET_INTERFACE alt!=0 stalls
  both; unhandled standard table entries are NOPs), class requests (only accepted when
  configured `core+0xd==3` and wIndex low <2; else both-direction stall), reserved type 0x60
  stalls one direction via `FUN_0800C870(bm & 0x80)` (IN/OUT), and vendor 0x40 is ignored.
  STALL bits are EP0 CTL bit21 (`0x50000900` IN / `0x50000b00` OUT) and persist across later
  SETUPs. Port adds `usb_stall` latch bits (1 IN, 2 OUT, 3 both), keeps `usb_stalled`; trace
  gains `stall` events. Traces: `usb_stall` (both + persistent latch + replies/vendor NOPs),
  `usb_stall_in` (1 then 3), `usb_stall_out` (2 then 3) — all transitions exact at u20/u40.

- slice 16 (power-on service panel test): boot key check in `FUN_080075A0` reads key 3
  (FUNCTION) plus key 13 (6) -> `FUN_080097A4` tuning tone, or key 12 (COPY) -> `FUN_08004424`
  panel test. Panel test sets internal LED word 0xFFFFFF, outputs old word via `FUN_08006008`
  (observable 23-bit 0x7FFFFF), keeps a held key's mask lit and clears it on the next scan
  after release; TEMPO low (<0x1E) then high (>=0xFE2), all 7 GROUP bands and all 4 MODE bands
  set countdown cVar12 (0x0F, or 5 when all buttons seen) clearing POWER bits 0-1 for that many
  scans. Port adds `service_mode/service_led/service_seen/power_count/tempo/group/mode` state and
  a `service panel` trace directive; cold-boot stock recorder enters via held FUNCTION+COPY.
  Trace `service_panel` (15 events, 1570 units) matches exactly.

- slice 17 (power-on tuning tone): `FUN_080075A0` FUNCTION+6 enters `FUN_080097A4`. Sets LED
  `|=0x2000`, CV note 0x21 (A, 0x20DF), gate on; 5 ms loop: A repeat period 9 iterations
  (gate off at i=4, on/reset at9), LED word delayed one loop via `FUN_08006008(old)`; key 13
  (6) resets to A, 17 DOWN note 0x15 + LED 0x200, 18 UP note 0x2D + LED 0x100, 19 ACCENT
  toggles repeat + clears LED 0x40, 21 SLIDE gate-off, 5-tick (~22.5 ms) delay then steady A
  with LED 0x20. Port adds `service_i/repeat/steady/delay/latch`, trace phase
  `scan_phase_cycles 588000` (7-unit scan offset), double-scan key edge. `service_tuning`
  (22 events, 940 units) matches exactly.

- slice 18 (TRIG start/stop gate): PA10/EXTI10 (IRQ7 handler `FUN_08003B20`, both edges
  enabled) with clock source 3: rising edge starts (`FA`, player flags), falling edge stops
  (`FUN_080081AC(0)` -> CC123 + FC). Board model adds EXTI_PD W1C at `0x40010414` and
  `trigInput(level)` (PA10 bit 0x400, pending line 10); trace gets `trig` action. Port adds
  `td3_trig_input` + `trig_level` initial high. Trace `trig_gate` (17 events, 280 units)
  matches exactly. Next TRIG piece: TIMER2 CH0 input capture period measurement (`FUN_08008CE4`).

- slice 19 (TRIG TIMER2 capture clock): TIMER2 base `0x40000400` is CH0 input capture
  (`chctl0=1`, `dmainten=2`, `psc=16799` = 10 kHz, ARR 0xFFFF); capture latches CNT into CHCV0
  (`0x34`), sets INTF bit1, pends IRQ16. `FUN_08008CE4` requires INTF bit1 + DMAINTEN bit1
  (`FUN_0800C100(base,2)`), reads CHCV0 (`FUN_0800BB26(base,0)`), clears INTF, and in source 3
  state 1 starts (`FUN_08008528`, state->2), state 2 measures capture interval, emits clock
  steps/F8 via `FUN_08007ca4/08007ce4/08007d40` and programs timer period (`FUN_08003EC0`).
  Board adds `trigClockEdge()` capture + CLK channel trace action `trigclk`; port adds
  `td3_trig_clock` (first capture starts, later captures tick + legato complete + F8). Trace
  `trig_clock` (68 events, 640 units) matches exactly.

- slice 20 (LED FUNCTION page/key LED): `led_keys` unmasked trace (led_flash_mask 0) shows
  stock FUNCTION page is `0x4001db` (0x1db indicators + selected pattern slot LED); pressing
  FUNCTION seeds the pattern blink phase so normal mode keeps the selected slot LED lit
  (`0x40004b`). Port publish_led now always includes the slot LED on FUNCTION page and seeds
  `seq.blink_bit=1`. 2 LED events (u64/u144 within tolerance) match exactly.

- slice 21 (LED PITCH/TIME held-note LEDs): fix port's held keyboard LED table to the real white
  keys 4,6,8,9,11,13,15,16 with masks 0x400000,0x100000,0x40000,0x20000,0x8000,0x2000,0x800,
  0x400. Trace `led_pitch` (PITCH entry, C/D/F held, exit; TIME entry/exit) unmasked matches
  all 35 events exactly.

- slice 22 (LED slot seeding/retention): pressing a white pattern-select key in normal mode
  seeds `seq.blink_bit=1` so the selected slot LED stays lit after release (`0x10004b` for
  slot 1); entering PITCH/TIME or returning via FUNCTION resets the blink bit. Trace `led_slot`
  (key 6 hold/release, PITCH entry, C note) unmasked matches all 13 events exactly.

- slice 23 (edit-mode slot LED timeout): stock slot LED lit by key press turns off once ~520
  trace units (260 ms) later even with no playback; port adds `TD3_LED_SEED_CYCLES` and
  `led_seed_until` checked on the 5 ms scan tick, cleared when entering PITCH/TIME or
  returning via FUNCTION. Trace `led_blink` (2 events, 1100 units) matches exactly.

- slice 24 (settings page LEDs/timing): FUNCTION+CH opens out-channel page LED `0x410043`;
  white digit keys apply on **release** (not press), channel 12 gives `0x510043`; SLIDE switches
  to in-channel page `0x410023` on press; channel 17 gives `0x410823`. Port adds
  `settings_is_digit_key` and defers digit handling to key release. Trace `led_settings`
  (4 events, 960 units, unmasked) matches exactly.

- slice 25 (sync settings page LED): stock sync page LED word is steady `0x56ac03` (all 8
  selectors + power bits), no timed flashing; BACK+WRITE/NEXT enter the page immediately on
  scan detection (bypassing the 75 ms delayed-command hold), `settings_open_sync()` at state 4.
  Port removes sync LED flashing and adds immediate combo open. Trace `led_sync` (1 event,
  760 units, unmasked) matches exactly.

Trace method notes: golden traces from a mid-run snapshot carry the stock's tick phases.
`play_long.phases` / `play_up.phases` supply the port's scan-tick and TIMER14 phase alignment
(`scan_phase_cycles` is a within-bin hint, calibrated so glide samples match; `timer14_phase_cycles`
is 0 because 84,000 = 5×16,800 cycles). LED events whose masked value did not change (pure
pattern-LED blink) are dropped by the differ; CV tolerance is 0 on both extended traces.

## Boot / clock / core

| 1.3.7 | role | target | status |
|---|---|---|---|
| `0x0800B4E8` main | init chain then superloop: `FUN_080067C0`, `FUN_08009E1C`, `FUN_08009D80`, `FUN_080087E4`, `FUN_080087CC`, `FUN_0800881C`, `FUN_08008848` | `app_main` + `base/app/loop` | done |
| `0x080088D0` SystemInit, `0x0800BA90` SystemClock_Config | 168 MHz from HSI/PLL, flash wait states | `base/device/clock.c` | done |
| `0x08008764` SysTick init | 1 kHz (`RVR=167999`) | `base/device/systick.c` | done |
| `0x0800AE18` ADC cal, `0x080040B0` flash protection check | option byte level 1, reset path | `base/device/flash.c` | done |

## Panel hardware

| 1.3.7 | role | target | status |
|---|---|---|---|
| `FUN_08005C08` key scan | 8 blocks × 3 cols, PB0–PB2, PA6 row-clock, state table `0x20000B24 + id*8` | `base/app/keys.c` | done |
| `FUN_08004F5C` / `FUN_08005BC8` | key down/up debounce, `FUN_0800AA18(4, key, 1)` event | `base/app/keys.c` | done |
| `FUN_08004FD8` | key dispatcher / UI state machine (863 lines) | `base/app/ui.c` | done |
| `FUN_08005FA8` / `FUN_08005FE4` / `FUN_08005FCC` / `FUN_08006008` | LED shift out PB14 data, PB12 clk (rise), PB13 latch, 23 bits LSB-first; key→LED mask table flash `0x0800D82C` | `base/device/led.c` | done |
| `FUN_08007908` | TEMPO decoder: 0..0xFE1 → 40..300 BPM (`<0x1e`→40; `<0x7f0` v*80/2002+40; else (v-0x7f0)*180/2033+120) | `base/app/knobs.c` | done |
| `FUN_0800798C` | GROUP decoder 7 bands (<0x300,<0x500,<0x6ff,<0x8fe,<0xafd,<0xcfc,≥) | `base/app/knobs.c` | done |
| `0x08007820` | MODE decoder 4 bands (<0x4a0→3 PATTERN WRITE, <0x7a0→2 PATTERN PLAY, <0xb00→1 TRACK PLAY, else 0 TRACK WRITE) | `base/app/knobs.c` | done |
| `FUN_08002C54` | ADC ring average (DMA ch0 ring `0x20000CF4`, 24 halfwords → `0x200003DC/E0/E4`) | `base/device/adc.c` | done |

## Storage (I2C EEPROM)

| 1.3.7 | role | target | status |
|---|---|---|---|
| `0x08004910/492C/4994/49EC` etc. | bit-banged I2C master on PB10 SCL (0x400) / PB11 SDA (0x800), 24C512-style 16-bit address | `base/device/eeprom.c` | done |
| boot blank-EEPROM init | defaults at `0x3080` (`A5 00 00 0C 02 02 FF 00 01 60 02 00`) + fills 64 patterns with deterministic random data (stock uses SysTick entropy) | `base/app/boot.c` | parity: `boot_init` (defaults/layout/validity) |
| layout | patterns 0x0000–0x0FFF (64 B each), tracks 0x1000–0x16FF, Poly Chain 0x3000, settings 0x3080, calibration 0x3100/0x3180 | `base/app/storage.c` | done |

## UI / panel behaviour

| 1.3.7 | role | target | status |
|---|---|---|---|
| key ids | 0 CLEAR, 1 START/STOP, 2 PITCH MODE, 3 FUNCTION, 4–16 keyboard C..C, 17 DOWN, 18 UP, 19 ACCENT (A), 20 TIME MODE, 21 SLIDE (B), 22 BACK, 23 WRITE/NEXT | `base/app/ui.c` | parity: `panel_pitch.json` |
| `FUN_080037C4` + struct `0x20000C0C` | delayed command (cmd, arg, arg2, countdown); START/STOP, CLEAR, BACK, WRITE/NEXT need ~75 ms hold | `base/app/ui.c` | done |
| `FUN_08002FBC` | CLEAR handler (pattern clear, tap-write start, track reset) | `base/app/ui.c` | done |
| `FUN_080083AC` | START/STOP dispatch: flag `0x2000055C` 0 → `FUN_08005F58` start, else `FUN_08009350` stop | `base/app/ui.c` | done |
| `FUN_080076FC` / `0x08003E40` | PITCH/TIME entry mode (state `0x20000364` 1=pitch 2=time) | `base/app/ui.c` | done |
| black keys | DEL INS CH COPY PASTE; with FUNCTION | `base/app/ui.c` | done |
| settings pages | BACK+WRITE/NEXT (sync source/rate), FUNCTION+CH (channels) | `base/app/ui.c` | done |

## Sequencer

| 1.3.7 | role | target | status |
|---|---|---|---|
| `FUN_08008BC0` TIMER13 ISR | 24 ppqn tick, step gate, `FUN_08007D40`, track/pattern branch | `base/app/seq.c` | done |
| `FUN_08005F58` → `FUN_08007EA4` | start: enable TIMER13, load working pattern, first note | `base/app/seq.c` | parity: `play_pattern.json` |
| `FUN_08009350` | stop | `base/app/seq.c` | done |
| `FUN_08008004` | step player: note-start mask, pitch CV via `FUN_0800767C`, gate PB5, accent PB3, slide PA3, MIDI note on/off | `base/app/seq.c` | done |
| `FUN_08007E04` / `FUN_08007E58` | MIDI note on/off (velocity 0x50 normal / 0x70 accent) | `base/device/midi_out.c` | done |
| `FUN_08008C2C` TIMER14 ISR | CV glide / portamento (float maths, `FUN_0800D364`) | `base/app/pitch.c` | done |
| working pattern buffer | `0x20000D54`, 0x38 B: 0 flag, 1–16 pitches, 17–32 accents, 33–48 slides, 0x31 triplet, 0x32 steps, 0x34–35 note-start mask, 0x36–37 rest mask | `base/app/pattern.c` | done |
| tracks | `0x1000–0x16FF`, 7 tracks, segno (repeat point), D.S. | `base/app/track.c` | done |

## Sound outputs / MIDI

| 1.3.7 | role | target | status |
|---|---|---|---|
| `FUN_0800767C` + table `0x20000C7C` | pitch CV = `table[n] - 9324`, `table = 0x3060 + 255*(note-0x0c)`, 255 counts/semitone, C (0x18) at 6120; PA3 slide | `base/app/pitch.c` | done |
| step player | gate PB5 (0x20), accent PB3 (0x8, active low), slide PA3 (0x8) via BOP/BC `0x48000418/0x48000428` | `base/app/output.c` | done |
| `FUN_0800C20E` / `FUN_0800C1BC` | USART0 STAT0 `0x1C` (TC 6, TBE 7), STAT1 `0x20`, DATA `0x28`; DIN MIDI OUT | `base/device/usart.c` | done |
| `FUN_080061F0` etc. | MIDI realtime/clock/sysex parsing (DIN in) | `base/app/midi_in.c` | done |
| USB FS device | MIDI class, sysex `77` read / `78` write patterns | `base/device/usb_midi.c` | done |

## Deferred / hardware-only items

- TD-3-MO alternate USB descriptor selection (not needed for this unit).
- Analog pitch CV factory-calibration float path and board-variant CC74 cutoff PWM.
- Exact vendor random-pattern seed entropy on real hardware (host uses deterministic seed).
- Physical-board validation/calibration: see `docs/DEVICE_BRINGUP.md`.
- Manual check: queued pattern selection/range during Pattern Play is implemented and covered by `play_range`.
- Manual check: live tuning via PITCH+A does not emit tone in stock 1.3.7; power-on service tuning remains the traced path.
- Manual check: PITCH-held transpose during PATTERN PLAY is implemented and covered by `play_transpose`.
- RAND shortcut (CLEAR+START/STOP in PATTERN WRITE) implemented in `base/app/td3.c`
  (`randomize_pattern`), smoke-tested by `tools/rand_smoke.mjs`.
- Remaining LED masks on `midi_*`/`usb_*`/`service_tuning`/`settings_sync_select` traces are
  deliberate trace-level masks (non-LED behaviour is exact).
