#include "node.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "dump.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "frame.h"
#include "health.h"
#include "link.h"
#include "node_view.h"
#include "ota_port.h"
#include "rh_usb.h"
#include "status_led.h"
#include "store.h"
#include "uart_link.h"

using hostlink::say;

// RotorHazard's node protocol on the link UART too (platformio.ini
// c5mkaio_rhuart), for a network bridge wired where an S3 would be.
#ifndef NODE_RH_UART
#define NODE_RH_UART 0
#endif

namespace nodelink {
namespace {

// Without it nothing can set rhOnUart, and the compiler drops the UART side.
constexpr bool kRhUart = NODE_RH_UART;

// A trial without a UART heartbeat or explicit standalone confirmation after
// booting restarts, and the bootloader goes back to the previous one.
constexpr int64_t kTrialUs = 60000000;
// The status LED shows a host for this long after its last command.
constexpr int64_t kHostSeenUs = 2000000;
// How often to try the radio again once it failed while RH has it.
constexpr int64_t kRhRetryUs = 2000000;

uint32_t nowUs() { return (uint32_t)esp_timer_get_time(); }
uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

// Who has the radio. isActive: a host or RH; rhActive: RH, on USB, or on the
// UART if rhOnUart.
bool isActive = false, rhActive = false, rhOnUart = false;
bool enabled = true;     // `node off` ignores the S3
bool onTrial = false;    // a new image not yet confirmed
int storedGain = -1;
int64_t lastGateCommand = -3000000;
uint32_t rhClaims = 0, nodeSteps = 0, relayCount = 0;

struct UartIo : node::Io {
    bool echo = false;
    void write(const char* line, size_t n) override {
        if (rhActive) return;  // RH reads binary snapshots, not the S3 stream.
        if (!uartlink::ready()) return;
        uartlink::write(line, n);
        if (echo && n && (uint8_t)line[0] != node::kRecordSync) hostlink::send(mp::kTypeText, line, (uint16_t)n, 5);
    }
    bool rxPending() override { return !rhActive && uartlink::pending() > 0; }
};

UartIo io;
OtaPort ota;
node::Core* core = nullptr;

// ---- RotorHazard ---------------------------------------------------------------

struct RhPort : rhusb::Port {
    void write(const uint8_t* data, size_t size) override {
        if (rhOnUart) uartlink::write(data, size);
        else hostlink::sendRaw(data, size);
    }
    void frequencies(const uint16_t* mhz) override {
        memcpy(seats_, mhz, sizeof seats_);
        // The scan's slot list must not change under it: a write read between
        // scan visits waits for the end of the cycle.
        if (inVisit) held_ = true;
        else apply();
    }
    void applyHeld() {
        if (held_) apply();
    }
    // The radio gave up after repeated failed dumps. RH writes a frequency
    // once and never again, so nothing else would restart the scan.
    void retryFailed() {
        if (core->state() != node::State::ErrRf) return;
        const int64_t now = esp_timer_get_time();
        if (now - lastApply_ < kRhRetryUs) return;
        ++retries;
        apply();
    }
    void dropHeld() { held_ = false; }
    bool inVisit = false;
    uint32_t retries = 0;

private:
    uint16_t seats_[rhusb::kSeats] = {};
    bool held_ = false;
    int64_t lastApply_ = 0;
    void apply() {
        held_ = false;
        lastApply_ = esp_timer_get_time();
        char payload[64];
        size_t used = (size_t)snprintf(payload, sizeof payload, "P");
        for (uint16_t mhz : seats_) used += (size_t)snprintf(payload + used, sizeof payload - used, ",%u", mhz);
        core->handle(payload, nowUs());
    }
} rhPort;
rhusb::Core rh(rhPort);

void rhSample(unsigned slot, uint16_t value, uint32_t sampleUs);

// Only RH's revision probe claims the radio, and never an active S3's.
bool rhMayClaim() { return !isActive && core->state() != node::State::ErrRf; }

void claimRh() {
    ++rhClaims;
    rhActive = isActive = true;
    core->onScanSample = rhSample;
    rh.begin(nowMs());
}

// RH's USB session ends only when the console asks: RH starts polling only
// once a browser connects, so silence from it says nothing.
void releaseRh() {
    if (rhOnUart) uartlink::setPromptRx(false);
    rhOnUart = false;
    rhPort.dropHeld();
    core->onVisit = nullptr;
    rh.end();
    core->handle("F,0", nowUs());
    rhActive = false;
    core->onScanSample = nullptr;
    isActive = false;
    nodeview::clear();
    hostlink::setBinaryMode(false);
}

// While RH has USB, a whole console command line (the dashboard's "status"
// or "scan on", mp.py, a person) takes it back. RH's binary traffic can't
// form one: only printable text, ended by '\n', starting with a known word.
bool consoleCommand(const char* line) {
    static const char* const kWords[] = {"help", "status", "regs", "scan", "node", "pilots", "gain", "timer"};
    for (const char* word : kWords) {
        size_t n = strlen(word);
        if (!strncmp(line, word, n) && (line[n] == 0 || line[n] == ' ')) return true;
    }
    return false;
}

bool usbByte(uint8_t byte) {
    if (rhOnUart) return false;   // RH is on the UART: USB stays the console
    const uint32_t now = nowMs();
    if (!rhActive) {
        // Do not steal an active S3's radio. Only the RH revision probe claims USB.
        if (byte != rhusb::READ_REVISION_CODE || !rhMayClaim()) return false;
        claimRh();
        hostlink::setBinaryMode(true);
    }
    static char text[32];
    static size_t textLen = 0;
    if (byte == '\n') {
        text[textLen] = 0;
        // RH's single-byte reads can be printable (':', '"', '#', digits) and sit
        // just before the command: it starts at a known word not after a letter.
        const char* command = nullptr;
        for (size_t i = 0; textLen < sizeof text - 1 && i < textLen && !command; ++i)
            if ((i == 0 || !isalpha((unsigned char)text[i - 1])) && consoleCommand(text + i)) command = text + i;
        textLen = 0;
        if (command) {
            releaseRh();
            hostlink::pushLine(command);   // and run it
            return true;
        }
    } else if (byte < 0x20 || byte >= 0x7F) {
        textLen = 0;                    // RH's binary bytes: a command line starts after them
    } else if (textLen < sizeof text - 1) {
        text[textLen++] = (char)byte;
    } else {
        textLen = sizeof text - 1;      // too long: not a command until the next '\n'
    }
    rh.feed(byte, now);
    statusled::activity();
    return true;
}

void rhSample(unsigned slot, uint16_t value, uint32_t sampleUs) {
    if (!rhActive) return;
    // Extend the scan's 32-bit microsecond timestamp before converting to milliseconds.
    uint64_t now = (uint64_t)esp_timer_get_time();
    uint32_t age = (uint32_t)now - sampleUs;
    rh.sample(slot, value, (uint32_t)((now - age) / 1000));
}

// ---- RotorHazard on the UART (kRhUart) -----------------------------------------

// The presence reply of Widscan58's UART link, which c5netbridge probes for
// (a lone 0xFF, about once a second while no client is connected) before it
// opens its node port.
const uint8_t kPresence[] = {0xFF, 'W', '5', '8'};
// Answer at most this often, so a floating or noisy RX line can't flood it.
constexpr int64_t kPresenceEveryUs = 250000;

void presenceReply() {
    static int64_t last = -kPresenceEveryUs;
    int64_t now = esp_timer_get_time();
    if (now - last < kPresenceEveryUs) return;
    last = now;
    uartlink::write(kPresence, sizeof kPresence);
}

// A stray 0x22 (a glitch or boot byte) can claim the UART for RH. A valid S3
// link line seen while RH holds it hands the UART back; poll() replays it.
struct S3Probe {
    node::LineReader reader;
    char line[node::kMaxLine + 8];
    size_t len = 0;
    bool seen = false;
    uint32_t reclaims = 0;
    void restart() {
        reader.feed('\n');   // a fresh line
        seen = false;
    }
    void feed(uint8_t byte) {
        const char* text = reader.feed((char)byte);
        if (!text || seen || !printable(text)) return;
        len = node::formatLine(text, line, sizeof line);
        seen = len > 0;
    }
    // RH's binary traffic has to end '*', two hex digits and '\n' with a matching
    // XOR to pass the reader, and an S3 line is printable text as well.
    static bool printable(const char* s) {
        for (; *s; ++s)
            if ((uint8_t)*s < 0x20 || (uint8_t)*s >= 0x7F) return false;
        return true;
    }
} s3Probe;

void uartRhByte(uint8_t byte) {
    const uint32_t now = nowMs();
    // The bridge's probe between RH commands; 0xFF is no RH command.
    if (byte == kPresence[0] && rh.idle(now)) return presenceReply();
    s3Probe.feed(byte);
    rh.feed(byte, now);
    statusled::activity();
}

// Between scan visits (~120 us apart), not once per ~1 ms cycle: RH places
// each reading half way through its round trip, so a reply held to the end
// of the cycle would move the pass time by up to half the wait.
void serviceUart() {
    if (!uartlink::pending()) return;
    uint8_t buf[32];
    int n;
    rhPort.inVisit = true;
    while ((n = uartlink::read(buf, sizeof buf)) > 0)
        for (int i = 0; i < n; ++i) uartRhByte(buf[i]);
    rhPort.inVisit = false;
}

void claimUart() {
    rhOnUart = true;
    core->onVisit = serviceUart;
    uartlink::setPromptRx(true);
    s3Probe.restart();
    claimRh();
}

// ---- the host on the UART --------------------------------------------------------

#ifdef BENCH_UART_RECOVERY
int64_t lastRecoveryQuery = 0;

// Resets the UART driver once a host that was there has gone quiet, and
// reports whether it then comes back.
void stepUartRecovery() {
    static int64_t resetAt = 0;
    static bool checking = false;
    const int64_t now = esp_timer_get_time();
    if (checking && lastRecoveryQuery > resetAt) {
        say("[UARTRECOVERY] C5 received a status query after reset\n");
        resetAt = 0;
        checking = false;
    } else if (checking && now - resetAt >= 10000000) {
        say("[UARTRECOVERY] C5 still has no status query\n");
        checking = false;
    }
    if (!resetAt && enabled && !rhActive && !onTrial && !ota.open() &&
        lastRecoveryQuery > 0 && now - lastRecoveryQuery >= 15000000) {
        resetAt = now;
        checking = true;
        const uartlink::Stats& s = uartlink::stats();
        say("[UARTRECOVERY] C5 reset rx=%lu tx=%lu frame=%lu\n",
            (unsigned long)s.rxBytes, (unsigned long)s.txBytes, (unsigned long)s.frameErrors);
        if (uartlink::restart()) core->reader.discardPartial();
    }
}
#endif

// The S3's link bytes: lines and update chunks for the core.
void gateBytes(const uint8_t* buf, int n) {
    if (rhActive || !enabled) return;
    uint32_t before = core->reader.good;
    uint32_t queriesBefore = core->statusQueries;
    for (int i = 0; i < n; ++i) core->onByte((char)buf[i], nowUs());
    if (core->reader.good != before) {
        lastGateCommand = esp_timer_get_time();
        statusled::activity();
        isActive = true;
        if (core->statusQueries != queriesBefore) {
#ifdef BENCH_UART_RECOVERY
            lastRecoveryQuery = lastGateCommand;
#endif
            confirmImage();
        }
    }
}

// An S3 is talking on a UART that RH holds: end RH's session, then hand the
// S3 the line that showed it.
void reclaimForS3() {
    s3Probe.seen = false;
    if (!rhOnUart) return;
    releaseRh();
    ++s3Probe.reclaims;
    gateBytes((const uint8_t*)s3Probe.line, (int)s3Probe.len);
}

// Takes RotorHazard's bytes and the bridge's presence probe out of buf. The
// rest, moved to its start, is the S3's link protocol; returns its length.
int takeRhBytes(uint8_t* buf, int n) {
    int keep = 0;
    for (int i = 0; i < n; ++i) {
        uint8_t b = buf[i];
        if (rhOnUart) {
            uartRhByte(b);
            if (s3Probe.seen) {
                // Bytes kept before RH claimed the UART go first; the
                // rest of this read is the S3's.
                gateBytes(buf, keep);
                keep = 0;
                reclaimForS3();
            }
        } else if (rhActive || !enabled) {
            // RH on USB, or `node off`: dropped
        } else if (!isActive && b == kPresence[0]) {
            presenceReply();
        } else if (b == rhusb::READ_REVISION_CODE && rhMayClaim()) {
            claimUart();
            uartRhByte(b);
        } else {
            buf[keep++] = b;
        }
    }
    return keep;
}

}  // namespace

void begin(node::RadioPort* radio, bool radioOk) {
    uartlink::begin();
    static node::Core instance(*radio, io, &ota);
    core = &instance;
    core->onSample = nodeview::sample;
    core->onHealth = health::fill;
    health::begin();
    // The image's version is "<version>+<board>" (CMakeLists.txt).
    char version[32];
    snprintf(version, sizeof version, "%s", esp_app_get_description()->version);
    char* plus = strchr(version, '+');
    if (plus) *plus++ = 0;
    core->setIdentity(version, plus ? plus : "?");
    uint8_t factoryMac[6];
    if (esp_read_mac(factoryMac, ESP_MAC_EFUSE_FACTORY) == ESP_OK) core->setFactoryMac(factoryMac);
    rh.setIdentity(version, plus ? plus : "ESP32-C5");
    hostlink::setByteHandler(usbByte);
    esp_ota_img_states_t state;
    onTrial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
              state == ESP_OTA_IMG_PENDING_VERIFY;
    storedGain = store::gain();
    int mx = radio->gainMax();
    core->boot(nowUs(), storedGain > mx ? mx : storedGain, radioOk);
#ifdef BENCH_TX_PAD_CYCLE
    uartlink::startTxPadCycle(12000000);
#endif
}

void poll() {
    uartlink::drainEvents();
    if (kRhUart && s3Probe.seen) reclaimForS3();   // seen during a scan visit
    // The length check is a lot cheaper than a read that finds nothing, and
    // this runs once per ~1 ms scan cycle.
    if (!uartlink::pending()) return;
    uint8_t buf[128];
    int n;
    // Read even when nobody wants the bytes (RH on USB, `node off`), so that
    // no stale command is waiting when that ends; gateBytes() drops them.
    while ((n = uartlink::read(buf, sizeof buf)) > 0) gateBytes(buf, kRhUart ? takeRhBytes(buf, n) : n);
}

bool relay(const uint8_t* data, size_t len) {
    if (isActive || !len || !uartlink::write(data, len)) return false;
    relayCount += (uint32_t)len;
    return true;
}

uint32_t relayed() { return relayCount; }

void confirmImage() {
    if (!onTrial) return;
    if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) onTrial = false;
}

