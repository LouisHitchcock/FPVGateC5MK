// While a host has the radio, the USB dashboard still sees its readings: the
// latest one per frequency, 50 times a second.
#ifndef C5MK_NODE_VIEW_H
#define C5MK_NODE_VIEW_H

#include <stdint.h>

namespace nodeview {

// A reading from the node core (node::Core::onSample).
void sample(int mhz, float rawDb, float filtDb, uint16_t rssi, uint32_t tUs);
// Sends a record if one is due.
void step(int64_t nowUs, int gain);
void clear();

}  // namespace nodeview

#endif
