// Console commands that measure the radio itself: timings, captures and the
// RF research tools of docs/RF_RESEARCH.md. Each takes over the radio while it
// runs and prints its result to the USB console.
#ifndef C5MK_BENCH_H
#define C5MK_BENCH_H

namespace bench {

constexpr int kMaxSpikeHops = 500;

void registers();
void timer();
void compare(int count);
void hopProfile(int mhz, int jump, int skip);
void hopSpikes(int mhz, int count, int how);
void bandShape(int mhz);
void capture(int mhz, int n);
void sramTest();

}  // namespace bench

#endif
