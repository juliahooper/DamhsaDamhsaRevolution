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
gcc -Itest/stub -Imain test/test_protocol.c main/protocol.c main/dance_reel1.c -o t && ./t
gcc -Wall -Itest/stub -Imain test/test_peer.c main/protocol.c main/dance_reel1.c main/battle.c -o tp && ./tp
gcc -Wall -Itest/stub -Imain test/test_dance.c main/dance_reel1.c main/score.c -o td && ./td
```
`test_dance` checks the spec's timing table, the chart, the rating windows and the
streaks. `test_peer` checks the protocol messages (round trips, corrupted, split and
garbage frames, validation) and `battle_winner()`. Both print `ALL PASS`; exit code = failures.

## The dance (DANCE_SPEC v1)
The laptop page plays `Reel 1 - Dean Crouch.mp3`; the board keeps time and judges.
Time is counted in slots ("1 e & a", 263.15 ms): a step at slot `s` is due at
`T0 + ANCHOR_US + s * SLOT_US + offset`, where T0 is the board's time for MP3 position 0.
- `start` -> the board picks T0 = now + 1 s and sends `{"t":"go","t0":...,"slot_us":...,"anchor_us":...,"off":...}`.
  The page starts the MP3 so position 0 plays at device time `t0` (or seeks if late).
- Scoring: Perfect <=45 ms (3), Good <=90 ms (2), OK <=135 ms (1), else Miss. `hit` events carry
  `j` (P/G/O/S) and `dt` for the engineer panel; the main screen should not show per-step ratings.
- `popup` events (`k`: `great`, `bad`, `sevens`): the page owns the words (`POPUP_TEXT`).
- `end`: `score, p, g, o, m, acc`. Hearing delay: `{"cmd":"set","key":"offset_ms","val":50}`.
- Every timing and scoring number is in one block in `main/app.h`; the steps are in `main/dance_reel1.c`.
- The start button still starts a round (no music), so the game runs without a laptop.

## Two-player ("Feis Battle")
Both boards run the identical build. Wire them with 3 wires (crossed over):
```
board A  GPIO22 [SCL] (TX) ---> GPIO35 (RX)  board B
board A  GPIO35 (RX)      <--- GPIO22 [SCL] (TX)  board B
         GND ---------------------- GND
```
When the boards hear each other (`PEER_UP`), pressing start on either board starts
both: the leader sends T0 (MP3 position 0) and both boards judge against that same
moment, so one page plays the MP3 once for both. Each board judges its own dancer;
they swap scores and both show win/lose/draw on the strip (green/red/white) + a jingle. Pull the cable:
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
| beat_clock.c | gptimer slot ISR -> task notification | L6, L8 |
| sequencer.c | slot clock, cue strip, end of dance (prio 20) | L5, L8 |
| judge.c | matches landings to steps, sevens, active object (prio 18) | L7, L10 |
| score.c | rating windows, points, streaks: pure, host-tested | L9, L18 |
| game.c | state machine + commands (prio 14) | L9, L15 |
| audio_leds.c | LEDC PWM buzzer tones + WS2812B cue strip on RMT (`strip_test/` checks a strip on its own) | L8, L11, L13, L14 |
| dance.h, dance_reel1.c | the steps and sevens as const data in flash | L4, L9 |
| protocol.c | line framing, CRC-16, ack/retry | L15 |
| host_link.c | UART rx/tx tasks on core 0 | L15 |
| peer_link.c | UART2 to the other board, ack/retry, heartbeat (prio 8/5, core 0) | L11, L12, L15 |
| battle.c | who won: pure function, host-tested | L9, L18 |
| monitor.c | watchdog supervisor, stats, stress test | L2, L8, L12 |
| cloud.c | optional MQTT leaderboard + ring buffer | L9, L16 |
