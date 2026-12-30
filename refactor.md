# Refactor handoff (temporary: delete before merging)

For the next reviewer, human or AI. Branch `refactor`, cut from `main` at 6639ef8.

**Do not merge yet: the refactor has not run on hardware.** On a XIAO ESP32-C5 (`c5mkaio`, esptool verified every hash),
`main` ran normally: 121 us per visit, about 1031 scans a second, no failed captures. After flashing this branch the C5
never answered over USB. esptool cannot reach its ROM either, also after a USB re-enumeration and with all the Pi's USB
ports switched off and on. A hung application should not block the ROM, so the cause is open: firmware, or a wedged board.
Next: recover it by holding BOOT while plugging in, flash `main`, then this branch again.
Everything below is from builds, PC tests and a simulated receiver.

## What changed

**Settings in one place**
- `multipilot/src/config.h`: tunable range, slots, Raceband, gain, filter, scan and RSSI scale defaults, link baud, RH median.
- `multipilot/CMakeLists.txt`: the version, and one table of boards (link pins, LED, antenna switch, UART0 console).
  A `platformio.ini` env now only passes `-DNODE_BOARD`. Passing pins or `C5MK_VERSION` by hand still works.
- `sdkconfig.noconsole.defaults` (4 lines) goes on top of `sdkconfig.defaults`; it replaces `sdkconfig.c5mkaio.defaults`, a full copy.
- `host/c5host` keeps its own constants on purpose: it is shipped alone.

**Firmware**: `main.cpp` (890 lines) and `node.cpp` (965) were split.

| File | Holds |
|---|---|
| `main.cpp` | start-up and the scan task's loop |
| `scanner.*` | radio settings, a pilot visit, the USB scan cycle, the node's radio port |
| `console.*`, `args.h` | command table and argument reading |
| `bench.*` | timing, capture and RF research commands |
| `node.*` | who has the radio: host, RotorHazard (USB or UART) or nobody |
| `uart_link.*` | link UART driver, pads, counters, pad bench commands |
| `ota_port.*`, `health.*`, `node_view.*`, `store.*`, `antenna.*` | image writing, H data, USB view, NVS, C5-Zero antenna |

`NODE_RH_UART` is one constant now rather than twelve `#if` blocks; the UART side is always compiled, and dropped by the
optimiser when it is off.

**Web**: the dashboard had its own copy of the framing, CRC, record decoding, clock, band tables and connection code.
All three pages now use `C5Link` (`c5mk-link.js`) over `usb-port.js` (was `dashboard-transport.js` plus `UsbCdc`).
The dashboard's script is an ES module, so it no longer renders from `file://`; it could not connect from there before either.

## Bugs fixed

1. **Browser timer: wrong laps after an unplug.** The C5's clock restarts with its power. Reproduced on the old page: a
   lap of -37.60 s, kept as the best. `ChipClock` carries time across a restart, a 71.6 minute wrap, and old repeated entries.
2. RotorHazard: after 40 failed captures in a row every seat stayed dead until a replug. The scan is now retried every 2 s.
3. Console: `capture`, `hopprof`, `hopspikes` or `node map` followed only by spaces dereferenced null.
4. `H` reply: long values were cut short but still carried a valid checksum. It is now not sent if it doesn't fit.
5. While RH had USB, bytes from the host UART were left queued and handled when it ended. They are now read and dropped.
6. Pages: unplugging any other permitted USB device dropped the C5; a stalled WebUSB endpoint was polled in a tight loop;
   damaged stored settings broke the timer page; stop then start during a countdown ran two; a CSV changed columns
   if the channels changed while recording (it is now saved at that point).

## Deliberate behaviour changes

- Console numbers must be whole and valid: `gain 3x` is refused, not read as 3. A command missing its argument prints its usage.
- `node map` needs both values. `cmp` refuses a count outside 1-1000 instead of using 100.
- `node diag` ends its `image=` line with `rhRetries=`.

## Checks run

- `bash test/run.sh`, and the four browser suites with Node 24: all pass. New: `test_args.cpp`, `test_c5_link.mjs`, an `H` length case.
- `test/run_linux_usb.sh` and `test_rh_usb.py` with RotorHazard's Python source on a Raspberry Pi: 6 of 6 each, on `main` and here.
- Builds: `c5zero`, `c5mkaio`, `xiaoc5`, `c5zero_gpio11_12`, `c5mkaio_rhuart`, both `BENCH_` options together, and a custom-pin port.
- `package_release.mjs 1.3.1` accepts the four release images (run in a scratch copy).
- Against `main`: version strings and generated sdkconfigs identical. `NodeRadio` hop and measure have the same instruction
  counts; `dump`, `meter`, `radio`, `node::Core::step` and `scanCycle` have the same instruction (mnemonic) sequence. Flash is about 4 KB smaller.

| BSS headroom, bytes | main | refactor |
|---|---|---|
| c5zero | 2528 | 2472 |
| c5zero_gpio11_12 | 2752 | 2720 |
| c5mkaio | 6672 | 6624 |
| c5mkaio_rhuart | 6400 | 6384 |
| xiaoc5 | 6432 | 6400 |

- `capture_web.mjs` in headless Chrome: every page and size passes. A scratch script also drove the real dashboard, timer
  and VTX pages against a fake Web Serial C5: connect, 1000 records/s with none lost, capture, CSV, unplug, replug, disconnect.

## Not checked

- Any hardware: RF, scan rate, USB, UART, RH discovery, an update over the link, the LED or the antenna switch.
- WebUSB on Android. README screenshots and GIFs were not regenerated (the pages look the same).

Suggested bench order: `status` and `timer` on each board, `nodeprof` with 8 pilots against `main`, RH over USB with a replug,
one S3 update and rollback, then the timer page with an unplug mid-session.

## Left alone, worth a decision

- **C5-Zero has about 2.4 KB of static RAM left** before the capture bank; the docs said 9 KB. The next feature may not link.
- `c5zero_gpio11_12` is a C5-Zero but never drives the antenna switch on GPIO26 and has no `ant` command. If that is an
  oversight, set `ant` to 1 for `c5zero1112` in the board table; it needs a board to check.
- CONTRIBUTING asks for an issue before a broad refactor. Upstream PR 15 edits `node.cpp`, `link.*` and `test_link.cpp`, so it will conflict.
- `release/SOURCE_MANIFEST.json` still names `sdkconfig.c5mkaio.defaults`: it records a past release and was not touched.