void step() {
#ifdef BENCH_TX_PAD_CYCLE
    uartlink::stepTxPadCycle();
#endif
#ifdef BENCH_UART_RECOVERY
    stepUartRecovery();
#endif
    ++nodeSteps;
    statusled::update(enabled && !rhActive && esp_timer_get_time() - lastGateCommand < kHostSeenUs,
                      core->state() == node::State::ErrRf);
    if (onTrial && esp_timer_get_time() >= kTrialUs) esp_restart();   // back to the previous image
    core->step(nowUs());
    if (rhActive) {
        // A write read during this cycle's visits takes effect as the cycle ends.
        if (kRhUart) rhPort.applyHeld();
        rhPort.retryFailed();
    }
    if (core->gain() != storedGain) {
        storedGain = core->gain();
        store::setGain(storedGain);
    }
    if (isActive && !rhActive) nodeview::step(esp_timer_get_time(), core->gain());
}

bool active() { return isActive; }
bool rhUsbActive() { return rhActive && !rhOnUart; }

void deactivate() {
    if (rhOnUart) return releaseRh();   // `scan on` or `node off` ends RH's UART session
    if (!isActive) return;
    isActive = false;
    core->handle("F,0", nowUs());
    nodeview::clear();
}

// ---- console ---------------------------------------------------------------------

