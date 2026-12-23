# Direct USB to RotorHazard

Firmware `1.2.0` and later exposes eight native RotorHazard serial
nodes over the C5's USB port. It needs no S3, Wi-Fi connection, FPVGate plugin
or split-timer/Sensor Tuning PR. Software tests pass and native USB discovery
has been verified on a Waveshare C5-Zero, with timing reported working in
local RH testing. XIAO USB, multi-pilot RF detection and timing accuracy
against video still need validation.

## Setup

1. Download the firmware for your board from the release, or build from
   `multipilot` with `pio run -e c5zero` or `pio run -e xiaoc5`. Follow
   [release/README.md](../release/README.md) to flash it. The same image supports
   both direct USB and the existing S3/UART connection; no mode-specific flash
   is needed.
2. Connect the C5's native USB port directly to the computer running RH, using
   a data cable. Fit the correct antenna. An S3 must not also control the receiver.
3. In RH, open **Advanced Settings > Hardware > Serial Ports**. Add its port,
   such as `COM5` on Windows or `/dev/ttyACM0` on Linux, and restart RH. A Linux
   `/dev/serial/by-id/` path is preferable when available because port numbers
   can change. The host account needs permission to open the port.
4. RH discovers eight nodes and applies its frequency profile. For Raceband,
   select R1-R8, assign each pilot to the matching seat, and calibrate EnterAt
   and ExitAt in the normal Sensor Tuning panel.
5. Start a race in RH. C5MK detects crossings on the device; RH records laps,
   displays them, announces times and saves results.

This is native serial compatibility, not OS-wide automatic port registration.
The port must be configured once. After unplugging, reconnect the board and
restart RH if its serial connection does not recover. RH's discovery and
reconnection behaviour is unchanged.

Close the C5 web dashboard, `mp.py`, flashing tools and serial monitors first:
only one application can own the port. If the FPVGate plugin is also installed,
do not configure a network gate as additional timing hardware unless you
actually want its extra race seats. The direct C5 does not use the plugin.

## Firmware behaviour

- After a reset the C5 sends nothing on USB until the host sends a byte; the
  dashboard and `mp.py` send a command first, and `mp.py console` stays quiet
  until something is typed. On Linux, opening the port resets the C5 (the
  kernel raises DTR and RTS, then the serial library lowers DTR first), and RH
  reads nothing for 2 s before its revision request. Output sent in that time
  was held by the host's USB serial driver, which clearing the port's input
  does not empty, so RH read scanner data as its revision code, failed, reopened
  the port and reset the C5 again. From 1.2.2 the scanner waits, scanner
  output still queued when RH takes USB is dropped, and the bootloader logs
  only warnings, leaving a few ROM lines that RH clears.
- Boot still opens the existing USB scanner. RH's revision request switches
  USB to its standard binary serial protocol, with eight independent seats. From
  1.2.2 it reports node API 36, RH's newest, so RH no longer shows "Node firmware
  update is available"; 1.2.1 and earlier report 35.
- Discovery starts at R1-R8; RH then applies its saved profile. Turning a seat
  off in RH (RH writes 1111, or 0) stops the C5 scanning it; 1.2.1 and earlier
  kept scanning it. Supported frequencies remain 5180-5917 MHz. After each
  frequency write RH runs API 36's register test, which passes when the seat is
  on a supported frequency.
- RSSI is the existing C5 node-filter output divided by four, clamped to RH's
  valid range 1-254. This does not add Widscan58's 255 ms median filter. Calibrate
  this mode rather than assuming thresholds from a different receiver transfer.
- EnterAt/ExitAt hysteresis and peak-plateau timing run on every successful
  capture. Pass timestamps use the plateau midpoint on the C5 clock, reported
  as milliseconds since the pass. USB polling delay is not added to that age;
  RH applies its own round-trip correction.
- Pass counters wrap at 256, as in RH's node protocol. Only the latest pass per
  seat is retained between host reads; this is not an unbounded event queue.
- RH polls each receiver a few times a second and its live graph adds a point
  about every 200 ms, while the C5 samples each seat about 1000 times a second.
  From 1.2.2 the RSSI the C5 reports to RH is the highest sample of about the
  last 250 ms, so every pass reaches the live graph at its real height; before,
  it was the latest sample, and a short pass could fall between graph points.
  RH's Capture averages this value, so captured levels come out a few counts
  higher than with 1.2.1 (on the safe side). Crossing detection still uses
  every sample.
