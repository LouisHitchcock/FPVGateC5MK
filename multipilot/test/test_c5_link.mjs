// The browser's link to the C5 (web/c5mk-link.js): its clock, framing, counters
// and reconnecting. Run: node --test test/test_c5_link.mjs
import assert from "node:assert/strict";
import { ChipClock, C5Link, crc16x25, channelName } from "../web/c5mk-link.js";

const near = (a, b, tol, what) => assert.ok(Math.abs(a - b) <= tol, `${what ?? ""} ${a} not within ${tol} of ${b}`);
const one = (clock, us, ms) => clock.times([{ mhz: 5658, us: us >>> 0 }], ms)[0];

// ---- the clock -------------------------------------------------------------------
{
  const c = new ChipClock();
  assert.equal(c.now(0), null);
  assert.equal(one(c, 5e6, 0), 5);
  near(one(c, 5.001e6, 1), 5.001, 1e-9);
  near(c.now(501), 5.501, 1e-9);
}
{ // Across the 32-bit wrap, with an entry measured just before it arriving after.
  const c = new ChipClock();
  one(c, 2 ** 32 - 1000, 0);
  const [a, b] = c.times([{ mhz: 1, us: 500 }, { mhz: 2, us: 2 ** 32 - 200 }], 2);
  near(a, (2 ** 32 + 500) / 1e6, 1e-6);
  near(b, (2 ** 32 - 200) / 1e6, 1e-6);
  near(one(c, 1500, 3), (2 ** 32 + 1500) / 1e6, 1e-6);
}
{ // FPVGate's view repeats old readings: they keep their time however old they get.
  const c = new ChipClock();
  const stale = { mhz: 5695, us: 1e6 };
  let us = 2e6, last = 0;
  for (let ms = 0; ms < 3 * 3600e3; ms += 10000, us += 10e6) {
    const [t, s] = c.times([{ mhz: 5658, us: us >>> 0 }, stale], ms);
    near(s, 1, 1e-6, "stale");
    near(t, us / 1e6, 1e-3, "live");
    assert.ok(t > last);
    last = t;
  }
}
for (const uptime of [20, 40 * 60, 70 * 60]) { // Unplugged and replugged: starts again from zero.
  const c = new ChipClock();
  one(c, uptime * 1e6, 0);
  c.reopened();
  near(one(c, 1.5e6, 8000), uptime + 8, 1e-6, "restart");
  near(one(c, 1.501e6, 8001), uptime + 8.001, 1e-6);
}
{ // Reopened without a restart: the C5's own clock still counts.
  const c = new ChipClock();
  one(c, 100e6, 0);
  c.reopened();
  near(one(c, 105.2e6, 5300), 105.2, 1e-6);
}
{ // Restarted with the port still open.
  const c = new ChipClock();
  one(c, 100e6, 0);
  near(one(c, 0.8e6, 1200), 101.2, 1e-6);
}
{ // The page was held up, then got everything at once: no jump.
  const c = new ChipClock();
  one(c, 100e6, 0);
  for (let k = 1; k <= 20; k++) near(one(c, 100e6 + k * 1e6, 20000 + k * 1e-3), 100 + k, 1e-6);
}

// ---- framing and counters ----------------------------------------------------------
// The CRC is CRC-16/X-25, whose check value is 0x906E.
assert.equal(crc16x25(new TextEncoder().encode("123456789"), 0, 9), 0x906E);
assert.equal(channelName(5880), "R7");
assert.equal(channelName(5700), "5700");

function frame(type, payload) {
  const b = new Uint8Array(payload.length + 7);
  b.set([0xA5, 0x5A, type.charCodeAt(0), payload.length & 255, payload.length >> 8]);
  b.set(payload, 5);
  const crc = crc16x25(b, 2, 5 + payload.length);
  b.set([crc & 255, crc >> 8], 5 + payload.length);
  return b;
}
function record(seq, { drops = 0, flags = 0, entries = [{ us: 1000 * seq, mhz: 5658 }] } = {}) {
  const v = new DataView(new ArrayBuffer(12 + 14 * entries.length));
  v.setUint16(0, seq, true); v.setUint8(2, entries.length); v.setUint8(3, flags);
  v.setUint32(4, drops, true); v.setUint32(8, 1020, true);
  entries.forEach((e, k) => {
    const o = 12 + 14 * k;
    v.setUint32(o, e.us, true); v.setInt16(o + 4, 1234, true); v.setInt16(o + 6, -250, true);
    v.setUint16(o + 8, e.mhz, true); v.setUint8(o + 10, 30); v.setUint8(o + 12, e.flags ?? 0);
  });
  return frame("R", new Uint8Array(v.buffer));
}

