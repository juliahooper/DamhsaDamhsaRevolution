/*
 * judge.c - scores every step. An "active object" (L10): one task, one queue,
 * and it alone owns the chart progress, score and streaks, so no locks are
 * needed on them.
 *
 * KEY IDEA: the time of a step comes from the ISR timestamp, not from when
 * this task gets to run. If the judge runs late, the step is still scored
 * correctly. Lateness only delays the feedback.
 *
 * Rules (DANCE_SPEC 4) live in score.c as pure functions; this file applies
 * them to the chart: which step a landing belongs to, misses, sevens bonus.
 */
#include <stdlib.h>
#include "app.h"
#include "judge.h"
#include "dance.h"
#include "score.h"
#include "audio_leds.h"
#include "pads.h"
#include "esp_timer.h"
#include "soc/gpio_reg.h"

#define MAX_STEPS    DANCE_MAX_STEPS       /* dance.h: the host test checks the chart fits */
#define MAX_SEGMENTS 8

static const dance_t *s_dance;
static bool     s_active;
static int64_t  s_t0_us;                   /* MP3 position 0 */
static uint32_t s_slot_us;
static int32_t  s_offset_us;
static uint16_t s_cursor;                  /* first step not fully resolved */
static uint8_t  s_done[MAX_STEPS];         /* square bits already hit or missed */

static uint32_t s_score;
static uint16_t s_perfect, s_good, s_ok, s_miss, s_stray;
static streak_t s_streak;

/* Sevens (spec 4.2): each segment covers chart steps [first, last]. One miss
 * in it = no bonus. Checked when the sweep passes its last step. */
static struct { int first, last; bool failed, done; } s_sevens[MAX_SEGMENTS];

/* Latency stats: judge writes on core 1, monitor reads on core 0.
 * A spinlock is the right tool across cores for a few instructions (L7). */
static portMUX_TYPE s_lat_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_lat_sum, s_lat_max, s_lat_n;

/* When step i should land: its place in the MP3 + the hearing delay (spec 1). */
static inline int64_t step_due_us(uint16_t i)
{
    return s_t0_us + slot_time_us(s_dance->chart[i].slot, ANCHOR_US, s_slot_us) + s_offset_us;
}

static void publish_snapshot(void)
{
    xSemaphoreTake(g_snap_mtx, portMAX_DELAY);    /* held for 1 store */
    g_snap.score = s_score;
    xSemaphoreGive(g_snap_mtx);
}

/* Pop-up on the page + tone on the speaker, together (spec 4.3). The tone is
 * a timer-driven tune, so starting it never blocks the judge (spec 4.4). */
static void popup(popup_t p, int64_t now_us)
{
    if (p == POP_NONE) return;
    event_t e = { .type = EV_POPUP, .t_ms = now_us / 1000, .popup.kind = popup_name(p) };
    post_event(&e);
    if (p == POP_GREAT) buzzer_feedback(true);
    if (p == POP_BAD)   buzzer_feedback(false);
}

static void on_start(const jq_msg_t *m)
{
    s_dance = &g_dance;
    s_t0_us = m->t_us;
    s_slot_us = m->slot_us;
    s_offset_us = m->offset_us;
    s_cursor = 0;
    s_score = s_perfect = s_good = s_ok = s_miss = s_stray = 0;
    s_streak = (streak_t){ 0 };
    for (int i = 0; i < s_dance->n_steps && i < MAX_STEPS; i++) s_done[i] = 0;
    /* Which steps does each bonus segment cover? (-1 = none yet) */
    for (int g = 0; g < s_dance->n_segments && g < MAX_SEGMENTS; g++) {
        const segment_t *segment = &s_dance->segments[g];
        s_sevens[g].first = s_sevens[g].last = -1;
        s_sevens[g].failed = s_sevens[g].done = false;
        for (int i = 0; i < s_dance->n_steps; i++) {
            uint16_t slot = s_dance->chart[i].slot;
            if (slot < segment->first || slot > segment->last) continue;
            if (s_sevens[g].first < 0) s_sevens[g].first = i;
            s_sevens[g].last = i;
        }
    }
    s_active = true;
    publish_snapshot();
}

