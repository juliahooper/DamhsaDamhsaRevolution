#pragma once
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
/* Hardware beat clock: a gptimer alarm every subdivision of a beat.
 * Call init from the sequencer task (core 1) - it is the task that's notified. */
void     beat_clock_init(TaskHandle_t notify);
void     beat_clock_start(uint32_t period_us);
void     beat_clock_start_at(uint32_t period_us, int64_t first_tick_us);  /* esp_timer time */
void     beat_clock_stop(void);
void     beat_clock_set_period(uint32_t period_us);
int64_t  beat_clock_last_tick_us(void);   /* esp_timer time of the latest tick */
