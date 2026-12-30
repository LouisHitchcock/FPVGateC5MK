#include "node_view.h"

#include <string.h>

#include <algorithm>

#include "config.h"
#include "esp_timer.h"
#include "frame.h"
#include "link.h"

namespace nodeview {
namespace {

constexpr int64_t kEveryUs = 20000;

struct Slot {
    int mhz;
    float raw, filt;
    uint32_t tUs;
    int64_t touched;
};
Slot view[c5mk::kSlots];
int count = 0;
int64_t lastSent = 0;
uint16_t seq = 0;

// One 'R' record (the scanner's format, header flag kRecNodeMode) with the
// latest reading of each frequency the S3 is cycling through, by MHz.
void send(int gain) {
    if (!count) return;
    Slot s[c5mk::kSlots];
    memcpy(s, view, sizeof(Slot) * count);
    std::sort(s, s + count, [](const Slot& a, const Slot& b) { return a.mhz < b.mhz; });
    uint8_t buf[sizeof(mp::RssiHeader) + c5mk::kSlots * sizeof(mp::RssiPilot)];
    mp::RssiHeader h = {seq++, (uint8_t)count, mp::kRecNodeMode, hostlink::drops(), 0};
    memcpy(buf, &h, sizeof h);
    for (int k = 0; k < count; ++k) {
        mp::RssiPilot p = {};
        p.tUs = s[k].tUs;
        p.rawCdb = mp::centiDb(s[k].raw);
        p.filtCdb = mp::centiDb(s[k].filt);
        p.mhz = (uint16_t)s[k].mhz;
        p.gain = (uint8_t)gain;
        memcpy(buf + sizeof h + k * sizeof p, &p, sizeof p);
    }
    // Never wait: with no dashboard reading the USB the buffer stays full, and
    // a 2 ms wait every 20 ms took 10% of the scan.
    hostlink::send(mp::kTypeRssi, buf, (uint16_t)(sizeof h + count * sizeof(mp::RssiPilot)), 0);
}

}  // namespace

void sample(int mhz, float rawDb, float filtDb, uint16_t, uint32_t t) {
    int i = 0;
    while (i < count && view[i].mhz != mhz) ++i;
    if (i == count) {
        if (count < c5mk::kSlots) {
            ++count;
        } else {   // replace the one not heard from for longest
            i = 0;
            for (int k = 1; k < c5mk::kSlots; ++k)
                if (view[k].touched < view[i].touched) i = k;
        }
        view[i].mhz = mhz;
    }
    view[i].raw = rawDb;
    view[i].filt = filtDb;
    view[i].tUs = t;
    view[i].touched = esp_timer_get_time();
}

void step(int64_t nowUs, int gain) {
    if (nowUs - lastSent < kEveryUs) return;
    lastSent = nowUs;
    send(gain);
}

void clear() { count = 0; }

}  // namespace nodeview