static void on_hit(uint8_t zone, int64_t t_us)
{
    const uint8_t zone_bit = 1 << zone;
    const int64_t window_us = WIN_OK_MS * 1000LL;
    int best_step = -1;
    int64_t best_dt_us = 0;

    /* Search forward from the cursor for the closest unjudged step on this square. */
    for (int i = s_cursor; i < s_dance->n_steps; i++) {
        int64_t dt_us = t_us - step_due_us(i);              /* < 0 early, > 0 late */
        if (dt_us < -window_us) break;                      /* rest are in the future */
        if (!(s_dance->chart[i].pads & zone_bit) || (s_done[i] & zone_bit)) continue;
        if (llabs(dt_us) <= window_us && (best_step < 0 || llabs(dt_us) < llabs(best_dt_us))) {
            best_step = i;
            best_dt_us = dt_us;
        }
    }

    event_t e = { .type = EV_HIT, .t_ms = t_us / 1000, .hit.zone = zone };
    if (best_step < 0) {
        /* Stepped where no step is due: no points, streaks untouched (spec 4.1). */
        s_stray++;
        e.hit.j = 'S';
    } else {
        s_done[best_step] |= zone_bit;
        rating_t rating = rate(best_dt_us);                 /* never R_MISS here: |dt| <= OK */
        if (rating == R_PERFECT) s_perfect++; else if (rating == R_GOOD) s_good++; else s_ok++;
        s_score += points(rating);
        e.hit.j = rating_char(rating);
        e.hit.dt_ms = best_dt_us / 1000;                    /* for the engineer panel only */
        popup(streak_update(&s_streak, 1), t_us);
    }
    e.hit.score = s_score;
    post_event(&e);
    publish_snapshot();
    /* Two-player: our live score to the other board. Zero timeout (post_peer):
     * the link can never slow the judge down. */
    peer_msg_t pm = { .type = PM_SCORE, .score = s_score };
    post_peer(&pm);

    /* Timing evidence: probe pulse + pad-edge-to-judgement latency. */
    REG_WRITE(GPIO_OUT_W1TS_REG, 1UL << PIN_PROBE_JUDGE);
    uint32_t lat = (uint32_t)(esp_timer_get_time() - t_us);
    portENTER_CRITICAL(&s_lat_mux);
    s_lat_sum += lat;
    s_lat_n++;
    if (lat > s_lat_max) s_lat_max = lat;
    portEXIT_CRITICAL(&s_lat_mux);
    REG_WRITE(GPIO_OUT_W1TC_REG, 1UL << PIN_PROBE_JUDGE);
}

/* A miss on step i: count it, break the streak, and spoil any sevens it is in. */
static void on_miss(int i, int zone, int64_t now_us)
{
    s_miss++;
    event_t e = { .type = EV_MISS, .t_ms = now_us / 1000, .miss.zone = zone };
    post_event(&e);
    popup(streak_update(&s_streak, 0), now_us);
    for (int g = 0; g < s_dance->n_segments && g < MAX_SEGMENTS; g++)
        if (i >= s_sevens[g].first && i <= s_sevens[g].last) s_sevens[g].failed = true;
}

