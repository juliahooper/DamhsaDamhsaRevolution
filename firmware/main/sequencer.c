/*
 * sequencer.c - highest-priority task. Woken by the beat clock ISR every
 * subdivision. Plays the next note, lights the cue LEDs, tells the judge the
 * time, and sends beat + cue events to the screen.
 *
 * Deadline 2 ms: a late note is audible. Everything here is O(1) and
 * never blocks, so its worst-case execution time (WCET) is tiny (L8).
 */
#include "app.h"
#include "sequencer.h"
#include "beat_clock.h"
#include "audio_leds.h"
#include "songs.h"
#include "esp_timer.h"

#define LOOKAHEAD_BEATS 4          /* screen sees notes 4 beats early */

static const song_t   *s_song;
static uint32_t        s_period_us;
static int32_t         s_offset_us;
static volatile bool   s_running;
static bool            s_melody;          /* two-player: only the round's leader plays the tune */
static int32_t         s_sub;             /* negative during the count-in */
static int64_t         s_t0_us;           /* time of sub 0 */
static uint16_t        s_cue_idx, s_led_idx;   /* chart cursors */

/* first_tick_us = 0: start now (first count-in click one period from now).
 * Otherwise the first count-in click lands exactly at that esp_timer time. */
void seq_start_at(uint8_t song, uint16_t bpm, int16_t offset_ms, int64_t first_tick_us, bool melody)
{
    /* Written before the timer starts, so the first tick sees complete data. */
    s_song      = &g_songs[song];
    s_period_us = song_period_us(s_song, bpm) * SLOWDOWN;
    s_offset_us = offset_ms * 1000;
    s_sub       = -(COUNTDOWN_BEATS * s_song->subs_per_beat) - 1;
    s_cue_idx = s_led_idx = 0;
    s_melody    = melody;
    s_running   = true;
    if (first_tick_us) beat_clock_start_at(s_period_us, first_tick_us);
    else               beat_clock_start(s_period_us);
}

void seq_start(uint8_t song, uint16_t bpm, int16_t offset_ms)
{
    seq_start_at(song, bpm, offset_ms, 0, true);       /* single-player: as before */
}

void seq_stop(void)
{
    s_running = false;
    beat_clock_stop();
    buzzer_note(0);
    for (int z = 0; z < N_ZONES; z++) led_set(z, LED_OFF);
}

static void judge_post(const jq_msg_t *m)
{
    if (xQueueSend(g_judge_q, m, 0) != pdTRUE) g_drops_rt++;
}

static void on_tick(int64_t tick_us)
{
    const song_t *s = s_song;
    const int spb = s->subs_per_beat;
    s_sub++;

    /* First tick of the count-in: now we know exactly when sub 0 will be. */
    if (s_sub == -(COUNTDOWN_BEATS * spb)) {
        s_t0_us = tick_us + (int64_t)(-s_sub) * s_period_us;
        jq_msg_t m = { .type = JQ_START, .t_us = s_t0_us, .period_us = s_period_us,
                       .offset_us = s_offset_us, .song = (uint8_t)(s - g_songs) };
        judge_post(&m);
    }

    /* 1. Sound: count-in clicks, then the melody. */
    if (s_sub < 0) {
        if (s_sub % spb == 0)
            buzzer_click(s_sub == -(COUNTDOWN_BEATS * spb) ? 1760 : 880, 40);
    } else if (s_sub < s->len_subs) {
        uint8_t n = s->melody[s_sub];
        if (s_melody && n != N_HOLD) buzzer_note(g_note_hz[n]);   /* follower: silent */
    } else {
        buzzer_note(0);
    }

    /* 2. Beat event: the screen locks its scrolling to these. */
    if (s_sub % spb == 0) {
        event_t e = { .type = EV_BEAT, .t_ms = tick_us / 1000, .beat.n = s_sub / spb };
        post_event(&e);
    }

    /* 3. Cue LEDs: glow the pads needed on the NEXT subdivision. */
    while (s_led_idx < s->n_steps && s->chart[s_led_idx].sub < s_sub + 1) s_led_idx++;
    uint8_t next = (s_led_idx < s->n_steps && s->chart[s_led_idx].sub == s_sub + 1)
                   ? s->chart[s_led_idx].mask : 0;
    for (int z = 0; z < N_ZONES; z++) led_set(z, (next & (1 << z)) ? LED_CUE : LED_OFF);

    /* 4. Cue events: tell the screen about notes LOOKAHEAD beats ahead. */
    while (s_cue_idx < s->n_steps &&
           s->chart[s_cue_idx].sub <= s_sub + LOOKAHEAD_BEATS * spb) {
        const step_t *st = &s->chart[s_cue_idx++];
        int64_t due = s_t0_us + (int64_t)st->sub * s_period_us + s_offset_us;
        event_t e = { .type = EV_CUE, .t_ms = tick_us / 1000,
                      .cue = { .mask = st->mask, .due_ms = (uint32_t)(due / 1000) } };
        post_event(&e);
    }

    /* 5. Let the judge sweep for missed steps. */
    jq_msg_t t = { .type = JQ_TICK, .t_us = tick_us };
    judge_post(&t);

    /* 6. End of song, one beat after the last note. */
    if (s_sub >= s->len_subs + spb) {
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
