/*
 * game.c - the game state machine (L9) and the command handler.
 *
 *    IDLE --start--> PLAYING --dance done--> RESULTS --start--> PLAYING
 *      ^                |  stop                 |
 *      +----------------+-----------------------+  stop
 *
 * Commands arrive on g_cmd_q from the host, the push button, the sequencer,
 * the judge, and the other board. Every host command gets exactly one ack or
 * err back (L15: request/response); so does every peer message with an id.
 * Validate everything: out-of-range values are refused, never obeyed.
 *
 * Two-player ("Feis Battle"), a second small state machine beside the first:
 *
 *    B_OFF --we start, peer up--> B_ASKING --peer acks ok--> B_ON --both results--> B_OFF
 *      |                              +---- refused / no ack: play solo ----------> B_OFF
 *      +------peer's pstart arrives (we follow) ---------------------------> B_ON
 *
 * Whoever presses start leads that round and picks T0 (MP3 position 0); the
 * other board uses the same moment. With no peer, everything is single-player.
 *
 * Music sync (DANCE_SPEC 7): on start we choose T0 = now + START_LEAD_MS and
 * send it to the page in a "go" event; the page plays the MP3 so position 0
 * lands at T0, and the board judges every step against T0. The start button
 * works too. With no laptop there is no MP3 or screen: the speaker clicks the beat
 * and the steps slide along the strip.
 */
#include <string.h>
#include "app.h"
#include "sequencer.h"
#include "dance.h"
#include "monitor.h"
#include "battle.h"
#include "audio_leds.h"
#include "peer_link.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_random.h"

static game_state_t s_state = ST_IDLE;
static int16_t  s_offset_ms = OFFSET_MS_DEFAULT;   /* hearing delay, set from the web */
static uint8_t  s_speed_pct = SPEED_PCT_DEFAULT;   /* v1: always 100 (v2: Easy mode)  */
static bool     s_host_seen;      /* the web page has talked to us: it plays the music */
static uint16_t s_last_host_id;   /* id of the last host command: spots a retry      */
static const char *s_last_host_err; /* ... and the answer we gave it (NULL = ok)       */

/* The last round's result and battle verdict, kept until the next start. If
 * the USB cable was out when they were sent, the page asks again with hello
 * on reconnect and gets them again (we kept judging while it was away). */
static event_t  s_last_end;       /* EV_END                                          */
static bool     s_have_end;
static event_t  s_last_verdict;   /* EV_BATTLE: win / lose / draw / none              */
static bool     s_have_verdict;

/* ---- Two-player state: only this task touches it, so no locks (L10) ---- */
static uint8_t  s_players = 2;    /* 2 = battle whenever the other board is connected */
typedef enum {
    B_OFF,      /* solo, or no battle running                          */
    B_ASKING,   /* we sent pstart and are waiting for the peer's ack   */
    B_ON,       /* both boards are dancing the same round              */
} battle_state_t;
static battle_state_t s_battle_state;
static uint16_t s_peer_id;        /* ids for OUR messages to the peer               */
static uint16_t s_start_id;       /* id of our pstart, to match its ack             */
static uint16_t s_last_peer_id;   /* duplicate detection for THEIR retries          */
static const char *s_last_peer_err;
static bool     s_have_mine, s_have_theirs;
static round_result_t s_mine, s_theirs;
static uint32_t s_their_score;    /* live, during the song */
static int64_t  s_wait_until_us;  /* stop waiting for their result: "no contest"    */

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static uint32_t now_ms(void) { return esp_timer_get_time() / 1000; }

/* Publish the game state: into the shared snapshot (for the monitor) and as a
 * "state" event to the page. Called on every state change and on hello. */
static void send_state(void)
{
    xSemaphoreTake(g_snap_mtx, portMAX_DELAY);
    g_snap.state = s_state;
    g_snap.offset_ms = s_offset_ms;
    xSemaphoreGive(g_snap_mtx);

    event_t e = { .type = EV_STATE, .t_ms = now_ms(),
                  .state = { .state = s_state, .speed_pct = s_speed_pct,
                             .offset_ms = s_offset_ms, .players = s_players } };
    post_event(&e);
}

/* Start the dance with MP3 position 0 at t0_us, and tell the page when (spec 7).
 * no_laptop: the speaker plays the beat. It has no delay to allow for: the
 * hearing offset is for the laptop's sound. */
