// td3-engine.js: board-compatible adapter around the td3-base WASM shim.
//
// Exposes the subset of TD3Board that web/ui/handlers.js uses:
//   adcChannels[3], ledWord, midiTx[], gpio[0/1].octl, timers[0x40000000].chcv[0],
//   setKey(id, down), runCycles(cycles), plus runUnits(units) for parity tests.
export async function createEngine(options = {}) {
  const modUrl = new URL(options.moduleUrl || '../build/td3-web.mjs', import.meta.url);
  const ver = modUrl.search;
  const factory = options.factory || (await import(modUrl.href)).default;
  const mod = await factory(ver && !options.factory
    ? { locateFile: (p) => new URL(p, modUrl).href + ver }
    : undefined);
  const seed = (options.seed ?? 0x13579bdf) >>> 0;
  mod._td3_web_init(seed);

  const board = {
    adcChannels: new Uint32Array([0, 0, 0]),
    ledWord: 0,
    midiTx: [],
    usbRx: [],
    insnTotal: 0,
    lastError: null,
    gpio: [{ octl: 0 }, { octl: 0x20 }],
    timers: { 0x40000000: { chcv: new Uint16Array(1) } },
    _lastAdc: new Uint32Array([0xffffffff, 0xffffffff, 0xffffffff]),

    _pushAdc() {
      for (let i = 0; i < 3; i++) {
        const v = this.adcChannels[i] >>> 0;
        if (v !== this._lastAdc[i]) {
          mod._td3_web_set_adc(i, v);
          this._lastAdc[i] = v;
        }
      }
    },
    _drain() {
      const n = mod._td3_web_midi_len();
      for (let i = 0; i < n; i++) this.midiTx.push(mod._td3_web_midi_at(i));
      mod._td3_web_midi_clear();
      const un = mod._td3_web_usb_len();
      for (let i = 0; i < un; i++) this.usbRx.push(mod._td3_web_usb_at(i));
      mod._td3_web_usb_clear();
    },
    _syncPins() {
      this.ledWord = mod._td3_web_led() >>> 0;
      const gate = mod._td3_web_gate() ? 1 : 0;
      const accent = mod._td3_web_accent() ? 1 : 0;
      const slide = mod._td3_web_slide() ? 1 : 0;
      this.gpio[1].octl = ((gate & 1) << 5) | ((accent ? 0 : 1) << 3);
      this.gpio[0].octl = (slide & 1) << 3;
      this.timers[0x40000000].chcv[0] = mod._td3_web_cv() & 0xffff;
    },
    _after() {
      this._drain();
      this._syncPins();
    },

    setWatchdog(ms) { this._watchdogMs = ms >>> 0; },
    setKey(id, down) {
      this._pushAdc();
      mod._td3_web_key(id & 0xff, down ? 1 : 0);
      this._after();
    },
    runCycles(cycles) {
      let left = cycles | 0;
      if (left < 0) left = -left;
      this._pushAdc();
      if (left > 0) { mod._td3_web_run_cycles(left >>> 0); this.insnTotal += left; }
      this._after();
      return true;
    },
    runUnits(units) {
      this._pushAdc();
      if (units > 0) { mod._td3_web_run_units(units >>> 0); this.insnTotal += units * 84000; }
      this._after();
      return true;
    },
    midiIn(bytes) {
      for (const b of bytes) mod._td3_web_midi_rx_byte(b & 0xff);
      this._after();
    },
    usbAttach() { mod._td3_web_usb_attach(); this._after(); },
    usbMidiPacket(p) {
      mod._td3_web_usb_rx_packet(p[0] & 0xff, p[1] & 0xff, p[2] & 0xff, p[3] & 0xff);
      this._after();
    },
    trigInput(level) { mod._td3_web_trig_input(level ? 1 : 0); this._after(); },
    trigClock() { mod._td3_web_trig_clock(); this._after(); },
    serviceStart(mode) { mod._td3_web_service_start(mode & 0xff); this._after(); },
    eepromByte(addr) { return mod._td3_web_eeprom_at(addr >>> 0); },
    eepromSet(addr, value) { mod._td3_web_eeprom_set(addr >>> 0, value & 0xff); },
  };
  board._syncPins();
  return board;
}

export default createEngine;
