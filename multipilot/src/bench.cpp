#include "bench.h"

#include <math.h>
#include <string.h>

#include <algorithm>

#include "dump.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "frame.h"
#include "link.h"
#include "meter.h"
#include "radio.h"
#include "scanner.h"

using hostlink::say;
using scanner::cfg;
using scanner::meter;
using scanner::resetFilters;
using scanner::visit;

namespace bench {
namespace {

constexpr int kProfileSamples = 256;

struct Acc {
    double sum = 0, sum2 = 0;
    float mx = -1e9f;
    int n = 0;
    void add(double v) {
        sum += v;
        sum2 += v * v;
        if (v > mx) mx = (float)v;
        ++n;
    }
    double mean() const { return n ? sum / n : 0; }
    double sd() const { return n > 1 ? sqrt(fmax(0, (sum2 - sum * sum / n) / (n - 1))) : 0; }
};

}  // namespace

void registers() {
    auto rd = [](uint32_t a) { return *(volatile uint32_t*)a; };
    say("702C=%08lx (forced %lu, en %lu, max %lu)  9004=%08lx  9008=%08lx  9018=%08lx  95004=%08lx\n",
        (unsigned long)radio::gainReg(), (unsigned long)(radio::gainReg() >> 24),
        (unsigned long)((radio::gainReg() >> 23) & 1), (unsigned long)((radio::gainReg() >> 8) & 0x7F),
        (unsigned long)rd(0x600A9004), (unsigned long)rd(0x600A9008), (unsigned long)rd(0x600A9018),
        (unsigned long)rd(0x60095004));
}

// Hop, full-setup, dump and meter timings.
void timer() {
    Acc hop, full, stock, direct, met, vis;
    int bad = 0;
    int a = cfg.pilots[0] - cfg.offsetMhz, b = cfg.pilots[cfg.count > 1 ? 1 : 0] - cfg.offsetMhz + 1;
    for (int i = 0; i < 200; ++i) {
        int64_t t0 = esp_timer_get_time();
        radio::hop(i & 1 ? b : a);
        hop.add((double)(esp_timer_get_time() - t0));
    }
    for (int i = 0; i < 20; ++i) {
        int64_t t0 = esp_timer_get_time();
        radio::fullTune(i & 1 ? b : a, cfg.bw);
        full.add((double)(esp_timer_get_time() - t0));
    }
    radio::bandSetup(cfg.bw);
    radio::forceGain(cfg.gain);
    radio::hop(a);
    int64_t tm;
    bool fb;
    for (int i = 0; i < 20; ++i) {
        int64_t t0 = esp_timer_get_time();
        bad += !dump::capture(cfg.n, dump::Mode::Stock, &tm, &fb);
        stock.add((double)(esp_timer_get_time() - t0));
    }
    uint32_t to0 = dump::stats().timeouts;
    for (int i = 0; i < 500; ++i) {
        int64_t t0 = esp_timer_get_time();
        bad += !dump::capture(cfg.n, dump::Mode::Direct, &tm, &fb);
        direct.add((double)(esp_timer_get_time() - t0));
    }
    mp::MeterResult r;
    for (int i = 0; i < 200; ++i) {
        int64_t t0 = esp_timer_get_time();
        meter.measure(dump::words(), cfg.gain, r);
        met.add((double)(esp_timer_get_time() - t0));
    }
    Acc fast;
    float fastDb = 0;
    for (int i = 0; i < 200; ++i) {
        int64_t t0 = esp_timer_get_time();
        fastDb = meter.power((const uint32_t*)dump::words());
        fast.add((double)(esp_timer_get_time() - t0));
    }
    say("  meter power() %.1f / %.1f us, %.3f dB vs measure() %.3f dB\n", fast.mean(), fast.mx, fastDb, r.db);
    for (int i = 0; i < 200; ++i) {
        int64_t t0 = esp_timer_get_time();
        bad += !visit(cfg.pilots[i % cfg.count] - cfg.offsetMhz, &tm, r, &fb, meter);
        vis.add((double)(esp_timer_get_time() - t0));
    }
    say("timer (us, avg/max), n=%d settle=%d:\n"
        "  hop (pll)  %7.1f / %7.1f\n  full setup %7.1f / %7.1f\n  stock dump %7.1f / %7.1f\n"
        "  direct     %7.1f / %7.1f  (timeouts %lu)\n  meter      %7.1f / %7.1f\n"
        "  visit      %7.1f / %7.1f  -> %d pilots: %.0f updates/s each\n  failed dumps %d\n",
        cfg.n, cfg.settleUs, hop.mean(), hop.mx, full.mean(), full.mx, stock.mean(), stock.mx, direct.mean(),
        direct.mx, (unsigned long)(dump::stats().timeouts - to0), met.mean(), met.mx, vis.mean(), vis.mx,
        cfg.count, 1e6 / (vis.mean() * cfg.count), bad);
    resetFilters();
}

// Stock against direct dumps on each pilot: raw dB mean and sd.
void compare(int count) {
    say("pilot  stock mean/sd   direct mean/sd   (raw dB, %d dumps each)\n", count);
    for (int i = 0; i < cfg.count; ++i) {
        Acc s, d;
        radio::hop(cfg.pilots[i] - cfg.offsetMhz);
        radio::forceGain(cfg.gain);
        esp_rom_delay_us(500);
        mp::MeterResult r;
        int64_t tm;
        bool fb;
        for (int j = 0; j < count; ++j) {
            if (dump::capture(cfg.n, dump::Mode::Stock, &tm, &fb)) {
                meter.measure(dump::words(), cfg.gain, r);
                s.add(r.db);
            }
            if (dump::capture(cfg.n, dump::Mode::Direct, &tm, &fb)) {
                meter.measure(dump::words(), cfg.gain, r);
                d.add(r.db);
            }
        }
        say("%5d  %6.2f / %4.2f   %6.2f / %4.2f   diff %+.2f\n", cfg.pilots[i], s.mean(), s.sd(), d.mean(),
            d.sd(), d.mean() - s.mean());
    }
    resetFilters();
}

// Research: where a PLL hop's time goes, and how soon after hopNoWait() (no
// fixed 300 us wait) a short dump reads the same as after a full hop. For
// each delay, hop in from `jump` MHz below with hopNoWait, wait, read PLL
// register 11 and take a 256-sample dump. skip: as for hopNoWait.
void hopProfile(int mhz, int jump, int skip) {
    mp::BandMeter m;
    if (!m.configure(kProfileSamples, cfg.offsetMhz * 1000000)) return say("hopprof: no memory\n");
    int lo = mhz - cfg.offsetMhz;
    Acc stage[5], total;
    for (int i = 0; i < 100; ++i) {
        uint32_t s[5];
        radio::hop(lo - jump);
        int64_t t0 = esp_timer_get_time();
        radio::hopNoWait(lo, s, skip);
        total.add((double)(esp_timer_get_time() - t0));
        for (int k = 0; k < 5; ++k) stage[k].add(s[k]);
    }
    say("hopprof %d MHz (LO %d) from %d MHz below, skip %d; hopNoWait stages (us, avg/max):\n"
        "  pll+sdm+i2c %.1f/%.0f  restart_cal %.1f/%.0f  sdm_en %.1f/%.0f  ckgen_5g %.1f/%.0f  freq_mem %.1f/%.0f"
        "  total %.1f/%.0f\n",
        mhz, lo, jump, skip, stage[0].mean(), stage[0].mx, stage[1].mean(), stage[1].mx, stage[2].mean(), stage[2].mx,
        stage[3].mean(), stage[3].mx, stage[4].mean(), stage[4].mx, total.mean(), total.mx);

    // Steady state: full hop, 2 ms, then dumps.
    Acc ref, refReg;
    radio::hop(lo);
    radio::forceGain(cfg.gain);
    esp_rom_delay_us(2000);
    for (int i = 0; i < 40; ++i) {
        int64_t tm;
        bool fb;
        mp::MeterResult r;
        refReg.add(radio::pllReg(11));
        if (dump::capture(kProfileSamples, cfg.mode, &tm, &fb)) m.measure(dump::words(), cfg.gain, r), ref.add(r.db);
    }
    say("  steady: dB %.2f sd %.2f  reg11 %.1f (max %.0f)\n  delay_us  dB_mean  dB_sd  vs_steady  reg11\n",
        ref.mean(), ref.sd(), refReg.mean(), refReg.mx);
    constexpr int kReps = 12;
    static const int kDelays[] = {0, 5, 10, 15, 20, 30, 40, 60, 80, 100, 150, 200, 300};
    for (int d : kDelays) {
        Acc db, reg;
        for (int j = 0; j < kReps; ++j) {
            radio::hop(lo - jump);
            radio::hopNoWait(lo, nullptr, skip);
            radio::forceGain(cfg.gain);
            if (d) esp_rom_delay_us(d);
            reg.add(radio::pllReg(11));
            int64_t tm;
            bool fb;
            mp::MeterResult r;
            if (dump::capture(kProfileSamples, cfg.mode, &tm, &fb)) m.measure(dump::words(), cfg.gain, r), db.add(r.db);
        }
        say("  %6d  %7.2f  %5.2f  %+7.2f  %5.1f\n", d, db.mean(), db.sd(), db.mean() - ref.mean(), reg.mean());
    }
    resetFilters();
}

// Research: occasional high readings right after a hop. count hops from
// 37 MHz below onto mhz, then one 256-sample dump each. how: 0 stock hop,
// 1 hopNoWait, 2 hopNoWait skip 3, 3 no hop at all (stays on mhz).
// Reports dumps whose gain field strays from the forced index, that clip,
// or that read 6 dB over the median, with details of the first few.
void hopSpikes(int mhz, int count, int how) {
    mp::BandMeter m;
    if (!m.configure(kProfileSamples, cfg.offsetMhz * 1000000)) return say("hopspikes: no memory\n");
    int lo = mhz - cfg.offsetMhz;
    static float db[kMaxSpikeHops];
    static uint8_t gmin[kMaxSpikeHops], gmax[kMaxSpikeHops];
    static uint16_t clips[kMaxSpikeHops], firstBad[kMaxSpikeHops];
    if (count > kMaxSpikeHops) count = kMaxSpikeHops;
    radio::hop(lo);
    radio::forceGain(cfg.gain);
    for (int i = 0; i < count; ++i) {
        if (how != 3) {
            radio::hop(lo - 37);
            radio::forceGain(cfg.gain);
            if (how == 0) radio::hop(lo);
            else radio::hopNoWait(lo, nullptr, how == 2 ? 3 : 0);
            radio::forceGain(cfg.gain);
        }
        int64_t tm;
        bool fb;
        mp::MeterResult r;
        db[i] = NAN;
        if (!dump::capture(kProfileSamples, cfg.mode, &tm, &fb)) continue;
        m.measure(dump::words(), cfg.gain, r);
        db[i] = r.db;
        clips[i] = (uint16_t)r.clips;
        const volatile uint32_t* w = dump::words();
        gmin[i] = 127, gmax[i] = 0, firstBad[i] = 0xFFFF;
        for (int k = 0; k < kProfileSamples; ++k) {
            int g = mp::wordGain(w[k]);
            if (g < gmin[i]) gmin[i] = (uint8_t)g;
            if (g > gmax[i]) gmax[i] = (uint8_t)g;
            if (g != cfg.gain && firstBad[i] == 0xFFFF) firstBad[i] = (uint16_t)k;
        }
    }
    static float sorted[kMaxSpikeHops];
    int n = 0;
    for (int i = 0; i < count; ++i)
        if (!isnan(db[i])) sorted[n++] = db[i];
    std::sort(sorted, sorted + n);
    float med = n ? sorted[n / 2] : 0;
    int high = 0, gainBad = 0, clipped = 0, shown = 0;
    for (int i = 0; i < count; ++i) {
        if (isnan(db[i])) continue;
        bool h = db[i] > med + 6, g = gmin[i] != cfg.gain || gmax[i] != cfg.gain, c = clips[i] > 0;
        high += h, gainBad += g, clipped += c;
        if ((h || g || c) && shown < 8) {
            ++shown;
            say("  #%d: %.2f dB, gain field %u..%u (first stray word %d), clips %u\n", i, db[i], gmin[i], gmax[i],
                firstBad[i] == 0xFFFF ? -1 : firstBad[i], clips[i]);
        }
    }
    static const char* names[] = {"stock hop", "hopNoWait", "hopNoWait skip 3", "no hop"};
    say("hopspikes %d MHz, %s, %d dumps (%d complete): median %.2f dB, high %d, gain strayed %d, clipped %d\n", mhz,
        names[how], count, n, med, high, gainBad, clipped);
    resetFilters();
}

// Research: the receive passband and image rejection against LO offset.
// For a carrier at mhz, put the LO at each offset below it (negative: above)
// and read the band power at the carrier and at its mirror. Says whether
// one dump can serve two pilots 37 MHz apart (LO between them, +-18.5 MHz).
void bandShape(int mhz) {
    say("bandshape %d MHz, n %d, gain %d, bw %d\n  offset_MHz  signal_dB  mirror_dB  rejection\n", mhz, cfg.n,
        cfg.gain, cfg.bw);
    for (int off2 = -76; off2 <= 76; off2 += 3) {   // half-MHz units, -38..+38 MHz
        if (off2 == 0) continue;
        int offHz = off2 * 500000;
        mp::BandMeter sig, img;
        if (!sig.configure(cfg.n, offHz) || !img.configure(cfg.n, -offHz)) return say("bandshape: no memory\n");
        radio::hop(mhz - off2 / 2);
        // Integer-MHz PLL: odd half-MHz offsets put the LO 0.5 MHz off, which
        // the meter's ~10 MHz band absorbs.
        radio::forceGain(cfg.gain);
        esp_rom_delay_us(300);
        Acc s, m;
        for (int i = 0; i < 16; ++i) {
            int64_t tm;
            bool fb;
            mp::MeterResult r;
            if (!dump::capture(cfg.n, cfg.mode, &tm, &fb)) continue;
            sig.measure(dump::words(), cfg.gain, r);
            s.add(r.db);
            img.measure(dump::words(), cfg.gain, r);
            m.add(r.db);
        }
        say("  %+6.1f  %8.2f  %8.2f  %+7.2f\n", off2 / 2.0, s.mean(), m.mean(), s.mean() - m.mean());
    }
    resetFilters();
}

// Raw capture with the LO at exactly mhz, sent as 'C' chunks.
void capture(int mhz, int n) {
    static uint16_t id = 0;
    radio::hop(mhz);
    radio::forceGain(cfg.gain);
    esp_rom_delay_us(500);
    int64_t tm;
    bool fb;
    if (!dump::capture(n, cfg.mode, &tm, &fb)) return say("capture: dump incomplete\n");
    const volatile uint32_t* w = dump::words();
    int clips = 0, gmin = 127, gmax = 0;
    for (int i = 0; i < n; ++i) {
        int vi = mp::wordI(w[i]), vq = mp::wordQ(w[i]), g = mp::wordGain(w[i]);
        clips += (vi >= 511 || vi <= -512 || vq >= 511 || vq <= -512);
        if (g < gmin) gmin = g;
        if (g > gmax) gmax = g;
    }
    ++id;
    static uint8_t chunk[sizeof(mp::CaptureHeader) + 256 * 4];
    int lost = 0;
    for (int first = 0; first < n; first += 256) {
        int cnt = n - first < 256 ? n - first : 256;
        mp::CaptureHeader h = {id, (uint16_t)mhz, (uint8_t)cfg.gain, (uint8_t)cfg.bw, (uint16_t)n,
                               (uint16_t)first, (uint16_t)cnt};
        memcpy(chunk, &h, sizeof h);
        for (int i = 0; i < cnt; ++i) {
            uint32_t v = w[first + i];
            memcpy(chunk + sizeof h + 4 * i, &v, 4);
        }
        lost += !hostlink::send(mp::kTypeCapture, chunk, (uint16_t)(sizeof h + 4 * cnt), 50);
    }
    say("capture id %u: LO %d MHz, n %d, gain field %d..%d (forced %d), clips %d, chunks lost %d\n", id, mhz, n,
        gmin, gmax, cfg.gain, clips, lost);
    resetFilters();
}

// Does a dump disturb the lower half of the reserved bank?
void sramTest() {
    volatile uint32_t* lo = (volatile uint32_t*)0x40820000;
    const int words = 0x10000 / 4;
    for (int i = 0; i < words; ++i) lo[i] = 0x9E3779B9u * (uint32_t)(i + 1);
    int64_t tm;
    bool fb;
    int fails = 0;
    for (int j = 0; j < 100; ++j) fails += !dump::capture(cfg.n, cfg.mode, &tm, &fb);
    int bad = 0;
    for (int i = 0; i < words; ++i) bad += lo[i] != 0x9E3779B9u * (uint32_t)(i + 1);
    say("sramtest: 100 dumps (%d failed), %d of %d words in 0x40820000-0x4082FFFF changed\n", fails, bad, words);
}

}  // namespace bench
