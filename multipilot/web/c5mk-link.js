// The C5MK USB link for the browser pages: the framing, the C5's records and
// clock, and connecting. usb-port.js opens the port itself.
//
// Frames from the C5 (multipilot/src/frame.h):
//   A5 5A | type | length (u16 LE) | payload | CRC-16/X-25 (u16 LE)
// 'T' is text, 'R' one scan cycle: a 12-byte header and 14 bytes per entry,
// 'C' a chunk of a raw capture.
import { transportKind, receiverProblem, requestReceiver, knownReceivers, watchReceivers, samePort } from "./usb-port.js";

export { receiverProblem };
export const FLAG = { FAIL: 1, GAIN: 2, CLIP: 4, FALLBACK: 8 };   // per entry
const REC_SETTINGS_CHANGED = 1, REC_NODE_MODE = 2;                // per record

// Public 5.8 GHz channel tables, MHz.
export const BANDS = {
  R: [5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917],
  A: [5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725],
  B: [5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866],
  E: [5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945],
  F: [5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880],
  L: [5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621],
};
export const BAND_LABEL = { R: "Raceband", A: "Boscam A", B: "Boscam B", E: "Boscam E", F: "Fatshark", L: "Lowband" };
export const MIN_MHZ = 5180, MAX_MHZ = 5917;   // what the C5 tunes

export function channelName(mhz) {
  for (const b of ["R", "F", "E", "A", "B", "L"]) {   // Raceband first for shared frequencies
    const i = BANDS[b].indexOf(mhz);
    if (i >= 0) return b + (i + 1);
  }
  return String(mhz);
}

const CRC_TABLE = Uint16Array.from({ length: 256 }, (_, n) => {
  for (let k = 0; k < 8; k++) n = n & 1 ? (n >>> 1) ^ 0x8408 : n >>> 1;
  return n;
});

export function crc16x25(b, start, end) {
  let c = 0xFFFF;
  for (let i = start; i < end; i++) c = CRC_TABLE[(c ^ b[i]) & 0xFF] ^ (c >>> 8);
  return ~c & 0xFFFF;
}

// The C5's 32-bit microsecond clock as seconds that never jump back: it wraps
// every 71.6 minutes, and restarts from zero when the C5 does, which a replug
// always causes as USB powers it. After a restart the clock carries on from
// this computer's, so a lap across it is only as exact as the USB delay.
export class ChipClock {
  constructor() {
    this.base = null;       // { us, t }: the newest reading, raw and in seconds
    this.at = 0;            // this computer's clock then, ms
    this.check = false;
    this.prev = [];         // the last record's entries: { mhz, us, t }
  }

  // The port was opened again: the C5 may have restarted meanwhile.
  reopened() { this.check = true; }

  // The C5's clock now, seconds, or null before the first reading.
  now(nowMs = performance.now()) { return this.base && this.base.t + (nowMs - this.at) / 1000; }

  // The times of one record's entries, [{ mhz, us }], seconds. While FPVGate
  // tunes the C5, a record repeats a frequency's last reading until there is a
  // new one, however old: a repeat keeps its time and says nothing about now.
  times(entries, nowMs = performance.now()) {
    const repeat = entries.map((e, k) => this.prev[k]?.mhz === e.mhz && this.prev[k].us === e.us);
    let newest = null;
    entries.forEach((e, k) => { if (!repeat[k] && (newest === null || (e.us - newest | 0) > 0)) newest = e.us; });
    if (newest !== null) this.advance(newest, nowMs);
    const times = entries.map((e, k) => repeat[k] ? this.prev[k].t : this.base.t + (e.us - this.base.us | 0) / 1e6);
    this.prev = entries.map((e, k) => ({ mhz: e.mhz, us: e.us, t: times[k] }));
    return times;
  }

  advance(us, nowMs) {
    if (!this.base) {
      this.base = { us, t: us / 1e6 };
    } else {
      const wall = Math.max(0, (nowMs - this.at) / 1000);
      const chip = (us - this.base.us | 0) / 1e6;   // signed, so right across a wrap
      // Not the same run of the clock: it went back, or on by far more than the
      // time that passed (readings can queue up while the page is held up),
      // or the silence was too long to tell.
      const restarted = chip < -0.5 || chip > wall + 600 || wall > 1800 || (this.check && Math.abs(chip - wall) > 2);
      if (!restarted && chip <= 0) return;
      this.base = { us, t: this.base.t + (restarted ? wall : chip) };
    }
    this.at = nowMs;
    this.check = false;
  }
}

