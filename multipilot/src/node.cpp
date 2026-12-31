#include "node.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/temperature_sensor.h"
#include "driver/uart.h"
#include "dump.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_ota_ops.h"
#include "esp_rom_gpio.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "frame.h"
#include "link.h"
#include "image_profile.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "rh_usb.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"
#include "soc/uart_struct.h"
#include "soc/io_mux_reg.h"
#include "status_led.h"

// The link UART, on the same pins for every board: S3 GPIO4 (D3, TX) -> C5
// GPIO12, S3 GPIO5 (D4, RX) <- C5 GPIO11. These are UART0's console pads, so
// builds turn that console off (sdkconfig.c5mkaio.defaults).
#ifndef NODE_UART_TX_PIN
#define NODE_UART_TX_PIN 11  // to the S3's RX
#endif
#ifndef NODE_UART_RX_PIN
#define NODE_UART_RX_PIN 12  // from the S3's TX
#endif
// RotorHazard's node protocol on the link UART too (on in both platformio.ini
// boards), for a network bridge wired where an S3 would be.
#ifndef NODE_RH_UART
#define NODE_RH_UART 0
#endif

#if NODE_UART_TX_PIN == 11 && NODE_UART_RX_PIN == 12 && defined(CONFIG_ESP_CONSOLE_UART) && CONFIG_ESP_CONSOLE_UART_NUM == 0
#error "UART1 and the UART0 console must not share C5 GPIO11/12"
#endif

namespace nodelink {
namespace {

constexpr uart_port_t kUart = UART_NUM_1;
constexpr int kBaud = 921600;
constexpr int kViewSlots = 8;
constexpr int64_t kViewEveryUs = 20000;
// A trial without a UART heartbeat or explicit standalone confirmation after
// booting restarts, and the bootloader goes back to the previous one.
constexpr int64_t kTrialUs = 60000000;
// How often to try the radio again once it failed while RH has it.
constexpr int64_t kRhRetryUs = 2000000;
bool rhActive = false;
uint32_t rhClaims = 0, nodeSteps = 0;

esp_err_t installResult = ESP_ERR_INVALID_STATE, configResult = ESP_ERR_INVALID_STATE, routeResult = ESP_ERR_INVALID_STATE;
uint32_t rxBytes = 0, txBytes = 0, txFailures = 0, lastRxMs = 0;
uint32_t staleTxPads = 0;   // bit per GPIO found still driven by UART1 TX at boot

// A software restart (an update, a rollback, esp_restart) keeps the GPIO
// matrix. Its output selection is per pad and its input selection per
// signal, so an image routing UART1 to other pads than the one before it
// takes over RX but leaves the old TX pad sending too: the S3 keeps getting
// status from a C5 that can't hear it. Seen on a C5MK AIO PCB. Hand every
// pad still outputting UART1 TX, other than this image's, back to plain GPIO.
void releaseStaleTxPads() {
    for (int pin = 0; pin < SOC_GPIO_PIN_COUNT; ++pin) {
        if (pin == NODE_UART_TX_PIN || !GPIO_IS_VALID_OUTPUT_GPIO(pin)) continue;
        gpio_io_config_t io = {};
        if (gpio_get_io_config((gpio_num_t)pin, &io) != ESP_OK) continue;
        if (io.fun_sel != PIN_FUNC_GPIO || io.sig_out != U1TXD_OUT_IDX) continue;
        // gpio_reset_pin() only turns the pad's driver off; detach the
        // signal too, so the matrix no longer names UART1 TX there.
        esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
        gpio_reset_pin((gpio_num_t)pin);
        staleTxPads |= 1u << pin;
    }
}

// Pads actually driving UART1 TX now: routed there and output enabled.
uint32_t txPadsNow() {
    uint32_t mask = 0;
    for (int pin = 0; pin < SOC_GPIO_PIN_COUNT; ++pin) {
        gpio_io_config_t io = {};
        if (gpio_get_io_config((gpio_num_t)pin, &io) != ESP_OK) continue;
        if (io.fun_sel == PIN_FUNC_GPIO && io.sig_out == U1TXD_OUT_IDX && (io.oe || io.oe_ctrl_by_periph))
            mask |= 1u << pin;
    }
    return mask;
}

QueueHandle_t uartEvents = nullptr;
uint32_t fifoOverflows = 0, bufferFull = 0, frameErrors = 0, parityErrors = 0;
esp_err_t lastDriverError = ESP_OK;
temperature_sensor_handle_t tempSensor = nullptr;

void initTempSensor() {
    temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&cfg, &tempSensor) == ESP_OK) {
        if (temperature_sensor_enable(tempSensor) != ESP_OK) {
            temperature_sensor_uninstall(tempSensor);
            tempSensor = nullptr;
        }
    } else {
        tempSensor = nullptr;
    }
}

