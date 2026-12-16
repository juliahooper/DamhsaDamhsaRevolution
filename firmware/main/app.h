/*
 * app.h - everything the modules share: pins, priorities, queue items.
 * Damhsa Damhsa Revolution, CS4447 embedded project.
 *
 * One header so the whole system design is readable on one page.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

/* ---------- Pins (Firebeetle ESP32 silkscreen label in brackets) ---------- */
#define N_ZONES        4
/* Zone = square index 0..3 (LB, LF, RF, RB): see dance.h for the names and colours. */
#define PAD_PINS       { 25, 26, 27, 13 }          /* [D2 D3 D4 D7] foil pads, pull-up */
#define PIN_STRIP      16                          /* [DI]   WS2812B cue strip, data via 220R */
#define STRIP_LEDS     60                          /* longest piece we use. A shorter strip is fine */
#define STRIP_LIT_EVERY 3                          /* whole-strip colours: every 3rd LED, keeps USB power low */
#define STRIP_BEAT_LEDS 15                         /* no laptop: steps slide this many LEDs per beat: 4 beats show */
#define STRIP_NOTE_LEDS 4                          /* length of one step on the strip */
#define STRIP_LINE_LEDS 6                          /* the landing spot, at the wired end */
#define STRIP_FRAME_MS  20                         /* redraw while dancing: 50 times a second */
#define STRIP_FLASH_MS  120                        /* how long a landing step flashes */
#define PIN_BUZZER     14                          /* [BCLK] speaker module, LEDC PWM */
#define PIN_BUTTON     21                          /* [SDA]  kit push button = start/stop */
#define PIN_HEARTBEAT  2                           /* [D9] on-board LED */
#define PIN_PROBE_ISR  18                          /* [SCK]  scope: high while pad ISR runs */
#define PIN_PROBE_JUDGE 19                         /* [MISO] scope: pulse when judgement done */
#define PIN_PROBE_BEAT 23                          /* [MOSI] scope: toggles every slot tick */
/* Board-to-board link (two-player). UART2 is routed to these pins by the GPIO
 * matrix (L11). Wires CROSS: our TX -> their RX, their TX -> our RX, GND-GND. */
#define PIN_PEER_TX    22                          /* [SCL] output                        */
#define PIN_PEER_RX    35                          /* input-only pin: can never drive back */

/* ---------- Task priorities (higher number = more urgent, L5) ----------
 * Deadline-monotonic: shortest deadline gets the highest priority (L8). */
#define PRIO_SEQ       20   /* slot clock + cue strip, deadline 2 ms        */
#define PRIO_JUDGE     18   /* score a step, deadline 10 ms (feels instant) */
#define PRIO_GAME      14   /* commands + state machine, deadline 50 ms     */
#define PRIO_PEER_RX    8   /* soft real-time from here down. Above host_rx:
                               its arrival time sets the two-board start     */
#define PRIO_HOST_RX    7
#define PRIO_HOST_TX    6
#define PRIO_PEER_TX    5   /* scores to the other board: nothing waits on it */
#define PRIO_MONITOR    3
#define PRIO_CLOUD      2
#define PRIO_BURNER    10   /* stress test only: above comms, below RT      */

#define CLOUD_ENABLED 0    /* 1 = MQTT leaderboard (needs secrets.h) */

#define CORE_RT    1        /* real-time work on core 1 ...                 */
#define CORE_COMMS 0        /* ... USB, Wi-Fi, MQTT on core 0 (spec stretch) */

/* ---------- Pads ---------- */
#define DEBOUNCE_US        40000   /* pad must be steady for 40 ms before a new press (L6) */
#define PAD_STUCK_MS        4500   /* held this long = PAD_STUCK fault: "lift off" */
#define STUCK_POLL_MS        250   /* monitor looks at the pads this often (divides 1000) */

/* ===== Timing (DANCE_SPEC 1, 5). Measured from the MP3: tune here, never in the logic ===== */
/* Cooley's Reel backing track, exactly 140 BPM. One count = one bar = 4 beats,
 * so one slot ("1", "e", "&", "a") is one beat: 60 / 140 s. The MP3 opens with
 * a one-bar click count-in (0.000, 0.429, 0.858, 1.286 s); count 1 is the
 * band's first downbeat, the bar after the clicks. */
#define SLOT_US            428571   /* one 1 / e / & / a slot = one beat at 140 BPM */
#define ANCHOR_US         1715000   /* count 1 = band's first downbeat, after the click bar */
#define OFFSET_MS_DEFAULT      50   /* hearing delay; also settable from the web UI */
#define SPEED_PCT_DEFAULT     100   /* v1: one level at 100 %. v2: Easy mode        */
#define START_LEAD_MS         700   /* start -> music starts playing: time for the
                                       page (and the other board) to hear about it */