void printStatus() {
    say("node %s%s: %s %d MHz gain %d  map %.1f..%.1f dB  uart tx %d rx %d\n"
        "  lines ok %lu bad %lu long %lu  cmds %lu rejected %lu  samples %lu stale-dropped %lu "
        "failed %lu  status %lu\n"
        "  scan mask %02x  cycles %lu aborted %lu\n"
        "  firmware %s%s  update chunks %lu bad %lu\n",
        isActive ? "ACTIVE" : "idle", enabled ? "" : " (ignoring S3)", node::stateName(core->state()),
        core->mhz(), core->gain(), core->mapLo(), core->mapHi(), NODE_UART_TX_PIN, NODE_UART_RX_PIN,
        (unsigned long)core->reader.good, (unsigned long)core->reader.bad, (unsigned long)core->reader.overflow,
        (unsigned long)core->commands, (unsigned long)core->rejected, (unsigned long)core->samples,
        (unsigned long)core->staleDropped, (unsigned long)core->failedDumps, (unsigned long)core->statuses,
        core->scanMask(), (unsigned long)core->cycles, (unsigned long)core->abortedCycles,
        esp_app_get_description()->version, onTrial ? " (on trial)" : "", (unsigned long)core->chunks,
        (unsigned long)core->badChunks);
    if (kRhUart)
        say("  rotorhazard %s (uart link on, taken back by S3 %lu)\n",
            !rhActive ? "off" : rhOnUart ? "on UART" : "on USB", (unsigned long)s3Probe.reclaims);
}