// ---- the link ------------------------------------------------------------------
// Events (addEventListener):
//   "state"   detail: { connected, text, phase, error, quiet }
//             phase: "connecting" | "connected" | "failed" (couldn't open) |
//             "lost" (unplugged or reset) | "closed" (disconnect()); error: the
//             browser's message, if any; quiet: it connected by itself
//   "record"  detail: { seq, cycleUs, nodeMode, settingsChanged,
//                       entries: [{ t, us, raw, filt, mhz, gain, clips, flags }] }
//             t is the C5's clock in seconds (see ChipClock), us as sent,
//             raw/filt in dB (raw NaN if the capture failed)
//   "text"    detail: string from the C5
//   "capture" detail: DataView of one raw capture chunk
//   "restart" the C5 restarted while connected
//   "sent"    detail: the console line sent
export class C5Link extends EventTarget {
  constructor() {
    super();
    this.kind = transportKind();
    this.port = null;        // SerialPort or UsbSerialPort
    this.connected = false;
    this.userDisconnected = false;
    // Counted from the connection: records lost on the way, frames with a bad
    // CRC, records received, records the C5 dropped as its USB buffer was full,
    // bytes received; and the longest run of lost records (reset it at will).
    this.stats = { lost: 0, crc: 0, records: 0, drops: 0, bytes: 0, maxRun: 0 };
    this.clock = new ChipClock();
    this._opening = false;
    this._rx = new Uint8Array(0);
    this._textDecoder = new TextDecoder();
    this._lastSeq = -1;
    this._dropsBase = null;
    this._dropsRaw = 0;
    this._settleUntil = 0;
  }

  _emit(type, detail) { this.dispatchEvent(new CustomEvent(type, { detail })); }

  _state(text, phase = this.connected ? "connected" : "closed", more = {}) {
    this._emit("state", { connected: this.connected, text, phase, ...more });
  }

  // Asks the user to pick the C5. Returns true once connected.
  async connect() {
    this.userDisconnected = false;
    if (!this.kind) return false;
    let port;
    try {
      port = await requestReceiver();
    } catch (e) {
      return false;   // picker closed
    }
    return this._open(port, false);
  }

  // A C5 this browser has already been allowed to use: connect without asking.
  async autoConnect() {
    if (this.connected || this.userDisconnected) return false;
    const [port] = await knownReceivers().catch(() => []);
    return port ? this._open(port, true) : false;
  }

  // Reconnect when the C5 is plugged back in, unless disconnect() was called:
  // the page then leaves the board alone (it may be being flashed).
  watch() {
    watchReceivers(
      port => setTimeout(() => { if (!this.userDisconnected) this._open(port, true); }, 300),
      port => { if (this.connected && samePort(port, this.port)) this._lost(); },
    );
  }

  async _open(port, quiet) {
    if (this.connected) return true;
    if (this._opening) return false;
    this._opening = true;
    this._state("Connecting…", "connecting", { quiet });
    try {
      await port.open({ baudRate: 115200, bufferSize: 1 << 16 });
      try {
        // DTR and RTS low, so opening the port doesn't reset the C5.
        await port.setSignals({ dataTerminalReady: false, requestToSend: false });
      } catch (e) {
        await port.close().catch(() => {});
        throw e;
      }
    } catch (e) {
      this._opening = false;
      this._state(quiet ? "Not connected" :
        /open|in use|access|claim/i.test(e.message)
          ? "The receiver is in use by another program or tab. Close it and try again."
          : `Couldn't open the receiver: ${e.message}`, "failed", { error: e.message, quiet });
      return false;
    }
    this.port = port;
    this.connected = true;
    this._opening = false;
    this._rx = new Uint8Array(0);
    Object.assign(this.stats, { lost: 0, crc: 0, records: 0, drops: 0, bytes: 0, maxRun: 0 });
    this._lastSeq = -1;
    this._dropsBase = null;
    this.clock.reopened();
    // The first bytes can be left over from before the open: part of a frame,
    // or records from before the C5 was reset by it (some browsers reset it).
    // Gaps and CRC errors then aren't counted.
    this._settleUntil = performance.now() + 750;
    this._writer = port.writable.getWriter();
    this._reader = port.readable.getReader();
    this._reading = this._read();
    this._reading.then(error => { if (this.port === port) this._lost(error); });
    this._state("Connected", "connected", { quiet });
    // The C5 says nothing until the host does (C5MK 1.2.2 and later).
    await this.send("status");
    return true;
  }

