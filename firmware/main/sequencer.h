#pragma once
#include <stdint.h>
/* Sequencer: runs the song, one step per beat-clock tick. Called by game task. */
void seq_start(uint8_t song, uint16_t bpm, int16_t offset_ms);
void seq_stop(void);