// A serial port the test feeds, and the browser API around it.
class FakePort {
  constructor() { this.wrote = ""; this.opens = 0; this.locked = 0; }
  getInfo() { return { usbVendorId: 0x303A, usbProductId: 0x1001 }; }
  async open() {
    this.opens++;
    this.ended = new Promise(r => { this.end = r; });
    this.queue = []; this.wake = () => {};
    this.readable = { getReader: () => (this.locked++, {
      read: async () => {
        while (!this.queue.length) {
          const how = await Promise.race([this.ended, new Promise(r => { this.wake = r; })]);
          if (how instanceof Error) throw how;
          if (how === "cancel") return { done: true };
        }
        return { value: this.queue.shift(), done: false };
      },
      cancel: async () => this.end("cancel"),
      releaseLock: () => { this.locked--; },
    }) };
    this.writable = { getWriter: () => (this.locked++, {
      write: async b => { this.wrote += new TextDecoder().decode(b); },
      releaseLock: () => { this.locked--; },
    }) };
  }
  async setSignals(s) { assert.deepEqual(s, { dataTerminalReady: false, requestToSend: false }); }
  async close() { assert.equal(this.locked, 0, "closed with a stream locked"); this.closed = true; }
  give(...chunks) { this.queue.push(...chunks); this.wake(); }
}
const tick = (ms = 0) => new Promise(r => setTimeout(r, ms));
const port = new FakePort(), serial = new EventTarget();
serial.getPorts = async () => [port];
serial.requestPort = async () => port;
Object.defineProperty(globalThis, "navigator", { value: { serial, userAgent: "" }, configurable: true });
const unplug = p => { const e = new Event("disconnect"); Object.defineProperty(e, "target", { value: p }); serial.dispatchEvent(e); };

const link = new C5Link(), got = { state: [], record: [], text: [], capture: [], restart: [], sent: [] };
for (const type of Object.keys(got)) link.addEventListener(type, e => got[type].push(e.detail));
link.watch();
// Two attempts at once open the port once.
await Promise.all([link.connect(), link.autoConnect()]);
assert.equal(port.opens, 1);
assert.equal(link.connected, true);
assert.equal(port.wrote, "status\n");
assert.deepEqual(got.sent, ["status"]);
link._settleUntil = 0;

const bytes = [...record(1), ...record(2), 1, 2, 0xA5, ...record(5), ...frame("T", new TextEncoder().encode("hi\n"))];
for (let i = 0; i < bytes.length; i += 7) port.give(Uint8Array.from(bytes.slice(i, i + 7)));
await tick();
assert.equal(got.record.length, 3);
assert.deepEqual(got.text, ["hi\n"]);
assert.deepEqual(link.stats, { lost: 2, crc: 0, records: 3, drops: 0, bytes: bytes.length, maxRun: 2 });
assert.deepEqual(got.record[0].entries, [{ t: 0.001, us: 1000, raw: 12.34, filt: -2.5, mhz: 5658, gain: 30, clips: 0, flags: 0 }]);
assert.deepEqual([got.record[0].seq, got.record[0].cycleUs, got.record[0].nodeMode, got.record[0].settingsChanged], [1, 1020, false, false]);

const bad = record(6); bad[10] ^= 1;
port.give(bad, record(7, { drops: 3, flags: 3, entries: [{ us: 7000, mhz: 5658, flags: 1 }] }), frame("C", new Uint8Array([9, 8])));
await tick();
assert.equal(link.stats.crc, 1);
assert.equal(link.stats.drops, 3);
assert.ok(Number.isNaN(got.record.at(-1).entries[0].raw));
assert.ok(got.record.at(-1).nodeMode && got.record.at(-1).settingsChanged);
assert.equal(got.capture[0].getUint8(1), 8);

// The C5's drop count fell: it restarted, and the sequence starts again.
const lost = link.stats.lost;
port.give(record(0));
await tick();
assert.equal(got.restart.length, 1);
assert.equal(link.stats.lost, lost);

// Another device unplugged is none of our business; ours is.
unplug(new FakePort());
await tick();
assert.equal(link.connected, true);
unplug(port);
await tick();
assert.equal(link.connected, false);
assert.ok(port.closed);
assert.equal(got.state.at(-1).phase, "lost");
await link.send("nobody listens");

// Reopened after a restart: times carry on.
const before = got.record.at(-1).entries[0].t;
await link.autoConnect();
port.give(record(1, { entries: [{ us: 5, mhz: 5658 }] }));
await tick();
assert.ok(got.record.at(-1).entries[0].t >= before);

// A read error ends the connection once, with the reason.
const states = got.state.length;
port.end(new Error("device gone"));
await tick(5);
assert.deepEqual(got.state.slice(states).map(s => [s.phase, s.error]), [["lost", "device gone"]]);

// Disconnect stays disconnected until connect().
await link.connect();
await link.disconnect();
assert.equal(got.state.at(-1).phase, "closed");
assert.equal(await link.autoConnect(), false);

// A port that won't open says why, and leaves nothing half open.
port.open = async () => { throw new Error("Failed to open serial port."); };
assert.equal(await link.connect(), false);
assert.equal(got.state.at(-1).phase, "failed");
assert.match(got.state.at(-1).text, /in use/);
assert.equal(link.connected, false);
console.log("C5 link: clock, framing, counters, connecting and losing the receiver passed");