/* Any step whose window has fully passed without a foot is a miss. */
static void sweep_missed_steps(int64_t now_us)
{
    const int64_t window_us = WIN_OK_MS * 1000LL;
    bool moved = false;
    while (s_cursor < s_dance->n_steps && step_due_us(s_cursor) + window_us < now_us) {
        uint8_t zones_never_hit = s_dance->chart[s_cursor].pads & ~s_done[s_cursor];
        for (int z = 0; z < N_ZONES; z++)
            if (zones_never_hit & (1 << z)) on_miss(s_cursor, z, now_us);
        s_done[s_cursor] = s_dance->chart[s_cursor].pads;
        s_cursor++;
        moved = true;
    }

    /* A segment has ended once the sweep is past its last step. */
    for (int g = 0; moved && g < s_dance->n_segments && g < MAX_SEGMENTS; g++) {
        if (s_sevens[g].done || s_sevens[g].last < 0 || s_cursor <= s_sevens[g].last) continue;
        s_sevens[g].done = true;
        if (!s_sevens[g].failed) {
            s_score += s_dance->segments[g].bonus;
            popup(POP_SEVENS, now_us);
        }
    }
    publish_snapshot();
}

/* stopped: the dancer pressed stop part-way (a normal finish, not an error).
 * Accuracy is out of the steps that were due: every step is either rated or
 * swept as a miss, so P + G + O + M is the steps so far. At the end of the
 * song that is the whole dance; after a stop it is the part that was danced,
 * so half the dance done well still scores high accuracy. */
static void on_end(bool stopped)
{
    s_active = false;
    uint32_t due = (uint32_t)s_perfect + s_good + s_ok + s_miss;
    uint32_t max_pts = due * PTS_PERFECT;
    uint32_t got = (uint32_t)s_perfect * PTS_PERFECT + s_good * PTS_GOOD + s_ok * PTS_OK;
    uint32_t acc = max_pts ? got * 100u / max_pts : 0;
    event_t e = { .type = EV_END, .t_ms = esp_timer_get_time() / 1000,
                  .end = { .score = s_score, .perfect = s_perfect, .good = s_good,
                           .ok = s_ok, .miss = s_miss, .acc_pct = acc, .stopped = stopped } };
    post_event(&e);
    /* The game task decides the battle, so it gets our result as a message (L10). */
    cmd_t c = { .type = CMD_RESULT, .res = e.end };
    if (xQueueSend(g_cmd_q, &c, 0) != pdTRUE) g_drops_rt++;
}

void judge_take_latency(uint32_t *avg_us, uint32_t *max_us, uint32_t *n)
{
    portENTER_CRITICAL(&s_lat_mux);
    *n = s_lat_n;
    *avg_us = s_lat_n ? s_lat_sum / s_lat_n : 0;
    *max_us = s_lat_max;
    s_lat_sum = s_lat_max = s_lat_n = 0;
    portEXIT_CRITICAL(&s_lat_mux);
}

/* How long to wait for a message: until the next step's window closes, so a miss
 * is called then. Waiting for the next beat would put it 429 ms after the step,
 * just as the NEXT shamrock lands, and it would look like that one was missed. */
static TickType_t wait_ticks(void)
{
    int64_t ms = 500;                             /* idle: just the watchdog check-in */
    if (s_active && s_cursor < s_dance->n_steps) {
        int64_t left = step_due_us(s_cursor) + WIN_OK_MS * 1000LL - esp_timer_get_time();
        int64_t until = left > 0 ? left / 1000 + 1 : 0;
        if (until < ms) ms = until;
    }
    return pdMS_TO_TICKS(ms) + 1;                 /* +1: never wake just before the deadline */
}

void judge_task(void *arg)
{
    pads_init();                                  /* pad ISR lands on core 1 */
    jq_msg_t m;
    for (;;) {
        BaseType_t got = xQueueReceive(g_judge_q, &m, wait_ticks());
        xEventGroupSetBits(g_alive, ALIVE_JUDGE);
        if (!got) {                               /* no step came: sweep for misses now */
            if (s_active) sweep_missed_steps(esp_timer_get_time());
            continue;
        }
        switch (m.type) {
        case JQ_START: on_start(&m); break;
        case JQ_HIT:   if (s_active) on_hit(m.zone, m.t_us); break;
        case JQ_TICK:  if (s_active) sweep_missed_steps(m.t_us); break;
        case JQ_END:   if (s_active) on_end(m.stopped); break;
        }
    }
}
