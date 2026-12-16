idf_component_register(
    SRCS "app_main.c" "pads.c" "beat_clock.c" "audio_leds.c" "dance_cooleys.c" "score.c"
         "sequencer.c" "judge.c" "game.c" "protocol.c" "host_link.c"
         "monitor.c" "cloud.c" "battle.c" "peer_link.c"
    INCLUDE_DIRS "."
    REQUIRES esp_timer esp_driver_gptimer esp_driver_ledc esp_driver_rmt esp_driver_uart
             esp_driver_gpio esp_wifi esp_netif esp_event nvs_flash)