/* Where in the MP3 the music starts: the "1" of count 5. The band's intro is
 * 8 bars (counts 1-8); skipping the click bar and the first 4 bars halves the
 * wait. The steps don't move: they stay on the same notes, in phrase with the
 * tune. Count 5 plays 0.7 s after start, the first step (count 9) 7.6 s after. */
#define PLAY_FROM_US  (ANCHOR_US + 4LL * 4 * SLOT_US)   /* 8 572 136 us into the MP3 */

/* ===== Scoring (DANCE_SPEC 4, 5) ===== */
#define WIN_PERFECT_MS         45
#define WIN_GOOD_MS            90
#define WIN_OK_MS             135   /* further off = Miss                           */
#define PTS_PERFECT             3
#define PTS_GOOD                2
#define PTS_OK                  1
#define SEVENS_BONUS           20
#define STREAK_GREAT            4   /* hits in a row   -> happy tone + "Great!"      */
#define STREAK_BAD              3   /* misses in a row -> sad tone  + "Bad!"        */

/* Two-player link timing (L8: every number here is on the timing slide) */
#define PEER_BAUD         115200   /* 10 bits per byte -> 86.8 us per byte on the wire  */
#define PEER_RX_FIXED_US     200   /* rx timeout (1 symbol) + task wake-up. TUNE from
                                      the logic analyser (Blaithin), not a guess        */
#define PEER_RETRY_MS         50   /* resend a frame that needs an ack after 50 ms ...  */
#define PEER_RETRIES           3   /* ... up to 3 times, then give up (L15)             */
#define PEER_TIMEOUT_US  3000000   /* no frame for 3 s = peer lost, play solo (L12)     */

/* ---------- Messages into the judge (one queue = active object, L10) ---------- */
typedef enum { JQ_HIT, JQ_TICK, JQ_START, JQ_END } jq_type_t;
typedef struct {
    jq_type_t type;
    uint8_t   zone;      /* JQ_HIT                                          */
    int64_t   t_us;      /* HIT: ISR timestamp. START: T0 = MP3 position 0  */
    uint32_t  slot_us;   /* JQ_START: length of one slot at this speed      */
    int32_t   offset_us; /* JQ_START: hearing delay, added to every step    */
    bool      stopped;   /* JQ_END: stop was pressed (true) or the song ended */
} jq_msg_t;

/* One dancer's final result: the judge makes it, the screen and the other board get it. */
typedef struct {
    uint32_t score;
    uint16_t perfect, good, ok, miss;
    uint8_t  acc_pct;        /* points earned / points possible, over the steps that were due */
    bool     stopped;        /* stopped early: the totals cover the steps danced so far */
} round_result_t;

/* ---------- Commands into the game task (host, button, sequencer, judge, PEER) ----------
 * Messages from the other board arrive on the SAME queue as host commands (L10),
 * so the game state machine is the one place that decides what to do with them. */
typedef enum { CMD_HELLO, CMD_START, CMD_STOP, CMD_SET_OFFSET,
               CMD_STRESS, CMD_SONG_DONE, CMD_MODE,
               CMD_RESULT,                               /* judge: my final result      */
               CMD_PEER_START, CMD_PEER_ACK, CMD_PEER_SCORE,   /* from the other board  */
               CMD_PEER_END, CMD_PEER_STOP } cmd_type_t;
typedef struct {
    cmd_type_t type;
    int32_t    arg;       /* offset in ms, on/off, players */
    uint16_t   id;        /* sender's id, echoed in the ack; 0 = local, no ack */
    bool       from_peer; /* came over the board link: the ack goes back there */
    union {                                               /* extra data, by type */
        struct { uint8_t speed_pct; bool no_laptop; int64_t t0_us; } start;   /* CMD_PEER_START */
        struct { uint16_t id; bool ok; } ack;                   /* CMD_PEER_ACK   */
        uint32_t       score;                                   /* CMD_PEER_SCORE */
        round_result_t res;                       /* CMD_RESULT, CMD_PEER_END */
    };
} cmd_t;

/* ---------- Messages to the other board (peer_tx task sends them) ---------- */
typedef enum { PM_HELLO, PM_ACK, PM_START, PM_SCORE, PM_END, PM_STOP } peer_type_t;
typedef struct {
    peer_type_t type;
    uint16_t id;          /* START/END/STOP: non-zero, must be acked. ACK: the id acked */
    bool     ok;          /* ACK: false = refused (busy, solo)                         */
    uint8_t  speed_pct;   /* START                                                     */
    bool     no_laptop;   /* START: no music, both boards click and slide the lights   */
    int32_t  in_us;       /* START on the wire: the music starts playing (at PLAY_FROM_US)
                             this long after sending                                    */
    int64_t  t0_us;       /* START, sender only: local time of MP3 position 0          */
    uint32_t score;       /* SCORE                                                     */
    round_result_t res;   /* END                                                       */
} peer_msg_t;

