#pragma once
#include <stdint.h>
/* Sequencer: runs the song, one step per beat-clock tick. Called by game task. */
#include <stdbool.h>
void seq_start(uint8_t song, uint16_t bpm, int16_t offset_ms);
/* Two-player: first count-in click at an exact esp_timer time; melody off on the follower. */
void seq_start_at(uint8_t song, uint16_t bpm, int16_t offset_ms, int64_t first_tick_us, bool melody);
void seq_stop(void);
