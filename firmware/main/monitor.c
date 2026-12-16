/*
 * monitor.c - the supervisor (L12) and the statistics source (L2, L8).
 *
 * Every 250 ms (STUCK_POLL_MS):
 *   - Stuck pad: a pad held closed for PAD_STUCK_MS (4.5 s) is reported as a
 *     fault, once per hold. The page shows "Yellow PAD STUCK. Lift off!".
 * Every second (every 4th wake-up):
 *   1. Watchdog: feed the task watchdog ONLY if every important task checked
 *      in during the last second. One stuck task -> no feed -> reset.
 *   2. Stats: CPU % per task, latency, drops, stack high-water marks -> host.
 *   3. Peer link: heartbeat to the other board, PEER_LOST if it goes quiet.
 *      Losing the peer is a fault we REPORT, never one that resets us.
 *
 * Also owns the stress test: "burner" tasks that waste CPU at a priority above
 * the comms tasks but below the real-time ones, to prove deadlines still hold.
 */
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "monitor.h"
#include "judge.h"
#include "pads.h"
#include "host_link.h"
#include "peer_link.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_rom_sys.h"
#include "driver/gpio.h"

static volatile bool s_stress;

void monitor_set_stress(bool on) { s_stress = on; }

/* Stress-test load: does nothing until "stress" is on, then ~90% busy. */
static void burner_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!s_stress) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        esp_rom_delay_us(9000);                 /* busy-wait 9 ms ...           */
        vTaskDelay(1);                          /* ... rest 1 ms: ~90% load     */
    }
}

/* One burner per core, so both the RT core and the comms core are loaded. */
void monitor_start_burners(void)
{
    BaseType_t created0 = xTaskCreatePinnedToCore(burner_task, "burn0", 2048, NULL, PRIO_BURNER, NULL, 0);
    BaseType_t created1 = xTaskCreatePinnedToCore(burner_task, "burn1", 2048, NULL, PRIO_BURNER, NULL, 1);
    configASSERT(created0 == pdPASS && created1 == pdPASS);
}

/* Send a pre-built JSON object to the host (host_tx adds "q" and "ts"). */

static void post_raw(const char *json)
{
    event_t e = { .type = EV_RAW, .t_ms = esp_timer_get_time() / 1000 };
    strlcpy(e.raw, json, sizeof e.raw);
    post_event(&e);
}

/* Once at boot: why did we last reset? A TASK_WDT here means a task hung. */
static void report_reset_reason(void)
{
    static const char *names[] = { [ESP_RST_POWERON] = "POWERON", [ESP_RST_SW] = "SW",
        [ESP_RST_PANIC] = "PANIC", [ESP_RST_INT_WDT] = "INT_WDT", [ESP_RST_TASK_WDT] = "TASK_WDT",
        [ESP_RST_WDT] = "WDT", [ESP_RST_BROWNOUT] = "BROWNOUT" };
    esp_reset_reason_t reason = esp_reset_reason();
    const char *reason_name = (reason < sizeof names / sizeof names[0] && names[reason]) ? names[reason] : "OTHER";
    char buf[64];
    snprintf(buf, sizeof buf, "{\"t\":\"boot\",\"reset\":\"%s\"}", reason_name);
    post_raw(buf);
}

/* CPU % per task over the last second, from FreeRTOS run-time counters. */
#define MAX_TASKS 20
static void report_cpu(void)
{
    static TaskStatus_t now[MAX_TASKS];
    static struct { TaskHandle_t h; uint32_t rt; } prev[MAX_TASKS];
    static uint32_t prev_total;
    uint32_t total;
    UBaseType_t n = uxTaskGetSystemState(now, MAX_TASKS, &total);
    uint32_t dt = total - prev_total;
    prev_total = total;
    if (dt == 0) return;

    char buf[160];
    int len = snprintf(buf, sizeof buf, "{\"t\":\"cpu\"");
    for (UBaseType_t i = 0; i < n && len < (int)sizeof buf - 24; i++) {
        uint32_t before = 0;
        for (int k = 0; k < MAX_TASKS; k++)
            if (prev[k].h == now[i].xHandle) before = prev[k].rt;
        uint32_t pct = (now[i].ulRunTimeCounter - before) * 100ULL / dt;  /* % of one core */
        if (pct > 0)
            len += snprintf(buf + len, sizeof buf - len, ",\"%s\":%lu",
                            now[i].pcTaskName, (unsigned long)pct);
    }
    for (UBaseType_t i = 0; i < n && i < MAX_TASKS; i++) {
        prev[i].h = now[i].xHandle;
        prev[i].rt = now[i].ulRunTimeCounter;
    }
    snprintf(buf + len, sizeof buf - len, "}");
    post_raw(buf);
}

