#ifndef ELEVATOR_H
#define ELEVATOR_H

// Include common system structures
#include "common.h"

// Run loop for the delivery elevator which carries characters
void delivery_elevator_run(SysState *st);
// Run loop for the reposition elevator which carries empty letter carriers
void reposition_elevator_run(SysState *st);

#endif /* ELEVATOR_H */
