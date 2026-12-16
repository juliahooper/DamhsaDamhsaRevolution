/*
 * host_link.c - USB serial to the web UI. Both tasks live on core 0 at low
 * priority. The real-time tasks never touch the UART: they only drop events
 * into g_event_q. So a slow, busy or unplugged host cannot delay the game.
 */
#include <string.h>
#include "app.h"
#include "protocol.h"
#include "host_link.h"
#include "driver/uart.h"
#include "esp_timer.h"

#define UART           UART_NUM_0     /* the Firebeetle's USB-serial chip */
#define HOST_BAUD      115200
#define HOST_LINE_MAX  PROTO_LINE_MAX

volatile uint32_t g_rx_good, g_rx_bad;

/* host_rx (prio 7, core 0): bytes from the page -> frames -> commands on g_cmd_q.
 * A bad frame is dropped (the page retries); a good frame with a bad command,
 * or one the game has no room for, gets an err ack straight away. */
void host_rx_task(void *arg)
{
    (void)arg;
    uart_config_t uart_cfg = {
        .baud_rate = HOST_BAUD, .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT,
    };
    /* 1 KB rx buffer, 2 KB tx buffer: uart_write_bytes copies and returns. */
    ESP_ERROR_CHECK(uart_driver_install(UART, 1024, 2048, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART, &uart_cfg));
    xEventGroupSetBits(g_alive, LINK_READY);          /* tx task may start now */

    static line_rx_t frame_rx;                        /* framing state (protocol.c) */
    uint8_t rx_bytes[64];

    for (;;) {
        /* Block for 1 byte, then take whatever else is waiting (L15 pattern). */
        int n_bytes = uart_read_bytes(UART, rx_bytes, 1, portMAX_DELAY);
        size_t n_waiting = 0;
        uart_get_buffered_data_len(UART, &n_waiting);
        if (n_waiting) {
            size_t room = sizeof rx_bytes - 1;
            n_bytes += uart_read_bytes(UART, rx_bytes + 1, n_waiting < room ? n_waiting : room, 0);
        }

        for (int i = 0; i < n_bytes; i++) {
            line_result_t frame_status = line_rx_push(&frame_rx, rx_bytes[i]);
            if (frame_status == LINE_NONE) continue;  /* still inside a frame */
            cmd_t cmd = { 0 };
            proto_result_t decoded = (frame_status == LINE_TOO_LONG)
                                   ? PROTO_BAD_FRAME : proto_decode_cmd(frame_rx.buf, &cmd);
            if (decoded == PROTO_BAD_FRAME) {
                g_rx_bad++;                           /* drop it; host retries */
                continue;
            }
            g_rx_good++;
            if (decoded == PROTO_BAD_CMD || xQueueSend(g_cmd_q, &cmd, 0) != pdTRUE) {
                event_t err_ack = { .type = EV_ACK, .t_ms = esp_timer_get_time() / 1000,
                                    .ack = { cmd.id, false,
                                             decoded == PROTO_BAD_CMD ? "unknown" : "busy" } };
                post_event(&err_ack);
            }
        }
    }
}

/* host_tx (prio 6, core 0): events from g_event_q -> JSON frames -> UART.
 * The 500 ms timeout keeps the watchdog check-in going when nothing happens. */
void host_tx_task(void *arg)
{
    (void)arg;
    static char line_out[HOST_LINE_MAX + 64];
    uint32_t tx_seq = 0;                              /* "q" in every frame: the page spots gaps */
    event_t event;
    /* Startup race (L12): don't write until the rx task has installed the driver. */
    xEventGroupWaitBits(g_alive, LINK_READY, pdFALSE, pdTRUE, portMAX_DELAY);
    for (;;) {
        if (xQueueReceive(g_event_q, &event, pdMS_TO_TICKS(500)) == pdTRUE) {
            size_t line_len = proto_encode_event(&event, ++tx_seq, line_out, sizeof line_out);
            if (line_len) uart_write_bytes(UART, line_out, line_len);
        }
        xEventGroupSetBits(g_alive, ALIVE_TX);
    }
}