void fillHealth(node::Health* out) {
    if (!out) return;
    out->uptimeSec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    out->freeHeap = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    out->minFreeHeap = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    out->largestBlock = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    out->tempC10 = -999;
    if (tempSensor) {
        float c = 0.0f;
        if (temperature_sensor_get_celsius(tempSensor, &c) == ESP_OK) {
            int t10 = (int)(c * 10.0f + (c >= 0.0f ? 0.5f : -0.5f));
            if (t10 < -500) t10 = -500;
            if (t10 > 1500) t10 = 1500;
            out->tempC10 = (int16_t)t10;
        }
    }
    out->resetReason = (uint8_t)esp_reset_reason();
    const dump::Stats& ds = dump::stats();
    out->radioTimeouts = ds.timeouts;
    out->radioIncomplete = ds.incomplete;
    out->uartDriverErrors = fifoOverflows + bufferFull + frameErrors + parityErrors;
}

#if NODE_RH_UART
// RH claimed the UART rather than USB (rhActive is set for both).
bool rhOnUart = false;
// Count of RH bytes seen on the UART since claimUart(); < 2 means a lone 0x22
// has not been followed by a real RH handshake yet.
uint32_t rhUartBytes = 0;
// RH's frequency writes read between scan visits wait for the end of the
// cycle: the scan's slot list must not change under it.
bool inVisit = false, pendingFreq = false;
uint16_t pendingMhz[rhusb::kSeats];
// The presence reply of Widscan58's UART link, which c5netbridge probes for
// (a lone 0xFF, about once a second while no client is connected) before it
// opens its node port.
const uint8_t kPresence[] = {0xFF, 'W', '5', '8'};
// Answer at most this often, so a floating or noisy RX line can't flood it.
constexpr int64_t kPresenceEveryUs = 250000;
int64_t lastPresenceUs = -kPresenceEveryUs;
// RX timeout in character times: 1 while RH holds the UART (its commands are
// 1-4 bytes), the driver's default otherwise, for S3 traffic and updates.
constexpr uint8_t kRxTimeoutRh = 1, kRxTimeoutStock = 10;
// A stray 0x22 (a glitch or boot byte) can claim the UART for RH. A valid S3
// link line seen while RH holds it hands the UART back; poll() replays it.
node::LineReader s3Probe;
char s3Line[node::kMaxLine + 8];
size_t s3LineLen = 0;
bool s3Reclaim = false;
uint32_t s3Reclaims = 0;
#else
constexpr bool rhOnUart = false;
#endif

// Every write to the link UART, counted for `node diag`.
void uartWrite(const void* data, size_t n) {
    int written = uart_write_bytes(kUart, data, n);
    if (written < 0) lastDriverError = ESP_FAIL;
    if (written > 0) txBytes += written;
    if (written < 0 || (size_t)written != n) ++txFailures;
}

struct UartIo : node::Io {
    bool echo = false;
    void write(const char* line, size_t n) override {
        if (rhActive) return;  // RH reads binary snapshots, not the S3 stream.
        if (routeResult != ESP_OK) return;
        uartWrite(line, n);
        if (echo && n && (uint8_t)line[0] != node::kRecordSync) hostlink::send(mp::kTypeText, line, (uint16_t)n, 5);
    }
    bool rxPending() override {
        if (rhActive || routeResult != ESP_OK) return false;
        size_t n = 0;
        esp_err_t result = uart_get_buffered_data_len(kUart, &n);
        if (result != ESP_OK) lastDriverError = result;
        return n > 0;
    }
};

// An update from the S3 goes into the spare app partition. esp_ota_end()
// also checks the image itself; the SHA-256 checks it is the one the S3 sent.
struct OtaUpdate : node::UpdatePort {
    esp_ota_handle_t handle = 0;
    const esp_partition_t* target = nullptr;
    mbedtls_sha256_context sha;
    uint8_t want[32];
    uint32_t size = 0, got = 0;

    bool begin(uint32_t s, const uint8_t sha256[32]) override {
        abort();
        target = esp_ota_get_next_update_partition(nullptr);
        if (!target || s > target->size) return false;
        if (esp_ota_begin(target, s, &handle) != ESP_OK) {   // erases s bytes
            handle = 0;
            return false;
        }
        memcpy(want, sha256, sizeof want);
        size = s;
        got = 0;
        mbedtls_sha256_init(&sha);
        mbedtls_sha256_starts(&sha, 0);
        return true;
    }
    bool write(const uint8_t* data, size_t n) override {
        if (!handle) return false;
        mbedtls_sha256_update(&sha, data, n);
        got += (uint32_t)n;
        return esp_ota_write(handle, data, n) == ESP_OK;
    }
    bool finish() override {
        if (!handle) return false;
        uint8_t digest[32];
        mbedtls_sha256_finish(&sha, digest);
        mbedtls_sha256_free(&sha);
        if (got != size || memcmp(digest, want, sizeof digest) != 0) {
            esp_ota_abort(handle);
            handle = 0;
            return false;
        }
        esp_err_t e = esp_ota_end(handle);
        handle = 0;
        esp_app_desc_t candidate;
        if (e != ESP_OK || esp_ota_get_partition_description(target, &candidate) != ESP_OK) return false;
        if (!compatibleImage(esp_app_get_description()->version, candidate.version)) return false;
        return esp_ota_set_boot_partition(target) == ESP_OK;
    }
    void abort() override {
        if (!handle) return;
        esp_ota_abort(handle);
        mbedtls_sha256_free(&sha);
        handle = 0;
    }
    void restart() override {
        uart_wait_tx_done(kUart, pdMS_TO_TICKS(100));   // let u,done reach the S3
        esp_restart();
    }
};

