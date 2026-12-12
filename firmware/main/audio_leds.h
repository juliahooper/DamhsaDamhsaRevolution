#pragma once
#include <stdint.h>
#include <stdbool.h>
/* Outputs: passive buzzer + 4 square LEDs, all on the LEDC PWM peripheral (L13).
 * Everything else only calls led_set()/leds_all(), so the WS2812B strip can
 * replace the 4 LEDs later by changing this driver alone (L14 layering). */
void audio_leds_init(void);
void buzzer_note(uint16_t hz);           /* 0 = silence */
typedef enum { LED_OFF = 0, LED_CUE, LED_GOOD, LED_PERFECT } led_level_t;
void led_set(int zone, led_level_t level);
void leds_all(led_level_t level);
/* A short tune (battle result). hz 0 = rest. Plays in the background from a timer. */
typedef struct { uint16_t hz, ms; } tone_t;
void buzzer_tune(const tone_t *tune, int n);
void buzzer_feedback(bool happy);        /* streak tone: happy (Great!) or sad (Bad!) */
