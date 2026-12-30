// The settings kept across reboots, in NVS (namespace "mpnode").
#ifndef C5MK_STORE_H
#define C5MK_STORE_H

namespace store {

// The receiver gain index. NVS must be initialised (radio::begin does it).
int gain();
bool setGain(int gain);
// Waveshare C5-Zero: the IPEX-1 connector rather than the ceramic antenna.
bool externalAntenna();
bool setExternalAntenna(bool external);

}  // namespace store

#endif