// The latest reading per frequency, for the USB dashboard.
struct ViewSlot {
    int mhz;
    float raw, filt;
    uint32_t tUs;
    int64_t touched;
};

UartIo io;
OtaUpdate ota;
node::Core* core = nullptr;

struct RhPort : rhusb::Port {
    void write(const uint8_t* data, size_t size) override {
        if (rhOnUart) uartWrite(data, size);
        else hostlink::sendRaw(data, size);
    }
    void frequencies(const uint16_t* mhz) override {
#if NODE_RH_UART
        if (inVisit) {
            memcpy(pendingMhz, mhz, sizeof pendingMhz);
            pendingFreq = true;
            return;
        }
#endif
        apply(mhz);
    }
    void apply(const uint16_t* mhz) {
#if NODE_RH_UART
        pendingFreq = false;   // a newer write supersedes one held from a visit
#endif
        if (mhz != applied_) memcpy(applied_, mhz, sizeof applied_);
        lastApplyUs_ = esp_timer_get_time();
        char payload[64];
        size_t used = (size_t)snprintf(payload, sizeof payload, "P");
        for (unsigned i = 0; i < rhusb::kSeats; ++i)
            used += (size_t)snprintf(payload + used, sizeof payload - used, ",%u", mhz[i]);
        core->handle(payload, (uint32_t)esp_timer_get_time());
    }
    // The radio gave up after repeated failed dumps. RH writes a frequency
    // once and never again, so nothing else would restart the scan.
    void retryFailed() {
        if (core->state() != node::State::ErrRf || esp_timer_get_time() - lastApplyUs_ < kRhRetryUs) return;
        ++retries;
        apply(applied_);
    }
    uint32_t retries = 0;

private:
    uint16_t applied_[rhusb::kSeats] = {};
    int64_t lastApplyUs_ = 0;
} rhPort;
rhusb::Core rh(rhPort);
bool onTrial = false;   // a new image not yet confirmed
bool isActive = false;
bool enabled = true;     // `node off` ignores the S3
int storedGain = -1;
ViewSlot view[kViewSlots];
int viewCount = 0;
int64_t lastView = 0;
int64_t lastGateCommand = -3000000;
#ifdef BENCH_TX_PAD_CYCLE
int64_t txPadCycleAt = 0;
int txPadPhase = -1;
gpio_drive_cap_t txPadOriginalDrive = GPIO_DRIVE_CAP_2;
struct TxPadPhaseReading {
    int64_t timeUs;
    bool output;
    int level;
};
TxPadPhaseReading txPadReadings[5] = {};
static constexpr const char* txPadLabels[] = {"high-z", "low", "high", "high-z", "uart"};

