# C5MK development instructions

C5MK is the ESP32-C5 receiver, UART host library and direct USB RotorHazard node. The browser tools live in `multipilot/web/`. See [architecture](docs/ARCHITECTURE.md), [development](docs/DEVELOPMENT.md) and [contributing](CONTRIBUTING.md).

- Use public GitHub `main` for contributor PRs. Keep changes scoped and describe the exact validation and remaining bench checks.
- From `multipilot/`, use `python -m platformio run -e c5zero -e c5mkaio -e xiaoc5` to build the current variants and `bash test/run.sh` for portable tests. The latter needs GNU C++14 support, Bash, Node and Python for all checks. The S3 example is a separate build under `host/examples/esp32s3/`.
- Keep the ESP-IDF platform pin and SRAM check unless a toolchain change is explicitly in scope. Review `sdkconfig.defaults` and tracked board configurations together for config changes. Leave generated output under `.pio/` and preserve release manifests.
- Keep the scan task’s timing, I/Q SRAM reservation and IRAM placement. Respect UART/USB radio ownership and avoid flash or diagnostics work in the sample path unless the design provides a safe pause.
- Keep [wire compatibility](docs/LINK_PROTOCOL.md), capture timestamps, clock rollover, board identity and update recovery intact. Extend portable fixtures if behaviour changes, including existing host expectations. Follow [provenance](docs/PROVENANCE.md) for RF changes.
- Use the source style around the change and update the relevant guide. Portable and simulated tests cover software behaviour. RF, scan cadence and actual USB/UART behaviour need bench evidence.
