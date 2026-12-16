/*
 * peer_link.c - the wire to the other board (two-player "Feis Battle").
 *
 * A near copy of host_link.c, on UART2 instead of UART0 (L11), using the same
 * framing, CRC and ack/retry as the host protocol (L15). Both tasks live on
 * core 0 at comms priority. The real-time tasks never touch this UART: they
 * drop messages into g_peer_q with zero timeout (post_peer), and messages from
 * the other board arrive as cmd_t on g_cmd_q, like host commands (L10).
 * So a slow, missing or unplugged peer can never delay our game.
 *
 *    board A  TX (GPIO22) ------> RX (GPIO35)  board B
 *             RX (GPIO35) <------ TX (GPIO22)
 *             GND --------------- GND
 */
#include <string.h>
#include "app.h"
#include "protocol.h"
#include "peer_link.h"
#include "dance.h"
#include "driver/uart.h"
#include "esp_timer.h"

#define UART UART_NUM_2

volatile uint32_t g_peer_good, g_peer_bad;

/* Written by peer_rx, read by peer_tx / monitor, all on core 0. Both are 32 bits
 * or less, so one store is atomic: no lock needed (L7). A 64-bit time would NOT
 * be: a reader could see half an old value and half a new one. */
static volatile uint32_t s_last_rx_ms;    /* last good frame, for the heartbeat timeout */
static volatile uint16_t s_acked_id;      /* latest id the other board acked            */

bool peer_is_up(void) { return xEventGroupGetBits(g_alive) & PEER_UP; }

static uint32_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void heard_from_peer(void)
{
    s_last_rx_ms = now_ms();
    xEventGroupSetBits(g_alive, PEER_UP);
}

/* Turn a good message from the other board into a command for the game task. */
static void on_message(const peer_msg_t *m, int64_t t_rx_us, size_t frame_len)
{
    cmd_t c = { .from_peer = true, .id = m->id };
    switch (m->type) {
    case PM_HELLO:
        return;                                         /* liveness only */
    case PM_ACK:
        s_acked_id = m->id;                             /* tells peer_tx: stop resending */
        c.type = CMD_PEER_ACK;
        c.id = 0;                                       /* an ack is never acked */
        c.ack.id = m->id;
        c.ack.ok = m->ok;
        break;
    case PM_START: {
        /* The leader sent "the music starts in X us", measured just before the
         * first byte left. Our clock: the frame then took frame_len x 10 bits /
         * baud on the wire (L8, L11: ~4 ms for 45 bytes), plus a fixed rx delay.
         * The music starts at PLAY_FROM_US into the MP3, so T0 (MP3 position 0)
         * is that much earlier. Both boards run the same build: same constant. */
        int64_t wire_us = (int64_t)frame_len * 10 * 1000000 / PEER_BAUD;
        c.type = CMD_PEER_START;
        c.start.speed_pct = m->speed_pct;
        c.start.no_laptop = m->no_laptop;
        c.start.t0_us = t_rx_us + m->in_us - wire_us - PEER_RX_FIXED_US - PLAY_FROM_US;
        break;
    }
    case PM_SCORE:
        c.type = CMD_PEER_SCORE;
        c.score = m->score;
        break;
    case PM_END:
        c.type = CMD_PEER_END;
        c.res = m->res;
        break;
    case PM_STOP:
        c.type = CMD_PEER_STOP;
        break;
    }
    /* Never block: if the game's queue is full, drop it. Frames that matter
     * are retried by the other board; a lost score is replaced by the next. */
    if (xQueueSend(g_cmd_q, &c, 0) != pdTRUE) g_peer_bad++;
}

/* peer_rx (prio 8, core 0): bytes from the other board -> frames -> cmd_t on
 * g_cmd_q. Every good frame also counts as a heartbeat. */
