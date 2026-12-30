// The radio as the rest of the firmware uses it: its settings, one pilot
// visit, the USB scanner's cycle, and the port the node core scans through.
// Only the scan task may call any of this.
#ifndef C5MK_SCANNER_H
#define C5MK_SCANNER_H

#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "dump.h"
#include "meter.h"
#include "node_core.h"

namespace scanner {

struct Settings {
    int pilots[c5mk::kSlots];
    int count = c5mk::kSlots;
    int gain = c5mk::kDefaultGain;
    int offsetMhz = c5mk::kLoOffsetMhz;
    int n = 2048;
    int settleUs = 25;
    float alpha = c5mk::kFilterAlpha;
    bool fullTune = false;
    dump::Mode mode = dump::Mode::Direct;
    int bw = 1;
    bool scanning = true;
    // FPVGate scan mode (P): samples per dump and the hopNoWait skip mask.
    int nodeScanN = c5mk::kScanSamples;
    int nodeHopSkip = c5mk::kScanHopSkip;
    // USB scanner: the node scan's hop and capture (noden, nodeskip), ~1030
    // readings per pilot per second. Off: the original scan (n, settle, tune),
    // ~140 per second, for comparisons.
    bool fastScan = true;
};

// Change it freely, then call resetFilters(), or applyMeter() after a change
// to n, nodeScanN or offsetMhz.
extern Settings cfg;
// The full-length meter (cfg.n samples), as visit() uses it.
extern mp::BandMeter meter;

void resetFilters();
// False if a size is out of range or there is no memory; the old meters stay.
bool applyMeter();

// Brings the radio up and checks that dumps are live. False if it didn't
// (no Wi-Fi, or no live dumps). NVS is initialised from here on.
bool bringUp();
// What bringUp() found, for `status`.
const char* bootReport();
bool rxOnUsed();

// One pilot visit: tune the LO to loMhz, settle, dump, measure. Returns false
// if the dump failed.
bool visit(int loMhz, int64_t* tMid, mp::MeterResult& r, bool* fellBack, const mp::BandMeter& m);
// One pass over cfg.pilots, sent to the host as one 'R' record.
void cycle();
uint32_t lastCycleUs();

// The radio as the FPVGate node sees it.
node::RadioPort& nodeRadio();
// Prints the node scan's time per stage since the last call.
void printNodeProfile();

}  // namespace scanner

#endif
