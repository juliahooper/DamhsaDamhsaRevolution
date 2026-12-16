/*
 * audio_leds.c - the buzzer (LEDC PWM, L11, L13) and the cue strip (RMT, L8).
 *
 * Buzzer: a passive buzzer only makes a sound when you wiggle it. PWM at 50%
 * duty and frequency f plays the note f. Changing f changes the note.
 * Strip:  WS2812B LEDs on one data wire. A bit is a 1.2 us pulse: short high = 0,
 * long high = 1. The RMT hardware makes the pulses, so no task has to.
 */
#include "audio_leds.h"
#include "app.h"
#include "driver/ledc.h"
#include "driver/rmt_tx.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

#define BUZ_TIMER  LEDC_TIMER_0
#define BUZ_CH     LEDC_CHANNEL_0
#define MODE       LEDC_LOW_SPEED_MODE

/* One colour per square, the same as the screen (web/js/highway.js), tuned to
 * look right on the strip. 0..255, kept low: the strip runs from USB power. */
typedef struct { uint8_t r, g, b; } rgb_t;
static const rgb_t SQUARE_RGB[N_ZONES] = {
    /* Pink is mostly red with a little blue; purple is mostly blue with a
     * little red, so the two never look alike. Blue gets a touch of green to
     * keep it clear of purple. Same values as strip_test/main/strip_test.c. */
    [0] = {  0, 20, 64 },                     /* LB blue   */
    [1] = { 64,  0, 20 },                     /* LF pink   */
    [2] = { 34,  0, 64 },                     /* RF purple */
    [3] = { 64, 40,  0 },                     /* RB yellow */
};

#define STRIP_FRAME_US (STRIP_LEDS * 24 * 12 / 10)   /* 24 bits per LED, 1.2 us each */
#define STRIP_LATCH_US 300                           /* quiet line = "show it now"   */
static uint8_t              s_px[STRIP_LEDS * 3];    /* the LEDs want green, red, blue */
static rmt_channel_handle_t s_strip;
static rmt_encoder_handle_t s_strip_enc;
static SemaphoreHandle_t    s_strip_mtx;     /* sequencer and game both draw (L7) */
static int64_t              s_strip_sent_us;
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

static void strip_init(void)
{
    s_strip_mtx = xSemaphoreCreateMutex();
    configASSERT(s_strip_mtx);
    rmt_tx_channel_config_t cc = { .gpio_num = PIN_STRIP, .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10000000,                      /* 1 tick = 0.1 us */
        .mem_block_symbols = 256,                       /* big buffer: a late refill can't glitch it */
        .trans_queue_depth = 1 };
    ESP_ERROR_CHECK(rmt_new_tx_channel(&cc, &s_strip));
    rmt_bytes_encoder_config_t ec = {
        .bit0 = { .level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9 },
        .bit1 = { .level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3 },
        .flags.msb_first = 1 };
    ESP_ERROR_CHECK(rmt_new_bytes_encoder(&ec, &s_strip_enc));
    ESP_ERROR_CHECK(rmt_enable(s_strip));
    strip_off();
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

    strip_init();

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

/* Draw n colours in n equal parts along the strip (n = 0: all off).
 * Starting the RMT returns at once; the 1.7 ms of pulses go out in the background.
 * Only two draws back to back (stop, then result) wait for the first to finish. */
static void strip_draw(const rgb_t *col, int n)
{
    if (!s_strip) return;                               /* not initialised yet */
    xSemaphoreTake(s_strip_mtx, portMAX_DELAY);
    int64_t wait = s_strip_sent_us + STRIP_FRAME_US + STRIP_LATCH_US - esp_timer_get_time();
    if (s_strip_sent_us && wait > 0) esp_rom_delay_us((uint32_t)wait);
    if (rmt_tx_wait_all_done(s_strip, 5) == ESP_OK) {   /* s_px is free to change */
        for (int i = 0; i < STRIP_LEDS; i++) {
            rgb_t c = { 0, 0, 0 };
            if (n > 0 && i % STRIP_LIT_EVERY == 0) c = col[i * n / STRIP_LEDS];
            s_px[i * 3] = c.g; s_px[i * 3 + 1] = c.r; s_px[i * 3 + 2] = c.b;
        }
        static const rmt_transmit_config_t tc = { .loop_count = 0 };
        if (rmt_transmit(s_strip, s_strip_enc, s_px, sizeof s_px, &tc) == ESP_OK)
            s_strip_sent_us = esp_timer_get_time();
    }
    xSemaphoreGive(s_strip_mtx);
}

void strip_cue(uint8_t pads)
{
    rgb_t col[N_ZONES];
    int n = 0;
    for (int z = 0; z < N_ZONES; z++) if (pads & (1 << z)) col[n++] = SQUARE_RGB[z];
    strip_draw(col, n);
}

void strip_off(void) { strip_draw(NULL, 0); }

void strip_result(int w)
{
    static const rgb_t WIN = { 0, 64, 0 }, LOSE = { 64, 0, 0 }, DRAW = { 32, 32, 32 };
    strip_draw(w > 0 ? &WIN : w < 0 ? &LOSE : &DRAW, 1);
}
