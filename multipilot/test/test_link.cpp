// Exercise the actual USB line parser with an in-memory driver and RH endpoint.
#include "link.h"
#include "rh_usb.h"
#include <assert.h>
#include <deque>
#include <stdio.h>
#include <string.h>
#include <vector>
#include "driver/usb_serial_jtag.h"
#include "esp_timer.h"
#include "frame.h"

int64_t stubNowUs = 1000000;

static std::deque<uint8_t> input;
static std::vector<uint8_t> output;   // written, not yet read by the host
static bool installed = false;
int usb_serial_jtag_driver_install(const usb_serial_jtag_driver_config_t*) {
    installed = true;
    return 0;
}
// As the real driver: its TX ring buffer, and so anything still queued, goes.
int usb_serial_jtag_driver_uninstall() {
    installed = false;
    output.clear();
    return 0;
}
bool usb_serial_jtag_is_driver_installed() { return installed; }
int usb_serial_jtag_read_bytes(void* data, size_t size, uint32_t) {
    size_t n = 0;
    while (n < size && !input.empty()) {
        static_cast<uint8_t*>(data)[n++] = input.front();
        input.pop_front();
    }
    return static_cast<int>(n);
}
int usb_serial_jtag_write_bytes(const void* data, size_t size, uint32_t) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    output.insert(output.end(), bytes, bytes + size);
    return static_cast<int>(size);
}
struct Port : rhusb::Port {
    void write(const uint8_t* data, size_t size) override { hostlink::sendRaw(data, size); }
    void frequencies(const uint16_t*) override {}
} port;
static rhusb::Core rh(port);
static bool active = false;
static bool uartOwnsRadio = false;
static bool handleByte(uint8_t byte) {
    if (!active) {
        if (byte != rhusb::READ_REVISION_CODE || uartOwnsRadio) return false;
        active = true;
        rh.begin(1000);
        hostlink::setBinaryMode(true);
    }
    rh.feed(byte, 1000);
    return true;
}
// The bridge's UART: what the mirror writer received, and its room.
static std::vector<uint8_t> uartOut;
static size_t uartRoom = 4096;
static bool mirrorWrite(const uint8_t* data, size_t size) {
    if (size > uartRoom) return false;
    uartOut.insert(uartOut.end(), data, data + size);
    return true;
}
static void uartHostTests() {
    hostlink::setMirror(mirrorWrite);
    uartOut.clear();
    // No '~' line yet: nothing goes to the UART.
    assert(!hostlink::uartHostActive());
    hostlink::say("hello\n");
    assert(uartOut.empty());
    // A bridge line is queued for the console and wakes the UART host.
    hostlink::uartLine("status", 6);
    assert(hostlink::uartHostActive());
    const char* line = hostlink::pollLine();
    assert(line && !strcmp(line, "status"));
    assert(hostlink::pollLine() == nullptr);
    // Replies are framed exactly as on USB.
    hostlink::say("ok\n");
    assert(uartOut.size() == 3 + mp::kFrameOverhead);
    assert(uartOut[0] == mp::kSync0 && uartOut[1] == mp::kSync1 && uartOut[2] == mp::kTypeText);
    // Lines queue in order, at most four; the rest are dropped.
    for (int i = 0; i < 6; ++i) {
        char t[8];
        snprintf(t, sizeof t, "n %d", 64 * (i + 1));
        hostlink::uartLine(t, strlen(t));
    }
    for (int i = 0; i < 4; ++i) {
        char t[8];
        snprintf(t, sizeof t, "n %d", 64 * (i + 1));
        line = hostlink::pollLine();
        assert(line && !strcmp(line, t));
    }
    assert(hostlink::pollLine() == nullptr);
    // No room on the UART: the frame is dropped and counted, never blocks.
    uint32_t before = hostlink::drops();
    uartRoom = 3;
    uartOut.clear();
    // (USB is still open in these tests: it gets the frame, the UART doesn't.)
    output.clear();
    assert(hostlink::send(mp::kTypeText, "x", 1));
    assert(uartOut.empty() && output.size() == 1 + mp::kFrameOverhead && hostlink::drops() == before);
    uartRoom = 4096;
    // Keepalives ("~" alone) keep it up; silence ends it.
    stubNowUs += (int64_t)(hostlink::kUartHostMs - 100) * 1000;
    hostlink::uartLine("", 0);
    assert(hostlink::pollLine() == nullptr);
    stubNowUs += (int64_t)(hostlink::kUartHostMs - 100) * 1000;
    assert(hostlink::uartHostActive());
    stubNowUs += 200 * 1000;
    assert(!hostlink::uartHostActive());
    uartOut.clear();
    hostlink::say("gone\n");
    assert(uartOut.empty());
    hostlink::setMirror(nullptr);
    puts("UART bridge host: 7 scenarios passed");
}
// Feeds raw UART bytes and returns the ones left for the S3 protocol parser.
static std::vector<uint8_t> uartFeed(const std::vector<uint8_t>& bytes, bool nodeActive) {
    std::vector<uint8_t> kept;
    for (uint8_t c : bytes)
        if (!hostlink::uartByte(c, nodeActive)) kept.push_back(c);
    return kept;
}
static std::vector<uint8_t> raw(const char* text) { return std::vector<uint8_t>(text, text + strlen(text)); }
static void uartByteTests() {
    hostlink::setMirror(mirrorWrite);
    // 1. "~status\n" is a console line, and none of it reaches the S3 parser.
    assert(uartFeed(raw("~status\n"), false).empty());
    const char* line = hostlink::pollLine();
    assert(line && !strcmp(line, "status"));
    // 2. S3 lines pass through untouched, with a bridge line between them.
    assert(uartFeed(raw("Q*51\n~scan on\r\nG,30*58\n"), false) == raw("Q*51\n\nG,30*58\n"));
    line = hostlink::pollLine();
    assert(line && !strcmp(line, "scan on"));
    // 3. '~' anywhere but the start of a line is ordinary data.
    assert(uartFeed(raw("Q~status*00\n"), false) == raw("Q~status*00\n"));
    assert(hostlink::pollLine() == nullptr);
    // 4. "~\n" alone is a keepalive: no command, but the host stays alive.
    stubNowUs += (int64_t)(hostlink::kUartHostMs + 1000) * 1000;
    assert(!hostlink::uartHostActive());
    assert(uartFeed(raw("~\n"), false).empty());
    assert(hostlink::uartHostActive() && hostlink::pollLine() == nullptr);
    // 5. A line split across reads is still one line.
    assert(uartFeed(raw("~pilots 56"), false).empty());
    assert(hostlink::pollLine() == nullptr);
    assert(uartFeed(raw("58,5695\n"), false).empty());
    line = hostlink::pollLine();
    assert(line && !strcmp(line, "pilots 5658,5695"));
    // 6. Once an S3 has the link, "\n~" inside a binary update chunk is left alone.
    std::vector<uint8_t> chunk = {0xA6, 9, 'W', 0, 0, 0, 0, 0x0A, '~', 0x0A, '~', 0x3C};
    assert(uartFeed(chunk, true) == chunk);
    assert(hostlink::pollLine() == nullptr);
    // 7. An overlong line is cut, not written past the buffer.
    std::vector<uint8_t> longLine(400, 'x');
    longLine[0] = '~';
    longLine.back() = '\n';
    uartFeed({'\n'}, false);
    assert(uartFeed(longLine, false).empty());
    line = hostlink::pollLine();
    assert(line && strlen(line) == 159);
    hostlink::setMirror(nullptr);
    puts("UART bridge bytes: 7 scenarios passed");
}
static void reset() {
    input.clear();
    output.clear();
    active = uartOwnsRadio = false;
    rh.end();
    hostlink::setBinaryMode(false);
}
static void queue(const char* text) {
    while (*text) input.push_back(static_cast<uint8_t>(*text++));
}
static void probe() {
    input.push_back(rhusb::READ_REVISION_CODE);
    assert(hostlink::pollLine() == nullptr);
    assert(active);
    // API 36, verification prefix, and additive checksum.
    assert((output == std::vector<uint8_t>{0x25, 36, 0x49}));
}
int main() {
    hostlink::begin();
    hostlink::setByteHandler(handleByte);
    // Nothing goes out after boot until the host speaks: on Linux opening the
    // port resets the C5, and RH reads nothing for 2 s before its probe.
    hostlink::say("FPVGate C5MK ready\n");
    assert(output.empty());
    reset();
    probe();

    // Scanner output still queued when RH takes USB is dropped, so its first
    // bytes back are the reply (a host already reading, no reset on open).
    reset();
    queue("status\n");
    assert(hostlink::pollLine());
    hostlink::say("scanner output\n");
    assert(!output.empty());
    probe();

    reset();
    queue("AT"); // An external probe without a newline, in a previous poll.
    assert(hostlink::pollLine() == nullptr);
    probe();

    reset();
    queue("unfinished"); // Partial text and RH probe in the same read batch.
    probe();

    reset();
    for (int i = 0; i < 200; ++i) input.push_back('x');
    assert(hostlink::pollLine() == nullptr);
    probe(); // Even an overflowed console line must not block discovery.

    // Taking USB clears old text; returning to console accepts a fresh command.
    active = false;
    rh.end();
    hostlink::setBinaryMode(false);
    queue("status\n");
    const char* line = hostlink::pollLine();
    assert(line && !strcmp(line, "status"));

    reset();
    queue("pilots 5658 5695\r\n");
    line = hostlink::pollLine();
    assert(line && !strcmp(line, "pilots 5658 5695"));
    assert(hostlink::pollLine() == nullptr);
    assert(!active && output.empty());

    reset();
    for (int i = 0; i < 200; ++i) input.push_back('x');
    queue("\nstatus\n");
    line = hostlink::pollLine();
    assert(line && !strcmp(line, "status"));

    reset();
    uartOwnsRadio = true;
    queue("AT");
    input.push_back(rhusb::READ_REVISION_CODE);
    queue("\n");
    line = hostlink::pollLine();
    assert(line && !strcmp(line, "AT\""));
    assert(!active && output.empty()); // A rejected probe preserves console input.

    reset();
    hostlink::pushLine("scan on");
    line = hostlink::pollLine();
    assert(line && !strcmp(line, "scan on"));
    puts("USB line parser: 11 scenarios passed");
    uartHostTests();
    uartByteTests();
}
