# C5MK v1.3.1

Receiver firmware for **FPVGate v1.9.1**. Install it with that gate release:
v1.9.1's C5 identity, C5 system monitor and C5 checks need the 1.3.1
commands. The previous stable release was 1.2.6. These notes cover
everything since then, including 1.3.0.

**Status: release candidate.** The source is frozen on `release/v1.3.1`.
The board images in this folder are still the 1.2.6 build. The 1.3.1 images,
`SOURCE_MANIFEST.json`, `QUALIFICATION.json` and `SHA256SUMS.txt` are
replaced when the release is packaged.

## What's new in 1.3.1

- **Factory serial (`I`).** The C5 replies `I,C5MK-<12HEX>` with an ID derived
  from its eFuse MAC. FPVGate shows it in self-test and Diagnostics, and
  production tools record it.
- **On-demand health (`H`).** The C5 reports uptime, heap, die temperature,
  reset reason, scan cycles and RF/UART error counts. This feeds the C5
  System Monitor in FPVGate's Diagnostics.
- **Link health in status.** `S` lines gain a `<heard>` count of the
  command lines the C5 has received since boot. If the count stops rising
  while the host keeps sending, the C5 can't hear the host. Hosts that read
  six fields ignore it.
- **Safer OTA updates.** A new image is only confirmed once the host has
  actually queried it over UART, or once you confirm it deliberately with
  `node confirm-standalone` on a C5 that runs without a host. Otherwise
  it rolls back. Before switching OTA slots, the C5 also checks that the
  staged image was built for the same board, so a `xiaoc5` image can't
  replace a `c5mkaio` one.
- **UART fault counters.** `node diag` reports FIFO overflows,
  buffer-full, frame and parity errors and the last driver error. UART
  driver setup failures are reported instead of being ignored.
- **Waveshare C5-Zero GPIO11/12 variant.** A new build env,
  `c5zero_gpio11_12`, for C5-Zero boards wired to UART1 on GPIO11/12. It
  reports board `c5zero1112`. See [C5ZERO_GPIO11_12.md](../docs/C5ZERO_GPIO11_12.md).
  It has not been qualified on hardware yet.

Bench-only UART diagnostics are compiled out of release builds
(`BENCH_TX_PAD_CYCLE`, `BENCH_UART_RECOVERY`).

## From 1.3.0

- **`c5mkaio` board image.** The C5MK AIO PCB routes the S3 link to the
  XIAO C5's D6/D7 on UART1, so it has its own image and board name.
  `xiaoc5` (D4/D5) is now the legacy wiring for early AIOs and DIY XIAO C5
  receivers. FPVGate refuses an image built for the other wiring.
- **One filter for USB and UART.** Direct USB to RotorHazard and UART to
  FPVGate share the same filter. It is a 95 ms running median with merge
  300 ms, plus jump admission (rise 30 / hold 90 / quiet 100 ms, margin 16 on
  RotorHazard's 8-bit scale). The protocol 3 wire format is unchanged.
- Backup instructions use the detected flash size.

## Images

| Directory | Board | C5 UART TX / RX |
| --- | --- | --- |
| `c5mkaio/` | FPVGate C5MK AIO (production) | D6 / D7 (GPIO11 / GPIO12, UART1) |
| `xiaoc5/` | Seeed XIAO C5: DIY and early C5MK AIOs | GPIO24 / GPIO23 |
| `c5zero/` | Waveshare C5-Zero | GPIO5 / GPIO4 |
| `c5zero_gpio11_12/` | Waveshare C5-Zero on UART1 | GPIO11 / GPIO12 |

Never flash an image whose board name doesn't match the hardware. FPVGate's
**Run C5 Checks** shows the version and board the receiver reports, for
example `1.3.1 (c5mkaio)`.

## Installing

- **From the gate (recommended):** with FPVGate v1.9.1, open **Configuration >
  Firmware & backup > C5 receiver firmware** and choose the
  `<board>-firmware.bin` for your board. The gate refuses an image built for
  other wiring.
  A C5 on firmware older than 1.1.0 needs a USB install first.
- **Over USB:** use the [FPVGate web flasher](https://fpvgate.xyz/c5.html#flasher),
  or esptool 5.1 or later from the board's directory. See
  [INSTALL.md](INSTALL.md). Back up the full flash first. Writes that skip
  0x9000 keep NVS settings.

After installing, recalibrate and check a few deliberate passes before racing.

## Validation

The final results go in `QUALIFICATION.json` when the release is packaged.

- Done: native tests for `I`, `H`, OTA confirmation and the image profile.
  The C5 identity check passed on the physical C5MK AIO with FPVGate
  v1.9.1-rc.1.
- Pending: a 1.3.1 image build for every board, a C5 OTA update from the gate
  with rollback observed, eight-pilot RF and USB-to-RotorHazard soaks on
  1.3.1, and hardware qualification of `c5zero_gpio11_12`.
