#include "scanner.h"

#include <stdio.h>
#include <string.h>

#include "esp_cpu.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "frame.h"
#include "link.h"
#include "radio.h"

using hostlink::say;

namespace scanner {

Settings cfg;
mp::BandMeter meter;

namespace {

mp::BandMeter nodeScanMeter;
mp::PilotFilter filt[c5mk::kSlots];
bool settingsChanged = true;
uint16_t seq = 0;
uint32_t cycleUs = 0;
char report[400];
bool rxOnCalled = false;

}  // namespace

void resetFilters() {
    for (auto& f : filt) f.reset();
    settingsChanged = true;
}

bool applyMeter() {
    bool ok = meter.configure(cfg.n, cfg.offsetMhz * 1000000) &&
              nodeScanMeter.configure(cfg.nodeScanN, cfg.offsetMhz * 1000000);
    resetFilters();
    return ok;
}

bool visit(int loMhz, int64_t* tMid, mp::MeterResult& r, bool* fellBack, const mp::BandMeter& m) {
    if (cfg.fullTune) radio::fullTune(loMhz, cfg.bw);
    else radio::hop(loMhz);
    radio::forceGain(cfg.gain);
    if (cfg.settleUs > 0) esp_rom_delay_us(cfg.settleUs);
    if (!dump::capture(m.samples(), cfg.mode, tMid, fellBack)) return false;
    m.measure(dump::words(), cfg.gain, r);
    return true;
}

namespace {

// The same visit along the node scan's path: hopNoWait (no settle: the PLL
// has settled when it returns) and a short capture. The one-pass power()
// gives the same band power as measure(); measure() also reports DC,
// clipping and the gain field, so it runs only when `full` is set (every
// 16th cycle), which keeps the dashboard's warnings without slowing the scan.
bool visitFast(int loMhz, int64_t* tMid, mp::MeterResult& r, bool* fellBack, bool full) {
    radio::hopNoWait(loMhz, nullptr, cfg.nodeHopSkip);
    radio::forceGain(cfg.gain);
    if (!dump::capture(nodeScanMeter.samples(), cfg.mode, tMid, fellBack)) return false;
    if (full) nodeScanMeter.measure(dump::words(), cfg.gain, r);
    else r.db = nodeScanMeter.power((const uint32_t*)dump::words());
    return true;
}

// The radio as the FPVGate node sees it: same LO offset, dump and meter as
// the scanner, with the S3's gain.
class NodeRadio : public node::RadioPort {
public:
    bool tune(int mhz, int gain) override {
        meter_ = &meter;
        radio::hop(mhz - cfg.offsetMhz);
        // Always: forceGain only writes if the lock has gone, and the cached
        // index can't tell whether it has.
        radio::forceGain(gain);
        appliedGain_ = gain;
        if (cfg.settleUs > 0) esp_rom_delay_us(cfg.settleUs);
        // The first measurement after OK performs the dump. A warm-up dump
        // here doubled retune work and consumed the useful dwell time without
        // improving the following measurement.
        return true;
    }
    void setGain(int gain) override {
        if (gain == appliedGain_) return;
        radio::forceGain(gain);
        appliedGain_ = gain;
        esp_rom_delay_us(20);
    }
    // Scan mode: the PLL is settled when hopNoWait returns (measured with
    // hopprof, docs/RF_RESEARCH.md), so no settle delay. The gain is checked
    // after each hop (one register read) and written only if the lock went.
    void hop(int mhz, int gain) override {
        meter_ = &nodeScanMeter;
        uint32_t c0 = esp_cpu_get_cycle_count();
        if (lastEnd_) {
            // A hop back down to a lower slot frequency starts a new cycle.
            bool wrap = mhz <= lastMhz_;
            (wrap ? prof.boundary : prof.between) += c0 - lastEnd_;
            prof.cycles += wrap;
        }
        lastMhz_ = mhz;
        radio::hopNoWait(mhz - cfg.offsetMhz, nullptr, cfg.nodeHopSkip);
        radio::forceGain(gain);
        appliedGain_ = gain;
        prof.hop += esp_cpu_get_cycle_count() - c0;
        ++prof.visits;
    }
    bool measure(float* db, uint32_t* tUs) override {
        uint32_t c0 = esp_cpu_get_cycle_count();
        int64_t t = esp_timer_get_time();
        bool fb;
        bool ok = dump::capture(meter_->samples(), cfg.mode, &t, &fb);
        *tUs = (uint32_t)t;
        uint32_t c1 = esp_cpu_get_cycle_count();
        prof.dump += c1 - c0;
        if (ok) {
            // The dump is complete and nothing writes the bank until the next.
            *db = meter_->power((const uint32_t*)dump::words());
            prof.power += esp_cpu_get_cycle_count() - c1;
        }
        lastEnd_ = esp_cpu_get_cycle_count();
        return ok;
    }
    int gainMax() override { return radio::gainMax(); }

