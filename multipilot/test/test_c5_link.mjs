// The browser's link to the C5 (web/c5mk-link.js): its clock, framing
// and unplugging. Run: node --test test/test_c5_link.mjs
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
{ // The first record, with a reading FPVGate stopped updating 50 minutes ago.
  const c = new ChipClock(), stale = { mhz: 5700, us: 1e6 };
  assert.deepEqual(c.times([stale, { mhz: 5800, us: 3000e6 }], 0), [1, 3000]);
  assert.deepEqual(c.times([{ mhz: 5658, us: 3000.02e6 }, stale], 20).map(t => +t.toFixed(3)), [3000.02, 1]);
}
{ // Reopened without a restart, with readings queued since the unplug.
  const c = new ChipClock();
  one(c, 100e6, 0);
  c.reopened();
  for (let s = 101; s <= 110; s++) one(c, s * 1e6, 10000);
  near(one(c, 111e6, 11000), 111, 1e-6, "queued");
  near(one(c, 112e6, 12000), 112, 1e-6, "queued");
}
{ // Restarted, but up again for longer than it had been: known once any queue has drained.
  const c = new ChipClock();
  one(c, 5e6, 0);
  c.reopened();
  one(c, 60e6, 100e3);
  near(one(c, 61e6, 101e3), 106, 1e-6, "long restart");
  near(one(c, 62e6, 102e3), 107, 1e-6);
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
  constructor() { this.wrote = ""; }
  getInfo() { return { usbVendorId: 0x303A, usbProductId: 0x1001 }; }
  async open() {
    this.closed = false;
    this.readable = new ReadableStream({ start: c => { this.source = c; } });
    this.writable = new WritableStream({ write: b => { this.wrote += new TextDecoder().decode(b); } });
  }
  async setSignals(s) { assert.deepEqual(s, { dataTerminalReady: false, requestToSend: false }); }
  async close() {
    assert.ok(!this.readable.locked && !this.writable.locked, "closed with a stream locked");
    this.closed = true;
  }
  give(...chunks) { for (const c of chunks) this.source.enqueue(c); }
}
const tick = (ms = 0) => new Promise(r => setTimeout(r, ms));
const port = new FakePort(), serial = new EventTarget();
serial.getPorts = async () => [port];
serial.requestPort = async () => port;
Object.defineProperty(globalThis, "navigator", { value: { serial, userAgent: "" }, configurable: true });
const unplug = p => { const e = new Event("disconnect"); Object.defineProperty(e, "target", { value: p }); serial.dispatchEvent(e); };

const link = new C5Link(), records = [];
link.addEventListener("record", e => records.push(e.detail));
link.watch();
await link.connect();
assert.equal(port.wrote, "status\n");
link._settleUntil = 0;
port.give(record(1), record(2), record(5, { entries: [{ us: 20e6, mhz: 5658 }] }));
await tick();
assert.equal(records.length, 3);
assert.deepEqual(link.stats, { lost: 2, crc: 0, records: 3 });
assert.equal(records[0].entries[0].t, 0.001);

// Another device unplugged is none of our business; ours is.
unplug(new FakePort());
await tick();
assert.equal(link.connected, true);
unplug(port);
await tick();
assert.equal(link.connected, false);
assert.ok(port.closed);

// Reopened after a restart: times carry on.
const before = records.at(-1).entries[0].t, count = records.length;
await link.autoConnect();
port.give(record(1, { entries: [{ us: 5, mhz: 5658 }] }));
await tick();
assert.equal(records.length, count + 1);
assert.ok(records.at(-1).entries[0].t >= before);
await link.disconnect();

// The same over WebUSB, where the event names the device.
const device = { vendorId: 0x303A, productId: 0x1001, close: async () => {} };
const usb = new EventTarget();
Object.defineProperty(globalThis, "navigator", { value: { usb, userAgent: "" }, configurable: true });
const phone = new C5Link();
phone.watch();
phone.port = { device, close: async () => {} };
phone.connected = true;
usb.dispatchEvent(Object.assign(new Event("disconnect"), { device: { vendorId: 1, productId: 1 } }));
await tick();
assert.equal(phone.connected, true);
usb.dispatchEvent(Object.assign(new Event("disconnect"), { device }));
await tick();
assert.equal(phone.connected, false);
console.log("C5 link: clock, framing and losing the receiver passed");
