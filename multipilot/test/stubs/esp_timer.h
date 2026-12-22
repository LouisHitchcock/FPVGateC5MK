#pragma once
#include <stdint.h>
// PC tests drive the clock by hand.
extern int64_t stubNowUs;
inline int64_t esp_timer_get_time() { return stubNowUs; }
