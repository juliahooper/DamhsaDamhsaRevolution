#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Board-to-board link on UART2 (two-player). Tasks peer_rx/peer_tx are in app.h. */
extern volatile uint32_t g_peer_good, g_peer_bad;   /* link health counters (L2, L15) */
bool peer_is_up(void);        /* heard the other board in the last 3 s? */
void peer_link_tick(void);    /* call at 1 Hz (monitor): send heartbeat, check timeout */
