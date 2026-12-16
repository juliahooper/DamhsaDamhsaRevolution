/*
 * beat_clock.c - the heartbeat of the game.
 *
 * A hardware timer (gptimer) fires an alarm every subdivision, e.g. every
 * 60,000,000 / BPM / subs_per_beat microseconds. Auto-reload means the period
 * is kept by hardware, so there is no drift and almost no jitter (L8).
 * The ISR only stamps the time and notifies the sequencer task (L6).
 */
#include "beat_clock.h"
#include "app.h"
#include "driver/gptimer.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "soc/gpio_reg.h"

static gptimer_handle_t s_timer;
static TaskHandle_t     s_task_to_notify;  /* the sequencer task */
static volatile int64_t s_last_tick_us;   /* written in ISR, read in task (L3: volatile) */
static uint32_t         s_probe_level;    /* ISR only: the beat probe pin's current level */

/* Timer alarm ISR: one slot has started. Stamp it, toggle the probe, wake the task. */
static bool IRAM_ATTR on_alarm(gptimer_handle_t timer, const gptimer_alarm_event_data_t *event, void *user_ctx)
{
    (void)timer; (void)event; (void)user_ctx;
    s_last_tick_us = esp_timer_get_time();
    s_probe_level ^= 1;                                   /* scope: beat jitter */
    REG_WRITE(s_probe_level ? GPIO_OUT_W1TS_REG : GPIO_OUT_W1TC_REG, 1UL << PIN_PROBE_BEAT);

    BaseType_t higher_prio_task_woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_task_to_notify, &higher_prio_task_woken);   /* lightest FromISR hand-off */
    return higher_prio_task_woken == pdTRUE;              /* yield on exit if needed */
}

void beat_clock_init(TaskHandle_t notify)
{
    s_task_to_notify = notify;
    gptimer_config_t timer_cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,                         /* 1 tick = 1 us */
    };
    ESP_ERROR_CHECK(gptimer_new_timer(&timer_cfg, &s_timer));
    gptimer_event_callbacks_t callbacks = { .on_alarm = on_alarm };
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(s_timer, &callbacks, NULL));
    ESP_ERROR_CHECK(gptimer_enable(s_timer));             /* ISR allocated on this core */
}

/* Change the slot length; takes effect from the next alarm. */
void beat_clock_set_period(uint32_t period_us)
{
    gptimer_alarm_config_t alarm_cfg = {
        .alarm_count = period_us,
        .reload_count = 0,
        .flags.auto_reload_on_alarm = true,
    };
    ESP_ERROR_CHECK(gptimer_set_alarm_action(s_timer, &alarm_cfg));
}

/*
 * Start so the FIRST tick lands at an exact esp_timer time, then every period.
 * Two-player: both boards aim their first tick at the same moment (L8).
 *
 * Trick: the hardware counts up from `raw` and alarms at `alarm`. On each
 * alarm, auto-reload jumps the count back to `reload` = alarm - period.
 *
 *     raw ----- D us -----> alarm  (first tick, D from now)
 *                reload --- P us ---> alarm  (every tick after, period P)
 *
 * So the first gap is D and every gap after it is P, all kept by hardware,
 * with no extra ISR code. With D = P it is the old single-player start.
 */
void beat_clock_start_at(uint32_t period_us, int64_t first_tick_us)
{
    int64_t delay_us = first_tick_us - esp_timer_get_time();    /* "D": time to the first tick */
    if (delay_us < 100) delay_us = 100;                         /* already late: tick asap */
    uint64_t alarm = (uint64_t)delay_us > period_us ? (uint64_t)delay_us : period_us;
    gptimer_alarm_config_t alarm_cfg = {
        .alarm_count = alarm,
        .reload_count = alarm - period_us,
        .flags.auto_reload_on_alarm = true,
    };
    gptimer_set_raw_count(s_timer, alarm - (uint64_t)delay_us);   /* "raw" */
    ESP_ERROR_CHECK(gptimer_set_alarm_action(s_timer, &alarm_cfg));
    gptimer_start(s_timer);
}

/* Single-player start: first tick one period from now. */
void beat_clock_start(uint32_t period_us)
{
    beat_clock_start_at(period_us, esp_timer_get_time() + period_us);  /* first tick 1 period away */
}

void beat_clock_stop(void)
{
    gptimer_stop(s_timer);
}

int64_t beat_clock_last_tick_us(void)
{
    return s_last_tick_us;
}
