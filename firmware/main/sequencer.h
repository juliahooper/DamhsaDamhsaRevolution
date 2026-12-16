#pragma once
#include <stdint.h>
#include "dance.h"
/* Sequencer: keeps the dance's time, one tick per slot. Called by the game task.
 * t0_us = esp_timer time of MP3 position 0. Slot k ticks at t0 + ANCHOR_US + k * slot_us;
 * the first tick is the first slot still to come (negative during the click bar).
 * no_laptop: no music and no screen, so the speaker clicks every beat and the steps
 * slide along the strip. Otherwise the strip just shows the next square. */
void seq_start(const dance_t *d, int64_t t0_us, uint32_t slot_us, int16_t offset_ms, bool no_laptop);
void seq_stop(void);
