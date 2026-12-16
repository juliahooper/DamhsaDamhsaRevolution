/*
 * sequencer.c - highest-priority task. Woken by the beat clock ISR once per
 * SLOT (one "1 / e / & / a" = one beat, 429 ms). Lights the cue strip for the next slot,
 * tells the judge the time, and sends beat + cue events to the screen.
 *
 * The music is the MP3 on the laptop; this task only keeps its time. The
 * ticks land exactly on the slots of the MP3:
 *
 *     T0 = the esp_timer time of MP3 position 0 (chosen by game.c)
 *     tick k = T0 + ANCHOR_US + k * slot_us        (k = slot number)
 *
 * Deadline 2 ms: a late cue light is visible. Everything here is O(1) and
 * never blocks, so its worst-case execution time (WCET) is tiny (L8).
 */
#include "app.h"
#include "sequencer.h"
#include "beat_clock.h"
#include "audio_leds.h"
#include "dance.h"
#include "esp_timer.h"

#define LOOKAHEAD_SLOTS (4 * 4)    /* screen sees steps 4 counts early */

static const dance_t  *s_dance;
static uint32_t        s_slot_us;
static volatile bool   s_running;
static int32_t         s_slot;            /* slot of the latest tick */
static int32_t         s_end_slot;        /* 1 count after the last step (spec 3) */
static int64_t         s_t0_us;           /* MP3 position 0 */
static uint16_t        s_cue_idx, s_led_idx;   /* chart cursors */

static void judge_post(const jq_msg_t *m)
{
    if (xQueueSend(g_judge_q, m, 0) != pdTRUE) g_drops_rt++;
}

void seq_start(const dance_t *d, int64_t t0_us, uint32_t slot_us, int16_t offset_ms)
{
    /* Written before the timer starts, so the first tick sees complete data. */
    s_dance   = d;
    s_slot_us = slot_us;
    s_t0_us   = t0_us;
    s_end_slot = (d->n_steps ? d->chart[d->n_steps - 1].slot : 0) + 4;
    s_cue_idx = s_led_idx = 0;

    /* First tick = the first slot still to come, so tick k is always slot k.
     * Slot 0 is count 1; slots before it are negative (the click bar at the top
     * of the MP3 is slots -4..-1). Starting there lets the cues for the first
     * steps reach the screen before count 1. A late start (the other board)
     * joins part-way through instead. */
    int64_t now = esp_timer_get_time();
    int64_t ahead = (t0_us + ANCHOR_US) - now;           /* time until slot 0 */
    int32_t k0 = ahead >= 0 ? -(int32_t)(ahead / slot_us)                 /* floor towards slot 0 */
                            : (int32_t)((-ahead + slot_us - 1) / slot_us); /* round up past now   */
    int64_t first = t0_us + slot_time_us(0, ANCHOR_US, slot_us) + (int64_t)k0 * slot_us;
    s_slot = k0 - 1;                     /* on_tick increments before use */

    /* The judge works out every step time from T0 itself (L10: tell it once). */
    jq_msg_t m = { .type = JQ_START, .t_us = t0_us, .slot_us = slot_us,
                   .offset_us = offset_ms * 1000 };
    judge_post(&m);

    s_running = true;
    beat_clock_start_at(slot_us, first);
}

void seq_stop(void)
{
    s_running = false;
    beat_clock_stop();
    strip_off();
}

static void on_tick(int64_t tick_us)
{
    const dance_t *d = s_dance;
    s_slot++;

    /* 1. Beat event on every slot from count 1: one slot is one beat of the
     *    music. The page pulses and clicks on these (accent on b = 0, the "1");
     *    it times the click-bar count-in itself, from the go event's t0. */
    if (s_slot >= 0) {
        event_t e = { .type = EV_BEAT, .t_ms = tick_us / 1000,
                      .beat = { .n = s_slot / 4 + 1, .b = s_slot % 4 } };
        post_event(&e);
    }

    /* 2. Cue strip: the colour of the square needed on the NEXT slot. */
    while (s_led_idx < d->n_steps && d->chart[s_led_idx].slot < s_slot + 1) s_led_idx++;
    uint8_t next = (s_led_idx < d->n_steps && d->chart[s_led_idx].slot == s_slot + 1)
                   ? d->chart[s_led_idx].pads : 0;
    strip_cue(next);

    /* 3. Cue events: tell the screen about steps 4 counts ahead. "due" is when
     *    the step is in the MUSIC (no offset): the screen draws it on the beat. */
    while (s_cue_idx < d->n_steps && d->chart[s_cue_idx].slot <= s_slot + LOOKAHEAD_SLOTS) {
        const step_t *st = &d->chart[s_cue_idx++];
        int64_t due = s_t0_us + slot_time_us(st->slot, ANCHOR_US, s_slot_us);
        event_t e = { .type = EV_CUE, .t_ms = tick_us / 1000,
                      .cue = { .mask = st->pads, .due_ms = (uint32_t)(due / 1000) } };
        post_event(&e);
    }

    /* 4. Let the judge sweep for missed steps. */
    jq_msg_t t = { .type = JQ_TICK, .t_us = tick_us };
    judge_post(&t);

    /* 5. End of the dance, 1 count after the last step. */
    if (s_slot >= s_end_slot) {
        jq_msg_t m = { .type = JQ_END };
        judge_post(&m);
        cmd_t c = { .type = CMD_SONG_DONE };
        xQueueSend(g_cmd_q, &c, 0);
        s_running = false;          /* game task stops the clock */
    }
}

void seq_task(void *arg)
{
    beat_clock_init(xTaskGetCurrentTaskHandle());     /* timer ISR lands on core 1 */
    audio_leds_init();
    for (;;) {
        /* Block until the beat ISR gives a notification, or 500 ms passes. */
        uint32_t n = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
        xEventGroupSetBits(g_alive, ALIVE_SEQ);       /* watchdog check-in (L12) */
        if (n > 1) g_drops_rt += n - 1;               /* we fell behind: count it */
        if (n && s_running) on_tick(beat_clock_last_tick_us());
    }
}