    // Scan-mode CPU cycles per stage. `between` is the node's work from one
    // measure() to the next hop inside a cycle (filter, value); `boundary`
    // is from the last slot to the first of the next cycle (record, UART,
    // main loop). Assumes slots in rising frequency, as FPVGate sends them.
    struct Prof {
        uint64_t hop = 0, dump = 0, power = 0, between = 0, boundary = 0;
        uint32_t visits = 0, cycles = 0;
    } prof;
    void resetProf() {
        prof = Prof();
        lastEnd_ = 0;
    }

private:
    uint32_t lastEnd_ = 0;
    int lastMhz_ = 0;
    int appliedGain_ = -1;
    const mp::BandMeter* meter_ = &meter;
};
NodeRadio radioPort;

// ---- boot check: are dumps live without the extra RX-on calls? ------------

bool dumpLooksLive(const char* label, char* out, size_t cap) {
    mp::MeterResult r;
    int64_t t;
    bool fb;
    radio::forceGain(cfg.gain);
    radio::hop(cfg.pilots[0] - cfg.offsetMhz);
    esp_rom_delay_us(2000);
    bool ok = dump::capture(cfg.n, dump::Mode::Stock, &t, &fb);
    if (ok) meter.measure(dump::words(), cfg.gain, r);
    bool live = ok && r.db > -20 && r.gainMismatch == 0;
    snprintf(out, cap, "%s: complete=%d db=%.2f dc=%.2f/%.2f gainfield=%d (bad %d) -> %s\n", label, ok,
             ok ? r.db : 0.0f, r.dcI, r.dcQ, ok ? mp::wordGain(dump::words()[0]) : -1, r.gainMismatch,
             live ? "live" : "NOT live");
    return live;
}

}  // namespace

bool bringUp() {
    for (int i = 0; i < c5mk::kSlots; ++i) cfg.pilots[i] = c5mk::kRaceband[i];
    applyMeter();
    bool wifi = radio::begin(cfg.bw);
    char* p = report;
    size_t left = sizeof report;
    int k = snprintf(p, left, "wifi=%d gainmax=%d xtalsel=%u trim=%d\n", wifi, radio::gainMax(),
                     radio::xtalSel(), radio::freqTrim());
    p += k;
    left -= k;
    // First without any extra calls, then with TX forced off (kept as a
    // safety measure), and only if still flat, with the RX-on calls.
    bool live = dumpLooksLive("plain", p, left);
    k = strlen(p);
    p += k;
    left -= k;
    radio::txOff();
    live = dumpLooksLive("txoff", p, left);
    k = strlen(p);
    p += k;
    left -= k;
    if (!live) {
        radio::rxOn();
        rxOnCalled = true;
        live = dumpLooksLive("rxon", p, left);
    }
    return dump::seed(cfg.n) && wifi && live;
}

const char* bootReport() { return report; }
bool rxOnUsed() { return rxOnCalled; }
uint32_t lastCycleUs() { return cycleUs; }
node::RadioPort& nodeRadio() { return radioPort; }

void printNodeProfile() {
    const auto& p = radioPort.prof;
    double v = p.visits ? p.visits * 240.0 : 1;
    double between = p.visits > p.cycles ? (p.visits - p.cycles) * 240.0 : 1;
    double boundary = p.cycles ? p.cycles * 240.0 : 1;
    say("node scan per visit (us), %lu visits: hop %.1f  dump %.1f  power %.1f  between %.1f  total %.1f\n"
        "  per cycle (us), %lu cycles: between slots %.1f  cycle boundary %.1f\n",
        (unsigned long)p.visits, p.hop / v, p.dump / v, p.power / v, (p.between + p.boundary) / v,
        (p.hop + p.dump + p.power + p.between + p.boundary) / v, (unsigned long)p.cycles,
        p.between / between, p.boundary / boundary);
    radioPort.resetProf();
}

void cycle() {
    static uint8_t buf[sizeof(mp::RssiHeader) + c5mk::kSlots * sizeof(mp::RssiPilot)];
    int64_t c0 = esp_timer_get_time();
    mp::RssiPilot* out = (mp::RssiPilot*)(buf + sizeof(mp::RssiHeader));
    for (int i = 0; i < cfg.count; ++i) {
        mp::RssiPilot& p = out[i];
        memset(&p, 0, sizeof p);
        mp::MeterResult r;
        int64_t tm = 0;
        bool fb = false;
        bool ok = cfg.fastScan ? visitFast(cfg.pilots[i] - cfg.offsetMhz, &tm, r, &fb, (seq & 15) == 0)
                               : visit(cfg.pilots[i] - cfg.offsetMhz, &tm, r, &fb, meter);
        p.tUs = (uint32_t)tm;
        p.mhz = (uint16_t)cfg.pilots[i];
        p.gain = (uint8_t)cfg.gain;
        if (ok) {
            p.rawCdb = mp::centiDb(r.db);
            p.filtCdb = mp::centiDb(filt[i].push(r.db, cfg.alpha));
            p.clips = (uint8_t)(r.clips > 255 ? 255 : r.clips);
            if (r.clips) p.flags |= mp::kPilotClipped;
            if (r.gainMismatch) p.flags |= mp::kPilotGainMoved;
        } else {
            p.flags |= mp::kPilotDumpFailed;
            p.rawCdb = INT16_MIN;
            p.filtCdb = mp::centiDb(filt[i].value());
        }
        if (fb) p.flags |= mp::kPilotFallback;
    }
    cycleUs = (uint32_t)(esp_timer_get_time() - c0);
    mp::RssiHeader h = {seq++, (uint8_t)cfg.count, (uint8_t)(settingsChanged ? mp::kRecSettingsChanged : 0),
                        hostlink::drops(), cycleUs};
    settingsChanged = false;
    memcpy(buf, &h, sizeof h);
    // Fast: don't wait for buffer space. A host that falls behind loses
    // records (counted in `drops`) rather than slowing the scan.
    hostlink::send(mp::kTypeRssi, buf, (uint16_t)(sizeof h + cfg.count * sizeof(mp::RssiPilot)), cfg.fastScan ? 0 : 2);
}

}  // namespace scanner