/* ---------- Events out to the host (tagged union, L10) ---------- */
typedef enum { EV_ACK, EV_STATE, EV_BEAT, EV_CUE, EV_HIT, EV_MISS,
               EV_END, EV_FAULT, EV_RAW, EV_PEER, EV_BATTLE, EV_GO, EV_POPUP } ev_type_t;
typedef struct {
    ev_type_t type;
    uint32_t  t_ms;                                    /* device time */
    union {
        struct { uint16_t id; bool ok; const char *err; } ack;
        struct { uint8_t state, speed_pct; int16_t offset_ms; uint8_t players; } state;
        struct { int16_t n; uint8_t b; } beat;   /* count n, beat b (0 = "1" .. 3 = "a") */
        struct { uint8_t mask; uint32_t due_ms; } cue;
        struct { uint8_t zone; char j; int16_t dt_ms; uint32_t score; } hit;  /* j: P G O S */
        struct { uint8_t zone; } miss;
        round_result_t end;
        struct { const char *code; uint8_t zone; } fault;
        struct { bool up; uint32_t good, bad; } peer;            /* link status   */
        struct { uint32_t me, them; const char *res; } battle;   /* live/win/lose/draw/none */
        struct { int32_t t0_ms; uint32_t slot_us;   /* t0 = MP3 pos 0, in device ms */
                 uint8_t speed_pct; int16_t offset_ms; uint16_t first; } go;   /* first: slot of the first step */
        struct { const char *kind; } popup;                      /* great / bad / sevens   */
        char raw[160];                                 /* pre-built JSON (stats) */
    };
} event_t;

typedef enum { ST_IDLE, ST_PLAYING, ST_RESULTS } game_state_t;  /* lead-in is part of PLAYING */

/* Shared snapshot: judge + game write, host/monitor/cloud read. Guarded by a
 * mutex (priority inheritance, L7). Readers copy it out and let go. */
typedef struct {
    game_state_t state;
    int16_t  offset_ms;
    uint32_t score;
} snapshot_t;

/* ---------- Handles created in app_main ---------- */
extern QueueHandle_t     g_judge_q;   /* pad ISR + sequencer -> judge   */
extern QueueHandle_t     g_cmd_q;     /* host_rx, button, seq -> game   */
extern QueueHandle_t     g_event_q;   /* everyone -> host_tx            */
extern QueueHandle_t     g_peer_q;    /* game, judge, monitor -> peer_tx */
extern SemaphoreHandle_t g_snap_mtx;
extern snapshot_t        g_snap;
extern EventGroupHandle_t g_alive;    /* watchdog check-in bits (L12)   */
#define ALIVE_SEQ   (1 << 0)
#define ALIVE_JUDGE (1 << 1)
#define ALIVE_GAME  (1 << 2)
#define ALIVE_TX    (1 << 3)
#define ALIVE_ALL   (ALIVE_SEQ | ALIVE_JUDGE | ALIVE_GAME | ALIVE_TX)
#define PEER_UP     (1 << 5)     /* other board heard in the last 3 s          */
#define PEER_READY  (1 << 6)     /* start signal: UART2 driver installed (L12) */
#define LINK_READY  (1 << 7)     /* start signal: UART driver installed (L12) */
/* PEER_* are NOT in ALIVE_ALL: losing the other board must never reset ours. */

extern volatile uint32_t g_drops_rt;  /* events dropped by RT tasks (by design) */
extern volatile uint32_t g_drops_hit; /* pad hits lost: must stay 0 (prove it)  */

/* Real-time tasks never block on the host: post with zero timeout and count
 * the drop if the queue is full. */
static inline void post_event(const event_t *e)
{
    if (xQueueSend(g_event_q, e, 0) != pdTRUE) g_drops_rt++;
}

/* Same rule for the other board: zero timeout, count the drop, never wait. */
static inline void post_peer(const peer_msg_t *m)
{
    if (xQueueSend(g_peer_q, m, 0) != pdTRUE) g_drops_rt++;
}

/* Task entry points */
void seq_task(void *arg);
void judge_task(void *arg);
void game_task(void *arg);
void host_rx_task(void *arg);
void host_tx_task(void *arg);
void peer_rx_task(void *arg);
void peer_tx_task(void *arg);
void monitor_task(void *arg);
void cloud_task(void *arg);
void cloud_push_result(uint32_t score, uint8_t acc_pct);
