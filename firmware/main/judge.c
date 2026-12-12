/*
 * judge.c - scores every step. An "active object" (L10): one task, one queue,
 * and it alone owns the chart progress, score and combo, so no locks are
 * needed on them.
 *
 * KEY IDEA: the time of a step comes from the ISR timestamp, not from when
 * this task gets to run. If the judge runs late, the step is still scored
 * correctly. Lateness only delays the LED flash.
 */
#include <stdlib.h>
#include "app.h"
#include "judge.h"
#include "songs.h"
#include "audio_leds.h"
#include "pads.h"
#include "esp_timer.h"
#include "soc/gpio_reg.h"

#define MAX_STEPS 128

static const song_t *s_song;
static bool     s_active;
static int64_t  s_t0_us;
static uint32_t s_period_us;
static int32_t  s_offset_us;
static uint16_t s_cursor;                  /* first step not fully resolved */
static uint8_t  s_done[MAX_STEPS];         /* zone bits already hit or missed */
static int64_t  s_first_us[MAX_STEPS];     /* first foot down, for stamps */

static uint32_t s_score;
static uint16_t s_combo, s_max_combo, s_perfect, s_good, s_miss, s_stray, s_notes;

/* Latency stats: judge writes on core 1, monitor reads on core 0.
 * A spinlock is the right tool across cores for a few instructions (L7). */
static portMUX_TYPE s_lat_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_lat_sum, s_lat_max, s_lat_n;

static inline int64_t expected_us(uint16_t i)
{
    return s_t0_us + (int64_t)s_song->chart[i].sub * s_period_us + s_offset_us;
}

static int multiplier(void)
{
    return s_combo >= 50 ? 4 : s_combo >= 25 ? 3 : s_combo >= 10 ? 2 : 1;
}

static void publish_snapshot(void)
{
    xSemaphoreTake(g_snap_mtx, portMAX_DELAY);    /* held for 2 stores */
    g_snap.score = s_score;
    g_snap.combo = s_combo;
    xSemaphoreGive(g_snap_mtx);
}

static void on_start(const jq_msg_t *m)
{
    s_song = &g_songs[m->song];
    s_t0_us = m->t_us;
    s_period_us = m->period_us;
    s_offset_us = m->offset_us;
    s_cursor = 0;
    s_score = s_combo = s_max_combo = s_perfect = s_good = s_miss = s_stray = s_notes = 0;
    for (int i = 0; i < s_song->n_steps && i < MAX_STEPS; i++) {
        s_done[i] = 0;
        s_notes += __builtin_popcount(s_song->chart[i].mask);
    }
    s_active = true;
    publish_snapshot();
}

static void on_hit(uint8_t zone, int64_t t_us)
{
    const uint8_t zbit = 1 << zone;
    int best = -1;
    int64_t best_dt = 0;

    /* Search forward from the cursor for the closest unjudged step on this pad. */
    for (int i = s_cursor; i < s_song->n_steps; i++) {
        int64_t dt = t_us - expected_us(i);
        if (dt < -WIN_GOOD_US) break;                       /* rest are in the future */
        if (!(s_song->chart[i].mask & zbit) || (s_done[i] & zbit)) continue;
        if (llabs(dt) <= WIN_GOOD_US && (best < 0 || llabs(dt) < llabs(best_dt))) {
            best = i;
            best_dt = dt;
        }
    }

    event_t e = { .type = EV_HIT, .t_ms = t_us / 1000, .hit.zone = zone };
    if (best < 0) {                                         /* stepped where no note is */
        s_stray++;
        e.hit.j = 'S';
    } else {
        s_done[best] |= zbit;
        bool perfect = llabs(best_dt) <= WIN_PERFECT_US;
        e.hit.j = perfect ? 'P' : 'G';
        perfect ? s_perfect++ : s_good++;
        s_combo++;
        if (s_combo > s_max_combo) s_max_combo = s_combo;
        s_score += (perfect ? 300 : 100) * multiplier();

        /* Stamp: heel and toe of the same foot on one step, within 30 ms. */
        if (__builtin_popcount(s_song->chart[best].mask) == 2) {
            if (s_done[best] == s_song->chart[best].mask) {
                if (llabs(t_us - s_first_us[best]) <= STAMP_US) {
                    s_score += 50;
                    e.hit.stamp = true;
                }
            } else {
                s_first_us[best] = t_us;
            }
        }
        led_set(zone, perfect ? LED_PERFECT : LED_GOOD);
        e.hit.dt_ms = best_dt / 1000;
    }
    e.hit.score = s_score;
    e.hit.combo = s_combo;
    post_event(&e);
    publish_snapshot();
    /* Two-player: our live score to the other board. Zero timeout (post_peer):
     * the link can never slow the judge down. */
    peer_msg_t pm = { .type = PM_SCORE, .score = s_score, .combo = s_combo };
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

/* Any step whose window has fully passed without a foot is a miss. */
static void on_tick(int64_t now_us)
{
    while (s_cursor < s_song->n_steps && expected_us(s_cursor) + WIN_GOOD_US < now_us) {
        uint8_t left = s_song->chart[s_cursor].mask & ~s_done[s_cursor];
        for (int z = 0; z < N_ZONES; z++) {
            if (!(left & (1 << z))) continue;
            s_miss++;
            s_combo = 0;
            event_t e = { .type = EV_MISS, .t_ms = now_us / 1000, .miss.zone = z };
            post_event(&e);
        }
        s_done[s_cursor] = s_song->chart[s_cursor].mask;
        s_cursor++;
    }
    publish_snapshot();
}

static void on_end(void)
{
    s_active = false;
    uint32_t acc = s_notes ? (300u * s_perfect + 100u * s_good) * 100u / (300u * s_notes) : 0;
    event_t e = { .type = EV_END, .t_ms = esp_timer_get_time() / 1000,
                  .end = { .score = s_score, .perfect = s_perfect, .good = s_good,
                           .miss = s_miss, .max_combo = s_max_combo, .acc_pct = acc } };
    post_event(&e);
    /* The game task decides the battle, so it gets our result as a message (L10). */
    cmd_t c = { .type = CMD_RESULT, .res = e.end };
    if (xQueueSend(g_cmd_q, &c, 0) != pdTRUE) g_drops_rt++;
    cloud_push_result(s_score, acc);             /* ring buffer, never blocks */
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

void judge_task(void *arg)
{
    pads_init();                                  /* pad ISR lands on core 1 */
    jq_msg_t m;
    for (;;) {
        BaseType_t got = xQueueReceive(g_judge_q, &m, pdMS_TO_TICKS(500));
        xEventGroupSetBits(g_alive, ALIVE_JUDGE);
        if (!got) continue;
        switch (m.type) {
        case JQ_START: on_start(&m); break;
        case JQ_HIT:   if (s_active) on_hit(m.zone, m.t_us); break;
        case JQ_TICK:  if (s_active) on_tick(m.t_us); break;
        case JQ_END:   if (s_active) on_end(); break;
        }
    }
}
