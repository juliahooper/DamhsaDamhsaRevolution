/*
 * pads.c - the 4 foil pressure pads.
 *
 * Each pad is a switch from a GPIO to GND. The internal pull-up holds the pin
 * at 1; a foot closes the foil and pulls it to 0 -> falling edge -> ISR.
 *
 * Contacts bounce when they open as well as when they close, so the ISR runs
 * on both edges. A press only counts if the pad was released and steady for
 * DEBOUNCE_US first. That way letting go can never look like a second press.
 *
 * The ISR does three things only (L6): timestamp, debounce, hand off to the
 * judge task with xQueueSendFromISR. No printf, no malloc, no blocking.
 */
#include "pads.h"
#include "app.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "soc/gpio_reg.h"

static const DRAM_ATTR int s_pins[N_ZONES] = PAD_PINS;   /* in RAM: the ISR reads it */

/* Debounce state per pad. After start-up only the ISR touches this, and the
 * ISR only runs on one core, so it needs no lock. */
static int64_t s_last_edge_us[N_ZONES];   /* last edge of any kind, bounce included */
static bool    s_was_up[N_ZONES];         /* level seen at that edge: true = released */
static bool    s_armed[N_ZONES];          /* ready to accept one press */

/* Direct register write: one store instruction, fastest way to drive the
 * scope probe (memory-mapped I/O, L3). */
#define PROBE_HI(p) REG_WRITE(GPIO_OUT_W1TS_REG, 1UL << (p))
#define PROBE_LO(p) REG_WRITE(GPIO_OUT_W1TC_REG, 1UL << (p))

static void IRAM_ATTR pad_isr(void *arg)
{
    PROBE_HI(PIN_PROBE_ISR);
    int64_t now = esp_timer_get_time();          /* the timestamp IS the result */
    int zone = (int)(intptr_t)arg;
    BaseType_t woken = pdFALSE;

    bool up = (REG_READ(GPIO_IN_REG) >> s_pins[zone]) & 1;
    if (now - s_last_edge_us[zone] >= DEBOUNCE_US)     /* pad was steady until now */
        s_armed[zone] = s_was_up[zone];                /* steady and released: arm */
    s_last_edge_us[zone] = now;
    s_was_up[zone] = up;

    if (s_armed[zone] && !up) {                        /* one press, bounce ignored (L6) */
        s_armed[zone] = false;
        jq_msg_t m = { .type = JQ_HIT, .zone = (uint8_t)zone, .t_us = now };
        if (xQueueSendFromISR(g_judge_q, &m, &woken) != pdTRUE)
            g_drops_hit++;                       /* must stay 0: we prove it */
    }
    PROBE_LO(PIN_PROBE_ISR);
    if (woken) portYIELD_FROM_ISR();             /* judge runs straight after */
}

void pads_init(void)
{
    uint64_t mask = 0;
    for (int z = 0; z < N_ZONES; z++) mask |= 1ULL << s_pins[z];
    gpio_config_t cfg = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,        /* ~45k to 3.3 V inside the chip */
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE,          /* foot down and foot up */
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));

    gpio_config_t probes = {
        .pin_bit_mask = (1ULL << PIN_PROBE_ISR) | (1ULL << PIN_PROBE_JUDGE) |
                        (1ULL << PIN_PROBE_BEAT),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&probes));

    /* ISR service is installed on the calling core: call this on core 1. */
    ESP_ERROR_CHECK(gpio_install_isr_service(ESP_INTR_FLAG_IRAM));
    for (int z = 0; z < N_ZONES; z++) {
        s_was_up[z] = !pads_is_pressed(z);
        ESP_ERROR_CHECK(gpio_isr_handler_add(s_pins[z], pad_isr, (void *)(intptr_t)z));
    }
}

bool pads_is_pressed(int zone)
{
    return gpio_get_level(s_pins[zone]) == 0;
}
