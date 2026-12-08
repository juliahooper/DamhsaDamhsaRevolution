/*
 * cloud.c - OPTIONAL MQTT leaderboard (spec: optional cloud reporting, L16).
 *
 * Lowest-priority task on core 0. The judge drops each final score into a
 * ring buffer (never blocks). This task publishes them when online. If the
 * network is down, results wait in the buffer; when it's full, the oldest is
 * overwritten (L9 ring buffer, L16 "buffer while offline, drop the oldest").
 */
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "esp_timer.h"

#define RING 16
typedef struct { uint32_t score, t_ms; uint8_t acc; } result_t;
static result_t s_ring[RING];
static uint8_t  s_head, s_count;                     /* head = next write */
static portMUX_TYPE s_ring_mux = portMUX_INITIALIZER_UNLOCKED;  /* judge core 1, cloud core 0 */

void cloud_push_result(uint32_t score, uint8_t acc_pct)
{
    portENTER_CRITICAL(&s_ring_mux);
    s_ring[s_head] = (result_t){ score, esp_timer_get_time() / 1000, acc_pct };
    s_head = (s_head + 1) % RING;
    if (s_count < RING) s_count++;                   /* else: oldest overwritten */
    portEXIT_CRITICAL(&s_ring_mux);
}

static bool ring_peek(result_t *out)
{
    portENTER_CRITICAL(&s_ring_mux);
    bool any = s_count > 0;
    if (any) *out = s_ring[(s_head + RING - s_count) % RING];   /* oldest first */
    portEXIT_CRITICAL(&s_ring_mux);
    return any;
}

static void ring_pop(void)
{
    portENTER_CRITICAL(&s_ring_mux);
    if (s_count) s_count--;
    portEXIT_CRITICAL(&s_ring_mux);
}

#if CLOUD_ENABLED
#include "secrets.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "mqtt_client.h"

#define TOPIC(x) "cs4447/" TEAM "/" x
static esp_mqtt_client_handle_t s_client;
static volatile bool s_online;

static void on_wifi(void *a, esp_event_base_t base, int32_t id, void *data)
{
    if (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)
        esp_wifi_connect();                          /* keep trying, forever */
}

static void on_mqtt(void *a, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t ev = data;
    switch (id) {
    case MQTT_EVENT_CONNECTED:
        s_online = true;
        esp_mqtt_client_publish(s_client, TOPIC("status"), "online", 0, 1, 1);
        esp_mqtt_client_subscribe(s_client, TOPIC("cmd"), 1);   /* again after every reconnect */
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_online = false;
        break;
    case MQTT_EVENT_DATA: {
        /* Data is NOT null-terminated (L16). Copy, validate, queue, return. */
        char msg[16] = { 0 };
        memcpy(msg, ev->data, ev->data_len < 15 ? ev->data_len : 15);
        cmd_t c = { .id = 0 };
        if (!strcmp(msg, "start"))     { c.type = CMD_START; c.arg = 0; }
        else if (!strcmp(msg, "stop")) { c.type = CMD_STOP; }
        else break;                                   /* unknown: ignore */
        xQueueSend(g_cmd_q, &c, 0);
        break;
    }
    default: break;
    }
}

static void wifi_mqtt_start(void)
{
    nvs_flash_init();                                 /* Wi-Fi keeps calibration here */
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&init);
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, NULL);
    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, WIFI_SSID, sizeof cfg.sta.ssid);
    strlcpy((char *)cfg.sta.password, WIFI_PASSWORD, sizeof cfg.sta.password);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
    esp_wifi_start();

    esp_mqtt_client_config_t m = {
        .broker.address.uri = BROKER_URI,
        .session.keepalive = 30,
        .session.last_will = { .topic = TOPIC("status"), .msg = "offline", .qos = 1, .retain = 1 },
    };
    s_client = esp_mqtt_client_init(&m);
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, on_mqtt, NULL);
    esp_mqtt_client_start(s_client);                  /* runs its own task, reconnects itself */
}

void cloud_task(void *arg)
{
    wifi_mqtt_start();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        result_t r;
        while (s_online && ring_peek(&r)) {
            char json[96];
            int n = snprintf(json, sizeof json, "{\"v\":1,\"score\":%lu,\"acc_pct\":%u,\"t_ms\":%lu}",
                             (unsigned long)r.score, r.acc, (unsigned long)r.t_ms);
            /* QoS 1: at least once. Only pop when the client accepted it. */
            if (esp_mqtt_client_publish(s_client, TOPIC("leaderboard"), json, n, 1, 0) < 0) break;
            ring_pop();
        }
    }
}
#else
void cloud_task(void *arg) { vTaskDelete(NULL); }
#endif
