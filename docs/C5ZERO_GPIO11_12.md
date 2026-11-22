# Waveshare C5-Zero: GPIO11/12 UART variant

C5MK v1.3.0 build environment: c5zero_gpio11_12. This matches the default physical UART pins used by Widscan58.

| Waveshare S3-ETH | Waveshare C5-Zero |
|---|---|
| GPIO43 TX | GPIO12 RX |
| GPIO44 RX | GPIO11 TX |
| GND | GND |

Both firmware endpoints use UART1 at 921600 baud. C5 UART0 console output is disabled because it shares GPIO11/12. Native USB remains available. The receiver retains the Waveshare status LED mapping and reports board identity c5zero1112 (within the S3's 11-character limit); do not substitute a c5zero GPIO4/5 image or a XIAO image.

Build: pio run -e c5zero_gpio11_12 from multipilot/. Initial installation uses the C5 USB port. This pin mapping does not imply compatibility with Widscan58 protocols.

Hardware qualification of this Waveshare variant is pending.