/* Monitor task (prio 3, core 0): lowest priority, so it only runs when the
 * real work is done. If it starves, the watchdog is not fed: that is the point. */
void monitor_task(void *arg)
{
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));       /* only the monitor feeds the dog */
    report_reset_reason();
    int64_t held_since[N_ZONES] = { 0 };          /* 0 = not pressed at the last look */
    bool    reported[N_ZONES]   = { false };      /* one fault per hold, not one per poll */
    int     polls_this_second = 0;
    TaskHandle_t seq_handle = xTaskGetHandle("seq"), judge_handle = xTaskGetHandle("judge");

    TickType_t last_wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(STUCK_POLL_MS));   /* exactly 4 Hz, no drift */

        /* Stuck pad, on every wake-up so 4.5 s is timed to within one poll
         * (the fault comes 4.5 - 4.75 s after the foot lands). Lifting off
         * resets the timer and re-arms the fault. Judging is not affected:
         * a held pad makes no new presses anyway (pads.c). */
        int64_t now_us = esp_timer_get_time();
        for (int z = 0; z < N_ZONES; z++) {
            if (!pads_is_pressed(z)) { held_since[z] = 0; reported[z] = false; continue; }
            if (held_since[z] == 0) {
                held_since[z] = now_us;                       /* first seen down */
            } else if (!reported[z] && now_us - held_since[z] >= PAD_STUCK_MS * 1000LL) {
                reported[z] = true;
                event_t e = { .type = EV_FAULT, .t_ms = now_us / 1000, .fault = { "PAD_STUCK", z } };
                post_event(&e);
            }
        }

        if (++polls_this_second < 1000 / STUCK_POLL_MS) continue;   /* the rest runs once a second */
        polls_this_second = 0;

        /* 1. Supervisor: did every task check in this second? Read + clear. */
        EventBits_t checked_in = xEventGroupClearBits(g_alive, ALIVE_ALL);   /* returns bits BEFORE clearing */
        if ((checked_in & ALIVE_ALL) == ALIVE_ALL) {
            esp_task_wdt_reset();
            gpio_set_level(PIN_HEARTBEAT, !gpio_get_level(PIN_HEARTBEAT));  /* alive blink */
        } else {
            event_t e = { .type = EV_FAULT, .t_ms = now_us / 1000, .fault = { "TASK_LATE", 0 } };
            post_event(&e);
        }

        /* 2. Statistics. */
        uint32_t lat_avg_us, lat_max_us, n_hits;
        judge_take_latency(&lat_avg_us, &lat_max_us, &n_hits);
        char buf[160];
        snprintf(buf, sizeof buf,
                 "{\"t\":\"stats\",\"lat\":[%lu,%lu,%lu],\"drop\":[%lu,%lu],\"rx\":[%lu,%lu],"
                 "\"hwm\":[%u,%u],\"heap\":%lu,\"stress\":%d}",
                 (unsigned long)lat_avg_us, (unsigned long)lat_max_us, (unsigned long)n_hits,
                 (unsigned long)g_drops_rt, (unsigned long)g_drops_hit,
                 (unsigned long)g_rx_good, (unsigned long)g_rx_bad,
                 uxTaskGetStackHighWaterMark(seq_handle), uxTaskGetStackHighWaterMark(judge_handle),
                 (unsigned long)esp_get_free_heap_size(), s_stress);
        post_raw(buf);
        report_cpu();

        /* 3. Board-to-board link: heartbeat out, PEER_LOST after 3 s of silence,
         *    and a "peer" status event (up, good, bad) for the screen. */
        peer_link_tick();
    }
}