  // Until the port closes; resolves to the browser's message if it failed.
  async _read() {
    const reader = this._reader;
    try {
      for (;;) {
        const { value, done } = await reader.read();
        if (done) return undefined;
        if (value?.length) this._feed(value);
      }
    } catch (e) {
      return e.message;
    } finally {
      reader.releaseLock();
    }
  }

  async _lost(error) {
    await this._close();
    this._state("Disconnected. Plug the receiver back in to reconnect.", "lost", { error });
  }

  async disconnect() {
    this.userDisconnected = true;
    await this._close();
    this._state("Not connected", "closed");
  }

  async _close() {
    const port = this.port;
    if (!port) return;
    this.connected = false;
    this.port = null;
    // The port only closes once neither stream is locked.
    try { await this._reader.cancel(); } catch (e) {}
    await this._reading;
    try { this._writer.releaseLock(); } catch (e) {}
    try { await port.close(); } catch (e) {}
  }

  async send(line) {
    if (!this.connected) return;
    this._emit("sent", line);
    try { await this._writer.write(new TextEncoder().encode(line.trim() + "\n")); }
    catch (e) {}   // unplugged: _read() ends too and reports it
  }

  // Up to 8 frequencies, MHz.
  setChannels(list) { return this.send("pilots " + list.join(",")); }

  _settling() { return performance.now() < this._settleUntil; }

  _feed(chunk) {
    this.stats.bytes += chunk.length;
    let b = chunk;
    if (this._rx.length) {
      b = new Uint8Array(this._rx.length + chunk.length);
      b.set(this._rx);
      b.set(chunk, this._rx.length);
    }
    let i = 0;
    for (;;) {
      while (i + 1 < b.length && !(b[i] === 0xA5 && b[i + 1] === 0x5A)) i++;
      if (i + 5 > b.length) break;
      const len = b[i + 3] | (b[i + 4] << 8);
      if (len > 4096) { i += 2; continue; }
      if (i + 7 + len > b.length) break;
      const crc = b[i + 5 + len] | (b[i + 6 + len] << 8);
      if (crc16x25(b, i + 2, i + 5 + len) !== crc) { if (!this._settling()) this.stats.crc++; i += 2; continue; }
      this._frame(String.fromCharCode(b[i + 2]), new DataView(b.buffer, b.byteOffset + i + 5, len));
      i += 7 + len;
    }
    this._rx = b.slice(Math.min(i, b.length));
  }

  // p: the payload, only valid during the call.
  _frame(type, p) {
    if (type === "R") this._record(p);
    else if (type === "T") this._emit("text", this._textDecoder.decode(p));
    else if (type === "C") this._emit("capture", p);
  }

  _record(p) {
    if (p.byteLength < 12) return;
    const seq = p.getUint16(0, true), flags = p.getUint8(3), stats = this.stats;
    this._count(seq, p.getUint32(4, true));
    const entries = [];
    for (let k = 0, o = 12; k < p.getUint8(2) && o + 14 <= p.byteLength; k++, o += 14) {
      const f = p.getUint8(o + 12);
      entries.push({
        t: 0,
        us: p.getUint32(o, true),
        raw: f & FLAG.FAIL ? NaN : p.getInt16(o + 4, true) / 100,
        filt: p.getInt16(o + 6, true) / 100,
        mhz: p.getUint16(o + 8, true),
        gain: p.getUint8(o + 10),
        clips: p.getUint8(o + 11),
        flags: f,
      });
    }
    this.clock.times(entries).forEach((t, k) => { entries[k].t = t; });
    stats.records++;
    this._emit("record", { seq, cycleUs: p.getUint32(8, true), nodeMode: !!(flags & REC_NODE_MODE),
                           settingsChanged: !!(flags & REC_SETTINGS_CHANGED), entries });
  }

  _count(seq, drops) {
    const stats = this.stats;
    // The C5's drop counter only ever rises while it runs: if it fell, the C5
    // restarted and what came before is stale. Count afresh from here.
    const restarted = this._dropsBase !== null && drops < this._dropsRaw;
    if (restarted && !this._settling()) this._emit("restart");
    if (this._dropsBase === null || restarted || this._settling()) {
      this._dropsBase = drops;
      this._lastSeq = -1;
    }
    this._dropsRaw = drops;
    stats.drops = drops - this._dropsBase;
    if (this._lastSeq >= 0) {
      const run = ((seq - this._lastSeq) & 0xFFFF) - 1;
      if (run > 0) { stats.lost += run; stats.maxRun = Math.max(stats.maxRun, run); }
    }
    this._lastSeq = seq;
  }
}
