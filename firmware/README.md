# Damhsa Damhsa Revolution — firmware

Irish-dancing rhythm game for the Firebeetle ESP32 (ESP-IDF + FreeRTOS, C).

## Build and flash
```
idf.py set-target esp32
idf.py build flash        # then CLOSE idf.py monitor: the web UI needs the port
idf.py size               # flash + RAM numbers for the resource slide
```
For the optional MQTT leaderboard: copy `main/secrets.example.h` to `main/secrets.h`,
fill it in, and set `CLOUD_ENABLED 1` in `main/app.h`.

## Host test (no board)
```
gcc -Itest/stub -Imain test/test_protocol.c main/protocol.c main/songs.c -o t && ./t
gcc -Wall -Itest/stub -Imain test/test_peer.c main/protocol.c main/songs.c main/battle.c -o tp && ./tp
```
`test_peer` checks the two-player messages (round trips, corrupted, split and garbage
frames, validation) and `battle_winner()`. It prints `ALL PASS`; exit code = failures.

## Two-player ("Feis Battle")
Both boards run the identical build. Wire them with 3 wires (crossed over):
```
board A  GPIO22 [SCL] (TX) ---> GPIO35 (RX)  board B
board A  GPIO35 (RX)      <--- GPIO22 [SCL] (TX)  board B
         GND ---------------------- GND
```
When the boards hear each other (`PEER_UP`), pressing start on either board starts
both: the first count-in click lands on both 300 ms later. Whoever pressed start
plays the melody; the other plays only the clicks. Each board judges its own dancer;
they swap scores and both show win/lose/draw on the LEDs + a jingle. Pull the cable:
`PEER_LOST` fault, each board carries on solo. Host command `{"cmd":"mode","players":1}`
forces solo; new events: `peer` (`up`, `good`, `bad`) and `battle` (`me`, `them`, `res`).
Tune `PEER_RX_FIXED_US` in `app.h` from a logic-analyser capture of both boards' GPIO23.

## Web UI
```
cd ../web && python -m http.server 8000     # open http://localhost:8000 in Chrome/Edge
```

## Modules
| File | Job | Lecture |
|---|---|---|
| app.h | pins, priorities, message types | L5, L10 |
| app_main.c | create queues, then tasks | L5, L12 |
| pads.c | foil pads: pull-up, falling-edge ISR, debounce | L6, L11 |
| beat_clock.c | gptimer beat ISR -> task notification | L6, L8 |
| sequencer.c | song, buzzer, cue LEDs (prio 20) | L5, L8 |
| judge.c | scoring, active object (prio 18) | L7, L10 |
| game.c | state machine + commands (prio 14) | L9, L15 |
| audio_leds.c | LEDC PWM buzzer + LEDs | L11, L13 |
| songs.c | const tunes + charts in flash | L4, L9 |
| protocol.c | line framing, CRC-16, ack/retry | L15 |
| host_link.c | UART rx/tx tasks on core 0 | L15 |
| peer_link.c | UART2 to the other board, ack/retry, heartbeat (prio 8/5, core 0) | L11, L12, L15 |
| battle.c | who won: pure function, host-tested | L9, L18 |
| monitor.c | watchdog supervisor, stats, stress test | L2, L8, L12 |
| cloud.c | optional MQTT leaderboard + ring buffer | L9, L16 |
