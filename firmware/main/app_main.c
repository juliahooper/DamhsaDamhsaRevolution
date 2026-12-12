/*
 * app_main.c - creates the queues, then the tasks, then gets out of the way.
 *
 *  core 1 (real-time)                    core 0 (comms)
 *  ------------------                    --------------
 *  seq    prio 20  <- beat timer ISR     host_rx  prio 7  <- UART
 *  judge  prio 18  <- pad ISR, seq       host_tx  prio 6  -> UART
 *  game   prio 14  <- commands           monitor  prio 3  (1 Hz, watchdog)
 *                                        cloud    prio 2  (optional MQTT)
 *                                        peer_rx  prio 8  <- UART2 (other board)
 *                                        peer_tx  prio 5  -> UART2
 */
#include "app.h"
#include "monitor.h"
#include "driver/gpio.h"

QueueHandle_t      g_judge_q, g_cmd_q, g_event_q, g_peer_q;
SemaphoreHandle_t  g_snap_mtx;
snapshot_t         g_snap;
EventGroupHandle_t g_alive;
volatile uint32_t  g_drops_rt, g_drops_hit;

void app_main(void)
{
    /* Queues first, so no task can ever post to a NULL handle (L12 start-up races). */
    g_judge_q  = xQueueCreate(32, sizeof(jq_msg_t));   /* 4 pads x burst + ticks */
    g_cmd_q    = xQueueCreate(16, sizeof(cmd_t));      /* + peer scores, up to ~10/s */
    g_peer_q   = xQueueCreate(8,  sizeof(peer_msg_t)); /* to the other board */
    g_event_q  = xQueueCreate(32, sizeof(event_t));    /* ~1 s of worst-case events */
    g_snap_mtx = xSemaphoreCreateMutex();               /* mutex = priority inheritance */
    g_alive    = xEventGroupCreate();
    configASSERT(g_judge_q && g_cmd_q && g_event_q && g_peer_q && g_snap_mtx && g_alive);

    gpio_set_direction(PIN_HEARTBEAT, GPIO_MODE_INPUT_OUTPUT);  /* readable for toggling */

    /*                      function      name      stack  arg   priority       handle core */
    xTaskCreatePinnedToCore(seq_task,     "seq",     3072, NULL, PRIO_SEQ,      NULL, CORE_RT);
    xTaskCreatePinnedToCore(judge_task,   "judge",   3072, NULL, PRIO_JUDGE,    NULL, CORE_RT);
    xTaskCreatePinnedToCore(game_task,    "game",    3072, NULL, PRIO_GAME,     NULL, CORE_RT);
    xTaskCreatePinnedToCore(host_rx_task, "host_rx", 3072, NULL, PRIO_HOST_RX,  NULL, CORE_COMMS);
    xTaskCreatePinnedToCore(host_tx_task, "host_tx", 3072, NULL, PRIO_HOST_TX,  NULL, CORE_COMMS);
    xTaskCreatePinnedToCore(monitor_task, "monitor", 4096, NULL, PRIO_MONITOR,  NULL, CORE_COMMS);
    /* Two-player link: core 0 with the other comms, NOT in the watchdog set. */
    xTaskCreatePinnedToCore(peer_rx_task, "peer_rx", 3072, NULL, PRIO_PEER_RX,  NULL, CORE_COMMS);
    xTaskCreatePinnedToCore(peer_tx_task, "peer_tx", 3072, NULL, PRIO_PEER_TX,  NULL, CORE_COMMS);
#if CLOUD_ENABLED
    xTaskCreatePinnedToCore(cloud_task,   "cloud",   6144, NULL, PRIO_CLOUD,    NULL, CORE_COMMS);
#endif
    monitor_start_burners();                            /* idle until "stress" */
    /* app_main returns: its task is deleted, ours keep running (L12). */
}
