# C5MK development

## Set up and build

Use Git, Python and PlatformIO Core. Core 6.1.18 is a starting version for this project. From the repository root:

```sh
python -m pip install platformio==6.1.18
cd multipilot
python -m platformio run -e c5zero
```

Use PowerShell or cmd for PlatformIO on Windows. Use Git Bash for the portable test script. The firmware pulls its pinned ESP-IDF 5.5.1 toolchain through [platformio.ini](../multipilot/platformio.ini). The portable tests need Bash and GNU C++ with C++14 support, plus Node.js and Python for the browser and estimator checks. See [testing](TESTING.md) for the Linux PTY integration dependencies.

| Environment | Receiver |
| --- | --- |
| `c5zero` | Waveshare ESP32-C5-Zero |
| `c5mkaio` | Production C5MK AIO variant, XIAO C5 link on D6/D7 |
| `xiaoc5` | Legacy XIAO ESP32-C5 link on D4/D5 |

Running without `-e` selects all three defaults. The median environments are inherited development aliases. `c5zero_gpio11_12` is a diagnostic pin variant. Board identity also selects compatible update images. The host example is a separate project. Run `python -m platformio run` from [host/examples/esp32s3](../host/examples/esp32s3).

## Flash and debug

From `multipilot/`, select your actual env and port. For example, on Windows with a C5-Zero on COM3:

```sh
python -m platformio run -e c5zero -t upload --upload-port COM3
python -m platformio device monitor -e c5zero --port COM3
```

Close the dashboard, RotorHazard and any monitor holding the serial port before upload. Use BOOT during connection if needed. Review the [integration guide](INTEGRATION_GUIDE.md) and board-specific notes in [the release you are using](https://github.com/LouisHitchcock/FPVGateC5MK/releases) for recovery images and partition instructions. Gate-linked OTA sends only the correctly identified application to a compatible receiver. Treat the receiver USB port and the S3 port separately.

For diagnostics, install `pyserial` using `python -m pip install pyserial` and use [mp.py](../multipilot/tools/mp.py). From `multipilot/`, `python tools/mp.py --port COM3 cmd "status"` sends a status query. See [console commands and radio ownership](SCAN_ENGINE.md#usb-console) before running capture diagnostics against an attached host. If a build fails the [SRAM check](../multipilot/check_sram.py), inspect the link map and pinned framework rather than bypassing the check. An upload timeout often warrants checking port ownership and BOOT mode first.

## Testing

From `multipilot/`:

```sh
bash test/run.sh
node --test test/test_usb_port.mjs test/test_c5_link.mjs test/test_rssi_graph.mjs test/test_spectrum.mjs
```

The portable suite uses the real protocol and timing code with simulated transport, synthetic meter signals and hardware stubs. See [testing and validation](TESTING.md) for recorded-data replay, Linux serial integration and bench checks. Explicitly record when a suite skips Node or Python.

For browser asset work, run `python -m http.server --bind 127.0.0.1 --directory web 8000` from `multipilot/` and open `http://127.0.0.1:8000/`. Serving the files gives you the only UI source tree and basic layout. To reproduce the simulated screenshots from the repository root, see the usage header in [capture_web.mjs](../multipilot/tools/capture_web.mjs). It requires Chrome or Chromium, uses deterministic synthetic RSSI and writes screenshots into the repository. Use a scratch worktree for capture experiments.

Build all board variants for receiver changes. Bench changes that affect sampling, RF, the update path or connection ownership on the applicable C5 and host. Confirm version, link mode, sample rate and continuity, and record gaps and resets with the results.
