#include "image_profile.h"
// PC tests for the FPVGate RF-node protocol (docs/LINK_PROTOCOL.md), driving
// node::Core through a fake radio and UART.
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "node_core.h"

static int checks = 0, fails = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("  FAIL %s (%s:%d)\n", #c, __FILE__, __LINE__); \
        }                                                           \
    } while (0)

struct FakeRadio : node::RadioPort {
    int tunedMhz = 0, gain = -1, tunes = 0;
    bool failTune = false, failMeasure = false;
    int measures = 0;
    float sampleStepDb = 0;
    float level = 0;
    bool tune(int mhz, int g) override {
        ++tunes;
        if (failTune) return false;
        tunedMhz = mhz;
        gain = g;
        return true;
    }
    void setGain(int g) override { gain = g; }
    std::vector<int> hops;   // scan mode retunes, in order
    float slotLevel[8] = {};
    bool useSlotLevel = false;
    uint32_t clock = 1000;
    void hop(int mhz, int g) override {
        hops.push_back(mhz);
        tunedMhz = mhz;
        gain = g;
    }
    bool measure(float* db, uint32_t* tUs) override {
        ++measures;
        clock += 110;   // about one fast hop and dump
        *tUs = clock;
        if (failMeasure) return false;
        *db = level;
        if (useSlotLevel)
            for (int i = 0; i < 8; ++i)
                if (tunedMhz == 5658 + 37 * i) *db = slotLevel[i];
        *db += sampleStepDb * measures;
        return true;
    }
    int gainMax() override { return 89; }
};

// A decoded scan record.
struct Rec {
    uint8_t seq = 0, mask = 0;
    uint32_t t0 = 0;
    std::vector<uint16_t> value, dt;
};

struct TimedSample { unsigned slot; uint16_t value; uint32_t time; };
static std::vector<TimedSample> timedSamples;
static void timingSample(unsigned slot, uint16_t value, uint32_t time) {
    timedSamples.push_back({slot, value, time});
}

struct FakeIo : node::Io {
    std::vector<std::string> out;   // every line written, without the newline
    std::vector<Rec> recs;          // every scan record, decoded
    int badRecs = 0;
    std::string pending;            // bytes "in the UART FIFO"
    void write(const char* l, size_t n) override {
        if (n && (uint8_t)l[0] == node::kRecordSync) return record((const uint8_t*)l, n);
        std::string s(l, n);
        if (!s.empty() && s.back() == '\n') s.pop_back();
        out.push_back(s);
    }
    bool rxPending() override { return !pending.empty(); }
    void record(const uint8_t* b, size_t n) {
        size_t len = b[1];
        if (n != len + 3 || node::crc8(b + 1, len + 1) != b[len + 2] || len < 7 || b[2] != node::kRecordScan) {
            ++badRecs;
            return;
        }
        const uint8_t* p = b + 2;
        Rec r;
        r.seq = p[1];
        r.t0 = (uint32_t)p[2] | (uint32_t)p[3] << 8 | (uint32_t)p[4] << 16 | (uint32_t)p[5] << 24;
        r.mask = p[6];
        int slots = 0;
        for (int i = 0; i < 8; ++i) slots += (r.mask >> i) & 1;
        if (len != 7u + 4u * slots) {
            ++badRecs;
            return;
        }
        for (int k = 0; k < slots; ++k) {
            r.value.push_back((uint16_t)(p[7 + 4 * k] | p[8 + 4 * k] << 8));
            r.dt.push_back((uint16_t)(p[9 + 4 * k] | p[10 + 4 * k] << 8));
        }
        recs.push_back(r);
    }
};

// A framed line, as the S3 builds it.
// onVisit: what each visit sees of the cycle so far.
struct Visit {
    size_t hops, samples, recs;
};
static std::vector<Visit> visits;
static const FakeRadio* visitRadio = nullptr;
static const FakeIo* visitIo = nullptr;
static void recordVisit() {
    visits.push_back({visitRadio->hops.size(), timedSamples.size(), visitIo->recs.size()});
}

static std::string frame(const char* payload) {
    char b[128];
    node::formatLine(payload, b, sizeof b);
    return b;
}