static void begin_dance(int64_t t0_us, uint8_t speed_pct, bool no_laptop)
{
    uint32_t slot_us = slot_us_at(SLOT_US, speed_pct);
    int16_t offset_ms = no_laptop ? 0 : s_offset_ms;
    s_have_end = s_have_verdict = false;          /* a new round: forget the old result */
    seq_start(&g_dance, t0_us, slot_us, offset_ms, no_laptop);
    event_t e = { .type = EV_GO, .t_ms = now_ms(),
                  .go = { .t0_ms = (int32_t)(t0_us / 1000), .slot_us = slot_us,
                          .speed_pct = speed_pct, .offset_ms = offset_ms,
                          .first = g_dance.n_steps ? g_dance.chart[0].slot : 0 } };
    post_event(&e);
}

/* Answer a host command: ack (err == NULL) or err with a short reason code.
 * id 0 means the command came from this board (the button), so nobody waits. */
static void send_ack(uint16_t id, const char *err)
{
    if (id == 0) return;                          /* local command: no ack */
    event_t e = { .type = EV_ACK, .t_ms = now_ms(),
                  .ack = { .id = id, .ok = (err == NULL), .err = err } };
    post_event(&e);
}

/* The only place s_state changes, so every transition is reported to the page. */
static void enter_state(game_state_t next)
{
    s_state = next;
    send_state();
}

/* ---------------- two-player helpers ---------------- */

/* A fresh id for a message to the other board that needs an ack. */
static uint16_t next_peer_id(void)
{
    if (++s_peer_id == 0) s_peer_id = 1;          /* 0 means "no ack wanted" */
    return s_peer_id;
}

/* Our score so far this round. The judge owns the score, so read its snapshot. */
static uint32_t my_live_score(void)
{
    xSemaphoreTake(g_snap_mtx, portMAX_DELAY);    /* the judge's snapshot (L7) */
    uint32_t s = g_snap.score;
    xSemaphoreGive(g_snap_mtx);
    return s;
}

/* res: "live" during the song, then "win", "lose", "draw" or "none" (no contest). */
static void post_battle(const char *res)
{
    event_t e = { .type = EV_BATTLE, .t_ms = now_ms(),
                  .battle = { .me   = s_have_mine   ? s_mine.score   : my_live_score(),
                              .them = s_have_theirs ? s_theirs.score : s_their_score,
                              .res  = res } };
    post_event(&e);
    if (strcmp(res, "live") != 0) {               /* the verdict: keep it for a reconnect */
        s_last_verdict = e;
        s_have_verdict = true;
    }
}

/* Forget everything about the last battle, ready for a new round. */
static void reset_battle(void)
{
    s_battle_state = B_OFF;
    s_have_mine = s_have_theirs = false;
    s_their_score = 0;
}

/* The result with no laptop: strip colour + a jingle (L13).
 * outcome: +1 we won, -1 we lost, 0 draw (as battle_winner returns it). */
static void show_winner(int outcome)
{
    static const tone_t WIN[]  = { {1047, 120}, {1319, 120}, {1568, 120}, {2093, 400} };  /* rising  */
    static const tone_t LOSE[] = { {784, 250}, {659, 250}, {523, 500} };                  /* falling */
    static const tone_t DRAW[] = { {1047, 150}, {0, 80}, {1047, 150} };                   /* two beeps */
    strip_result(outcome);
    if (outcome > 0)      buzzer_tune(WIN,  ARRAY_SIZE(WIN));
    else if (outcome < 0) buzzer_tune(LOSE, ARRAY_SIZE(LOSE));
    else                  buzzer_tune(DRAW, ARRAY_SIZE(DRAW));
}

/* Both results known? Then both boards run the same pure function and agree. */
static void try_finish(void)
{
    if (s_battle_state != B_ON || !s_have_mine || !s_have_theirs) return;
    int outcome = battle_winner(&s_mine, &s_theirs);
    post_battle(outcome > 0 ? "win" : outcome < 0 ? "lose" : "draw");
    show_winner(outcome);
    s_battle_state = B_OFF;
}

/* ---------------- start / stop ---------------- */

/* Start a round from this board (host start or the button): we lead it.
 * dance_index: 0 = the only dance in v1; anything else is refused.
 * Returns NULL on success, or an error code for the ack. */
