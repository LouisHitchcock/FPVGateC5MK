# Link protocol

The UART protocol between the C5 and its host. This is the byte-level
reference; [HOST_IMPLEMENTATION.md](HOST_IMPLEMENTATION.md) explains how to
build a host around it, and `host/c5host` implements it.

UART, 921600 baud, 8N1, no flow control, 3.3 V. C5: UART1, pins per board
(`NODE_UART_RX_PIN`/`NODE_UART_TX_PIN`, default RX GPIO4 / TX GPIO5). Source
of truth: `multipilot/src/node_core.h`.

Two kinds of traffic share the wire: checksummed text lines (both ways) and
binary scan records (C5 to host, firmware 2 and later). With no S3 on the
link, a bridge can use the same wires to reach the USB console: see
[Bridge on the link UART](#bridge-on-the-link-uart).

## Text lines

```text
<payload>*<HH>\n        HH = upper-case hex XOR of the payload bytes
```

`\r` before `\n` is accepted. The C5 rejects and counts lines longer than 96
bytes, bad checksums and lower-case hex (`node` console: `lines ok/bad/long`).

### Host to C5

| Command | Meaning |
|---|---|
| `P,<MHz>,<MHz>,...` | **Scan mode** (firmware 2): one entry per slot, up to 8, `0` = slot off. All or nothing: any bad entry rejects the list and the old one stays. All entries 0 = no frequency. |
| `G,<gain>` | Forced receive gain index, 0 to the C5's limit (89 on chip v1.0). Higher is rejected and the old gain kept. Applies in both modes and is saved across reboots. |
| `Q` | Status request. |
| `I` | Factory identity request (1.3.1+): replies `I,C5MK-<12HEX>` (or `I,ERR`). |
| `H` | On-demand system health request (1.3.1+): replies `H,<uptime_s>,<free_heap>,<min_heap>,<largest_block>,<temp_c10>,<reset_reason>,<cycles>,<aborted>,<rf_timeouts>,<rf_incomplete>,<uart_err>,<uart_drv_err>`. |
| `F,<MHz>` | Single-frequency mode on one frequency (the firmware 1 protocol). Leaves scan mode. 5180-5917 or the C5 reports `ERR_FREQ`. |
| `U,<bytes>,<sha256>` `E` `A` | **Firmware update** (firmware 3), see below. |

### C5 to host

| Line | Meaning |
|---|---|
| `S,<MHz>,<gain>,<state>,<fw>,<version>,<board>[,<heard>]` | Status: after every F/G/P/Q, and a heartbeat every 900 ms. In scan mode MHz is 0 and state is `SCAN`. `<version>` and `<board>` (e.g. `1.1.0`, `c5zero`) are firmware 3; hosts reading four fields carry on working. `<heard>` (1.3.1+) counts the valid command lines the C5 has received since boot (u32, wraps). A host that keeps sending while `<heard>` stays still knows the C5 can't hear it, even though its status arrives. Hosts reading six fields ignore it. |
| `R,<seq u8>,<rssi 0-1023>` | Single-frequency mode only: one reading, ~1 kHz. |
| `u,...` | Firmware update replies (firmware 3), see below. |

States: `SCAN` (scanning the `P` list), `ERR_FREQ` (no or invalid frequency;
also at boot), `ERR_RF` (radio failed at boot, or repeated failed captures:
5 in a row in single-frequency mode, 40 in scan mode), `TUNING`/`OK`
(single-frequency mode), and `UPDATE` (an update is open; no scanning).
Firmware `1` = single-frequency protocol only, `2` = scan mode, `3` =
firmware updates over the link.

## Firmware update (firmware 3)

The host sends a new application image over the same two wires; the C5
writes it into its spare app slot. One chunk at a time: the next is sent only
once the last is acknowledged, so the C5 is never receiving while it writes
flash.

| Step | Host to C5 | C5 replies |
|---|---|---|
| Start | `U,<bytes>,<sha256 as 64 hex digits>` | `u,ready` once the slot is erased (a few seconds), or `u,err,<reason>` |
| Each chunk | `0xA6, len, 'W', offset u32 LE, data, crc8` (len = 5 + data, data up to 250 bytes, crc8 as for scan records over len and the payload) | `u,ack,<next offset>` |
| Finish | `E` | `u,done`, then it restarts into the new image; or `u,err,verify` |
| Abandon | `A` | `u,err,aborted` |

A chunk at the wrong offset is answered with the offset wanted, and a repeat
of one already written (its ack was lost) is acknowledged again, so the host
just resends from the offset in the last ack. A chunk with a bad CRC gets no
reply: resend it after a timeout (FPVGate: 300 ms, 10 tries). 30 s with no
chunk abandons the update. While it is open, `F`, `P` and `G` are refused.

On `E` the C5 checks the size and SHA-256, and ESP-IDF checks the image,
before switching slot. The new image runs on trial: it confirms itself on
its first valid command from the host (or the USB console), and if it hasn't
after 60 s it restarts and the bootloader goes back to the previous image.
So a host knows an update worked when the C5 reports the new version **and**
scans the slot list sent after the restart.

The image's version is `<version>+<board>` (ESP-IDF app description, byte 48
of the `.bin`). The boards' link pins differ, so a host must only send an
image whose board matches the `<board>` the C5 reports.

