// The link UART to the host (an FPVGate S3, a RotorHazard bridge or another
// timer): the driver, its pads, and counters of everything that passes. It
// knows nothing of the protocols on it; node.cpp does.
#ifndef C5MK_UART_LINK_H
#define C5MK_UART_LINK_H

#include <stddef.h>
#include <stdint.h>

#include "args.h"
#include "esp_err.h"

namespace uartlink {

struct Stats {
    esp_err_t install = ESP_ERR_INVALID_STATE, config = ESP_ERR_INVALID_STATE, route = ESP_ERR_INVALID_STATE;
    uint32_t rxBytes = 0, txBytes = 0, txFailures = 0, lastRxMs = 0;
    uint32_t fifoOverflows = 0, bufferFull = 0, frameErrors = 0, parityErrors = 0;
    esp_err_t lastError = ESP_OK;
    uint32_t errors() const { return fifoOverflows + bufferFull + frameErrors + parityErrors; }
};
const Stats& stats();

// Driver and pins up; stats() says how each step went.
void begin();
// Set up completely: nothing is sent or received otherwise.
bool ready();
bool installed();
// Reinstalls the driver (bench builds).
bool restart();

// Queues bytes for sending. False, and counted, if not all of them went in.
bool write(const void* data, size_t n);
// Bytes waiting. A lot cheaper than a read() that finds nothing.
size_t pending();
// Up to cap bytes, without waiting.
int read(uint8_t* buf, size_t cap);
// Counts the errors the driver reported.
void drainEvents();
// Hand over received bytes one character time after the last, not ten.
void setPromptRx(bool prompt);
// Until everything queued is on the wire (at most 100 ms).
void waitSent();

// The bench subcommands of `node`; false if sub isn't one, or is malformed.
bool console(const char* sub, Args& a);
// Parts of `node diag`. heard: command lines received.
void printErrors();
void printPads(uint32_t heard);

#ifdef BENCH_TX_PAD_CYCLE
void startTxPadCycle(int64_t delayUs);
void stepTxPadCycle();
#endif

}  // namespace uartlink

#endif
