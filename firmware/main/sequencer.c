/*
 * sequencer.c - highest-priority task. Woken by the beat clock ISR once per
 * SLOT (one "1 / e / & / a" = one beat, 429 ms). On every slot it:
 *   - sends a beat event and the cue events (steps 4 counts ahead) to the screen,
 *   - shows the next square on the cue strip,
 *   - tells the judge the time, so it can sweep for missed steps,
 *   - ends the round one count after the last step.
 * With no laptop it also wakes every 20 ms between slots, to slide the steps
 * along the strip, and clicks each beat on the speaker.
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
static bool            s_no_laptop;       /* speaker keeps the beat, steps slide on the strip */
static int32_t         s_slot;            /* slot of the latest tick */
static int32_t         s_end_slot;        /* 1 count after the last step (spec 3) */
static int64_t         s_t0_us;           /* MP3 position 0 */
static int32_t         s_offset_us;       /* hearing delay, as the judge uses it */
static uint16_t        s_cue_idx, s_led_idx;   /* chart cursors */
static bool            s_judge_told_end;  /* JQ_END reached the judge this round */

/* Hand a message to the judge without ever waiting. Returns false (and counts
 * the drop) if the judge's queue is full. */
static bool judge_post(const jq_msg_t *msg)
{
    if (xQueueSend(g_judge_q, msg, 0) == pdTRUE) return true;
    g_drops_rt++;
    return false;
}

void seq_start(const dance_t *d, int64_t t0_us, uint32_t slot_us, int16_t offset_ms, bool no_laptop)
{
    /* Written before the timer starts, so the first tick sees complete data. */
    s_dance   = d;
    s_slot_us = slot_us;
    s_t0_us   = t0_us;
    s_no_laptop = no_laptop;
    s_offset_us = offset_ms * 1000;
    s_end_slot = (d->n_steps ? d->chart[d->n_steps - 1].slot : 0) + 4;
    s_cue_idx = s_led_idx = 0;
    s_judge_told_end = false;

    /* First tick = the first slot still to come, so tick k is always slot k.
     * Slot 0 is count 1. The music starts part-way in (PLAY_FROM_US = count 5,
     * slot 16), so slot 0 is already in the past and the first tick is slot 15,
     * just before the music. The first step (slot 32) is 16 slots on, so its
     * cue still reaches the screen 4 counts early. */
    int64_t now_us = esp_timer_get_time();
    int64_t until_slot0_us = (t0_us + ANCHOR_US) - now_us;
    int32_t first_slot = until_slot0_us >= 0
        ? -(int32_t)(until_slot0_us / slot_us)                    /* floor towards slot 0 */
        : (int32_t)((-until_slot0_us + slot_us - 1) / slot_us);   /* round up past now   */
    int64_t first_tick_us = t0_us + slot_time_us(0, ANCHOR_US, slot_us) + (int64_t)first_slot * slot_us;
    s_slot = first_slot - 1;             /* on_slot_tick increments before use */

    /* The judge works out every step time from T0 itself (L10: tell it once). */
    jq_msg_t start_msg = { .type = JQ_START, .t_us = t0_us, .slot_us = slot_us,
                           .offset_us = offset_ms * 1000 };
    judge_post(&start_msg);

    s_running = true;
    beat_clock_start_at(slot_us, first_tick_us);
}

/* Stop the slot clock and blank the strip. Called by the game task. */
void seq_stop(void)
{
    s_running = false;
    beat_clock_stop();
    strip_off();
}

/* Slide the coming steps along the strip. A step reaches the end exactly when the
 * judge expects the foot, so "step when it flashes" is a Perfect. */
static void draw_strip(void)
{
    const dance_t *d = s_dance;
    const int64_t now_us = esp_timer_get_time();
    strip_note_t notes[STRIP_LEDS / STRIP_BEAT_LEDS + 2];   /* at most ~4 beats are visible */
    int n_notes = 0;
    for (int i = s_led_idx; i < d->n_steps && n_notes < (int)(sizeof notes / sizeof notes[0]); i++) {
        int64_t until_due_us = s_t0_us + slot_time_us(d->chart[i].slot, ANCHOR_US, s_slot_us)
                             + s_offset_us - now_us;
        if (until_due_us < -STRIP_FLASH_MS * 1000LL) { s_led_idx = i + 1; continue; }   /* landed: done */
        int64_t leds_to_go = until_due_us > 0 ? until_due_us * STRIP_BEAT_LEDS / s_slot_us + 1 : 0;
        if (leds_to_go >= STRIP_LEDS) break;            /* the rest are further away */
        notes[n_notes++] = (strip_note_t){ .pads = d->chart[i].pads, .at = (int16_t)leds_to_go };
    }
    strip_notes(notes, n_notes);
}

