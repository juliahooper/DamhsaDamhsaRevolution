#pragma once
#include <stdint.h>
/* Outputs: passive buzzer + 4 zone LEDs, all on the LEDC PWM peripheral (L13). */
void audio_leds_init(void);
void buzzer_note(uint16_t hz);           /* 0 = silence */
void buzzer_click(uint16_t hz, uint32_t ms);  /* short tick, silenced by a one-shot timer */
typedef enum { LED_OFF = 0, LED_CUE, LED_GOOD, LED_PERFECT } led_level_t;
void led_set(int zone, led_level_t level);
void leds_all(led_level_t level);
/* A short tune (battle result). hz 0 = rest. Plays in the background from a timer. */
typedef struct { uint16_t hz, ms; } tone_t;
void buzzer_tune(const tone_t *tune, int n);