void peer_rx_task(void *arg)
{
    (void)arg;
    uart_config_t uart_cfg = {
        .baud_rate = PEER_BAUD, .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT,
    };
    /* 1 KB rx buffer. tx buffer 0: uart_write_bytes puts a frame straight into
     * the 128-byte hardware FIFO, so it starts leaving at once (timing, below). */
    ESP_ERROR_CHECK(uart_driver_install(UART, 1024, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART, &uart_cfg));
    /* GPIO matrix: UART2 can be routed to (almost) any pin (L11). */
    ESP_ERROR_CHECK(uart_set_pin(UART, PIN_PEER_TX, PIN_PEER_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    /* Wake us 1 byte-time after the line goes quiet (default 10): a smaller,
     * steadier delay between a frame arriving and us timestamping it. */
    ESP_ERROR_CHECK(uart_set_rx_timeout(UART, 1));
    xEventGroupSetBits(g_alive, PEER_READY);          /* peer_tx may start now (L12) */

    static line_rx_t frame_rx;                        /* framing state (protocol.c) */
    uint8_t rx_bytes[64];
    for (;;) {
        /* Block for 1 byte, then take whatever else is waiting (same as host_rx). */
        int n_bytes = uart_read_bytes(UART, rx_bytes, 1, portMAX_DELAY);
        size_t n_waiting = 0;
        uart_get_buffered_data_len(UART, &n_waiting);
        if (n_waiting) {
            size_t room = sizeof rx_bytes - 1;
            n_bytes += uart_read_bytes(UART, rx_bytes + 1, n_waiting < room ? n_waiting : room, 0);
        }
        int64_t t_rx_us = esp_timer_get_time();       /* when these bytes reached us */

        for (int i = 0; i < n_bytes; i++) {
            line_result_t frame_status = line_rx_push(&frame_rx, rx_bytes[i]);
            if (frame_status == LINE_NONE) continue;  /* still inside a frame */
            peer_msg_t msg;
            if (frame_status == LINE_TOO_LONG || proto_decode_peer(frame_rx.buf, &msg) != PROTO_OK) {
                g_peer_bad++;                         /* noise, a floating pin, a bad frame */
                continue;
            }
            g_peer_good++;
            heard_from_peer();
            on_message(&msg, t_rx_us, strlen(frame_rx.buf) + 1);   /* +1: the '\n' was on the wire too */
        }
    }
}

/* Encode and write one frame. Returns false if it is not worth sending. */
static bool send_frame(peer_msg_t *m)
{
    static char line_out[PROTO_LINE_MAX];
    if (m->type == PM_START) {
        /* Send the start time as "in X us", measured just before the first byte
         * leaves, so how long the message waited on THIS board doesn't matter.
         * Wait for the line to be idle first so our frame isn't behind another. */
        uart_wait_tx_done(UART, pdMS_TO_TICKS(20));
        int64_t until_music_us = m->t0_us + PLAY_FROM_US - esp_timer_get_time();
        if (until_music_us < 5000) return false;      /* too late to sync: give up */
        m->in_us = until_music_us;
    }
    size_t line_len = proto_encode_peer(m, line_out, sizeof line_out);
    if (line_len) uart_write_bytes(UART, line_out, line_len);
    return line_len > 0;
}

/* peer_tx (prio 5, core 0): sends g_peer_q to the other board. Keeps ONE
 * frame that needs an ack and resends it every PEER_RETRY_MS until acked or
 * PEER_RETRIES runs out (stop-and-wait, L15). */
void peer_tx_task(void *arg)
{
    (void)arg;
    peer_msg_t m, pending;          /* pending = a frame waiting for its ack (L15) */
    bool have_pending = false;
    int resends = 0;
    TickType_t next_retry = 0;

    xEventGroupWaitBits(g_alive, PEER_READY, pdFALSE, pdTRUE, portMAX_DELAY);  /* L12 */
    for (;;) {
        /* Sleep until there is something to send, or until a resend is due. */
        TickType_t wait = portMAX_DELAY;
        if (have_pending) {
            int32_t left = (int32_t)(next_retry - xTaskGetTickCount());
            wait = left > 0 ? (TickType_t)left : 0;
        }
        if (xQueueReceive(g_peer_q, &m, wait) == pdTRUE) {
            bool sent = send_frame(&m);
            if (sent && m.id && m.type != PM_ACK) {   /* needs an ack: keep a copy */
                pending = m;                          /* one slot: the newest wins */
                have_pending = true;
                resends = 0;
                next_retry = xTaskGetTickCount() + pdMS_TO_TICKS(PEER_RETRY_MS);
            }
        }

        if (!have_pending) continue;
        if (s_acked_id == pending.id) {
            have_pending = false;                     /* acked: done */
        } else if ((int32_t)(xTaskGetTickCount() - next_retry) >= 0) {
            /* No ack in 50 ms: resend, the same id so the peer can spot repeats. */
            if (resends++ < PEER_RETRIES && send_frame(&pending))
                next_retry += pdMS_TO_TICKS(PEER_RETRY_MS);
            else
                have_pending = false;                 /* gave up: the game plays solo */
        }
    }
}

/* 1 Hz, from the monitor (the L12 supervisor idea applied to the link). */
void peer_link_tick(void)
{
    peer_msg_t hello = { .type = PM_HELLO };
    post_peer(&hello);

    if (peer_is_up() && now_ms() - s_last_rx_ms > PEER_TIMEOUT_US / 1000) {
        xEventGroupClearBits(g_alive, PEER_UP);       /* play solo from now on */
        event_t f = { .type = EV_FAULT, .t_ms = now_ms(), .fault = { "PEER_LOST", 0 } };
        post_event(&f);
    }
    event_t e = { .type = EV_PEER, .t_ms = now_ms(),
                  .peer = { peer_is_up(), g_peer_good, g_peer_bad } };
    post_event(&e);
}
