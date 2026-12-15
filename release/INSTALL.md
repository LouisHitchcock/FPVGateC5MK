# C5MK 1.3.1 installation

Choose the image for your board. Each image embeds its board identity, and link pins differ:

- `c5mkaio`: FPVGate C5MK AIO (production)
- `xiaoc5`: Seeed XIAO ESP32-C5, DIY and early C5MK AIOs
- `c5zero`: Waveshare ESP32-C5-Zero
- `c5zero1112`: Waveshare ESP32-C5-Zero wired to UART1 on GPIO11/12

## Update through FPVGate

For an existing C5 firmware 1.1.0 or later with compatible two-slot partitions, open FPVGate Settings > System > C5 Receiver Firmware and select the matching `<board>-firmware.bin`. Only the application goes over UART. Confirm receiver returns online with version 1.3.1 and the expected board.

## First USB installation

Use esptool 5.1.0 or later. Close applications using the C5 port. Hold BOOT during connection if needed. Replace `<PORT>` with the C5 port, not the connected S3 gate port.

Replace `<BOARD>` with the board name above, for example `c5mkaio`:

```text
python -m esptool --chip esp32c5 --port <PORT> --baud 921600 write-flash --flash-mode dio --flash-freq 80m --flash-size 4MB 0x2000 <BOARD>-bootloader.bin 0x8000 <BOARD>-partitions.bin 0xf000 <BOARD>-ota_data_initial.bin 0x20000 <BOARD>-firmware.bin
```

No erase-all is required. Existing NVS calibration occupies 0x9000-0xefff. Firmware has two application slots at 0x20000 and 0x200000, each 0x1e0000 bytes.

## Verification and recovery

Check SHA256SUMS.txt before flashing. After boot confirm board/version in FPVGate receiver status, live RSSI, all configured channels and a test race. A gate-linked OTA trial that the host never confirms rolls back after 60 seconds. If recovery is needed, use BOOT and USB to flash the previously qualified matching-board package.

Read QUALIFICATION.json and RELEASE_NOTES.md for the validation scope.
