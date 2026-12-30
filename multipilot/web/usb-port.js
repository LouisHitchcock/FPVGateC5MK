// The browser's way to the C5's USB port, with one SerialPort-shaped API:
//   - Web Serial (Chrome, Edge, Opera, Firefox on desktop).
//   - WebUSB, talking CDC-ACM to the C5's USB Serial/JTAG port directly, where
//     there's no Web Serial (Chrome on Android). Not tested on a phone yet.
// Bytes only: c5mk-link.js has the framing and the records.

const ESPRESSIF = { vendorId: 0x303A, productId: 0x1001 };
const isC5 = d => d.vendorId === ESPRESSIF.vendorId && d.productId === ESPRESSIF.productId;

// Which way this browser can reach the C5, or null.
// Chrome 138+ on Android exposes navigator.serial for Bluetooth RFCOMM only,
// not wired USB serial, so prefer WebUSB on Android when available.
export function transportKind() {
  const android = navigator.userAgentData?.platform === "Android"
    || /Android/i.test(navigator.userAgent || "");
  if (android && navigator.usb) return "usb";
  if (navigator.serial) return "serial";
  if (navigator.usb) return "usb";
  return null;
}

// Why this browser can't reach a C5, for the user; null if it can.
export function receiverProblem() {
  if (transportKind()) return null;
  if (!window.isSecureContext) return "USB only works on secure pages: open the https:// address.";
  if (/iPhone|iPad|iPod/.test(navigator.userAgent)) return "iPhones and iPads can't connect to USB devices from a browser. Use an Android phone or a computer.";
  return "This browser can't talk to USB devices. Use Chrome on Android, or Chrome, Edge or Firefox on a computer.";
}

// The C5's USB Serial/JTAG port is a standard CDC-ACM serial port. On Android
// nothing claims it, so WebUSB can drive it directly.
export class UsbSerialPort {
  constructor(device) {
    this.device = device;
    this.writable = { getWriter: () => ({ write: bytes => device.transferOut(this.epOut, bytes), releaseLock() {} }) };
    this.readable = { getReader: () => {
      let cancelled = false;
      return {
        read: async () => {
          if (cancelled) return { done: true };
          const value = await this.read();
          return { value, done: cancelled };
        },
        cancel: async () => { cancelled = true; await this.close(); },
        releaseLock() {},
      };
    } };
  }

  async open() {
    try { await this.claim(); }
    catch (error) { await this.close(); throw error; }
  }

  async claim() {
    const d = this.device;
    await d.open();
    if (!d.configuration) await d.selectConfiguration(1);
    let ctrl = null, data = null;
    for (const itf of d.configuration.interfaces) {
      const a = itf.alternates[0];
      if (a.interfaceClass === 0x02 && ctrl === null) ctrl = itf.interfaceNumber;
      if (a.interfaceClass === 0x0A && data === null) {
        data = itf.interfaceNumber;
        for (const ep of a.endpoints) {
          if (ep.type !== "bulk") continue;
          if (ep.direction === "in") this.epIn = ep.endpointNumber;
          else this.epOut = ep.endpointNumber;
        }
      }
    }
    if (data === null || this.epIn === undefined || this.epOut === undefined) throw new Error("no CDC data interface on this device");
    if (ctrl !== null) await d.claimInterface(ctrl);
    await d.claimInterface(data);
    // 115200 8N1 (ignored by the C5, but some stacks want it), then DTR and RTS
    // low so the C5 isn't reset.
    const setup = { requestType: "class", recipient: "interface", value: 0, index: ctrl ?? 0 };
    const coding = new Uint8Array([0x00, 0xC2, 0x01, 0x00, 0, 0, 8]);
    await d.controlTransferOut({ ...setup, request: 0x20 }, coding).catch(() => {});
    await d.controlTransferOut({ ...setup, request: 0x22 }).catch(() => {});
  }

  async read() {
    const r = await this.device.transferIn(this.epIn, 16384);
    // A stalled endpoint answers at once, every time, until it's cleared.
    if (r.status === "stall") await this.device.clearHalt("in", this.epIn);
    if (r.status !== "ok" || !r.data) return new Uint8Array(0);
    return new Uint8Array(r.data.buffer, r.data.byteOffset, r.data.byteLength);
  }

  async setSignals() {}   // open() already sets DTR and RTS low
  async close() { try { await this.device.close(); } catch (e) {} }
  getInfo() { return { usbVendorId: this.device.vendorId, usbProductId: this.device.productId }; }
}

// Asks the user to pick the C5. Throws if they close the picker.
export async function requestReceiver() {
  if (transportKind() === "serial")
    return navigator.serial.requestPort({ filters: [{ usbVendorId: ESPRESSIF.vendorId, usbProductId: ESPRESSIF.productId }] });
  return new UsbSerialPort(await navigator.usb.requestDevice({ filters: [ESPRESSIF] }));
}

// The C5s this browser has already been allowed to use.
export async function knownReceivers() {
  const kind = transportKind();
  if (kind === "serial") return (await navigator.serial.getPorts()).filter(p => p.getInfo().usbVendorId === ESPRESSIF.vendorId);
  if (kind !== "usb") return [];
  return (await navigator.usb.getDevices()).filter(isC5).map(d => new UsbSerialPort(d));
}

// Calls back with the port of an allowed C5 that is plugged in, or of any
// device unplugged: see samePort().
export function watchReceivers(onConnect, onDisconnect) {
  const kind = transportKind();
  if (kind === "serial") {
    navigator.serial.addEventListener("connect", e => onConnect(e.target));
    navigator.serial.addEventListener("disconnect", e => onDisconnect(e.target));
  } else if (kind === "usb") {
    navigator.usb.addEventListener("connect", e => { if (isC5(e.device)) onConnect(new UsbSerialPort(e.device)); });
    navigator.usb.addEventListener("disconnect", e => onDisconnect({ device: e.device }));
  }
}

export const samePort = (a, b) => a === b || (!!a?.device && a.device === b?.device);