void stepTxPadCycle(int64_t now) {
    if (txPadCycleAt <= 0 || now < txPadCycleAt) return;
    const int64_t elapsed = now - txPadCycleAt;
    const int phase = elapsed < 5000000 ? 0 : elapsed < 10000000 ? 1 :
                      elapsed < 13000000 ? 2 : elapsed < 18000000 ? 3 : 4;
    if (txPadPhase == phase) return;
    txPadPhase = phase;
    const auto pin = static_cast<gpio_num_t>(NODE_UART_TX_PIN);
    if (phase == 0) gpio_get_drive_capability(pin, &txPadOriginalDrive);
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    if (phase == 4) {
        gpio_set_pull_mode(pin, GPIO_PULLUP_ONLY);
        gpio_set_drive_capability(pin, txPadOriginalDrive);
        uart_set_pin(kUart, NODE_UART_TX_PIN, NODE_UART_RX_PIN,
                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        txPadCycleAt = 0;
    } else {
        esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
        gpio_set_pull_mode(pin, GPIO_FLOATING);
        if (phase == 1 || phase == 2) {
            gpio_set_drive_capability(pin, GPIO_DRIVE_CAP_0);
            gpio_set_level(pin, phase == 2);
            gpio_set_direction(pin, GPIO_MODE_INPUT_OUTPUT);
        } else {
            // The ROM matrix helper enables the output. Disable it after routing.
            gpio_set_direction(pin, GPIO_MODE_INPUT);
        }
    }
    gpio_io_config_t config = {};
    gpio_get_io_config(pin, &config);
    txPadReadings[phase] = {now, config.oe, gpio_get_level(pin)};
    hostlink::say("[TXPADCYCLE] %s us=%lld oe=%d level=%d\n", txPadLabels[phase],
                  (long long)now, config.oe, txPadReadings[phase].level);
}
#endif
#ifdef BENCH_UART_RECOVERY
int64_t lastRecoveryQuery = 0;
#endif
uint16_t viewSeq = 0;

uint32_t nowUs() { return (uint32_t)esp_timer_get_time(); }
void rhSample(unsigned slot, uint16_t value, uint32_t sampleUs);

// RH's USB session ends only when the console asks: RH starts polling only
// once a browser connects, so silence from it says nothing.
void releaseRh() {
#if NODE_RH_UART
    if (rhOnUart) uart_set_rx_timeout(kUart, kRxTimeoutStock);
    rhOnUart = false;
    rhUartBytes = 0;
    pendingFreq = false;
    core->onVisit = nullptr;
#endif
    rh.end();
    core->handle("F,0", nowUs());
    rhActive = false;
    core->onScanSample = nullptr;
    isActive = false;
    viewCount = 0;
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
    uint32_t nowMs = (uint32_t)(esp_timer_get_time() / 1000);
#if NODE_RH_UART
    if (rhOnUart) {
        // Active RH on UART: USB stays the console. If UART was only claimed
        // by a lone stray 0x22 or has gone idle past kIdleTimeoutMs, let USB's
        // revision probe take over cleanly.
        if (byte == rhusb::READ_REVISION_CODE && (rhUartBytes < 2 || rh.expired(nowMs))) {
            releaseRh();
        } else {
            return false;
        }
    }
#else
    if (rhOnUart) return false;   // RH is on the UART: USB stays the console
#endif
    if (!rhActive) {
        // Do not steal an active S3's radio. Only the RH revision probe claims USB.
        if (byte != rhusb::READ_REVISION_CODE || isActive || core->state() == node::State::ErrRf) return false;
        ++rhClaims;
        rhActive = true;
        isActive = true;
        core->onScanSample = rhSample;
        rh.begin(nowMs);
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
    rh.feed(byte, nowMs);
    statusled::activity();
    return true;
}

#if NODE_RH_UART
void presenceReply() {
    int64_t now = esp_timer_get_time();
    if (now - lastPresenceUs < kPresenceEveryUs) return;
    lastPresenceUs = now;
    uartWrite(kPresence, sizeof kPresence);
}

// RH's binary traffic has to end '*', two hex digits and '\n' with a matching
// XOR to pass the reader, and an S3 line is printable text as well.
bool printable(const char* s) {
    for (; *s; ++s)
        if ((uint8_t)*s < 0x20 || (uint8_t)*s >= 0x7F) return false;
    return true;
}

void uartRhByte(uint8_t byte, uint32_t nowMs) {
    // The bridge's probe between RH commands; 0xFF is no RH command.
    if (byte == kPresence[0] && rh.idle(nowMs)) {
        presenceReply();
        return;
    }
    if (const char* line = s3Probe.feed((char)byte)) {
        if (!s3Reclaim && printable(line)) {
            s3LineLen = node::formatLine(line, s3Line, sizeof s3Line);
            s3Reclaim = s3LineLen > 0;
        }
    }
    ++rhUartBytes;
    rh.feed(byte, nowMs);
    statusled::activity();
}

// Between scan visits (~120 us apart), not once per ~1 ms cycle: RH places
// each reading half way through its round trip, so a reply held to the end
// of the cycle would move the pass time by up to half the wait.
void serviceUart() {
    size_t n = 0;
    uart_get_buffered_data_len(kUart, &n);
    if (!n) return;
    uint8_t buf[32];
    int k;
    inVisit = true;
    while ((k = uart_read_bytes(kUart, buf, sizeof buf, 0)) > 0) {
        uint32_t nowMs = (uint32_t)(esp_timer_get_time() / 1000);
        rxBytes += k;
        lastRxMs = nowMs;
        for (int i = 0; i < k; ++i) uartRhByte(buf[i], nowMs);
    }
    if (k < 0) lastDriverError = ESP_FAIL;
    inVisit = false;
}

void claimUart(uint32_t nowMs) {
    rhActive = true;
    rhOnUart = true;
    rhUartBytes = 0;
    isActive = true;
    core->onScanSample = rhSample;
    core->onVisit = serviceUart;
    uart_set_rx_timeout(kUart, kRxTimeoutRh);
    s3Probe.feed('\n');   // start the probe on a fresh line
    s3Reclaim = false;
    rh.begin(nowMs);
    ++rhClaims;
}
#endif

void rhSample(unsigned slot, uint16_t value, uint32_t sampleUs) {
    if (!rhActive) return;
    // Extend the scan's 32-bit microsecond timestamp before converting to milliseconds.
    uint64_t now = (uint64_t)esp_timer_get_time();
    uint32_t age = (uint32_t)now - sampleUs;
    rh.sample(slot, value, (uint32_t)((now - age) / 1000));
}

int loadGain() {
    nvs_handle_t h;
    int32_t g = 30;
    if (nvs_open("mpnode", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "gain", &g);
        nvs_close(h);
    }
    return g;
}

void saveGain(int g) {
    nvs_handle_t h;
    if (nvs_open("mpnode", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, "gain", g);
    nvs_commit(h);
    nvs_close(h);
}

void onSample(int mhz, float rawDb, float filtDb, uint16_t, uint32_t t) {
    int i = 0;
    while (i < viewCount && view[i].mhz != mhz) ++i;
    if (i == viewCount) {
        if (viewCount < kViewSlots) {
            ++viewCount;
        } else {   // replace the one not heard from for longest
            i = 0;
            for (int k = 1; k < kViewSlots; ++k)
                if (view[k].touched < view[i].touched) i = k;
        }
        view[i].mhz = mhz;
    }
    view[i].raw = rawDb;
    view[i].filt = filtDb;
    view[i].tUs = t;
    view[i].touched = esp_timer_get_time();
}

int16_t centi(float db) {
    float c = db * 100;
    return (int16_t)(c > 32767 ? 32767 : c < -32767 ? -32767 : c);
}

// One 'R' record (the scanner's format, header flag kRecNodeMode) with the
// latest reading of each frequency the S3 is cycling through, by MHz.
void sendView() {
    if (!viewCount) return;
    ViewSlot s[kViewSlots];
    memcpy(s, view, sizeof(ViewSlot) * viewCount);
    for (int a = 1; a < viewCount; ++a)
        for (int b = a; b > 0 && s[b].mhz < s[b - 1].mhz; --b) {
            ViewSlot t = s[b];
            s[b] = s[b - 1];
            s[b - 1] = t;
        }
    uint8_t buf[sizeof(mp::RssiHeader) + kViewSlots * sizeof(mp::RssiPilot)];
    mp::RssiHeader h = {viewSeq++, (uint8_t)viewCount, mp::kRecNodeMode, hostlink::drops(), 0};
    memcpy(buf, &h, sizeof h);
    for (int k = 0; k < viewCount; ++k) {
        mp::RssiPilot p = {};
        p.tUs = s[k].tUs;
        p.rawCdb = centi(s[k].raw);
        p.filtCdb = centi(s[k].filt);
        p.mhz = (uint16_t)s[k].mhz;
        p.gain = (uint8_t)core->gain();
        memcpy(buf + sizeof h + k * sizeof p, &p, sizeof p);
    }
    // Never wait: with no dashboard reading the USB the buffer stays full, and
    // a 2 ms wait every 20 ms took 10% of the scan.
    hostlink::send(mp::kTypeRssi, buf, (uint16_t)(sizeof h + viewCount * sizeof(mp::RssiPilot)), 0);
}

}  // namespace

static void startUart() {
    uart_config_t c = {};
    c.baud_rate = kBaud;
    c.data_bits = UART_DATA_8_BITS;
    c.parity = UART_PARITY_DISABLE;
    c.stop_bits = UART_STOP_BITS_1;
    c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    c.source_clk = UART_SCLK_DEFAULT;
    releaseStaleTxPads();
    uartEvents = nullptr;
    configResult = routeResult = ESP_FAIL;
    installResult = uart_driver_install(kUart, 1024, 4096, 32, &uartEvents, 0);
    if (installResult == ESP_OK) configResult = uart_param_config(kUart, &c);
    if (configResult == ESP_OK) {
        routeResult = uart_set_pin(kUart, NODE_UART_TX_PIN, NODE_UART_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        // Keep an unconnected link RX pin solidly idle-high so floating-pin
        // noise cannot generate false start bits (0x22 / 0xFF glitches).
        if (routeResult == ESP_OK) gpio_set_pull_mode((gpio_num_t)NODE_UART_RX_PIN, GPIO_PULLUP_ONLY);
    }
}

void begin(node::RadioPort* radio, bool radioOk) {
    startUart();
    static node::Core instance(*radio, io, &ota);
    core = &instance;
    core->onSample = onSample;
    core->onHealth = fillHealth;
    initTempSensor();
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
    storedGain = loadGain();
    int mx = radio->gainMax();
    core->boot(nowUs(), storedGain > mx ? mx : storedGain, radioOk);
#ifdef BENCH_TX_PAD_CYCLE
    txPadCycleAt = esp_timer_get_time() + 12000000;
#endif
}

// The S3's link bytes: lines and update chunks for the core.
static void gateBytes(const uint8_t* buf, int n) {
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

#if NODE_RH_UART
// An S3 is talking on a UART that RH holds: end RH's session, then hand the
// S3 the line that showed it.
static void reclaimForS3() {
    s3Reclaim = false;
    if (!rhOnUart) return;
    releaseRh();
    core->reader.discardPartial();
    ++s3Reclaims;
    gateBytes((const uint8_t*)s3Line, (int)s3LineLen);
}
#endif

void poll() {
    // The length check is a lot cheaper than a read that finds nothing, and
    // this runs once per ~1 ms scan cycle.
    uart_event_t event;
    // Bound queue work even if the sender is continuously active.
    for (int i = 0; uartEvents && i < 8 && xQueueReceive(uartEvents, &event, 0) == pdTRUE; ++i) {
        switch (event.type) {
        case UART_FIFO_OVF: ++fifoOverflows; break;
        case UART_BUFFER_FULL: ++bufferFull; break;
        case UART_FRAME_ERR: ++frameErrors; break;
        case UART_PARITY_ERR: ++parityErrors; break;
        default: break;
        }
    }
#if NODE_RH_UART
    if (s3Reclaim) reclaimForS3();   // seen during a scan visit
    size_t pending = 0;   // io.rxPending() is false while RH runs
    if (routeResult != ESP_OK || uart_get_buffered_data_len(kUart, &pending) != ESP_OK || !pending) return;
#else
    if (!io.rxPending()) return;
#endif
    uint8_t buf[128];
    int n;
    while ((n = uart_read_bytes(kUart, buf, sizeof buf, 0)) > 0) {
        rxBytes += n;
        lastRxMs = esp_timer_get_time() / 1000;
#if NODE_RH_UART
        // Take out RotorHazard's bytes and the bridge's presence probe; the
        // rest is the S3's link protocol, handled below as usual.
        int keep = 0;
        for (int i = 0; i < n; ++i) {
            uint8_t b = buf[i];
            if (rhOnUart) {
                uartRhByte(b, lastRxMs);
                if (s3Reclaim) {
                    keep = 0;
                    reclaimForS3();
                }
            } else if (rhActive || !enabled) {
                // RH on USB, or `node off`: dropped below
            } else if (!isActive && b == kPresence[0]) {
                presenceReply();
            } else if (!isActive && b == rhusb::READ_REVISION_CODE && core->state() != node::State::ErrRf) {
                // As on USB: only RH's revision probe claims the UART, and
                // only while no S3 has the radio.
                claimUart(lastRxMs);
                uartRhByte(b, lastRxMs);
            } else {
                buf[keep++] = b;
            }
        }
        n = keep;
        if (!n) continue;
#endif
        gateBytes(buf, n);
    }
    if (n < 0) lastDriverError = ESP_FAIL;
}

namespace { uint32_t relayCount = 0; }

bool relay(const uint8_t* data, size_t len) {
    if (isActive || !len) return false;
    int written = uart_write_bytes(kUart, data, len);
    if (written < 0) return false;
    relayCount += (uint32_t)written;
    return (size_t)written == len;
}

uint32_t relayed() { return relayCount; }

void confirmImage() {
    if (!onTrial) return;
    if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) onTrial = false;
}

void step() {
#ifdef BENCH_TX_PAD_CYCLE
    stepTxPadCycle(esp_timer_get_time());
#endif
#ifdef BENCH_UART_RECOVERY
    static int64_t resetAt = 0;
    static bool checking = false;
    const int64_t now = esp_timer_get_time();
    if (checking && lastRecoveryQuery > resetAt) {
        hostlink::say("[UARTRECOVERY] C5 received a status query after reset\n");
        resetAt = 0;
        checking = false;
    } else if (checking && now - resetAt >= 10000000) {
        hostlink::say("[UARTRECOVERY] C5 still has no status query\n");
        checking = false;
    }
    if (!resetAt && enabled && !rhActive && !onTrial && !ota.handle &&
        lastRecoveryQuery > 0 && now - lastRecoveryQuery >= 15000000) {
        resetAt = now;
        checking = true;
        hostlink::say("[UARTRECOVERY] C5 reset rx=%lu tx=%lu frame=%lu\n",
                      (unsigned long)rxBytes, (unsigned long)txBytes, (unsigned long)frameErrors);
        if (!uart_is_driver_installed(kUart) || uart_driver_delete(kUart) == ESP_OK) {
            core->reader.discardPartial();
            startUart();
        }
    }
#endif
    ++nodeSteps;
    statusled::update(enabled && !rhActive && esp_timer_get_time() - lastGateCommand < 2000000,
                      core->state() == node::State::ErrRf);
    if (onTrial && esp_timer_get_time() >= kTrialUs) esp_restart();   // back to the previous image
    core->step(nowUs());
#if NODE_RH_UART
    // A write read during this cycle's visits takes effect as the cycle ends,
    // before poll() can apply a newer one directly (apply() clears the flag).
    if (pendingFreq) rhPort.apply(pendingMhz);
#endif
    if (rhActive) rhPort.retryFailed();
    if (core->gain() != storedGain) {
        storedGain = core->gain();
        saveGain(storedGain);
    }
    int64_t t = esp_timer_get_time();
    if (isActive && !rhActive && t - lastView >= kViewEveryUs) {
        lastView = t;
        sendView();
    }
}

bool active() { return isActive; }
bool rhUsbActive() { return rhActive && !rhOnUart; }

void deactivate() {
#if NODE_RH_UART
    if (rhOnUart) {   // `scan on` or `node off` ends RH's UART session
        releaseRh();
        return;
    }
#endif
    if (!isActive) return;
    isActive = false;
    core->handle("F,0", nowUs());
    viewCount = 0;
}

void describe(char* out, size_t cap) {
    snprintf(out, cap,
             "node %s%s: %s %d MHz gain %d  map %.1f..%.1f dB  uart tx %d rx %d\n"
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
#if NODE_RH_UART
    size_t used = strlen(out);
    snprintf(out + used, cap - used, "  rotorhazard %s (uart link on, taken back by S3 %lu)\n",
             !rhActive ? "off" : rhOnUart ? "on UART" : "on USB", (unsigned long)s3Reclaims);
#endif
}

void console(char* args) {
    char* sub = args ? strtok(args, " ") : nullptr;
    char* rest = sub ? strtok(nullptr, "") : nullptr;
    if (rest && !*(rest += strspn(rest, " "))) rest = nullptr;   // only spaces: no argument
    char line[400];
    if (!sub) {
        describe(line, sizeof line);
        hostlink::say("%s", line);
    } else if (!strcmp(sub, "confirm-standalone")) {
        confirmImage();
        hostlink::say("trial pending: %d\n", onTrial);
#ifdef BENCH_TX_PAD_CYCLE
    } else if (!strcmp(sub, "padcycle") && !txPadCycleAt && !onTrial && !ota.handle) {
        txPadPhase = -1;
        txPadCycleAt = esp_timer_get_time() + 1000000;
    } else if (!strcmp(sub, "padresult")) {
        for (int phase = 0; phase <= txPadPhase; ++phase) {
            const auto& reading = txPadReadings[phase];
            hostlink::say("[TXPADRESULT] %s us=%lld oe=%d level=%d\n", txPadLabels[phase],
                          (long long)reading.timeUs, reading.output, reading.level);
        }
#endif
    } else if (!strcmp(sub, "txpad") && rest &&
               (!strcmp(rest, "off") || !strcmp(rest, "on") || !strcmp(rest, "low"))) {
        // Bench experiment: take the TX pad off the wire (high impedance) or
        // hold it low, to see what reaches the S3, then route it back.
        if (!strcmp(rest, "off")) {
            gpio_set_direction((gpio_num_t)NODE_UART_TX_PIN, GPIO_MODE_INPUT);
        } else if (!strcmp(rest, "low")) {
            esp_rom_gpio_connect_out_signal(NODE_UART_TX_PIN, SIG_GPIO_OUT_IDX, false, false);
            gpio_set_direction((gpio_num_t)NODE_UART_TX_PIN, GPIO_MODE_INPUT_OUTPUT);
            gpio_set_level((gpio_num_t)NODE_UART_TX_PIN, 0);
        } else {
            uart_set_pin(kUart, NODE_UART_TX_PIN, NODE_UART_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        }
        hostlink::say("txpad %s\n", rest);
    } else if (!strcmp(sub, "probe") && rest) {
        // Bench experiment: sample a pad's input for <ms> (max 2000) and count
        // low samples and edges, e.g. "probe 11 1000" with the TX pad off.
        int pin = -1, ms = 0;
        if (sscanf(rest, "%d %d", &pin, &ms) == 2 && pin >= 0 && pin < SOC_GPIO_PIN_COUNT && ms > 0 && ms <= 2000) {
            uint32_t samples = 0, lows = 0, edges = 0;
            int last = gpio_get_level((gpio_num_t)pin);
            const int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
            while (esp_timer_get_time() < end) {
                const int v = gpio_get_level((gpio_num_t)pin);
                ++samples;
                lows += v == 0;
                edges += v != last;
                last = v;
            }
            hostlink::say("probe %d %dms samples=%lu lows=%lu edges=%lu\n", pin, ms, (unsigned long)samples,
                (unsigned long)lows, (unsigned long)edges);
        } else {
            hostlink::say("probe <pin> <ms 1-2000>\n");
        }
    } else if (!strcmp(sub, "pads")) {
        // Read-only: what each link-candidate pad is routed to and doing, and
        // where the UARTs take their RX from. sig 256 = plain GPIO output.
        const int pins[] = {11, 12, 23, 24};
        for (int pin : pins) {
            gpio_io_config_t io = {};
            gpio_get_io_config((gpio_num_t)pin, &io);
            hostlink::say("pad %d fun=%lu sig=%lu oe=%d oePeriph=%d od=%d ie=%d pu=%d pd=%d drv=%d level=%d\n", pin,
                (unsigned long)io.fun_sel, (unsigned long)io.sig_out, io.oe, io.oe_ctrl_by_periph, io.od, io.ie,
                io.pu, io.pd, (int)io.drv, gpio_get_level((gpio_num_t)pin));
        }
        hostlink::say("u0rx from=%d matrix=%d  u1rx from=%d matrix=%d\n",
            (int)GPIO.func_in_sel_cfg[U0RXD_IN_IDX].in_sel, (int)GPIO.func_in_sel_cfg[U0RXD_IN_IDX].sig_in_sel,
            (int)GPIO.func_in_sel_cfg[U1RXD_IN_IDX].in_sel, (int)GPIO.func_in_sel_cfg[U1RXD_IN_IDX].sig_in_sel);
        hostlink::say("uart0 loopback=%d rxinv=%d txinv=%d  uart1 loopback=%d rxinv=%d txinv=%d\n",
            (int)UART0.conf0_sync.loopback, (int)UART0.conf0_sync.rxd_inv, (int)UART0.conf0_sync.txd_inv,
            (int)UART1.conf0_sync.loopback, (int)UART1.conf0_sync.rxd_inv, (int)UART1.conf0_sync.txd_inv);
    } else if (!strcmp(sub, "diag")) {
        hostlink::say("fifoOverflow=%lu bufferFull=%lu frameErrors=%lu parityErrors=%lu lastDriverError=%d\n",
            (unsigned long)fifoOverflows, (unsigned long)bufferFull, (unsigned long)frameErrors, (unsigned long)parityErrors, lastDriverError);
        const esp_partition_t* slot = esp_ota_get_running_partition();
        esp_ota_img_states_t imageState;
        esp_err_t stateResult = esp_ota_get_state_partition(slot, &imageState);
        const esp_app_desc_t* descriptor = esp_app_get_description();
        char buildId[65];
        for (size_t i = 0; i < sizeof(descriptor->app_elf_sha256); ++i)
            snprintf(buildId + 2 * i, 3, "%02x", descriptor->app_elf_sha256[i]);
        hostlink::say("elfSha256=%s\n", buildId);
        hostlink::say("image=%s idf=%s slot=%s state=%d stateResult=%d uptimeUs=%lld rhClaims=%lu steps=%lu rhRetries=%lu\n",
            esp_app_get_description()->version, esp_app_get_description()->idf_ver, slot->label,
            stateResult == ESP_OK ? (int)imageState : -1, stateResult, (long long)esp_timer_get_time(), (unsigned long)rhClaims, (unsigned long)nodeSteps,
            (unsigned long)rhPort.retries);
        hostlink::say("uart rxPin=%d txPin=%d install=%d config=%d route=%d installed=%d rxBytes=%lu txBytes=%lu txFailures=%lu lastRxMs=%lu gateUs=%lld rh=%d active=%d enabled=%d trial=%d reset=%d slot=%s\n",
            NODE_UART_RX_PIN, NODE_UART_TX_PIN, installResult, configResult, routeResult, uart_is_driver_installed(kUart),
            (unsigned long)rxBytes, (unsigned long)txBytes, (unsigned long)txFailures, (unsigned long)lastRxMs,
            (long long)lastGateCommand, rhActive, isActive, enabled, onTrial, esp_reset_reason(), esp_ota_get_running_partition()->label);
        // Pads still routed to UART1 TX by the previous image, released at
        // boot (bit n = GPIOn), and which pads drive it now.
        hostlink::say("staleTxPads=0x%08lx txPadsNow=0x%08lx heard=%lu\n", (unsigned long)staleTxPads,
            (unsigned long)txPadsNow(), (unsigned long)core->commands);
    } else if (!strcmp(sub, "on")) {
        enabled = true;
        hostlink::say("node: listening to the S3\n");
    } else if (!strcmp(sub, "off")) {
        enabled = false;
        deactivate();
        hostlink::say("node: ignoring the S3\n");
    } else if (!strcmp(sub, "led") && rest && (!strcmp(rest, "on") || !strcmp(rest, "off"))) {
        statusled::enable(!strcmp(rest, "on"));
        hostlink::say("node led %s (until reboot)\n", rest);
    } else if (!strcmp(sub, "echo")) {
        io.echo = rest && !strcmp(rest, "on");
        hostlink::say("node echo %s\n", io.echo ? "on" : "off");
    } else if (!strcmp(sub, "map") && rest) {
        float lo = strtof(strtok(rest, " "), nullptr);
        char* h = strtok(nullptr, " ");
        if (h) core->setMap(lo, strtof(h, nullptr));
        hostlink::say("node map %.2f..%.2f dB -> 0..1023\n", core->mapLo(), core->mapHi());
    } else if (!strcmp(sub, "alpha") && rest) {
        float a = strtof(rest, nullptr);
        if (a > 0 && a <= 1) core->setAlpha(a);
        hostlink::say("node alpha %.2f\n", a);
    } else if (!strcmp(sub, "reject")) {
        // RH over USB: crossings that start with a jump off the floor (see rhusb::Reject).
        rhusb::Reject r = rh.reject();
        char* v = rest ? strtok(rest, " ") : nullptr;
        if (v) r.riseMs = (uint16_t)atoi(v);
        if (v && (v = strtok(nullptr, " "))) r.holdMs = (uint16_t)atoi(v);
        if (v && (v = strtok(nullptr, " "))) r.quietMs = (uint16_t)atoi(v);
        if (v && (v = strtok(nullptr, " "))) r.margin = (uint8_t)atoi(v);
        rh.setReject(r);
        hostlink::say("node reject: rise %u ms, hold %u ms, quiet %u ms, margin %u%s\n", r.riseMs, r.holdMs,
                      r.quietMs, r.margin, r.riseMs ? "" : " (off)");
    } else if (!strcmp(sub, "detect")) {
        // RH over USB: how long under ExitAt ends a pass, and optional smoothing (see rhusb::Detect).
        rhusb::Detect d = rh.detect();
        char* v = rest ? strtok(rest, " ") : nullptr;
        if (v) d.mergeMs = (uint16_t)atoi(v);
        if (v && (v = strtok(nullptr, " "))) d.smoothMs = (uint16_t)atoi(v);
        if (v && (v = strtok(nullptr, " "))) d.medianMs = (uint16_t)atoi(v);
        rh.setDetect(d);
        d = rh.detect();
        hostlink::say("node detect: merge %u ms%s, smooth %u ms%s, median %u ms%s\n", d.mergeMs, d.mergeMs ? "" : " (off)",
                      d.smoothMs, d.smoothMs ? "" : " (off)", d.medianMs,
                      !d.medianMs ? " (off)" : rh.medianActive() ? "" : " (no memory: off)");
        hostlink::say("node filter: required %u bytes, active %u, heap free %u low %u largest %u\n",
                      (unsigned)(sizeof(rhusb::RssiFilter) * rhusb::kSeats), rh.medianActive() ? 1u : 0u,
                      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                      (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    } else if (!strcmp(sub, "cmd") && rest) {
        // Commands as if from the S3 (unframed payloads, ';' between them,
        // handled back to back like F then G on the UART), for bench tests.
        isActive = true;
        for (char* p = strtok(rest, ";"); p; p = strtok(nullptr, ";")) core->handle(p, nowUs());
    } else {
        hostlink::say("node [diag|pads|confirm-standalone|on|off|led on|off|echo on|off|map <dBlo> <dBhi>|alpha A|reject [rise hold quiet margin]|detect [merge smooth]|cmd <F,MHz|G,n|Q>]\n");
    }
}

}  // namespace nodelink