static const char *start_round(int32_t dance_index)
{
    if (s_state == ST_PLAYING) return "busy";
    if (dance_index != 0) return "bad_song";      /* v1 has one dance */
    reset_battle();

    /* The music starts playing START_LEAD_MS from now (L8: a deadline we
     * chose), from PLAY_FROM_US into the MP3 (count 5). So T0, the moment MP3
     * position 0 WOULD have played, is in the past: that's fine, every step
     * time is still T0 + its place in the MP3. First step: 7.6 s from now.
     * No laptop: the speaker clicks from the same point, so the wait is as short. */
    int64_t t0_us = esp_timer_get_time() + START_LEAD_MS * 1000LL - PLAY_FROM_US;
    if (s_players == 2 && peer_is_up()) {
        /* We lead this round: the other board uses the same T0. */
        s_start_id = next_peer_id();
        peer_msg_t start_msg = { .type = PM_START, .id = s_start_id, .speed_pct = s_speed_pct,
                                 .no_laptop = !s_host_seen, .t0_us = t0_us };
        post_peer(&start_msg);
        s_battle_state = B_ASKING;                /* B_ON once they ack */
    }
    begin_dance(t0_us, s_speed_pct, !s_host_seen);
    enter_state(ST_PLAYING);
    return NULL;
}

/* Stop mid-dance is a normal way to finish (half the dance is fine): the
 * judge sends the results so far, marked "stopped", and we go to RESULTS just
 * as at the end of the song. Stop on the results screen clears back to IDLE.
 * tell_peer: false when the stop came FROM the peer, so we don't echo it back. */
static void stop_round(bool tell_peer)
{
    bool was_playing = (s_state == ST_PLAYING);
    if (was_playing) {
        seq_stop();
        jq_msg_t end_msg = { .type = JQ_END, .stopped = true };
        if (xQueueSend(g_judge_q, &end_msg, 0) != pdTRUE) g_drops_rt++;
    } else {
        strip_off();                              /* clear any battle result lights */
    }
    if (s_battle_state != B_OFF) {
        if (tell_peer) {                          /* stop on either board stops both */
            peer_msg_t stop_msg = { .type = PM_STOP, .id = next_peer_id() };
            post_peer(&stop_msg);
        }
        post_battle("none");                      /* a stopped battle has no winner: say
                                                     so now, the page needn't wait for one */
    }
    reset_battle();
    enter_state(was_playing ? ST_RESULTS : ST_IDLE);
}

/* Act on one command, whoever sent it (host, button, sequencer, judge, peer).
 * Returns NULL on success, or a short error code for the err reply. */
static const char *handle_command(const cmd_t *c)
{
    switch (c->type) {
    case CMD_HELLO:                               /* (re)connect: full snapshot */
        send_state();
        /* Cable pulled mid-dance: we finished without the page. Send the
         * result (and battle verdict) again so it can show the results. */
        if (s_state == ST_RESULTS) {
            if (s_have_end)     { s_last_end.t_ms = now_ms();     post_event(&s_last_end); }
            if (s_have_verdict) { s_last_verdict.t_ms = now_ms(); post_event(&s_last_verdict); }
        }
        return NULL;

    case CMD_START:
        return start_round(c->arg);

    case CMD_STOP:
        stop_round(true);
        return NULL;

    case CMD_SONG_DONE:
        /* Stop pressed just before the end: we are already in RESULTS. */
        if (s_state != ST_PLAYING) return NULL;
        seq_stop();
        enter_state(ST_RESULTS);
        return NULL;

    case CMD_SET_OFFSET:
        if (s_state == ST_PLAYING) return "busy";
        if (c->arg < -200 || c->arg > 200) return "range";
        s_offset_ms = c->arg;
        send_state();
        return NULL;

    case CMD_STRESS:
        monitor_set_stress(c->arg != 0);
        return NULL;

    case CMD_MODE:                                /* 1 = always solo, 2 = battle if peer */
        if (s_state == ST_PLAYING) return "busy";
        if (c->arg != 1 && c->arg != 2) return "range";
        s_players = c->arg;
        send_state();
        return NULL;

    case CMD_RESULT:                              /* from our judge, at the end */
        s_mine = c->res;
        s_have_mine = true;
        s_last_end = (event_t){ .type = EV_END, .t_ms = now_ms(), .end = c->res };
        s_have_end = true;
        if (s_battle_state == B_ON) {
            peer_msg_t end_msg = { .type = PM_END, .id = next_peer_id(), .res = s_mine };
            post_peer(&end_msg);
            s_wait_until_us = esp_timer_get_time() + PEER_TIMEOUT_US;   /* L12: wait has a timeout */
            try_finish();
        }
        return NULL;

    /* ---- from the other board ---- */
    case CMD_PEER_START:                          /* they lead, we follow */
        if (s_players == 1) return "solo";
        if (s_state == ST_PLAYING) return "busy"; /* both pressed at once: each plays solo */
        reset_battle();
        s_battle_state = B_ON;
        begin_dance(c->start.t0_us, c->start.speed_pct, c->start.no_laptop);   /* all as the leader */
        enter_state(ST_PLAYING);
        post_battle("live");
        return NULL;

    case CMD_PEER_ACK:
        if (s_battle_state == B_ASKING && c->ack.id == s_start_id) {
            s_battle_state = c->ack.ok ? B_ON : B_OFF;  /* refused: we just play solo */
            if (c->ack.ok) post_battle("live");
        }
        return NULL;

    case CMD_PEER_SCORE:
        if (s_state == ST_PLAYING && s_battle_state == B_ON) {
            s_their_score = c->score;
            post_battle("live");                  /* the screen's tug-of-war bar */
        }
        return NULL;

    case CMD_PEER_END:
        if (s_battle_state == B_ON) {
            s_theirs = c->res;
            s_have_theirs = true;
            try_finish();
        }
        return NULL;                              /* ack anyway, so they stop resending */

    case CMD_PEER_STOP:
        if (s_battle_state != B_OFF) stop_round(false); /* don't echo it back */
        return NULL;
    }
    return "unknown";
}

