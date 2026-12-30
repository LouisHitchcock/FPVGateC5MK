#include "antenna.h"

#if C5ZERO_ANT
#include "driver/gpio.h"
#include "store.h"
#endif

namespace antenna {

#if C5ZERO_ANT

// GPIO26 drives the RF switch (low = ceramic antenna, high = IPEX-1
// connector). The ceramic antenna is the default, so a board that never got
// the command behaves as before.
namespace {
constexpr gpio_num_t kSelect = GPIO_NUM_26;
bool isExternal = false;

void apply() {
    gpio_reset_pin(kSelect);
    gpio_set_direction(kSelect, GPIO_MODE_OUTPUT);
    gpio_set_level(kSelect, isExternal ? 1 : 0);
}
}  // namespace

void begin() {
    isExternal = store::externalAntenna();
    apply();
}

bool external() { return isExternal; }

bool select(bool external) {
    isExternal = external;
    apply();
    return store::setExternalAntenna(external);
}

#else

void begin() {}
bool external() { return false; }
bool select(bool) { return false; }

#endif

}  // namespace antenna
