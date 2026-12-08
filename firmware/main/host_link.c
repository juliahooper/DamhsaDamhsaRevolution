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

#define UART           UART_NUM_0     /* the Firebeetle's USB-serial chip */
#define HOST_LINE_MAX  160

volatile uint32_t g_rx_good, g_rx_bad;

void host_rx_task(void *arg)
{
    uart_config_t cfg = {
        .baud_rate = 115200, .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT,
    };
    /* 1 KB rx buffer, 2 KB tx buffer: uart_write_bytes copies and returns. */
    ESP_ERROR_CHECK(uart_driver_install(UART, 1024, 2048, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART, &cfg));
    xEventGroupSetBits(g_alive, LINK_READY);          /* tx task may start now */

    char line[HOST_LINE_MAX];
    size_t len = 0;
    bool overflow = false;
    uint8_t buf[64];

    for (;;) {
        /* Block for 1 byte, then take whatever else is waiting (L15 pattern). */
        int n = uart_read_bytes(UART, buf, 1, portMAX_DELAY);
        size_t more = 0;
        uart_get_buffered_data_len(UART, &more);
        if (more) n += uart_read_bytes(UART, buf + 1, more < sizeof buf - 1 ? more : sizeof buf - 1, 0);

        for (int i = 0; i < n; i++) {
            char ch = buf[i];
            if (ch == '\r') continue;
            if (ch != '\n') {                         /* still inside a frame */
                if (len < HOST_LINE_MAX - 1) line[len++] = ch;
                else overflow = true;                 /* too long: junk this frame */
                continue;
            }
            line[len] = 0;                            /* end of frame */
            cmd_t c;
            proto_result_t r = overflow ? PROTO_BAD_FRAME : proto_decode_cmd(line, &c);
            if (r == PROTO_BAD_FRAME) {
                g_rx_bad++;                           /* drop it; host retries */
            } else {
                g_rx_good++;
                if (r == PROTO_BAD_CMD || xQueueSend(g_cmd_q, &c, 0) != pdTRUE) {
                    event_t e = { .type = EV_ACK, .ack = { c.id, false,
                                  r == PROTO_BAD_CMD ? "unknown" : "busy" } };
                    post_event(&e);
                }
            }
            len = 0;
            overflow = false;
        }
    }
}

void host_tx_task(void *arg)
{
    static char out[HOST_LINE_MAX + 64];
    uint32_t seq = 0;
    event_t e;
    /* Startup race (L12): don't write until the rx task has installed the driver. */
    xEventGroupWaitBits(g_alive, LINK_READY, pdFALSE, pdTRUE, portMAX_DELAY);
    for (;;) {
        if (xQueueReceive(g_event_q, &e, pdMS_TO_TICKS(500)) == pdTRUE) {
            size_t n = proto_encode_event(&e, ++seq, out, sizeof out);
            if (n) uart_write_bytes(UART, out, n);
        }
        xEventGroupSetBits(g_alive, ALIVE_TX);
    }
}
