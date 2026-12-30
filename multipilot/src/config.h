// Settings shared by the firmware's modules: the band, the pilot slots and the
// scan defaults. Portable (the PC tests use it). Per-board pins are in
// ../boards.cmake, the version in ../CMakeLists.txt, ESP-IDF options in
// ../sdkconfig.defaults.
#ifndef C5MK_CONFIG_H
#define C5MK_CONFIG_H

#include <stdint.h>

namespace c5mk {

// Up to Raceband R8 (5917), the highest frequency checked with a carrier.
constexpr int kMinMhz = 5180, kMaxMhz = 5917;
constexpr bool tunable(int mhz) { return mhz >= kMinMhz && mhz <= kMaxMhz; }
// The USB console accepts a little more, for RF research.
constexpr int kConsoleMinMhz = 5100, kConsoleMaxMhz = 5950;

constexpr int kSlots = 8;   // pilots per scan, and RotorHazard seats
constexpr uint16_t kRaceband[kSlots] = {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917};

constexpr int kDefaultGain = 30;          // receiver gain index until one is stored
constexpr float kFilterAlpha = 0.3f;      // EMA after the median of 3
constexpr int kLoOffsetMhz = 10;          // a pilot sits this far above the LO
constexpr int kScanSamples = 256;         // per capture in the fast scan
constexpr int kScanHopSkip = 3;           // radio::hopNoWait() skip mask in the fast scan
// A dB level becomes 0..1023 over this range: 16 counts per dB, idle about 116.
constexpr float kMapLoDb = -10.0f, kMapHiDb = 53.75f;

constexpr uint32_t kLinkBaud = 921600;    // the UART to the host

}  // namespace c5mk

// Running median ahead of RotorHazard's crossing detection, ms. A build can
// override it (0 turns it off, as the portable protocol tests do).
#ifndef C5_RH_MEDIAN_MS
#define C5_RH_MEDIAN_MS 95
#endif

#endif
