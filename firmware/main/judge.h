#pragma once
#include <stdint.h>
/* Latency from pad edge to finished judgement, since the last call (resets). */
void judge_take_latency(uint32_t *avg_us, uint32_t *max_us, uint32_t *n);
