#pragma once
#include <stdint.h>
#include <stdbool.h>
/* Outputs: passive buzzer (LEDC PWM, L13) + the WS2812B cue strip (RMT).
 * The rest of the game says WHAT to show; only this driver knows how (L14). */
void audio_leds_init(void);
void buzzer_note(uint16_t hz);           /* 0 = silence */
void strip_cue(uint8_t pads);            /* squares to step on next (bit mask). 0 = dark.
                                            Two squares: half the strip each */
void strip_result(int w);                /* battle: >0 win green, <0 lose red, 0 draw white */
void strip_off(void);
/* A short tune (battle result). hz 0 = rest. Plays in the background from a timer. */
typedef struct { uint16_t hz, ms; } tone_t;
void buzzer_tune(const tone_t *tune, int n);
void buzzer_feedback(bool happy);        /* streak tone: happy (Great!) or sad (Bad!) */
