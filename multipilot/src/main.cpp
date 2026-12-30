// FPVGate C5MK: multi-pilot RSSI receiver firmware for the ESP32-C5.
//
// For each pilot: retune the LO to 10 MHz below it (PLL only), take one
// I/Q dump, measure the band power around the pilot, filter it. One 'R'
// record per scan cycle goes to the host over native USB. Receive only.
// How the radio is driven: docs/RADIO_INTERNALS.md. Host tools: tools/mp.py
// and web/index.html.
//
// FPVGate node mode (node.cpp): the first valid command from the host on the
// link UART stops the USB scanner and hands the radio to the node, which
// follows the host's F/G/P commands (docs/LINK_PROTOCOL.md).
#include <string.h>

#include "antenna.h"
#include "console.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "link.h"
#include "node.h"
#include "scanner.h"
#include "status_led.h"

using hostlink::say;
using scanner::cfg;

namespace {

constexpr int kYieldEvery = 50;   // USB scan cycles between FreeRTOS yields
constexpr int kScanPriority = 10, kScanStack = 8192;

void scanTask(void*) {
    bool radioOk = scanner::bringUp();   // NVS is initialised from here on
    antenna::begin();
    nodelink::begin(&scanner::nodeRadio(), radioOk);
    say("FPVGate C5MK ready\n");
    console::printStatus();
    uint32_t cycles = 0, passes = 0;
    for (;;) {
        // In node mode a pass can be a whole ~1 ms scan cycle; the USB
        // console still answers within ~16 ms.
        // Native RH requests need a prompt reply for its round-trip clock correction.
        bool consoleDue = nodelink::rhUsbActive() || !nodelink::active() || (++passes & 15) == 0;
        if (const char* l = consoleDue ? hostlink::pollLine() : nullptr) {
            static char copy[hostlink::kMaxConsoleLine];
            strncpy(copy, l, sizeof copy - 1);
            console::run(copy);
        }
        nodelink::poll();
        if (nodelink::active()) {
            // FPVGate has the radio. The node paces itself at 1 kHz, so no
            // sleeping here; it only stops when `scan on` hands the radio back.
            if (cfg.scanning) {
                cfg.scanning = false;
                say("node mode: FPVGate S3 in control (scan paused; 'scan on' to take it back)\n");
            }
            nodelink::step();
            continue;
        }
        nodelink::step();   // heartbeat status to the S3
        if (cfg.scanning) {
            scanner::cycle();
            if (++cycles % kYieldEvery == 0) vTaskDelay(1);
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}

}  // namespace

extern "C" void app_main(void) {
    hostlink::begin();
    statusled::begin();
    xTaskCreate(scanTask, "scan", kScanStack, nullptr, kScanPriority, nullptr);
}