Releases put each board's application image at
`release/<board>/firmware.bin` in the repository at the release tag, which
`raw.githubusercontent.com` serves to browsers (FPVGate's update page).

## Scan records (firmware 2)

```text
0xA5, len, payload[len], crc8
crc8: polynomial 0x07, initial value 0, over len and the payload

payload:
  'M'                 record type
  seq      u8         cycle counter (wraps)
  t0       u32 LE     C5 esp_timer time (us) at the middle of the first slot's capture
  mask     u8         bit i = slot i is in this record
  per slot in the mask, in slot order:
    value  u16 LE     bits 0-9 RSSI 0..1023, bit 15 = this slot's capture failed
    dt     u16 LE     us after t0 (the middle of this slot's capture)
```

8 slots: 7 + 32 = 39-byte payload, 42 bytes on the wire. At ~1030 cycles/s
that is ~43 KB/s, about 47% of the link. A worked example is in
HOST_IMPLEMENTATION.md section 5.

`0xA5` never appears in a text line, so outside a record it always starts
one. Inside a record (payload bytes can be `0xA5`) the parser counts bytes.
The C5 writes each line or record with one `uart_write_bytes` from one task,
so they never interleave.

A command arriving at the C5 while it scans: if bytes are waiting at the
start of a cycle, the cycle is skipped (`aborted` counter) so the command is
handled first; one arriving mid-cycle waits for the end (~1 ms).

## RSSI scale

The C5 maps band power in dB to 0..1023: -10 dB is 0, 53.75 dB is 1023, so
**16 counts per dB** (`Core::setMap`, console `node map lo hi`). The noise
floor at gain 30 is about -3 dB, which reads about 116. FPVGate stores
thresholds on the old 0..255 RX5808 scale, compares against
`threshold x 4`, and its web UI shows `value / 4`.

## Host behaviour

What a host must do, as FPVGate's `C5Link` and `host/c5host` do it:

- **Mode detection.** Send `Q` at start. A status with firmware 2 or more
  means scan mode: send `P` with all 8 slots. (FPVGate falls back to an
  `F`/`OK` slot cycle for firmware 1.)
- **Keeping the list in force.** Resend `P` when the frequencies change, and
  every 250 ms while the C5's state isn't `SCAN` and a slot is enabled (the
  C5 rebooted, or `P` was lost).
- **Stale records.** After sending `P`, drop records until the C5's `SCAN`
  status arrives, and drop any record whose mask doesn't match the slots
  sent.
- **Gain.** Send a changed gain as `G` straight away.
- **Clock mapping.** For each record, `candidate = now_at_parse - t0`. The
  offset is the smallest candidate seen: a lower one replaces it at once;
  otherwise it creeps up 1 us every 16 records (~60 us/s), faster than any
  crystal drift, so it follows drift both ways. Sample time =
  `t0 + dt + offset`. Reset when `P` is sent, and after 8 records in a row
  arrive more than 20 ms late (the C5 clock jumped).
- **Counters** worth keeping: sequence gaps, bad records (length or CRC),
  records accepted, and any queue overflows on the host side.
- **Buffers.** A UART receive buffer of 4096 bytes holds ~95 ms of data.
  FPVGate keeps 128 samples per slot between the link task and lap
  detection.

## Bridge on the link UART

A module wired in place of the S3 (for example a XIAO ESP32-S3 relaying
Bluetooth LE to a phone) can act as a second host for the USB console. It
speaks the console's own language, so a tool that works over USB works
through the bridge without a new protocol.

| Direction | On the wire | Meaning |
|---|---|---|
| Bridge to C5 | `~<console command>\n` | Handled exactly like the same line typed on USB, for example `~pilots 5658,5695`, `~scan on`, `~status`. No checksum. At most 159 characters after the `~`; the rest is cut. |
| Bridge to C5 | `~\n` | Keepalive, no command. |
| C5 to bridge | `A5 5A, type, length u16 LE, payload, CRC-16/X-25 u16 LE` | The USB frames (`multipilot/src/frame.h`): `T` text, `R` readings, `C` capture. |

```text
~status\n    7E 73 74 61 74 75 73 0A
~\n          7E 0A
```

- **Only when a bridge talks.** Nothing changes on the wire until the C5 gets
  a `~` line. Each one, a keepalive included, keeps the frames coming for 3 s;
  send `~\n` about once a second. After 3 s of silence the C5 stops.
- **An S3 always wins.** FPVGate never sends `~`. After the first valid
  command from an S3, `~` lines are no longer recognised and no frames are
  written to the link until the console takes the radio back (`scan on` over
  USB) or the C5 restarts. Update chunks are binary and may contain `0A 7E`,
  so this also protects a firmware update.
- **It never blocks the scan.** A frame that doesn't fit in the UART transmit
  buffer is dropped. The link carries about 92 KB/s and full-rate readings
  with 8 entries need about 135 KB/s, so expect gaps. Readings carry the C5's
  own timestamps, so a gap doesn't shift lap times. A long reply such as
  `status` can be lost in the stream: send `~scan off` first, then `~scan on`.
- **Queue.** Up to 4 lines wait to be handled; more are dropped.
- **Other traffic to skip.** The bridge also sees the `S` heartbeat lines meant
  for an S3, and any bytes relayed with `bp`.
- **USB still works.** With both hosts connected, both get every reply. USB
  writes then stop waiting for buffer space.
- **Firmware updates.** A bridge can update the C5 with the commands in
  [Firmware update](#firmware-update-firmware-3), acting as the S3. `U` gives
  it the link as an S3, so `~` lines are ignored until the restart. Afterwards
  send `~node confirm-standalone` within 60 s, or the C5 goes back to the
  previous image. If an update fails before the restart, power-cycle the C5
  to get the console back.
