// What the H command reports about the chip, the radio and the link.
#ifndef C5MK_HEALTH_H
#define C5MK_HEALTH_H

#include "node_core.h"

namespace health {

void begin();   // starts the die temperature sensor
void fill(node::Health* out);

}  // namespace health

#endif
