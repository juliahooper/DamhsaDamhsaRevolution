/*
 * game.c - the game state machine (L9) and the command handler.
 *
 *    IDLE --start--> PLAYING --song done--> RESULTS --start--> PLAYING
 *      ^                |  stop                 |
 *      +----------------+-----------------------+  stop
 *
 * Commands arrive on g_cmd_q from the host, the push button or the sequencer.
 * Every host command gets exactly one ack or err back (L15: request/response).
 * Validate everything: out-of-range values are refused, never obeyed.
 */
#include "app.h"
#include "sequencer.h"
#include "songs.h"
#include "monitor.h"
#include "driver/gpio.h"
#include "esp_timer.h"

static game_state_t s_state = ST_IDLE;
static uint8_t  s_song;
static uint16_t s_bpm;            /* 0 = use the song's own tempo */
static int16_t  s_offset_ms;
static uint16_t s_last_id;        /* duplicate detection for retried commands */

static uint32_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void send_state(void)
{
    xSemaphoreTake(g_snap_mtx, portMAX_DELAY);
    g_snap.state = s_state;
    g_snap.song = s_song;
    g_snap.bpm = s_bpm ? s_bpm : g_songs[s_song].bpm;
    g_snap.offset_ms = s_offset_ms;
    xSemaphoreGive(g_snap_mtx);

    event_t e = { .type = EV_STATE, .t_ms = now_ms(),
                  .state = { s_state, s_song, s_bpm ? s_bpm : g_songs[s_song].bpm, s_offset_ms } };
    post_event(&e);
}

static void reply(uint16_t id, const char *err)
{
    if (id == 0) return;                          /* local command: no ack */
    event_t e = { .type = EV_ACK, .t_ms = now_ms(),
                  .ack = { .id = id, .ok = (err == NULL), .err = err } };
    post_event(&e);
}

static void go(game_state_t next)
{
    s_state = next;
    send_state();
}

/* Returns NULL on success, or a short error code for the err reply. */
static const char *handle(const cmd_t *c)
{
    switch (c->type) {
    case CMD_HELLO:                               /* (re)connect: full snapshot */
        send_state();
        return NULL;

    case CMD_START:
        if (s_state == ST_PLAYING) return "busy";
        if (c->arg < 0 || c->arg >= g_n_songs) return "bad_song";
        s_song = c->arg;
        seq_start(s_song, s_bpm ? s_bpm : g_songs[s_song].bpm, s_offset_ms);
        go(ST_PLAYING);
        return NULL;

    case CMD_STOP:
        if (s_state == ST_PLAYING) {
            seq_stop();
            jq_msg_t m = { .type = JQ_END };
            xQueueSend(g_judge_q, &m, 0);
        }
        go(ST_IDLE);
        return NULL;

    case CMD_SONG_DONE:
        seq_stop();
        go(ST_RESULTS);
        return NULL;

    case CMD_SET_BPM:
        if (s_state == ST_PLAYING) return "busy";
        if (c->arg != 0 && (c->arg < 60 || c->arg > 200)) return "range";
        s_bpm = c->arg;
        send_state();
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
    }
    return "unknown";
}

void game_task(void *arg)
{
    gpio_config_t b = { .pin_bit_mask = 1ULL << PIN_BUTTON, .mode = GPIO_MODE_INPUT,
                        .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&b);
    int last_level = 1;
    send_state();

    for (;;) {
        cmd_t c;
        /* Wait up to 20 ms for a command; the timeout doubles as the button poll. */
        if (xQueueReceive(g_cmd_q, &c, pdMS_TO_TICKS(20)) == pdTRUE) {
            if (c.id != 0 && c.id == s_last_id) {
                reply(c.id, NULL);                /* a retry we already did: ack again */
            } else {
                reply(c.id, handle(&c));
                if (c.id) s_last_id = c.id;
            }
        }

        /* Kit push button, polled every 20 ms: polling IS the debounce (L6).
         * This is how the game runs with no laptop at all (spec req. 6). */
        int level = gpio_get_level(PIN_BUTTON);
        if (last_level == 1 && level == 0) {
            cmd_t local = { .type = (s_state == ST_PLAYING) ? CMD_STOP : CMD_START, .arg = s_song };
            handle(&local);
        }
        last_level = level;

        xEventGroupSetBits(g_alive, ALIVE_GAME);
    }
}
