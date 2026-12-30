// The antenna switch of the Waveshare ESP32-C5-Zero (boards.cmake sets
// C5ZERO_ANT). Does nothing on other boards.
#ifndef C5MK_ANTENNA_H
#define C5MK_ANTENNA_H

namespace antenna {

// Applies the stored choice. Call once NVS is up.
void begin();
bool external();
// Switches and stores; false if it couldn't be stored.
bool select(bool external);

}  // namespace antenna

#endif
