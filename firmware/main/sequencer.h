#pragma once
#include <stdint.h>
#include "dance.h"
/* Sequencer: keeps the dance's time, one tick per slot. Called by the game task.
 * t0_us = esp_timer time of MP3 position 0; the first tick is t0 + ANCHOR_US. */
void seq_start(const dance_t *d, int64_t t0_us, uint32_t slot_us, int16_t offset_ms);
void seq_stop(void);
