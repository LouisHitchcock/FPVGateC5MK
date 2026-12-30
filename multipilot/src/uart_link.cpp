#include "uart_link.h"

#include <stdio.h>
#include <string.h>

#include "config.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_rom_gpio.h"
#include "esp_timer.h"
#include "link.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"
#include "soc/io_mux_reg.h"
#include "soc/uart_struct.h"

using hostlink::say;

// The link has its own pins (boards in ../CMakeLists.txt), so no boot or debug
// text ever reaches the S3.
#if !defined(NODE_UART_TX_PIN) || !defined(NODE_UART_RX_PIN)
#error "NODE_UART_TX_PIN and NODE_UART_RX_PIN come from CMakeLists.txt"
#endif
#if NODE_UART_TX_PIN == 11 && NODE_UART_RX_PIN == 12 && defined(CONFIG_ESP_CONSOLE_UART) && CONFIG_ESP_CONSOLE_UART_NUM == 0
#error "UART1 and the UART0 console must not share C5 GPIO11/12"
#endif

namespace uartlink {
namespace {

constexpr uart_port_t kUart = UART_NUM_1;
constexpr int kRxBuffer = 1024, kTxBuffer = 4096, kEventQueue = 32;
// RX timeout in character times: the driver's default, and the shortest for
// commands of a few bytes that want a prompt reply.
constexpr uint8_t kRxTimeoutStock = 10, kRxTimeoutFast = 1;

QueueHandle_t events = nullptr;
Stats st;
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

esp_err_t routePins() {
    return uart_set_pin(kUart, NODE_UART_TX_PIN, NODE_UART_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
}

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
        routePins();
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
    say("[TXPADCYCLE] %s us=%lld oe=%d level=%d\n", txPadLabels[phase],
        (long long)now, config.oe, txPadReadings[phase].level);
}
#endif

}  // namespace

const Stats& stats() { return st; }
bool ready() { return st.route == ESP_OK; }

void begin() {
    uart_config_t c = {};
    c.baud_rate = c5mk::kLinkBaud;
    c.data_bits = UART_DATA_8_BITS;
    c.parity = UART_PARITY_DISABLE;
    c.stop_bits = UART_STOP_BITS_1;
    c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    c.source_clk = UART_SCLK_DEFAULT;
    releaseStaleTxPads();
    events = nullptr;
    st.config = st.route = ESP_FAIL;
    st.install = uart_driver_install(kUart, kRxBuffer, kTxBuffer, kEventQueue, &events, 0);
    if (st.install == ESP_OK) st.config = uart_param_config(kUart, &c);
    if (st.config == ESP_OK) st.route = routePins();
}

bool restart() {
    if (uart_is_driver_installed(kUart) && uart_driver_delete(kUart) != ESP_OK) return false;
    begin();
    return true;
}

bool write(const void* data, size_t n) {
    int written = uart_write_bytes(kUart, data, n);
    if (written < 0) st.lastError = ESP_FAIL;
    if (written > 0) st.txBytes += written;
    if (written >= 0 && (size_t)written == n) return true;
    ++st.txFailures;
    return false;
}

size_t pending() {
    if (!ready()) return 0;
    size_t n = 0;
    esp_err_t result = uart_get_buffered_data_len(kUart, &n);
    if (result == ESP_OK) return n;
    st.lastError = result;
    return 0;
}

int read(uint8_t* buf, size_t cap) {
    int n = uart_read_bytes(kUart, buf, cap, 0);
    if (n < 0) st.lastError = ESP_FAIL;
    if (n <= 0) return 0;
    st.rxBytes += n;
    st.lastRxMs = (uint32_t)(esp_timer_get_time() / 1000);
    return n;
}

void drainEvents() {
    uart_event_t event;
    // Bound queue work even if the sender is continuously active.
    for (int i = 0; events && i < 8 && xQueueReceive(events, &event, 0) == pdTRUE; ++i) {
        switch (event.type) {
        case UART_FIFO_OVF: ++st.fifoOverflows; break;
        case UART_BUFFER_FULL: ++st.bufferFull; break;
        case UART_FRAME_ERR: ++st.frameErrors; break;
        case UART_PARITY_ERR: ++st.parityErrors; break;
        default: break;
        }
    }
}

void setPromptRx(bool prompt) { uart_set_rx_timeout(kUart, prompt ? kRxTimeoutFast : kRxTimeoutStock); }

void waitSent() { uart_wait_tx_done(kUart, pdMS_TO_TICKS(100)); }

#ifdef BENCH_TX_PAD_CYCLE
void startTxPadCycle(int64_t delayUs) {
    txPadPhase = -1;
    txPadCycleAt = esp_timer_get_time() + delayUs;
}
void stepTxPadCycle() { stepTxPadCycle(esp_timer_get_time()); }
#endif

// ---- bench commands ------------------------------------------------------------

namespace {

// Take the TX pad off the wire (high impedance) or hold it low, to see what
// reaches the S3, then route it back.
bool txPad(Args& a) {
    const gpio_num_t pin = (gpio_num_t)NODE_UART_TX_PIN;
    const char* how = a.word();
    if (!how) return false;
    if (!strcmp(how, "off")) {
        gpio_set_direction(pin, GPIO_MODE_INPUT);
    } else if (!strcmp(how, "low")) {
        esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
        gpio_set_direction(pin, GPIO_MODE_INPUT_OUTPUT);
        gpio_set_level(pin, 0);
    } else if (!strcmp(how, "on")) {
        routePins();
    } else {
        return false;
    }
    say("txpad %s\n", how);
    return true;
}

// Sample a pad's input for <ms> and count low samples and edges, e.g.
// "probe 11 1000" with the TX pad off.
void probe(Args& a) {
    int pin, ms;
    if (!a.number(&pin) || !a.number(&ms) || pin < 0 || pin >= SOC_GPIO_PIN_COUNT || ms < 1 || ms > 2000)
        return say("probe <pin> <ms 1-2000>\n");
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
    say("probe %d %dms samples=%lu lows=%lu edges=%lu\n", pin, ms, (unsigned long)samples,
        (unsigned long)lows, (unsigned long)edges);
}

// Read-only: what each link-candidate pad is routed to and doing, and where
// the UARTs take their RX from. sig 256 = plain GPIO output.
void pads() {
    const int pins[] = {11, 12, 23, 24};
    for (int pin : pins) {
        gpio_io_config_t io = {};
        gpio_get_io_config((gpio_num_t)pin, &io);
        say("pad %d fun=%lu sig=%lu oe=%d oePeriph=%d od=%d ie=%d pu=%d pd=%d drv=%d level=%d\n", pin,
            (unsigned long)io.fun_sel, (unsigned long)io.sig_out, io.oe, io.oe_ctrl_by_periph, io.od, io.ie,
            io.pu, io.pd, (int)io.drv, gpio_get_level((gpio_num_t)pin));
    }
    say("u0rx from=%d matrix=%d  u1rx from=%d matrix=%d\n",
        (int)GPIO.func_in_sel_cfg[U0RXD_IN_IDX].in_sel, (int)GPIO.func_in_sel_cfg[U0RXD_IN_IDX].sig_in_sel,
        (int)GPIO.func_in_sel_cfg[U1RXD_IN_IDX].in_sel, (int)GPIO.func_in_sel_cfg[U1RXD_IN_IDX].sig_in_sel);
    say("uart0 loopback=%d rxinv=%d txinv=%d  uart1 loopback=%d rxinv=%d txinv=%d\n",
        (int)UART0.conf0_sync.loopback, (int)UART0.conf0_sync.rxd_inv, (int)UART0.conf0_sync.txd_inv,
        (int)UART1.conf0_sync.loopback, (int)UART1.conf0_sync.rxd_inv, (int)UART1.conf0_sync.txd_inv);
}

}  // namespace

bool console(const char* sub, Args& a) {
    if (!strcmp(sub, "txpad")) return txPad(a);
    if (!strcmp(sub, "probe")) return probe(a), true;
    if (!strcmp(sub, "pads")) return pads(), true;
#ifdef BENCH_TX_PAD_CYCLE
    if (!strcmp(sub, "padresult")) {
        for (int phase = 0; phase <= txPadPhase; ++phase) {
            const auto& reading = txPadReadings[phase];
            say("[TXPADRESULT] %s us=%lld oe=%d level=%d\n", txPadLabels[phase],
                (long long)reading.timeUs, reading.output, reading.level);
        }
        return true;
    }
    if (!strcmp(sub, "padcycle") && !txPadCycleAt) return startTxPadCycle(1000000), true;
#endif
    return false;
}

void printErrors() {
    say("fifoOverflow=%lu bufferFull=%lu frameErrors=%lu parityErrors=%lu lastDriverError=%d\n",
        (unsigned long)st.fifoOverflows, (unsigned long)st.bufferFull, (unsigned long)st.frameErrors,
        (unsigned long)st.parityErrors, st.lastError);
}

void printPads(uint32_t heard) {
    // Pads still routed to UART1 TX by the previous image, released at
    // boot (bit n = GPIOn), and which pads drive it now.
    say("staleTxPads=0x%08lx txPadsNow=0x%08lx heard=%lu\n", (unsigned long)staleTxPads, (unsigned long)txPadsNow(),
        (unsigned long)heard);
}

bool installed() { return uart_is_driver_installed(kUart); }

}  // namespace uartlink
