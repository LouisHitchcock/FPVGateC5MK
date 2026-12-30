# Refactor handoff (temporary: delete before merging)

For the next reviewer, human or AI. Branch `refactor`, cut from `main` at 6639ef8.

**Runs on hardware: one XIAO ESP32-C5 (`c5mkaio`), see "Bench results". No other board, RF source or S3 has been tried.**

## Start-up faults (in `main` too)

Found on a XIAO ESP32-C5 (rev 1.0, `c5mkaio`), both worked around in `multipilot/src/early_boot.cpp`:

1. **Crash on the first boot after a USB reset**, then a restart that works. `main` did it 10 times out of 10, unseen because
   there is no console. The bootloader hands over at 80 MHz taken from the 240 MHz PLL; code read from flash then sometimes
   arrives 6 bits out of place. Whether it hits depends on where the linker put the start-up code: about half the layouts tried.
   Running from the crystal until IDF selects 240 MHz cured all 5 layouts that crashed (first tried as a wrapper around
   `pmu_init`; the final one sits a step earlier, at `esp_rtc_init`, and booted in all 4 builds tried).
   Waiting, invalidating the cache, resetting the modem or bypassing the root clock gating did not cure it.
2. **Hang in the ROM at the next USB reset after a clean boot**, out of reach of esptool until a replug with BOOT held. IDF
   stops the UART0 clock when the console is not on UART0 (espressif/esp-idf issue 18089). Fault 1 hid this in `main`: the
   restart after the crash skips that step. The first build of this branch booted cleanly, so it hung.

A build without the second workaround hung at every USB reset. With both, 27 USB resets in a row each gave one clean boot
(12 on a watchdog build, 15 on the project build). Power-on resets were not counted. Why the PLL state corrupts fetches is not
known; the cure was found by comparing registers between a bad boot and a good one. Worth reporting to Espressif.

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
| `early_boot.cpp` | workarounds for the two start-up faults above |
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

## Bench results

XIAO ESP32-C5 on a Raspberry Pi over USB, nothing transmitting:

| | main | refactor |
|---|---|---|
| node scan, us per visit | 121.0 | 120.8 |
| hop / direct dump / meter, us | 398.5 / 54.9 / 420.5 | 398.6 / 55.0 / 422.3 |
| USB scan cycle, us average | 943 | 943 |
| failed captures, `sramtest` words changed | 0, 0 | 0, 0 |

- Radio registers (`regs`) are identical. Both versions drop about 420 to 550 records in one gap of 0.4 to 0.5 s when a
  recording starts.
- Bad console input (`capture` with only spaces, `gain 3x`, `cmp 0` and others) prints the usage and the firmware carries on.
- RotorHazard's Python interface: 8 nodes found, tuned and read back, 300 lap-stat reads with none failed. A Rust RotorHazard
  server also finds all 8.

## Checks run

- `bash test/run.sh`, and the four browser suites with Node 24: all pass. New: `test_args.cpp`, `test_c5_link.mjs`, an `H` length case.
- `test/run_linux_usb.sh` and `test_rh_usb.py` with RotorHazard's Python source on a Raspberry Pi: 6 of 6 each, on `main` and here.
- Builds: `c5zero`, `c5mkaio`, `xiaoc5`, `c5zero_gpio11_12`, `c5mkaio_rhuart`, both `BENCH_` options together, and a custom-pin port.
- `package_release.mjs 1.3.1` accepts the four release images (run in a scratch copy).
- Against `main`: version strings and generated sdkconfigs identical. `NodeRadio` hop and measure have the same instruction
  counts; `dump`, `meter`, `radio`, `node::Core::step` and `scanCycle` have the same instruction (mnemonic) sequence. Flash is about 4 KB smaller.

| BSS headroom, bytes | main | refactor |
|---|---|---|
| c5zero | 2528 | 2216 |
| c5zero_gpio11_12 | 2752 | 2464 |
| c5mkaio | 6672 | 6368 |
| c5mkaio_rhuart | 6400 | 6128 |
| xiaoc5 | 6432 | 6144 |

- `capture_web.mjs` in headless Chrome: every page and size passes. A scratch script also drove the real dashboard, timer
  and VTX pages against a fake Web Serial C5: connect, 1000 records/s with none lost, capture, CSV, unplug, replug, disconnect.

## Not checked

- On hardware: any real video signal or lap, the UART link, an update from the S3, the LED, the antenna switch, the C5-Zero,
  RotorHazard over UART, and the RotorHazard retry after failed captures (tested on the PC only).
- WebUSB on Android. README screenshots and GIFs were not regenerated (the pages look the same).

Suggested bench order: repeated USB resets on a C5-Zero, a lap with a real transmitter, RH over USB with a replug, one S3 update and rollback, then the timer page with an unplug mid-session.

## Left alone, worth a decision

- **C5-Zero has about 2.2 KB of static RAM left** before the capture bank; the docs said 9 KB. The next feature may not link.
- `c5zero_gpio11_12` is a C5-Zero but never drives the antenna switch on GPIO26 and has no `ant` command. If that is an
  oversight, set `ant` to 1 for `c5zero1112` in the board table; it needs a board to check.
- CONTRIBUTING asks for an issue before a broad refactor. Upstream PR 15 edits `node.cpp`, `link.*` and `test_link.cpp`, so it will conflict.
- `release/SOURCE_MANIFEST.json` still names `sdkconfig.c5mkaio.defaults`: it records a past release and was not touched.
