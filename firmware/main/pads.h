#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Foil pads: GPIO input with internal pull-up, falling-edge interrupt.
 * Call from a task pinned to core 1 so the ISR runs on core 1 too. */
void pads_init(void);
bool pads_is_pressed(int zone);   /* level read, for the stuck-pad check */
