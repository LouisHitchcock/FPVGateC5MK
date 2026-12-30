# Link wiring from 1.3.2

From 1.3.2 there is one image per board, and both use the same C5 pins for the
link to the S3. They are also the default UART pins of
[Widscan58](https://github.com/CapnBry/widscan58), so one set of wiring suits
either firmware. The protocols are different: a host still has to support the
one you flash.

| FPVGate S3 | C5 | C5-Zero (`c5zero`) | XIAO C5 or AIO (`c5mkaio`) |
|---|---|---|---|
| Link TX | RX | GPIO12 | D7 / GPIO12 |
| Link RX | TX | GPIO11 | D6 / GPIO11 |
| GND | GND | GND | GND |

On a XIAO ESP32-S3 the link TX is GPIO4 / D3 and the RX is GPIO5 / D4. On a
Waveshare S3-ETH they are GPIO43 and GPIO44.

UART1 runs at 921600 baud. GPIO11/12 are UART0's console pads, so that console
is off. Native USB still works for flashing, `mp.py` and RotorHazard.

## Moving from 1.3.1 or earlier

A C5 used only over USB needs no wiring changes.

| Running now | Wired to | What to do |
|---|---|---|
| `c5mkaio` | D6 / D7 | Update as usual |
| `c5zero` | GPIO4 / GPIO5 | Move the two link wires to GPIO12 / GPIO11 **and** flash 1.3.2 over USB |
| `c5zero1112` | GPIO11 / GPIO12 | Flash `c5zero` 1.3.2 over USB. The wiring is already right |
| `xiaoc5` | D4 / D5 | Move the two link wires to D7 / D6 and flash `c5mkaio` over USB, or stay on 1.3.1 |

**Don't update a `c5zero` on GPIO4/5 through FPVGate.** The board name is the
same, so FPVGate will offer the update, but the new image listens on other
pins. It can't hear the gate, so after 60 seconds the C5 goes back to the
firmware it had.

`c5zero1112` and `xiaoc5` can't be updated to the new images through FPVGate,
because the board names differ. That takes one USB flash.

1.3.2 on a C5-Zero wired to GPIO11/12 has been built but not yet tested on
hardware.