- For RH's RSSI history (Marshal), each poll also reports one extremum of the
  samples since the previous poll, at its own sample times: the peak if it rose
  further from the extremum reported last than the nadir fell, otherwise the
  nadir. The full 1 kHz trace is not transferred. During a crossing, a poll
  whose samples reach the pass peak always reports that peak, so the history
  holds the first and last samples at the peak level. Marshal's
  recalculation times a lap from those, as the live lap is, so with the same
  EnterAt/ExitAt the two agree to the millisecond. Before this the peak's
  poll often reported a multipath dip instead and recalculated laps were
  tens of ms off (up to 142 ms with slow polls in a simulation against RH
  4.4.0's own client).
- After any frequency change no crossing starts for 100 ms, and NodePeak and
  NodeNadir ignore those samples: the scan restarts with empty filters, and a
  lone settling sample could otherwise blip the crossing flag or count a pass.
- A VTX powering on or changing channel jumps from the noise floor past
  EnterAt in a few ms, and often lights up neighbouring channels for 10-80 ms
  on the way. A quad flying in takes far longer to rise that far. So a
  crossing that starts within 30 ms of leaving the floor, after at least 100 ms
  at the floor (within 16 levels of the seat's nadir), is hidden from RH for
  90 ms and dropped if it ends sooner. One that lasts becomes a normal
  crossing, timed from its peak as usual. A dropped jump is left out of RH's
  RSSI, history and NodePeak too, so its graph doesn't show it; one that lasts
  appears up to 90 ms late, at its own time. The same goes for a jump that
  stays under EnterAt: anything that rises twice the margin off the floor (or
  to EnterAt, if that is lower) that fast and falls back within 90 ms is left
  out.
  `node reject [rise hold quiet margin]` on the console changes the four
  values (`node reject 0` turns it off) until the C5 restarts. On a bench
  recording on 2026-10-16 this dropped 116 of 128 VTX start-up and
  channel-change bursts and no passes.
- A pass ends only once the level has stayed under ExitAt for 300 ms. A quad
  passing a gate in a small room dips under ExitAt and back (multipath); back
  over EnterAt within 300 ms is the same pass, timed at its highest sample, as
  FPVGate's own lap detection does. Rising only to between ExitAt and EnterAt
  doesn't rejoin it. The lap count reaches RH 300 ms after the pass, still
  timed at the peak. A pass already waiting out the 300 ms when the samples
  stop still counts; RH's force-end drops it, as it drops any crossing. In a
  whoop hall with 1-unit ExitAt hysteresis, each pass produced up to five
  extra crossings without this.
  `node detect [merge smooth]` on the console changes it until the C5
  restarts: `node detect 0` ends a pass at the first sample under ExitAt, as
  before. `smooth` (ms, off by default) averages the level over about that
  long before crossing detection and before RH sees it. That steadies a noisy
  trace but lowers passes shorter than it on RH's graph, so try it per venue.
- The crossing flag RH reads stays set for 250 ms after a pass ends. RH reads
  it about every 100 ms and a fast pass can be over EnterAt for less, so
  without this most fast passes never showed as crossings on its graph. Lap
  counts and times are unchanged, and RH's force-end (race start and stop)
  clears it at once.
- Invalid checksums, unsupported frequencies and invalid seat indexes do not
  change settings. Thresholds are 1-254; detection is suspended while EnterAt
  is not higher than ExitAt. Failed captures do not produce timing samples.
- Crossings are cancelled after a sample gap over 100 ms. Stale reads report
  RSSI 1 with no crossing rather than showing the last reading as live.
- USB does not take the radio from an already active S3/UART session. While RH
  owns it, UART commands are ignored and framed scanner output is suppressed.
  From 1.2.2 RH keeps USB until the console asks for it back, however long it
  stays quiet: RH only starts polling once a browser connects, and 1.2.1 and
  earlier released USB after 5 s of silence and could not be reclaimed by RH,
  which then failed with "Error setting WRITE_CURNODE_INDEX" or "Unable to fetch
  revision code". A console command line (`scan on`, `status`, `node`, `help`,
  `regs`, `pilots`, `gain` or `timer`, as sent by the dashboard or `mp.py`) ends
  the RH session and runs. Power-cycle before switching an
  actively S3-controlled receiver to standalone USB.
- Thresholds are held in RAM; RH supplies calibration from its saved profile.
  C5 receiver gain remains the existing stored node gain. USB firmware updating
  through RH's STM32 updater is not advertised; use the normal C5 flash tool.

## Checks

From 1.2.2-rc.3, an unfinished or overflowed USB console line no longer blocks
RH's revision request. Earlier builds could report "Unable to fetch revision
code" repeatedly even after RH restarted. Linux PTY integration tests reproduce
this failure with the original parser and verify discovery after partial input,
overflow and tty echo with the fix. These tests do not validate physical Pi USB
hardware; see [TESTING.md](TESTING.md#linux-serial-integration-no-pi-or-c5-required).

That was not the only cause on a Raspberry Pi. With 1.2.2-rc.3 on a C5-Zero, RH
4.4.0 on a Pi 4 (Raspberry Pi OS Bookworm) still failed discovery: each
connection attempt reset the C5, and the scanner output it then sent arrived
ahead of the revision reply. 1.2.2 on the same setup was found at the first
attempt in all seven server starts (as 1.2.2-rc.4 and as the release image),
with eight seats and no communication errors; see [TESTING.md](TESTING.md#raspberry-pi-discovery).

Run the portable C++ tests with `bash test/run.sh` from `multipilot`.
For integration tests, install RH's dependencies, set `RH_SOURCE` to a standard
RH checkout (4.5.0-beta.1 was tested), and run:

```text
python -m unittest discover -s test -p test_rh_usb.py
```

The integration test feeds RH's actual `serial_node.discover()` and
`RHInterface` through a simulated serial port backed by the compiled C++
endpoint. It checks eight-seat discovery, firmware identification, independent
tuning, disabling a seat, calibration capture and peak-timestamp lap recording.
No live RH server, serial port or gate is contacted.

Local validation on 2026-10-13: 160 USB protocol checks, four integration tests
against stock RH 4.5.0-beta.1, 60 meter checks, 1201 node/UART checks and 48
reference-host checks passed. Both `c5zero` and `xiaoc5` development and 1.2.0
release firmware built successfully; their SRAM guard checks passed.

The Waveshare C5-Zero was subsequently flashed with all written
sections hash-verified. Boot checks reported live captures, and stock RH's
actual serial client discovered API 35 firmware `1.2.0-dev.1`, eight slots,
R1-R8 frequencies and live RSSI 28-31. A local RH server was then switched to
this USB receiver, preserving the R6 pilot assignment and two-minute heat.
The tester reported it working. This does not establish RF rate, gate-pass
accuracy against video, USB reconnection or XIAO behaviour.

Before deploying, use a spare C5 to check discovery, all eight graphs,
frequency/threshold readback, deliberate gate passes, unplug/replug and
switching back to the original S3/UART connection. Compare recorded pass times
against video before making accuracy claims.

## Reference

[Widscan58's RH setup](https://github.com/CapnBry/widscan58/blob/main/docs/RotorHazard.md)
demonstrates this native serial-node approach. C5MK's endpoint is independently
implemented from RotorHazard's public serial-client command IDs, checksums,
byte order and API 35 data layouts; no Widscan58 firmware code was copied.

## RotorHazard on the link UART

Built into both standard v1.3.2 boards (`c5zero` on GPIO5/4 and `c5mkaio` on
D6/D7 = GPIO11/12, 921600 baud) via `NODE_RH_UART=1`, for a C5MK wired to a
network bridge ([c5netbridge](https://github.com/jrwrodgers/c5netbridge),
ESP32-P4-ETH, `LINK UART 22 23 921600`) instead of an FPVGate S3. The C5's USB
stays the console and stays free for flashing while RotorHazard runs.

```
pio run -e c5mkaio -t upload --upload-port <port>
pio run -e c5zero -t upload --upload-port <port>
```

`NODE_RH_UART=1` adds:

- RotorHazard's first byte, `READ_REVISION_CODE` (0x22), on the UART claims
  it as it claims USB, while no S3 has the radio. Replies go to the port that
  claimed it. While RotorHazard holds the UART, the S3 output is muted,
  0x22 on USB is ignored, and USB console lines work as usual; `scan on` or
  `node off` ends the UART session. So does a valid S3 link line (checksummed
  text) on the UART, which the node then handles: a stray 0x22 can't lock an
  S3 out. The link RX pin enables its internal pull-up, and if a UART claim
  never receives a second RH byte or goes idle for more than 5 s, 0x22 on USB
  can reclaim the radio cleanly.
- The UART is read between pilot visits (~120 µs apart), not once per scan
  cycle (~0.9 ms): RotorHazard places each reading half way through its round
  trip, so a later reply moves the pass time. Frequency writes read there
  are applied at the end of the cycle. While RotorHazard holds the UART, it
  hands bytes to the driver one character time after the last instead of ten;
  S3 traffic and updates keep the default.
- A lone 0xFF between commands is answered with `FF 57 35 38`, the presence
  probe the bridge sends while no client is connected, before it opens its
  node port. It is answered at most every 250 ms, so a noisy RX line can't
  flood the UART.
- `node` on the USB console reports `rotorhazard off|on USB|on UART` and how
  many times an S3 took the UART back.

Power from the bridge's 5 V goes through a Schottky diode (anode at the
bridge), so a PC on the C5's USB-C can't feed the bridge.