namespace {

void printDiag() {
    uartlink::printErrors();
    const esp_partition_t* slot = esp_ota_get_running_partition();
    esp_ota_img_states_t imageState;
    esp_err_t stateResult = esp_ota_get_state_partition(slot, &imageState);
    const esp_app_desc_t* image = esp_app_get_description();
    char buildId[2 * sizeof image->app_elf_sha256 + 1];
    for (size_t i = 0; i < sizeof image->app_elf_sha256; ++i)
        snprintf(buildId + 2 * i, 3, "%02x", image->app_elf_sha256[i]);
    say("elfSha256=%s\n", buildId);
    say("image=%s idf=%s slot=%s state=%d stateResult=%d uptimeUs=%lld rhClaims=%lu steps=%lu rhRetries=%lu\n",
        image->version, image->idf_ver, slot->label, stateResult == ESP_OK ? (int)imageState : -1, stateResult,
        (long long)esp_timer_get_time(), (unsigned long)rhClaims, (unsigned long)nodeSteps,
        (unsigned long)rhPort.retries);
    const uartlink::Stats& s = uartlink::stats();
    say("uart rxPin=%d txPin=%d install=%d config=%d route=%d installed=%d rxBytes=%lu txBytes=%lu txFailures=%lu "
        "lastRxMs=%lu gateUs=%lld rh=%d active=%d enabled=%d trial=%d reset=%d slot=%s\n",
        NODE_UART_RX_PIN, NODE_UART_TX_PIN, s.install, s.config, s.route, uartlink::installed(),
        (unsigned long)s.rxBytes, (unsigned long)s.txBytes, (unsigned long)s.txFailures, (unsigned long)s.lastRxMs,
        (long long)lastGateCommand, rhActive, isActive, enabled, onTrial, esp_reset_reason(), slot->label);
    uartlink::printPads(core->commands);
}

// The next argument, if there is one, as an unsigned setting no larger than max.
// False if it is there but isn't one.
template <class T>
bool setting(Args& a, T* out, int max) {
    int v;
    if (!a.number(&v, *out) || v < 0 || v > max) return false;
    *out = (T)v;
    return true;
}

// RH: crossings that start with a jump off the floor (see rhusb::Reject).
bool setReject(Args& a) {
    rhusb::Reject r = rh.reject();
    if (!setting(a, &r.riseMs, 10000) || !setting(a, &r.holdMs, 10000) || !setting(a, &r.quietMs, 10000) ||
        !setting(a, &r.margin, 255))
        return false;
    rh.setReject(r);
    say("node reject: rise %u ms, hold %u ms, quiet %u ms, margin %u%s\n", r.riseMs, r.holdMs,
        r.quietMs, r.margin, r.riseMs ? "" : " (off)");
    return true;
}

// RH: how long under ExitAt ends a pass, and optional smoothing (see rhusb::Detect).
bool setDetect(Args& a) {
    rhusb::Detect d = rh.detect();
    if (!setting(a, &d.mergeMs, 10000) || !setting(a, &d.smoothMs, 10000) || !setting(a, &d.medianMs, 10000)) return false;
    rh.setDetect(d);
    d = rh.detect();
    say("node detect: merge %u ms%s, smooth %u ms%s, median %u ms%s\n", d.mergeMs, d.mergeMs ? "" : " (off)",
        d.smoothMs, d.smoothMs ? "" : " (off)", d.medianMs,
        !d.medianMs ? " (off)" : rh.medianActive() ? "" : " (no memory: off)");
    node::Health h;
    health::fill(&h);
    say("node filter: required %u bytes, active %u, heap free %u low %u largest %u\n",
        (unsigned)(sizeof(rhusb::RssiFilter) * rhusb::kSeats), rh.medianActive() ? 1u : 0u,
        (unsigned)h.freeHeap, (unsigned)h.minFreeHeap, (unsigned)h.largestBlock);
    return true;
}

bool setMap(Args& a) {
    float lo, hi;
    if (!a.number(&lo) || !a.number(&hi)) return false;
    core->setMap(lo, hi);
    say("node map %.2f..%.2f dB -> 0..1023\n", core->mapLo(), core->mapHi());
    return true;
}

bool setAlpha(Args& a) {
    float v;
    if (!a.number(&v) || !(v > 0 && v <= 1)) return false;
    core->setAlpha(v);
    say("node alpha %.2f\n", v);
    return true;
}

bool setLed(Args& a) {
    const bool on = a.is("on");
    if (!on && !a.is("off")) return false;
    statusled::enable(on);
    say("node led %s (until reboot)\n", on ? "on" : "off");
    return true;
}

// Commands as if from the S3 (unframed payloads, ';' between them, handled
// back to back like F then G on the UART), for bench tests.
bool inject(Args& a) {
    char* list = a.rest();
    if (!list) return false;
    isActive = true;
    for (char* p = strtok(list, ";"); p; p = strtok(nullptr, ";")) core->handle(p, nowUs());
    return true;
}

// False if it isn't a command, or its arguments are wrong.
bool runConsole(Args& a) {
    const char* sub = a.word();
    if (!sub) return printStatus(), true;
    if (!strcmp(sub, "confirm-standalone")) {
        confirmImage();
        say("trial pending: %d\n", onTrial);
        return true;
    }
    if (!strcmp(sub, "diag")) return printDiag(), true;
    if (!strcmp(sub, "on")) {
        enabled = true;
        say("node: listening to the S3\n");
        return true;
    }
    if (!strcmp(sub, "off")) {
        enabled = false;
        deactivate();
        say("node: ignoring the S3\n");
        return true;
    }
    if (!strcmp(sub, "echo")) {
        io.echo = a.is("on");
        say("node echo %s\n", io.echo ? "on" : "off");
        return true;
    }
    if (!strcmp(sub, "led")) return setLed(a);
    if (!strcmp(sub, "map")) return setMap(a);
    if (!strcmp(sub, "alpha")) return setAlpha(a);
    if (!strcmp(sub, "reject")) return setReject(a);
    if (!strcmp(sub, "detect")) return setDetect(a);
    if (!strcmp(sub, "cmd")) return inject(a);
#ifdef BENCH_TX_PAD_CYCLE
    if (!strcmp(sub, "padcycle") && (onTrial || ota.open())) return false;
#endif
    return uartlink::console(sub, a);
}

}  // namespace

void console(Args& a) {
    if (!runConsole(a))
        say("node [diag|pads|confirm-standalone|on|off|led on|off|echo on|off|map <dBlo> <dBhi>|alpha A|"
            "reject [rise hold quiet margin]|detect [merge smooth median]|cmd <F,MHz|G,n|Q>]\n");
}

}  // namespace nodelink
