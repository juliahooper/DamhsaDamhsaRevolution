/*
 * audio_leds.c - PWM outputs on the LEDC peripheral (L11, L13).
 *
 * Buzzer: a passive buzzer only makes a sound when you wiggle it. PWM at 50%
 * duty and frequency f plays the note f. Changing f changes the note.
 * LEDs:   PWM duty sets brightness. Our eyes are not linear (L13: why a linear
 * fade looks wrong), so a "dim" cue is only ~3% duty but looks like ~20%.
 */
#include "audio_leds.h"
#include "app.h"
#include "driver/ledc.h"
#include "esp_timer.h"

#define BUZ_TIMER  LEDC_TIMER_0
#define BUZ_CH     LEDC_CHANNEL_0
#define LED_TIMER  LEDC_TIMER_1
#define LED_RES    LEDC_TIMER_10_BIT          /* duty 0..1023 */
#define MODE       LEDC_LOW_SPEED_MODE

static const int s_led_pins[N_ZONES] = LED_PINS;
/* Lookup table (L9): perceived brightness -> duty. Roughly gamma 2.2. */
static const uint16_t s_led_duty[] = { [LED_OFF] = 0, [LED_CUE] = 30,
                                       [LED_GOOD] = 300, [LED_PERFECT] = 1023 };
static esp_timer_handle_t s_tune_timer;

/* Every sound is a short tune (feedback tone, battle jingle) played by ONE
 * one-shot timer: each time it fires, play the next note and re-arm. Nobody
 * waits, so the judge can start a tone without blocking (DANCE_SPEC 4.4).
 * Judge/game (core 1) start it, the timer task (core 0) steps it -> spinlock (L7). */
static portMUX_TYPE  s_tune_mux = portMUX_INITIALIZER_UNLOCKED;
static const tone_t *s_tune;
static int           s_tune_left;

static void tune_step_cb(void *arg)
{
    const tone_t *t = NULL;
    portENTER_CRITICAL(&s_tune_mux);
    if (s_tune_left > 0) { t = s_tune++; s_tune_left--; }
    portEXIT_CRITICAL(&s_tune_mux);
    if (!t) { buzzer_note(0); return; }                 /* tune over: silence */
    buzzer_note(t->hz);
    esp_timer_start_once(s_tune_timer, t->ms * 1000);
}

void audio_leds_init(void)
{
    /* Buzzer timer: 8-bit resolution leaves room for any audible frequency
     * (frequency x 2^resolution must stay <= 80 MHz, L13). */
    ledc_timer_config_t bt = { .speed_mode = MODE, .timer_num = BUZ_TIMER,
        .duty_resolution = LEDC_TIMER_8_BIT, .freq_hz = 440, .clk_cfg = LEDC_AUTO_CLK };
    ESP_ERROR_CHECK(ledc_timer_config(&bt));
    ledc_channel_config_t bc = { .gpio_num = PIN_BUZZER, .speed_mode = MODE,
        .channel = BUZ_CH, .timer_sel = BUZ_TIMER, .duty = 0 };
    ESP_ERROR_CHECK(ledc_channel_config(&bc));

    /* LED timer: 5 kHz is far above flicker, 10 bits of brightness. */
    ledc_timer_config_t lt = { .speed_mode = MODE, .timer_num = LED_TIMER,
        .duty_resolution = LED_RES, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK };
    ESP_ERROR_CHECK(ledc_timer_config(&lt));
    for (int z = 0; z < N_ZONES; z++) {
        ledc_channel_config_t c = { .gpio_num = s_led_pins[z], .speed_mode = MODE,
            .channel = LEDC_CHANNEL_1 + z, .timer_sel = LED_TIMER, .duty = 0 };
        ESP_ERROR_CHECK(ledc_channel_config(&c));
    }

    esp_timer_create_args_t a = { .callback = tune_step_cb, .name = "tune" };
    ESP_ERROR_CHECK(esp_timer_create(&a, &s_tune_timer));
}

void buzzer_note(uint16_t hz)
{
    if (hz == 0) {
        ledc_set_duty(MODE, BUZ_CH, 0);                 /* silence */
    } else {
        ledc_set_freq(MODE, BUZ_TIMER, hz * 4);
        ledc_set_duty(MODE, BUZ_CH, 128);               /* 50% of 8 bits */
    }
    ledc_update_duty(MODE, BUZ_CH);                     /* set_duty only stages it (L13) */
}

void buzzer_tune(const tone_t *tune, int n)
{
    esp_timer_stop(s_tune_timer);                       /* a new tune replaces the old */
    portENTER_CRITICAL(&s_tune_mux);
    s_tune = tune;
    s_tune_left = n;
    portEXIT_CRITICAL(&s_tune_mux);
    esp_timer_start_once(s_tune_timer, 1000);           /* first note in 1 ms */
}

/* Streak feedback (DANCE_SPEC 4.3): short, so it never covers the music for long. */
void buzzer_feedback(bool happy)
{
    static const tone_t HAPPY[] = { {784, 70}, {1047, 110} };   /* up: G5 -> C6   */
    static const tone_t SAD[]   = { {392, 110}, {294, 160} };   /* down: G4 -> D4 */
    buzzer_tune(happy ? HAPPY : SAD, 2);
}

void led_set(int zone, led_level_t level)
{
    ledc_set_duty(MODE, LEDC_CHANNEL_1 + zone, s_led_duty[level]);
    ledc_update_duty(MODE, LEDC_CHANNEL_1 + zone);
}

void leds_all(led_level_t level)
{
    for (int z = 0; z < N_ZONES; z++) led_set(z, level);
}
