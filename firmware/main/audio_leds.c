/*
 * audio_leds.c - the speaker (LEDC PWM, L11, L13) and the cue strip (RMT, L8).
 *
 * Speaker: a small amplifier module that plays whatever wave we send it. PWM at
 * 50% duty and frequency f plays the note f. Changing f changes the note.
 * Strip:  WS2812B LEDs on one data wire. A bit is a 1.2 us pulse: short high = 0,
 * long high = 1. The RMT hardware makes the pulses, so no task has to.
 */
#include <string.h>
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

/* Every sound is a short tune (beat click, feedback tone, battle jingle) played by ONE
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
    /* Speaker timer: 10 bits covers about 80 Hz to 78 kHz. Fewer bits can't go low
     * enough: the clock divider runs out (frequency x 2^bits <= 80 MHz, L13). */
    ledc_timer_config_t bt = { .speed_mode = MODE, .timer_num = BUZ_TIMER,
        .duty_resolution = LEDC_TIMER_10_BIT, .freq_hz = 440, .clk_cfg = LEDC_AUTO_CLK };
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
        ledc_set_freq(MODE, BUZ_TIMER, hz);
        ledc_set_duty(MODE, BUZ_CH, 512);               /* 50% of 10 bits = loudest */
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
    /* Notes around 500-2000 Hz: a speaker this small is faint much below that. */
    static const tone_t HAPPY[] = { {1568, 70}, {2093, 110} };  /* up: G6 -> C7   */
    static const tone_t SAD[]   = { {784, 110}, {587, 160} };   /* down: G5 -> D5 */
    buzzer_tune(happy ? HAPPY : SAD, 2);
}

/* One beat of the music when there is no laptop to play it. Never cuts off a
 * feedback tone: the player needs that more than one click. */
void buzzer_click(bool accent)
{
    static const tone_t HIGH = { 1500, 35 }, LOW = { 1000, 25 };
    if (esp_timer_is_active(s_tune_timer)) return;
    buzzer_tune(accent ? &HIGH : &LOW, 1);
}

/* Every drawing is strip_begin (all LEDs dark), set_px, strip_end.
 * Starting the RMT returns at once; the 1.7 ms of pulses go out in the background.
 * Only two draws back to back (stop, then result) wait for the first to finish. */
static bool strip_begin(void)
{
    if (!s_strip) return false;                         /* not initialised yet */
    xSemaphoreTake(s_strip_mtx, portMAX_DELAY);
    int64_t wait = s_strip_sent_us + STRIP_FRAME_US + STRIP_LATCH_US - esp_timer_get_time();
    if (s_strip_sent_us && wait > 0) esp_rom_delay_us((uint32_t)wait);
    if (rmt_tx_wait_all_done(s_strip, 5) != ESP_OK) {   /* s_px is still being sent */
        xSemaphoreGive(s_strip_mtx);
        return false;
    }
    memset(s_px, 0, sizeof s_px);
    return true;
}

static void strip_end(void)
{
    static const rmt_transmit_config_t tc = { .loop_count = 0 };
    if (rmt_transmit(s_strip, s_strip_enc, s_px, sizeof s_px, &tc) == ESP_OK)
        s_strip_sent_us = esp_timer_get_time();
    xSemaphoreGive(s_strip_mtx);
}

static void set_px(int i, rgb_t c)
{
    if (i < 0 || i >= STRIP_LEDS) return;
    s_px[i * 3] = c.g; s_px[i * 3 + 1] = c.r; s_px[i * 3 + 2] = c.b;
}

void strip_cue(uint8_t pads)
{
    rgb_t col[N_ZONES];
    int n = 0;
    for (int z = 0; z < N_ZONES; z++) if (pads & (1 << z)) col[n++] = SQUARE_RGB[z];
    if (!strip_begin()) return;
    for (int i = 0; n > 0 && i < STRIP_LEDS; i += STRIP_LIT_EVERY) set_px(i, col[i * n / STRIP_LEDS]);
    strip_end();
}

void strip_notes(const strip_note_t *notes, int n)
{
    static const rgb_t LINE = { 5, 5, 5 };              /* faint white: where steps land */
    if (!strip_begin()) return;
    for (int i = 0; i < STRIP_LINE_LEDS; i++) set_px(i, LINE);
    for (int k = n - 1; k >= 0; k--) {                  /* nearest last, so it is on top */
        rgb_t col[N_ZONES];
        int nc = 0;
        for (int z = 0; z < N_ZONES; z++) if (notes[k].pads & (1 << z)) col[nc++] = SQUARE_RGB[z];
        if (nc == 0) continue;
        bool land = notes[k].at <= 0;
        int from = land ? 0 : notes[k].at, len = land ? STRIP_LINE_LEDS : STRIP_NOTE_LEDS;
        for (int i = 0; i < len; i++) {
            rgb_t c = col[i % nc];
            if (land) { c.r *= 3; c.g *= 3; c.b *= 3; } /* the flash: SQUARE_RGB is at most 64 */
            set_px(from + i, c);
        }
    }
    strip_end();
}

void strip_off(void) { if (strip_begin()) strip_end(); }

void strip_result(int w)
{
    static const rgb_t WIN = { 0, 64, 0 }, LOSE = { 64, 0, 0 }, DRAW = { 32, 32, 32 };
    if (!strip_begin()) return;
    for (int i = 0; i < STRIP_LEDS; i += STRIP_LIT_EVERY) set_px(i, w > 0 ? WIN : w < 0 ? LOSE : DRAW);
    strip_end();
}
