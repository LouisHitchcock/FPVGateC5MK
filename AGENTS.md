# C5MK: Agent Development Instructions

C5MK is the ESP32-C5 multi-pilot receiver firmware, portable UART host library, direct USB RotorHazard node, and standalone browser tools. Host-side race management, lap history, and the FPVGate embedded web UI live in the separate [FPVGate](https://github.com/LouisHitchcock/FPVGate) repository.

Authoritative guides: [Architecture](docs/ARCHITECTURE.md) | [Development](docs/DEVELOPMENT.md) | [Testing](docs/TESTING.md) | [Contributing](CONTRIBUTING.md)

## Repository map

- `multipilot/src/`: ESP32-C5 receiver firmware, scan engine, radio control, UART link, and USB RotorHazard mode.
- `multipilot/web/`: Standalone browser dashboard, timer, and spectrum tools. All pages reach the C5 through `c5mk-link.js` (records, clock, connection) and `usb-port.js` (Web Serial or WebUSB).
- `multipilot/test/`: Portable C++14 host/protocol tests (`run.sh`), browser tests (`test_*.mjs`), and Linux PTY RotorHazard harness (`run_linux_usb.sh`).
- `multipilot/tools/`: CLI diagnostics (`mp.py`) and browser screenshot harness (`capture_web.mjs`).
- `host/c5host/` and `host/examples/esp32s3/`: Portable UART host reference library and ESP32-S3 example.

## Verified build and test commands

Firmware builds and test runners execute from `multipilot/` (not the repository root):

```sh
cd multipilot

# Build receiver targets (includes link-time SRAM placement check)
python -m platformio run -e c5zero -e c5mkaio -e xiaoc5

# Portable C++14 firmware/host/protocol suite (needs GNU C++14, Bash, Node, Python)
bash test/run.sh

# Standalone browser transport, graph, and spectrum tests (run separately from test/run.sh)
node --test test/test_usb_port.mjs test/test_c5_link.mjs test/test_rssi_graph.mjs test/test_spectrum.mjs
```

The ESP32-S3 host example is a separate PlatformIO project under `host/examples/esp32s3/`.

## Hard constraints and common mistakes

- **Run from `multipilot/`:** PlatformIO environments and `test/run.sh` live inside `multipilot/`, not the repo root.
- **SRAM, IRAM, and scan timing:** Preserve the scan task's cadence, I/Q SRAM reservation, and IRAM placement. Do not bypass the link-time SRAM check or alter the pinned ESP-IDF platform unless a toolchain change is explicitly in scope.
- **Radio ownership and flash safety:** Respect UART/USB radio ownership and avoid flash writes or heavy diagnostics in the active sample path unless the design provides a safe pause.
- **One place for settings:** Values the modules share are in `src/config.h`; the version and per-board pins, LED and console are in `multipilot/CMakeLists.txt`; an env in `platformio.ini` only names its board. `host/c5host` keeps its own copies because it ships on its own.
- **Config and generated files:** Review `sdkconfig.defaults` and tracked board configs together. Leave `.pio/` build output untracked and preserve release manifests.
- **Wire compatibility and provenance:** Keep [LINK_PROTOCOL.md](docs/LINK_PROTOCOL.md), capture timestamps, 32-bit clock rollover, board identity, and update recovery intact. Extend byte-level fixtures when protocol behaviour changes, and follow [PROVENANCE.md](docs/PROVENANCE.md) for RF changes.
- **Style, comments and docs:** Follow [CONTRIBUTING.md](CONTRIBUTING.md#code-style-comments-and-documentation) and `.editorconfig`. Do not use emojis or em dashes in code, comments or documentation. Write comments that explain why non-obvious code exists rather than restating what it does.

## Pull request expectations

- Target public GitHub `main` unless a maintainer specifies another branch. Keep PRs scoped and avoid reformatting untouched code.
- Update relevant guides and fixtures when behaviour changes.
- Record exact commands run and distinguish software/simulated results from bench evidence (real RF tuning, scan cadence, and physical USB/UART behaviour require hardware verification).