struct Rig {
    FakeRadio radio;
    FakeIo io;
    node::Core core{radio, io};
    uint32_t now = 0;
    Rig() { core.boot(0, 30, true); }
    // Bytes arrive in the FIFO; the main loop drains them, then steps.
    void rx(const std::string& bytes) {
        io.pending += bytes;
        drain();
    }
    void drain() {
        std::string b;
        b.swap(io.pending);
        for (char c : b) core.onByte(c, now);
    }
    void run(uint32_t us, uint32_t tick = 100) {
        for (uint32_t t = 0; t < us; t += tick) {
            now += tick;
            core.step(now);
        }
    }
    int countPrefix(const char* p, size_t from = 0) const {
        int n = 0;
        for (size_t i = from; i < io.out.size(); ++i) n += io.out[i].rfind(p, 0) == 0;
        return n;
    }
    // Strip and verify the checksum of an output line.
    static bool valid(const std::string& l) {
        size_t star = l.rfind('*');
        if (star == std::string::npos || l.size() != star + 3) return false;
        char hex[3];
        snprintf(hex, sizeof hex, "%02X", node::xorSum(l.data(), star));
        return l.compare(star + 1, 2, hex) == 0;
    }
};

int main() {
    // ---- framing ----
    // The spec's examples Q*51 and S,5732,40,OK,1*61 are right; its F,5732*60
    // and G,40*74 are not (the XORs are 69 and 6F).
    CHECK(frame("Q") == "Q*51\n");
    CHECK(frame("S,5732,40,OK,1") == "S,5732,40,OK,1*61\n");
    CHECK(frame("F,5732") == "F,5732*69\n");
    CHECK(frame("G,40") == "G,40*6F\n");
    {
        node::LineReader r;
        const char* p = nullptr;
        for (char c : frame("F,5732")) p = r.feed(c);
        CHECK(p && !strcmp(p, "F,5732"));
        std::string bad = "F,5732*00\n";   // wrong checksum
        for (char c : bad) p = r.feed(c);
        CHECK(!p && r.bad == 1);
        for (char c : std::string("F,5732\n")) p = r.feed(c);   // no checksum
        CHECK(!p && r.bad == 2);
        std::string q = "Q*51\n", ql = "Q*5a\n";
        for (char c : ql) p = r.feed(c);
        CHECK(!p && r.bad == 3);   // lower case / wrong: rejected
        std::string big(150, 'X');
        big += "\n";
        for (char c : big) p = r.feed(c);
        CHECK(!p && r.overflow == 1);
        for (char c : q) p = r.feed(c);   // resynchronised at the next line
        CHECK(p && !strcmp(p, "Q"));
        std::string crlf = frame("Q");
        crlf.insert(crlf.size() - 1, "\r");
        for (char c : crlf) p = r.feed(c);
        CHECK(p && !strcmp(p, "Q"));
    }

    // ---- boot and Q ----
    {
        Rig g;
        CHECK(g.io.out.size() == 1 && g.io.out[0].rfind("S,0,30,ERR_FREQ,3,?,?,0*", 0) == 0);
        size_t n = g.io.out.size();
        g.rx(frame("Q"));
        CHECK(g.io.out.size() == n + 1 && g.io.out.back().rfind("S,", 0) == 0);   // immediately
        g.run(5000);
        CHECK(g.countPrefix("R,") == 0);   // no frequency: no samples
        for (auto& l : g.io.out) CHECK(Rig::valid(l));
    }

    // ---- F, G, range ----
    {
        Rig g;
        g.rx(frame("F,5180"));
        CHECK(g.core.state() == node::State::Tuning);
        CHECK(g.io.out.back().rfind("S,5180,30,TUNING,3,", 0) == 0);
        g.run(300);
        CHECK(g.core.state() == node::State::Ok && g.radio.tunedMhz == 5180);
        g.rx(frame("F,5885"));
        g.run(300);
        CHECK(g.core.state() == node::State::Ok && g.radio.tunedMhz == 5885);
        g.rx(frame("F,5917"));
        g.run(300);
        CHECK(g.core.state() == node::State::Ok && g.radio.tunedMhz == 5917);

        size_t mark = g.io.out.size();
        g.rx(frame("F,5179"));
        CHECK(g.core.state() == node::State::ErrFreq);
        CHECK(g.io.out.back().rfind("S,5179,30,ERR_FREQ,3,", 0) == 0);
        g.run(20000);
        CHECK(g.countPrefix("R,", mark) == 0);
        g.rx(frame("F,5918"));
        CHECK(g.core.state() == node::State::ErrFreq);
        mark = g.io.out.size();
        g.run(20000);
        CHECK(g.countPrefix("R,", mark) == 0);

        for (int gain : {0, 40, 89}) {
            char cmd[16];
            snprintf(cmd, sizeof cmd, "G,%d", gain);
            g.rx(frame(cmd));
            CHECK(g.core.gain() == gain);
        }
        g.rx(frame("G,90"));   // rejected, old gain kept and reported
        CHECK(g.core.gain() == 89 && g.io.out.back().rfind("S,5918,89,ERR_FREQ", 0) == 0);
        g.rx(frame("G,abc"));
        CHECK(g.core.gain() == 89);
    }

    // ---- F then G back to back: one final OK after both, gain applied ----
    {
        Rig g;
        g.rx(frame("F,5732") + frame("G,40"));
        size_t mark = g.io.out.size();
        g.run(300);
        CHECK(g.core.state() == node::State::Ok);
        CHECK(g.radio.tunedMhz == 5732 && g.radio.gain == 40);
        CHECK(g.countPrefix("S,5732,40,OK", mark) == 1);
        // G arrives while the retune is running: OK waits for it.
        Rig h;
        h.rx(frame("F,5732"));
        h.io.pending = frame("G,44");   // in the FIFO, not read yet
        h.core.step(h.now += 100);      // retune happens, but input is waiting
        CHECK(h.core.state() == node::State::Tuning);
        h.drain();
        h.run(300);
        CHECK(h.core.state() == node::State::Ok && h.radio.gain == 44);
        CHECK(h.countPrefix("S,5732,44,OK") == 1 && h.countPrefix("S,5732,30,OK") == 0);
    }

    // ---- runtime: rate, no R during TUNING, wrap, heartbeat ----
    {
        Rig g;
        g.radio.level = -2.8f;
        g.rx(frame("F,5880"));
        // Nothing but status between F and OK.
        size_t ok = 0;
        g.run(100);
        for (size_t i = 0; i < g.io.out.size(); ++i)
            if (g.io.out[i].rfind("S,5880,30,OK", 0) == 0) ok = i;
        CHECK(ok > 0);
        for (size_t i = 0; i < ok; ++i) CHECK(g.io.out[i].rfind("R,", 0) != 0);
        size_t mark = g.io.out.size();
        g.run(1000000);   // 1 s
        int r = g.countPrefix("R,", mark);
        printf("samples in 1 s: %d\n", r);
        CHECK(r >= 990 && r <= 1001);
        CHECK(g.countPrefix("S,", mark) >= 1);   // heartbeat
        // Sequence wraps 255 -> 0.
        bool wrapped = false;
        for (size_t i = mark + 1; i < g.io.out.size(); ++i) {
            if (g.io.out[i].rfind("R,0,", 0) == 0 && i > mark && g.io.out[i - 1].rfind("R,255,", 0) == 0) wrapped = true;
        }
        CHECK(wrapped);
        // Idle level maps to a steady value: -2.8 dB -> about 116 on the
        // 10-bit wire scale.
        CHECK(g.io.out.back().rfind("R,", 0) == 0 || g.io.out.back().rfind("S,", 0) == 0);
        CHECK(g.core.rssiFromDb(-2.8f) == 116);
        // Monotonic and bounded.
        int prev = -1;
        bool mono = true;
        for (float db = -40; db < 90; db += 0.25f) {
            int v = g.core.rssiFromDb(db);
            if (v < prev || v > 1023) mono = false;
            prev = v;
        }
        CHECK(mono && g.core.rssiFromDb(-100) == 0 && g.core.rssiFromDb(100) == 1023);
        for (auto& l : g.io.out) CHECK(Rig::valid(l));

        // Heartbeat with no frequency at all.
        Rig h;
        h.run(3000000);
        CHECK(h.countPrefix("S,") >= 4);   // boot + at least one a second
    }

    // ---- a failed retune is ERR_RF, never OK; failed dumps lead to ERR_RF ----
    {
        Rig g;
        g.radio.failTune = true;
        g.rx(frame("F,5732"));
        g.run(5000);
        CHECK(g.core.state() == node::State::ErrRf);
        CHECK(g.countPrefix("S,5732,30,OK") == 0 && g.countPrefix("S,5732,30,ERR_RF") >= 1);
        CHECK(g.countPrefix("R,") == 0);
        g.radio.failTune = false;   // a new F recovers
        g.rx(frame("F,5732"));
        g.run(500);
        CHECK(g.core.state() == node::State::Ok);
        g.radio.failMeasure = true;
        g.run(20000);
        CHECK(g.core.state() == node::State::ErrRf);
    }

    // ---- a second tune cannot leak samples from the first ----
    {
        Rig g;
        g.radio.level = 30;
        g.rx(frame("F,5732"));
        g.run(5000);
        // F for a new frequency lands in the FIFO between a measurement and
        // its send: that sample must be dropped.
        uint32_t before = g.core.samples;
        g.io.pending = frame("F,5880");
        g.core.step(g.now += 1000);   // measures, sees input waiting, drops it
        CHECK(g.core.samples == before && g.core.staleDropped == 1);
        size_t mark = g.io.out.size();
        g.drain();
        CHECK(g.io.out.back().rfind("S,5880,30,TUNING", 0) == 0);
        // Everything after the TUNING line and before OK is status only.
        g.run(200);
        bool okSeen = false, leak = false;
        for (size_t i = mark; i < g.io.out.size(); ++i) {
            if (g.io.out[i].rfind("S,5880,30,OK", 0) == 0) okSeen = true;
            if (!okSeen && g.io.out[i].rfind("R,", 0) == 0) leak = true;
        }
        CHECK(okSeen && !leak);
        // Round robin over 8 channels, 20 ms each, like the S3.
        const int ch[8] = {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5880};
        int wrongAssoc = 0;
        for (int round = 0; round < 3; ++round)
            for (int k = 0; k < 8; ++k) {
                char cmd[16];
                snprintf(cmd, sizeof cmd, "F,%d", ch[k]);
                g.rx(frame(cmd) + frame("G,30"));
                size_t m2 = g.io.out.size();
                g.run(20000);
                if (g.radio.tunedMhz != ch[k]) ++wrongAssoc;
                char okl[32];
                snprintf(okl, sizeof okl, "S,%d,30,OK", ch[k]);
                CHECK(g.countPrefix(okl, m2) == 1);
                int r = g.countPrefix("R,", m2);
                CHECK(r >= 18 && r <= 20);
            }
        CHECK(wrongAssoc == 0);
    }

    // ---- scan mode: P, records, slot order, timing ----
    {
        Rig g;
        g.radio.useSlotLevel = true;
        for (int i = 0; i < 8; ++i) g.radio.slotLevel[i] = -2.8f + 4 * i;
        g.rx(frame("P,5658,5695,5732,5769,5806,5843,5880,5917"));
        CHECK(g.core.state() == node::State::Scan && g.core.scanMask() == 0xFF);
        CHECK(g.io.out.back().rfind("S,0,30,SCAN,3,", 0) == 0);
        size_t lines = g.io.out.size();
        for (int i = 0; i < 100; ++i) g.core.step(g.now += 900);
        CHECK(g.io.recs.size() == 100 && g.io.badRecs == 0);
        CHECK(g.countPrefix("R,", lines) == 0);   // records only, no R lines
        bool order = g.radio.hops.size() == 800, seq = true, dt = true, values = true;
        for (size_t i = 0; order && i < g.radio.hops.size(); ++i) order = g.radio.hops[i] == 5658 + 37 * (int)(i % 8);
        for (size_t i = 0; i < g.io.recs.size(); ++i) {
            const Rec& r = g.io.recs[i];
            seq = seq && r.seq == (uint8_t)i && r.mask == 0xFF && r.value.size() == 8;
            for (int k = 0; k < 8 && k < (int)r.value.size(); ++k) {
                dt = dt && r.dt[k] == 110 * k;
                values = values && r.value[k] == g.core.rssiFromDb(-2.8f + 4 * k);
            }
        }
        CHECK(order && seq && dt && values);
        // Consecutive records follow on in time: each t0 is one cycle on.
        CHECK(g.io.recs[1].t0 - g.io.recs[0].t0 == 8 * 110);
        CHECK(g.core.cycles == 100 && g.core.samples == 800);
        // Heartbeat continues in scan mode.
        g.run(1000000, 1000);
        CHECK(g.countPrefix("S,0,30,SCAN", lines) >= 1);
        for (auto& l : g.io.out) CHECK(Rig::valid(l));
    }

    // ---- repeated frequencies share one capture, filter and timestamp ----
    {
        Rig g;
        g.radio.sampleStepDb = 2;  // every physical capture is different
        g.core.onScanSample = timingSample;
        timedSamples.clear();
        g.rx(frame("P,0,5658,5695,5658,0,5695,5732,5658"));
        g.core.step(g.now);
        CHECK(g.radio.measures == 3 && g.radio.hops.size() == 3);
        CHECK(g.core.samples == 6 && g.io.badRecs == 0);
        CHECK(g.io.recs.size() == 1 && g.io.recs[0].mask == 0xEE);
        const Rec r = g.io.recs[0];
        CHECK(r.value[0] == r.value[2] && r.value[0] == r.value[5]);
        CHECK(r.value[1] == r.value[3] && r.value[0] != r.value[1]);
        CHECK((r.dt == std::vector<uint16_t>{0, 110, 0, 110, 220, 0}));
        CHECK(timedSamples.size() == 6);
        const unsigned slots[] = {1, 2, 3, 5, 6, 7};
        for (unsigned i = 0; i < 6; ++i) {
            CHECK(timedSamples[i].slot == slots[i]);
            CHECK(timedSamples[i].value == r.value[i]);
            CHECK(timedSamples[i].time == r.t0 + r.dt[i]);
        }
        g.core.step(g.now += 999);
        CHECK(g.io.recs.size() == 1);  // shared scans do not flood the UART
        g.core.step(++g.now);
        CHECK(g.io.recs.size() == 2 && g.radio.measures == 6);
        CHECK(g.io.recs.back().value[0] != r.value[0]);  // fresh next cycle

        // A failed shared capture is flagged on every alias, with no callbacks
        // or retries for aliases. Recovery uses a fresh capture next cycle.
        g.radio.failMeasure = true;
        timedSamples.clear();
        const uint32_t samples = g.core.samples;
        g.core.step(g.now += 1000);
        CHECK(g.core.failedDumps == 3 && g.radio.measures == 9);
        CHECK(g.core.samples == samples && timedSamples.empty());
        for (uint16_t v : g.io.recs.back().value) CHECK(v & node::kValueFailed);
        g.radio.failMeasure = false;
        g.core.step(g.now += 1000);
        CHECK(timedSamples.size() == 6 && g.core.samples == samples + 6);

        // Reassigning frequencies also resets the canonical filter and schedule.
        g.radio.sampleStepDb = 0;
        g.radio.level = 30;
        g.rx(frame("P,0,5695,5658,5695"));
        g.core.step(g.now);
        CHECK(g.io.recs.back().mask == 0x0E);
        CHECK(g.io.recs.back().value.size() == 3);
        for (uint16_t v : g.io.recs.back().value) CHECK(v == g.core.rssiFromDb(30));
        CHECK((g.io.recs.back().dt == std::vector<uint16_t>{0, 110, 0}));
    }
    {
        Rig g;
        g.now = 0xFFFFFE00u;
        g.radio.clock = 0xFFFFFFCDu;
        g.rx(frame("P,5658,5658,5658,5658,5658,5658,5658,5658"));
        g.core.step(g.now);
        CHECK(g.radio.measures == 1 && g.core.samples == 8);
        CHECK(g.io.recs[0].t0 < 110);  // capture clock wrapped
        for (uint16_t dt : g.io.recs[0].dt) CHECK(dt == 0);
        g.core.step(g.now += 999);
        CHECK(g.io.recs.size() == 1);
        g.core.step(++g.now);
        CHECK(g.io.recs.size() == 2 && g.radio.measures == 2);
    }

    // ---- scan mode: slots off, bad lists, commands mid-cycle, F, G, failures ----
    {
        Rig g;
        g.rx(frame("P,0,5695,0,5769"));
        CHECK(g.core.state() == node::State::Scan && g.core.scanMask() == 0x0A);
        g.core.step(g.now += 900);
        CHECK(g.io.recs.size() == 1 && g.io.recs[0].mask == 0x0A && g.io.recs[0].value.size() == 2);
        CHECK(g.radio.hops.size() == 2 && g.radio.hops[0] == 5695 && g.radio.hops[1] == 5769);
        // A bad list is rejected whole and the old slots stay.
        for (const char* bad : {"P,5658,abc", "P,5658,5179", "P,5658,,5695", "P,1,2,3,4,5,6,7,8,9", "P,"}) {
            uint32_t rej = g.core.rejected;
            g.rx(frame(bad));
            CHECK(g.core.rejected == rej + 1 && g.core.scanMask() == 0x0A);
        }
        // All slots off: no frequency, no records.
        g.rx(frame("P,0,0,0,0,0,0,0,0"));
        CHECK(g.core.state() == node::State::NoFreq && g.core.scanMask() == 0);
        size_t recs = g.io.recs.size();
        g.run(5000);
        CHECK(g.io.recs.size() == recs);
        // A command waiting in the FIFO ends the cycle unsent.
        g.rx(frame("P,5658,5695,5732"));
        g.io.pending = frame("Q");
        recs = g.io.recs.size();
        g.core.step(g.now += 900);
        CHECK(g.io.recs.size() == recs && g.core.abortedCycles == 1);
        g.drain();
        g.core.step(g.now += 900);
        CHECK(g.io.recs.size() == recs + 1);
        // G in scan mode: stays in SCAN, next hops use the new gain.
        g.rx(frame("G,44"));
        CHECK(g.core.state() == node::State::Scan && g.io.out.back().rfind("S,0,44,SCAN", 0) == 0);
        g.core.step(g.now += 900);
        CHECK(g.radio.gain == 44);
        // Failed dumps are flagged; a long run of them is ERR_RF.
        g.radio.failMeasure = true;
        g.core.step(g.now += 900);
        CHECK(!g.io.recs.empty() && (g.io.recs.back().value[0] & node::kValueFailed));
        g.run(100000, 900);
        CHECK(g.core.state() == node::State::ErrRf);
        g.radio.failMeasure = false;
        g.rx(frame("P,5658"));   // a new list recovers
        CHECK(g.core.state() == node::State::Scan);
        // F leaves scan mode for the single-frequency protocol.
        g.rx(frame("F,5732"));
        g.run(300);
        CHECK(g.core.state() == node::State::Ok && g.core.scanMask() == 0);
        recs = g.io.recs.size();
        size_t mark = g.io.out.size();
        g.run(10000);
        CHECK(g.io.recs.size() == recs && g.countPrefix("R,", mark) >= 9);
    }

    // ---- firmware update (fw 3) ----
    {
        // The image in memory, checked like the real port: size and SHA-256
        // are compared at the end (here a byte-sum stands in for the hash).
        struct FakeUpdate : node::UpdatePort {
            uint32_t size = 0;
            std::string image;
            int begins = 0, aborts = 0, restarts = 0;
            bool failWrite = false, finished = false;
            bool begin(uint32_t s, const uint8_t*) override { ++begins, size = s, image.clear(); return true; }
            bool write(const uint8_t* d, size_t n) override {
                if (failWrite) return false;
                image.append((const char*)d, n);
                return true;
            }
            bool finish() override { return finished = image.size() == size; }
            void abort() override { ++aborts, image.clear(); }
            void restart() override { ++restarts; }
        };
        // One chunk as the S3 frames it.
        auto chunk = [](uint32_t offset, const std::string& data) {
            std::string pl = "W";
            for (int b = 0; b < 4; ++b) pl += (char)(offset >> (8 * b));
            pl += data;
            std::string f(1, (char)node::kChunkSync);
            f += (char)pl.size();
            f += pl;
            std::string crcIn(1, (char)pl.size());
            crcIn += pl;
            f += (char)node::crc8((const uint8_t*)crcIn.data(), crcIn.size());
            return f;
        };
        const std::string sha(64, 'a');
        std::string image;
        for (int i = 0; i < 1000; ++i) image += (char)(i * 7 + 3);   // every byte value, '\n' and 0xA5/0xA6 too

        FakeRadio radio;
        FakeIo io;
        FakeUpdate up;
        node::Core core(radio, io, &up);
        core.setIdentity("1.0.0", "c5zero");
        core.boot(0, 30, true);
        CHECK(io.out.back().rfind("S,0,30,ERR_FREQ,3,1.0.0,c5zero,0*", 0) == 0);
        auto rx = [&](const std::string& b) { for (char c : b) core.onByte(c, 0); };
        rx(frame("P,5658,5695"));
        CHECK(core.state() == node::State::Scan);
        // The status counts the host's valid lines: P, then this Q. A bad
        // checksum is not a line the C5 heard.
        CHECK(io.out.back().rfind("S,0,30,SCAN,3,1.0.0,c5zero,1*", 0) == 0);
        rx("Q*00\n");
        CHECK(io.out.back().rfind("S,0,30,SCAN,3,1.0.0,c5zero,1*", 0) == 0);
        rx(frame("Q"));
        CHECK(io.out.back().rfind("S,0,30,SCAN,3,1.0.0,c5zero,2*", 0) == 0);

        // Bad arguments are refused without leaving scan mode.
        rx(frame("U,1000,xyz"));
        CHECK(io.out.back().rfind("u,err,args", 0) == 0 && core.state() == node::State::Scan);

        rx(frame(("U,1000," + sha).c_str()));
        CHECK(up.begins == 1 && io.out.back().rfind("u,ready", 0) == 0);
        CHECK(core.state() == node::State::Update && core.scanMask() == 0);
        bool sawUpdate = false;
        for (auto& l : io.out) sawUpdate |= l.rfind("S,0,30,UPDATE,3,", 0) == 0;
        CHECK(sawUpdate);
        // No retuning while updating; Q still answers.
        rx(frame("P,5658"));
        CHECK(core.state() == node::State::Update);
        rx(frame("Q"));
        CHECK(io.out.back().rfind("S,0,30,UPDATE", 0) == 0);

        // In order, a lost ack (repeat), a corrupt chunk and a skipped offset.
        uint32_t off = 0;
        rx(chunk(0, image.substr(0, 250)));
        CHECK(io.out.back().rfind("u,ack,250*", 0) == 0);
        rx(chunk(0, image.substr(0, 250)));   // repeat: acknowledged, not written twice
        CHECK(io.out.back().rfind("u,ack,250*", 0) == 0 && up.image.size() == 250);
        std::string bad = chunk(250, image.substr(250, 250));
        bad[10] ^= 0x40;
        size_t before = io.out.size();
        rx(bad);
        CHECK(io.out.size() == before && core.badChunks == 1);   // dropped silently; the S3 times out and resends
        rx(chunk(500, image.substr(500, 250)));   // ahead of where it is: told where to resume
        CHECK(io.out.back().rfind("u,ack,250*", 0) == 0 && up.image.size() == 250);
        for (off = 250; off < image.size(); off += 250) rx(chunk(off, image.substr(off, 250)));
        CHECK(io.out.back().rfind("u,ack,1000*", 0) == 0 && up.image == image && core.chunks == 4);

        rx(frame("E"));
        CHECK(up.finished && up.restarts == 1 && io.out.back().rfind("u,done", 0) == 0);

        // A short image fails the check and does not restart.
        FakeIo io2;
        FakeUpdate up2;
        node::Core c2(radio, io2, &up2);
        c2.boot(0, 30, true);
        auto rx2 = [&](const std::string& b) { for (char c : b) c2.onByte(c, 0); };
        rx2(frame(("U,1000," + sha).c_str()));
        rx2(chunk(0, image.substr(0, 250)));
        // Errors are followed by a status line, so look back for them.
        auto saw = [&](const char* prefix) {
            for (auto& l : io2.out)
                if (l.rfind(prefix, 0) == 0) return true;
            return false;
        };
        rx2(frame("E"));
        CHECK(saw("u,err,verify") && up2.restarts == 0 && up2.aborts == 1);
        CHECK(c2.state() == node::State::NoFreq && io2.out.back().rfind("S,0,30,ERR_FREQ", 0) == 0);

        // Abandoned by the S3, and abandoned by silence.
        rx2(frame(("U,1000," + sha).c_str()));
        rx2(frame("A"));
        CHECK(saw("u,err,aborted") && up2.aborts == 2);
        rx2(frame(("U,1000," + sha).c_str()));
        c2.step(node::kUpdateIdleUs + 1);
        CHECK(saw("u,err,timeout") && up2.aborts == 3 && c2.state() == node::State::NoFreq);

        // A write failure ends it.
        rx2(frame(("U,1000," + sha).c_str()));
        up2.failWrite = true;
        rx2(chunk(0, image.substr(0, 250)));
        CHECK(saw("u,err,write") && c2.state() == node::State::NoFreq);

        // Without an update port, U is refused.
        Rig g;
        g.rx(frame(("U,1000," + sha).c_str()));
        CHECK(g.io.out.back().rfind("u,err,unsupported", 0) == 0 && g.core.state() == node::State::NoFreq);
    }

    {
        static unsigned callbacks = 0;
        callbacks = 0;
        Rig g;
        g.core.onScanSample = [](unsigned slot, uint16_t value, uint32_t) {
            ++callbacks;
            CHECK(slot < 2 && value <= 1023);
        };
        g.rx(frame("P,5658,5695"));
        for (unsigned i = 0; i < 20; ++i) g.core.step(i * 1000);
        CHECK(callbacks == 40);  // full-rate timing samples, not every 16th cycle
        g.radio.failMeasure = true;
        g.core.step(21000);
        CHECK(callbacks == 40);  // failed captures never create timing samples
    }
    {
        Rig g;
        g.rx(frame("unknown"));
        g.rx("Q*00\n");
        CHECK(g.core.statusQueries == 0);
        g.rx(frame("Q"));
        CHECK(g.core.statusQueries == 1);
    }
    {
        char aio[32] = "1.3.0+c5mkaio", legacy[32] = "1.3.0+xiaoc5";
        char historical[32] = "1.3.0-pre-1-d6d7+xiaoc5";
        char malformed[32];
        memset(malformed, 'x', sizeof malformed);
        CHECK(nodelink::compatibleImage(aio, historical));
        CHECK(!nodelink::compatibleImage(legacy, historical));
        CHECK(!nodelink::compatibleImage(historical, legacy));
        CHECK(nodelink::compatibleImage(legacy, legacy));
        CHECK(!nodelink::compatibleImage(aio, malformed));
    }
    {
        // Factory eFuse serial identity (I) and on-demand system health (H).
        Rig g;
        g.rx(frame("I"));
        CHECK(g.io.out.back().rfind("I,ERR*", 0) == 0);
        const uint8_t badMac[6] = {0x01, 0x22, 0x33, 0x44, 0x55, 0x66};  // multicast rejected
        g.core.setFactoryMac(badMac);
        g.rx(frame("I"));
        CHECK(g.io.out.back().rfind("I,ERR*", 0) == 0);
        const uint8_t mac[6] = {0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03};
        g.core.setFactoryMac(mac);
        g.rx(frame("I"));
        CHECK(g.io.out.back().rfind("I,C5MK-AABBCC010203*", 0) == 0);

        // H without callback returns safe defaults (-999 temp) and does not count as statusQueries.
        const uint32_t sqBefore = g.core.statusQueries;
        g.rx(frame("H"));
        CHECK(g.io.out.back().rfind("H,0,0,0,0,-999,0,0,0,0,0,0,0*", 0) == 0);
        CHECK(g.core.statusQueries == sqBefore);

        // H with hardware callback formats all 12 fields under kMaxLine with valid XOR checksum.
        g.core.onHealth = [](node::Health* out) {
            out->uptimeSec = 3600;
            out->freeHeap = 198432;
            out->minFreeHeap = 184120;
            out->largestBlock = 147456;
            out->tempC10 = 435;
            out->resetReason = 1;
            out->radioTimeouts = 2;
            out->radioIncomplete = 3;
            out->uartDriverErrors = 4;
        };
        g.rx(frame("H"));
        const std::string& hLine = g.io.out.back();
        CHECK(hLine.rfind("H,3600,198432,184120,147456,435,1,0,0,2,3,0,4*", 0) == 0);
        CHECK(hLine.size() <= node::kMaxLine);
        node::LineReader verifyReader;
        const char* verified = nullptr;
        for (char ch : hLine) verified = verifyReader.feed(ch);
        if (!verified) verified = verifyReader.feed('\n');
        CHECK(verified != nullptr && strcmp(verified, "H,3600,198432,184120,147456,435,1,0,0,2,3,0,4") == 0);

        // Too long for a line: no reply, never one cut short with a valid checksum.
        g.core.onHealth = [](node::Health* out) {
            out->uptimeSec = out->freeHeap = out->minFreeHeap = out->largestBlock = 4000000000u;
            out->radioTimeouts = out->radioIncomplete = out->uartDriverErrors = 4000000000u;
        };
        g.core.cycles = g.core.abortedCycles = 4000000000u;
        const size_t lines = g.io.out.size();
        g.rx(frame("H"));
        CHECK(g.io.out.size() == lines);
    }
    // ---- onVisit: once after each slot's capture, before the cycle's record ----
    {
        Rig g;
        visits.clear();
        timedSamples.clear();
        visitRadio = &g.radio;
        visitIo = &g.io;
        g.core.onScanSample = timingSample;
        g.core.onVisit = recordVisit;
        // Tuned to one channel, or idle: no scan, no visits.
        g.run(5000);
        g.rx(frame("F,5732"));
        g.run(20000);
        CHECK(visits.empty());

        g.rx(frame("P,5658,5695,5732,5769,5806,5843,5880,5917"));
        CHECK(g.core.state() == node::State::Scan);
        const size_t hops0 = g.radio.hops.size(), recs0 = g.io.recs.size();
        g.core.step(g.now += 900);
        CHECK(visits.size() == 8 && g.io.recs.size() == recs0 + 1);
        bool afterCapture = true, beforeRecord = true;
        for (size_t i = 0; i < visits.size(); ++i) {
            afterCapture = afterCapture && visits[i].hops == hops0 + i + 1 && visits[i].samples == i + 1;
            beforeRecord = beforeRecord && visits[i].recs == recs0;
        }
        CHECK(afterCapture && beforeRecord);
        for (int i = 0; i < 9; ++i) g.core.step(g.now += 900);
        CHECK(visits.size() == 80 && g.io.recs.size() == recs0 + 10);

        // Shared frequencies: a visit per enabled slot, aliases included,
        // though only three slots are captured.
        g.rx(frame("P,0,5658,5695,5658,0,5695,5732,5658"));
        visits.clear();
        g.core.step(g.now += 900);
        CHECK(visits.size() == 6);
        if (visits.size() == 6) CHECK(visits[5].hops - visits[0].hops == 2);

        // Leaving scan mode stops the visits.
        g.rx(frame("F,0"));
        visits.clear();
        g.run(20000);
        CHECK(visits.empty());
        g.core.onVisit = nullptr;
        g.core.onScanSample = nullptr;
    }

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