/* One slot has started (tick_us = when the beat ISR fired). */
static void on_slot_tick(int64_t tick_us)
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

    /*    No laptop: click the beat, from the click bar on. High on the "1" of each
     *    count and on all 4 beats before the first step's count ("5, 6, 7, 8"). */
    if (s_no_laptop && s_slot >= -4) {
        int32_t first_step_count_slot = d->n_steps ? d->chart[0].slot / 4 * 4 : 0;
        buzzer_click(s_slot % 4 == 0                                /* the "1" of a count */
                     || (s_slot >= first_step_count_slot - 4         /* or the count-in   */
                         && s_slot < first_step_count_slot));
    }

    /* 2. Cue strip, with the web page: the colour of the square needed on the NEXT
     *    slot. The screen shows the exact moment. (No laptop: draw_strip.) */
    if (!s_no_laptop) {
        while (s_led_idx < d->n_steps && d->chart[s_led_idx].slot < s_slot + 1) s_led_idx++;
        strip_cue(s_led_idx < d->n_steps && d->chart[s_led_idx].slot == s_slot + 1
                  ? d->chart[s_led_idx].pads : 0);
    }

    /* 3. Cue events: tell the screen about steps 4 counts ahead. "due" is when
     *    the step is in the MUSIC (no offset): the screen draws it on the beat. */
    while (s_cue_idx < d->n_steps && d->chart[s_cue_idx].slot <= s_slot + LOOKAHEAD_SLOTS) {
        const step_t *step = &d->chart[s_cue_idx++];
        int64_t due_us = s_t0_us + slot_time_us(step->slot, ANCHOR_US, s_slot_us);
        event_t e = { .type = EV_CUE, .t_ms = tick_us / 1000,
                      .cue = { .mask = step->pads, .due_ms = (uint32_t)(due_us / 1000) } };
        post_event(&e);
    }

    /* 4. Let the judge sweep for missed steps. */
    jq_msg_t tick_msg = { .type = JQ_TICK, .t_us = tick_us };
    judge_post(&tick_msg);

    /* 5. End of the dance, 1 count after the last step. Both messages MUST
     *    arrive, or the round never ends. Still zero timeout (we never wait):
     *    if a queue is full, the drop is counted and the next tick tries again.
     *    The timer keeps ticking until the game task stops it. */
    if (s_slot >= s_end_slot) {
        if (!s_judge_told_end) {
            jq_msg_t end_msg = { .type = JQ_END, .stopped = false };
            s_judge_told_end = judge_post(&end_msg);
        }
        if (s_judge_told_end) {
            cmd_t done_cmd = { .type = CMD_SONG_DONE };
            if (xQueueSend(g_cmd_q, &done_cmd, 0) == pdTRUE) s_running = false;
            else g_drops_rt++;
        }
    }
}

/* Sequencer task (prio 20, core 1). */
void seq_task(void *arg)
{
    (void)arg;
    beat_clock_init(xTaskGetCurrentTaskHandle());     /* timer ISR lands on core 1 */
    audio_leds_init();
    for (;;) {
        /* Block until the beat ISR gives a notification, or it's time to move the lights. */
        bool slide_strip = s_running && s_no_laptop;
        uint32_t ticks_pending = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(slide_strip ? STRIP_FRAME_MS : 500));
        xEventGroupSetBits(g_alive, ALIVE_SEQ);       /* watchdog check-in (L12) */
        if (ticks_pending > 1) g_drops_rt += ticks_pending - 1;   /* we fell behind: count it */
        if (ticks_pending && s_running) on_slot_tick(beat_clock_last_tick_us());
        /* No tick this time: just a strip frame. Drawn between ticks, so never delays one. */
        if (!ticks_pending && s_running && s_no_laptop) draw_strip();
    }
}
