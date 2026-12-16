/*
 * app_main.c - creates the queues, then the tasks, then gets out of the way.
 *
 *  core 1 (real-time)                    core 0 (comms)
 *  ------------------                    --------------
 *  seq    prio 20  <- beat timer ISR     host_rx  prio 7  <- UART
 *  judge  prio 18  <- pad ISR, seq       host_tx  prio 6  -> UART
 *  game   prio 14  <- commands           monitor  prio 3  (1 Hz, watchdog)
 *                                        peer_rx  prio 8  <- UART2 (other board)
 *                                        peer_tx  prio 5  -> UART2
 */
#include "app.h"
#include "monitor.h"
#include "driver/gpio.h"

/* Definitions of the shared handles and counters declared extern in app.h. */
QueueHandle_t      g_judge_q, g_cmd_q, g_event_q, g_peer_q;
SemaphoreHandle_t  g_snap_mtx;
snapshot_t         g_snap;
EventGroupHandle_t g_alive;
volatile uint32_t  g_drops_rt, g_drops_hit;

/* Stack sizes in bytes (ESP-IDF counts stacks in bytes, not words). Each one is
 * checked at run time: the monitor reports the high-water marks in "stats". */
#define STACK_DEFAULT  3072
#define STACK_MONITOR  4096   /* snprintf of the stats JSON + uxTaskGetSystemState */

/* Create one task pinned to a core. A task that cannot be created (out of heap)
 * is a build/configuration error, not something to run without: stop at once
 * with a clear assert instead of running with a piece of the system missing. */
static void create_pinned_task(TaskFunction_t entry, const char *name, uint32_t stack_bytes,
                               UBaseType_t priority, BaseType_t core)
{
    BaseType_t created = xTaskCreatePinnedToCore(entry, name, stack_bytes, NULL, priority, NULL, core);
    configASSERT(created == pdPASS);
}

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

    /* INPUT_OUTPUT so the monitor can read the pin back to toggle the heartbeat LED. */
    ESP_ERROR_CHECK(gpio_set_direction(PIN_HEARTBEAT, GPIO_MODE_INPUT_OUTPUT));

    /*                 entry         name       stack          priority      core */
    create_pinned_task(seq_task,     "seq",     STACK_DEFAULT, PRIO_SEQ,     CORE_RT);
    create_pinned_task(judge_task,   "judge",   STACK_DEFAULT, PRIO_JUDGE,   CORE_RT);
    create_pinned_task(game_task,    "game",    STACK_DEFAULT, PRIO_GAME,    CORE_RT);
    create_pinned_task(host_rx_task, "host_rx", STACK_DEFAULT, PRIO_HOST_RX, CORE_COMMS);
    create_pinned_task(host_tx_task, "host_tx", STACK_DEFAULT, PRIO_HOST_TX, CORE_COMMS);
    create_pinned_task(monitor_task, "monitor", STACK_MONITOR, PRIO_MONITOR, CORE_COMMS);
    /* Two-player link: core 0 with the other comms, NOT in the watchdog set. */
    create_pinned_task(peer_rx_task, "peer_rx", STACK_DEFAULT, PRIO_PEER_RX, CORE_COMMS);
    create_pinned_task(peer_tx_task, "peer_tx", STACK_DEFAULT, PRIO_PEER_TX, CORE_COMMS);
    monitor_start_burners();                            /* idle until "stress" */
    /* app_main returns: its task is deleted, ours keep running (L12). */
}
