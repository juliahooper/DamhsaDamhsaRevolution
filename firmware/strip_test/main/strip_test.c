/*
 * strip_test.c - checks every LED on the WS2812B strip. Not part of the game.
 *
 * Wiring: GPIO16 -> 220R -> DIN, 5V -> 5V, GND -> GND.
 * Pass 1: blocks of 10 LEDs light dim red, then green, then blue, along the strip.
 * Pass 2: the four square colours side by side, 5 LEDs each, for 8 s.
 * At most 20 LEDs are lit, dimly, so USB power is enough.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/rmt_tx.h"
#include "esp_check.h"

#define PIN_STRIP 16
#define N_LEDS    120        /* after cutting: set to the new length */
#define BLOCK     10
#define DIM       40         /* out of 255 */

static uint8_t s_px[N_LEDS * 3];       /* the strip wants green, red, blue order */
static rmt_channel_handle_t s_chan;
static rmt_encoder_handle_t s_enc;

static void strip_init(void)
{
    rmt_tx_channel_config_t cc = {
        .gpio_num = PIN_STRIP, .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10000000,     /* 1 tick = 0.1 us */
        .mem_block_symbols = 64, .trans_queue_depth = 1,
    };
    ESP_ERROR_CHECK(rmt_new_tx_channel(&cc, &s_chan));
    rmt_bytes_encoder_config_t ec = {
        .bit0 = { .level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9 },
        .bit1 = { .level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3 },
        .flags.msb_first = 1,
    };
    ESP_ERROR_CHECK(rmt_new_bytes_encoder(&ec, &s_enc));
    ESP_ERROR_CHECK(rmt_enable(s_chan));
}

static void set_px(int i, uint8_t r, uint8_t g, uint8_t b)
{
    if (i < 0 || i >= N_LEDS) return;
    s_px[i * 3] = g; s_px[i * 3 + 1] = r; s_px[i * 3 + 2] = b;
}

static void show(void)
{
    static const rmt_transmit_config_t tc = { .loop_count = 0 };
    ESP_ERROR_CHECK(rmt_transmit(s_chan, s_enc, s_px, sizeof s_px, &tc));
    ESP_ERROR_CHECK(rmt_tx_wait_all_done(s_chan, 100));
    vTaskDelay(pdMS_TO_TICKS(20));     /* line stays low: strip latches the colours */
}

void app_main(void)
{
    static const struct { const char *name; uint8_t r, g, b; } RGB[] = {
        { "red", DIM, 0, 0 }, { "green", 0, DIM, 0 }, { "blue", 0, 0, DIM } };
    static const struct { const char *name; uint8_t r, g, b; } CUE[] = {
        /* same values as SQUARE_RGB in ../../main/audio_leds.c */
        { "LB blue", 0, 20, 64 }, { "LF pink", 64, 0, 20 },
        { "RF purple", 34, 0, 64 }, { "RB yellow", 64, 40, 0 } };

    strip_init();
    show();                            /* all off */
    while (1) {
        for (int c = 0; c < 3; c++) {
            for (int s = 0; s < N_LEDS; s += BLOCK) {
                memset(s_px, 0, sizeof s_px);
                for (int i = s; i < s + BLOCK; i++) set_px(i, RGB[c].r, RGB[c].g, RGB[c].b);
                show();
                printf("%s: LEDs %d-%d\n", RGB[c].name, s + 1, s + BLOCK);
                vTaskDelay(pdMS_TO_TICKS(500));
            }
        }
        memset(s_px, 0, sizeof s_px);
        printf("colours from the input end:");
        for (int c = 0; c < 4; c++) {
            for (int i = 0; i < 5; i++) set_px(c * 5 + i, CUE[c].r, CUE[c].g, CUE[c].b);
            printf(" %s,", CUE[c].name);
        }
        printf("\n");
        show();
        vTaskDelay(pdMS_TO_TICKS(8000));
    }
}
