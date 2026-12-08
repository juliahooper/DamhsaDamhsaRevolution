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
enum { Z_LH = 0, Z_LT = 1, Z_RT = 2, Z_RH = 3 };   /* left heel/toe, right toe/heel */
#define PAD_PINS       { 25, 26, 27, 13 }          /* [D2 D3 D4 D7] foil pads, pull-up */
#define LED_PINS       { 16, 17, 4, 5 }            /* [DI LRCK DO D8] LEDs via 220R */
#define PIN_BUZZER     14                          /* [BCLK] passive buzzer, LEDC PWM */
#define PIN_BUTTON     21                          /* [SDA]  kit push button = start/stop */
#define PIN_HEARTBEAT  2                           /* [D9] on-board LED */
#define PIN_PROBE_ISR  18                          /* [SCK]  scope: high while pad ISR runs */
#define PIN_PROBE_JUDGE 19                         /* [MISO] scope: pulse when judgement done */
#define PIN_PROBE_BEAT 23                          /* [MOSI] scope: toggles every beat tick */

/* ---------- Task priorities (higher number = more urgent, L5) ----------
 * Deadline-monotonic: shortest deadline gets the highest priority (L8). */
#define PRIO_SEQ       20   /* buzzer + cue LEDs, deadline 2 ms (audible)   */
#define PRIO_JUDGE     18   /* score a step, deadline 10 ms (feels instant) */
#define PRIO_GAME      14   /* commands + state machine, deadline 50 ms     */
#define PRIO_HOST_RX    7   /* soft real-time from here down                */
#define PRIO_HOST_TX    6
#define PRIO_MONITOR    3
#define PRIO_CLOUD      2
#define PRIO_BURNER    10   /* stress test only: above comms, below RT      */

#define CLOUD_ENABLED 0    /* 1 = MQTT leaderboard (needs secrets.h) */

#define CORE_RT    1        /* real-time work on core 1 ...                 */
#define CORE_COMMS 0        /* ... USB, Wi-Fi, MQTT on core 0 (spec stretch) */

/* ---------- Timing ---------- */
#define DEBOUNCE_US        40000   /* pad must be steady for 40 ms before a new press (L6) */
#define WIN_PERFECT_US     50000   /* +-50 ms  -> Ar fheabhas                 */
#define STAMP_US           30000   /* heel + toe within 30 ms = stamp bonus   */
#define COUNTDOWN_BEATS        4
#define SLOWDOWN               4   /* practice speed: 1 = normal, 2 = half, 4 = quarter */
#if SLOWDOWN > 1
#define WIN_GOOD_US       300000   /* practice: +-300 ms -> Go maith          */
#else
#define WIN_GOOD_US       120000   /* normal:   +-120 ms -> Go maith          */
#endif

/* ---------- Messages into the judge (one queue = active object, L10) ---------- */
typedef enum { JQ_HIT, JQ_TICK, JQ_START, JQ_END } jq_type_t;
typedef struct {
    jq_type_t type;
    uint8_t   zone;      /* JQ_HIT                                  */
    int64_t   t_us;      /* HIT: ISR timestamp, START: time of sub 0 */
    uint32_t  period_us; /* JQ_START                                */
    int32_t   offset_us; /* JQ_START: calibration offset            */
    uint8_t   song;      /* JQ_START                                */
} jq_msg_t;

/* ---------- Commands into the game task (host, button, sequencer) ---------- */
typedef enum { CMD_HELLO, CMD_START, CMD_STOP, CMD_SET_BPM, CMD_SET_OFFSET,
               CMD_STRESS, CMD_SONG_DONE } cmd_type_t;
typedef struct {
    cmd_type_t type;
    int32_t    arg;      /* song index, bpm, offset in ms, on/off */
    uint16_t   id;       /* host's id, echoed in the ack; 0 = local */
} cmd_t;

/* ---------- Events out to the host (tagged union, L10) ---------- */
typedef enum { EV_ACK, EV_STATE, EV_BEAT, EV_CUE, EV_HIT, EV_MISS,
               EV_END, EV_FAULT, EV_RAW } ev_type_t;
typedef struct {
    ev_type_t type;
    uint32_t  t_ms;                                    /* device time */
    union {
        struct { uint16_t id; bool ok; const char *err; } ack;
        struct { uint8_t state, song; uint16_t bpm; int16_t offset_ms; } state;
        struct { int16_t n; } beat;
        struct { uint8_t mask; uint32_t due_ms; } cue;
        struct { uint8_t zone; char j; int16_t dt_ms; uint32_t score;
                 uint16_t combo; bool stamp; } hit;
        struct { uint8_t zone; } miss;
        struct { uint32_t score; uint16_t perfect, good, miss, max_combo;
                 uint8_t acc_pct; } end;
        struct { const char *code; uint8_t zone; } fault;
        char raw[160];                                 /* pre-built JSON (stats) */
    };
} event_t;

typedef enum { ST_IDLE, ST_PLAYING, ST_RESULTS } game_state_t;  /* count-in is part of PLAYING */

/* Shared snapshot: judge + game write, host/monitor/cloud read. Guarded by a
 * mutex (priority inheritance, L7). Readers copy it out and let go. */
typedef struct {
    game_state_t state;
    uint8_t  song;
    uint16_t bpm;
    int16_t  offset_ms;
    uint32_t score;
    uint16_t combo;
} snapshot_t;

/* ---------- Handles created in app_main ---------- */
extern QueueHandle_t     g_judge_q;   /* pad ISR + sequencer -> judge   */
extern QueueHandle_t     g_cmd_q;     /* host_rx, button, seq -> game   */
extern QueueHandle_t     g_event_q;   /* everyone -> host_tx            */
extern SemaphoreHandle_t g_snap_mtx;
extern snapshot_t        g_snap;
extern EventGroupHandle_t g_alive;    /* watchdog check-in bits (L12)   */
#define ALIVE_SEQ   (1 << 0)
#define ALIVE_JUDGE (1 << 1)
#define ALIVE_GAME  (1 << 2)
#define ALIVE_TX    (1 << 3)
#define ALIVE_ALL   (ALIVE_SEQ | ALIVE_JUDGE | ALIVE_GAME | ALIVE_TX)
#define LINK_READY  (1 << 7)     /* start signal: UART driver installed (L12) */

extern volatile uint32_t g_drops_rt;  /* events dropped by RT tasks (by design) */
extern volatile uint32_t g_drops_hit; /* pad hits lost: must stay 0 (prove it)  */

/* Real-time tasks never block on the host: post with zero timeout and count
 * the drop if the queue is full. */
static inline void post_event(const event_t *e)
{
    if (xQueueSend(g_event_q, e, 0) != pdTRUE) g_drops_rt++;
}

/* Task entry points */
void seq_task(void *arg);
void judge_task(void *arg);
void game_task(void *arg);
void host_rx_task(void *arg);
void host_tx_task(void *arg);
void monitor_task(void *arg);
void cloud_task(void *arg);
void cloud_push_result(uint32_t score, uint8_t acc_pct);