/* A message from the other board: handle it, and ack it if it carries an id. */
static void handle_from_peer(const cmd_t *c)
{
    if (c->id == 0) { handle_command(c); return; }        /* scores, acks: no reply */
    const char *err;
    if (c->id == s_last_peer_id) {
        err = s_last_peer_err;                    /* a retry we already did: same answer (L15) */
    } else {
        err = handle_command(c);
        s_last_peer_id = c->id;
        s_last_peer_err = err;
    }
    peer_msg_t ack_msg = { .type = PM_ACK, .id = c->id, .ok = (err == NULL) };
    post_peer(&ack_msg);
}

/* Game task (prio 14, core 1): the state machine. Waits on g_cmd_q, polls the
 * start/stop button every 20 ms, and times out a battle whose peer went quiet. */
void game_task(void *arg)
{
    (void)arg;
    gpio_config_t button_cfg = { .pin_bit_mask = 1ULL << PIN_BUTTON, .mode = GPIO_MODE_INPUT,
                                 .pull_up_en = GPIO_PULLUP_ENABLE };
    ESP_ERROR_CHECK(gpio_config(&button_cfg));
    int last_button_level = 1;                    /* 1 = released (pull-up) */
    /* Random first id: after a reboot our ids don't repeat the old ones, so the
     * other board can't mistake a new message for a retry of an old one (L15). */
    s_peer_id = (uint16_t)esp_random();
    send_state();

    for (;;) {
        cmd_t c;
        /* Wait up to 20 ms for a command; the timeout doubles as the button poll. */
        if (xQueueReceive(g_cmd_q, &c, pdMS_TO_TICKS(20)) == pdTRUE) {
            if (c.id != 0 && !c.from_peer) s_host_seen = true;
            if (c.from_peer) {
                handle_from_peer(&c);
            } else if (c.id != 0 && c.id == s_last_host_id) {
                /* A retry of the command we just did (its ack was lost): don't do
                 * it twice, give the SAME answer again, ok or err (L15). */
                send_ack(c.id, s_last_host_err);
            } else {
                const char *err = handle_command(&c);
                send_ack(c.id, err);
                if (c.id) { s_last_host_id = c.id; s_last_host_err = err; }
            }
        }

        /* Kit push button, polled every 20 ms: polling IS the debounce (L6).
         * This is how the game runs with no laptop at all (spec req. 6). */
        int button_level = gpio_get_level(PIN_BUTTON);
        if (last_button_level == 1 && button_level == 0) {     /* just pressed */
            cmd_t button_cmd = { .type = (s_state == ST_PLAYING) ? CMD_STOP : CMD_START, .arg = 0 };
            handle_command(&button_cmd);
        }
        last_button_level = button_level;

        /* Battle over but their result never came (cable pulled, board reset). */
        if (s_battle_state == B_ON && s_have_mine && !s_have_theirs &&
            esp_timer_get_time() > s_wait_until_us) {
            post_battle("none");                  /* no contest */
            s_battle_state = B_OFF;
        }

        xEventGroupSetBits(g_alive, ALIVE_GAME);
    }
}
