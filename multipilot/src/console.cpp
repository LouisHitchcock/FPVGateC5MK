#include "console.h"

#include <stdio.h>
#include <string.h>

#include "antenna.h"
#include "args.h"
#include "bench.h"
#include "config.h"
#include "dump.h"
#include "link.h"
#include "node.h"
#include "radio.h"
#include "scanner.h"

using hostlink::say;
using scanner::applyMeter;
using scanner::cfg;
using scanner::resetFilters;

namespace console {
namespace {

bool consoleMhz(int mhz) { return mhz >= c5mk::kConsoleMinMhz && mhz <= c5mk::kConsoleMaxMhz; }

void help(Args&) {
    say("status | regs | bp [hex] |"
#if C5ZERO_ANT
        " ant [int|ext] |"
#endif
        " scan on|off | scanmode fast|full | pilots rb|<MHz,...> | gain N | offset MHz | n N | settle us |\n"
        "alpha A | tune pll|full | dump direct|stock | bw 0|1 | timer | cmp [count] |\n"
        "noden N | nodeskip 0-3 | nodeprof | hopprof MHz [jump] [skip] | hopspikes MHz [count] [how] | bandshape MHz |\n"
        "capture MHz [n] | sramtest | node [diag|confirm-standalone|on|off|echo on|off|map lo hi|alpha A|reject ...|cmd ...]\n");
}

// ---- scanner settings ----------------------------------------------------------

void scan(Args& a) {
    cfg.scanning = a.is("on");
    if (cfg.scanning) nodelink::deactivate();
    resetFilters();
    say("scan %s\n", cfg.scanning ? "on" : "off");
}

bool parsePilots(Args& a) {
    int mhz[c5mk::kSlots];
    int n = 0;
    if (a.is("rb")) {
        for (uint16_t f : c5mk::kRaceband) mhz[n++] = f;
    } else {
        for (char* t = a.empty() ? nullptr : strtok(a.rest(), " ,"); t; t = strtok(nullptr, " ,")) {
            if (n >= c5mk::kSlots || !Args::parse(t, &mhz[n]) || !consoleMhz(mhz[n])) return false;
            ++n;
        }
    }
    if (!n) return false;
    memcpy(cfg.pilots, mhz, sizeof(int) * n);
    cfg.count = n;
    return true;
}

void pilots(Args& a) {
    if (!parsePilots(a))
        return say("pilots: 1-%d values, %d-%d MHz, or 'rb'\n", c5mk::kSlots, c5mk::kConsoleMinMhz, c5mk::kConsoleMaxMhz);
    resetFilters();
    printStatus();
}

void gain(Args& a) {
    int v, max = radio::gainMax();
    if (!a.number(&v) || v < 0 || v > max) return say("gain: 0-%d\n", max);
    cfg.gain = v;
    radio::forceGain(v);
    resetFilters();
    say("gain %d\n", v);
}

// Sets one of the meters' inputs, and puts it back if they can't be rebuilt.
void setMeter(int& setting, int v) {
    int old = setting;
    setting = v;
    if (!applyMeter()) setting = old, applyMeter();
}

void offset(Args& a) {
    int v;
    if (!a.number(&v) || v < -35 || v > 35) return say("offset: -35..35 MHz\n");
    setMeter(cfg.offsetMhz, v);
    say("offset %d MHz\n", cfg.offsetMhz);
}

bool sampleCount(Args& a, int* v) {
    return a.number(v) && *v >= mp::kMinSamples && *v <= mp::kMaxSamples && *v % mp::kBlock == 0;
}

void samples(Args& a) {
    int v;
    if (!sampleCount(a, &v)) return say("n: 64-8192, multiple of 8\n");
    setMeter(cfg.n, v);
    say("n %d\n", cfg.n);
}

void nodeSamples(Args& a) {
    int v;
    if (!sampleCount(a, &v)) return say("noden: 64-8192, multiple of 8\n");
    setMeter(cfg.nodeScanN, v);
    say("node scan n %d\n", cfg.nodeScanN);
}

void nodeProfile(Args&) { scanner::printNodeProfile(); }

void nodeSkip(Args& a) {
    int v;
    if (!a.number(&v)) return say("nodeskip: 0-3\n");
    cfg.nodeHopSkip = v & 3;
    say("node scan hop skip %d\n", cfg.nodeHopSkip);
}

void settle(Args& a) {
    int v;
    if (!a.number(&v) || v < 0 || v > 5000) return say("settle: 0-5000 us\n");
    cfg.settleUs = v;
    resetFilters();
    say("settle %d us\n", v);
}

void alpha(Args& a) {
    float v;
    if (!a.number(&v) || !(v > 0 && v <= 1)) return say("alpha: (0, 1]\n");
    cfg.alpha = v;
    resetFilters();
    say("alpha %.3f\n", v);
}

void scanMode(Args& a) {
    if (a.empty()) return say("scanmode: fast|full\n");
    cfg.fastScan = !a.is("full");
    resetFilters();
    say("scanmode %s\n", cfg.fastScan ? "fast" : "full");
}

void tune(Args& a) {
    if (a.empty()) return say("tune: pll|full\n");
    cfg.fullTune = a.is("full");
    if (!cfg.fullTune) radio::bandSetup(cfg.bw);
    resetFilters();
    say("tune %s\n", cfg.fullTune ? "full" : "pll");
}

void dumpMode(Args& a) {
    if (a.empty()) return say("dump: direct|stock\n");
    cfg.mode = a.is("stock") ? dump::Mode::Stock : dump::Mode::Direct;
    resetFilters();
    say("dump %s\n", cfg.mode == dump::Mode::Stock ? "stock" : "direct");
}

void bandwidth(Args& a) {
    int v;
    if (!a.number(&v)) return say("bw: 0|1\n");
    cfg.bw = v ? 1 : 0;
    radio::bandSetup(cfg.bw);
    radio::forceGain(cfg.gain);
    resetFilters();
    say("bw %d (band setup redone)\n", cfg.bw);
}

// ---- measurements --------------------------------------------------------------

void compare(Args& a) {
    int count;
    if (!a.number(&count, 100) || count < 1 || count > 1000) return say("cmp [1-1000]\n");
    bench::compare(count);
}

void hopProfile(Args& a) {
    int mhz, jump, skip;
    if (!a.number(&mhz) || !a.number(&jump, 37) || !a.number(&skip, 0) || !consoleMhz(mhz) || jump < 1 || jump > 400)
        return say("hopprof MHz [jump MHz] [skip]\n");
    bench::hopProfile(mhz, jump, skip & 3);
}

void hopSpikes(Args& a) {
    int mhz, count, how;
    if (!a.number(&mhz) || !a.number(&count, 300) || !a.number(&how, 1) || !consoleMhz(mhz) || count < 1 || how < 0 || how > 3)
        return say("hopspikes MHz [count<=%d] [0 stock|1 nowait|2 nowait skip3|3 no hop]\n", bench::kMaxSpikeHops);
    bench::hopSpikes(mhz, count, how);
}

void bandShape(Args& a) {
    int mhz;
    if (!a.number(&mhz) || mhz < c5mk::kConsoleMinMhz + 40 || mhz > c5mk::kConsoleMaxMhz) return say("bandshape MHz\n");
    bench::bandShape(mhz);
}

void capture(Args& a) {
    int mhz, n;
    if (!a.number(&mhz) || !a.number(&n, cfg.n) || !consoleMhz(mhz) || n < 64 || n > dump::kMaxWords)
        return say("capture MHz [64-8192]\n");
    bench::capture(mhz, n);
}

// ---- the board and the link ------------------------------------------------------

#if C5ZERO_ANT
void antennaSwitch(Args& a) {
    bool saved = true;
    if (a.is("ext")) saved = antenna::select(true);
    else if (a.is("int")) saved = antenna::select(false);
    else if (!a.empty()) return say("ant: int|ext\n");
    say("ant %s\n", antenna::external() ? "external" : "internal");
    if (!saved) say("ant err save\n");
}
#endif

int hexDigit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// Link relay. "bp" alone reports the relay state; "bp <hex>" writes the bytes
// to the link UART (silent on success; one console line holds up to 77 bytes).
// Used to pass MSP frames from the USB host to an ESP-NOW bridge wired to the
// link pins.
void relay(Args& a) {
    const char* hex = a.rest();
    if (!hex) return say("bp relay %s %lu\n", nodelink::active() ? "busy" : "ready", (unsigned long)nodelink::relayed());
    if (strlen(hex) & 1) return say("bp err hex\n");
    uint8_t b[80];
    size_t n = 0;
    for (; hex[0]; hex += 2) {
        int hi = hexDigit(hex[0]), lo = hexDigit(hex[1]);
        if (hi < 0 || lo < 0) return say("bp err hex\n");
        if (n >= sizeof b) return say("bp err long\n");
        b[n++] = (uint8_t)(hi * 16 + lo);
    }
    if (!nodelink::relay(b, n)) say("bp err busy\n");
}

struct Command {
    const char* name;
    void (*run)(Args&);
};

const Command kCommands[] = {
    {"help", help},
    {"status", [](Args&) { printStatus(); }},
    {"regs", [](Args&) { bench::registers(); }},
    {"scan", scan},
    {"node", [](Args& a) { nodelink::console(a); }},
    {"pilots", pilots},
    {"gain", gain},
    {"offset", offset},
    {"n", samples},
    {"noden", nodeSamples},
    {"nodeprof", nodeProfile},
    {"nodeskip", nodeSkip},
    {"settle", settle},
    {"alpha", alpha},
    {"scanmode", scanMode},
    {"tune", tune},
    {"dump", dumpMode},
    {"bw", bandwidth},
    {"timer", [](Args&) { bench::timer(); }},
    {"cmp", compare},
    {"hopprof", hopProfile},
    {"hopspikes", hopSpikes},
    {"bandshape", bandShape},
    {"capture", capture},
    {"sramtest", [](Args&) { bench::sramTest(); }},
#if C5ZERO_ANT
    {"ant", antennaSwitch},
#endif
    {"bp", relay},
};

}  // namespace

void printStatus() {
    char pl[80];
    int k = 0;
    for (int i = 0; i < cfg.count; ++i) k += snprintf(pl + k, sizeof pl - k, "%s%d", i ? "," : "", cfg.pilots[i]);
    const dump::Stats& s = dump::stats();
    say("pilots %s\ngain %d (max %d)  offset %d MHz  n %d  settle %d us  alpha %.2f\n"
        "scanmode %s  tune %s  dump %s  bw %d  scan %s  rxon %d\n"
        "dumps stock %lu direct %lu timeouts %lu incomplete %lu  drops %lu  cycle %lu us\n%s",
        pl, cfg.gain, radio::gainMax(), cfg.offsetMhz, cfg.n, cfg.settleUs, cfg.alpha,
        cfg.fastScan ? "fast" : "full", cfg.fullTune ? "full" : "pll", cfg.mode == dump::Mode::Direct ? "direct" : "stock", cfg.bw,
        cfg.scanning ? "on" : "off", scanner::rxOnUsed(), (unsigned long)s.stock, (unsigned long)s.direct,
        (unsigned long)s.timeouts, (unsigned long)s.incomplete, (unsigned long)hostlink::drops(),
        (unsigned long)scanner::lastCycleUs(), scanner::bootReport());
    nodelink::printStatus();
}

void run(char* line) {
    Args args(line);
    const char* name = args.word();
    if (!name) return;
    for (const Command& c : kCommands)
        if (!strcmp(name, c.name)) return c.run(args);
    say("unknown command '%s' (try help)\n", name);
}

}  // namespace console
