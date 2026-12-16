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
gcc -Itest/stub -Imain test/test_protocol.c main/protocol.c main/dance_cooleys.c -o t && ./t
gcc -Wall -Itest/stub -Imain test/test_peer.c main/protocol.c main/dance_cooleys.c main/battle.c -o tp && ./tp
gcc -Wall -Itest/stub -Imain test/test_dance.c main/dance_cooleys.c main/score.c -o td && ./td
```
`test_dance` checks the timing table, the chart (sorted, fits `DANCE_MAX_STEPS`, every
step inside the music), the rating windows and the streaks. `test_peer` checks the
protocol messages (round trips, corrupted, split and garbage frames, validation) and
`battle_winner()`. `test_protocol` checks the CRC and the basic encode/decode.
All three print `ALL PASS`; exit code = failures.

## The dance (DANCE_SPEC v1)
The laptop page plays `web/audio/cooleys.mp3`: a Cooley's Reel backing track, exactly
140 BPM, 276.0 s long. The board keeps time and judges.

**Counting.** One count = one bar = 4 beats (1.714 s), so the "1 e & a" slots are the four
beats of the bar: one slot = one beat = 60 / 140 s = 428 571 µs (`SLOT_US`).
The MP3 opens with a one-bar click (0.000, 0.429, 0.858, 1.286 s). Count 1 is the band's
first downbeat, the bar after the clicks, at 1.715 s (`ANCHOR_US`). The band plays 8 bars
before the dance: the first step is on count 9 (15.43 s) and the last on count 40, 100
steps in all. The two sevens are counts 17-18 and 21-22. The page shows "5, 6, 7, 8" on the
4 beats of the count before the first step (count 8).

**Shorter intro.** The game doesn't play the click bar or the first 4 bars: the music starts
at count 5 (`PLAY_FROM_US`, 8.572 s into the MP3), so the dancer hears 4 bars of the band
and the first step comes 7.6 s after start. The steps don't move, so they stay in phrase.

A step at slot `s = (count - 1) * 4 + sub` (sub 0..3 = "1", "e", "&", "a") is due at
`T0 + ANCHOR_US + s * SLOT_US + offset`, where T0 is the board's time for MP3 position 0.
- `start` -> the music will start in `START_LEAD_MS` (0.7 s), from `PLAY_FROM_US`, so the board
  picks T0 = now + 0.7 s - `PLAY_FROM_US` (in the past) and sends
  `{"t":"go","t0":...,"from":...,"slot_us":...,"anchor_us":...,"off":...,"speed":...,"first":...}`.
  The page plays the MP3 from `from` µs at device time `t0 + from` (or joins part-way if late).
  `first` is the slot of the first step; the page times the count-in bar before it from `t0`.
- The board's slot clock starts on the first slot still to come (slot 15, just before the
  music), so every step's cue reaches the screen in time.
- `beat` events go out on every slot from count 1: `{"t":"beat","n":count,"b":0..3}`.
  The page pulses on each one and accents `b = 0`, the "1" of each count.
- The dance ends 1 count after the last step.
- Scoring: Perfect <=45 ms (3), Good <=90 ms (2), OK <=135 ms (1), else Miss. `hit` events carry
  `j` (P/G/O/S) and `dt` for the engineer panel; the main screen should not show per-step ratings.
- `popup` events (`k`: `great`, `bad`, `sevens`): the page owns the words (`POPUP_TEXT`).
- `end`: `score, p, g, o, m, acc, why` (`why`: `done` = song ended, `stop` = stopped part-way; totals and accuracy cover the steps danced, and stopped rounds are not sent to the leaderboard). Hearing delay: `{"cmd":"set","key":"offset_ms","val":50}`.
- Every timing and scoring number is in one block in `main/app.h`; the steps are in `main/dance_cooleys.c`.
- The squares and their colours (screen lanes and cue strip): LB left back = blue, LF left front = pink,
  RF right front = purple, RB right back = yellow (`SQUARE_RGB` in `audio_leds.c`, `LANES` in `web/js/highway.js`).
- LED strip: in a round with the web page it shows the colour of the next square, one beat ahead. With no
  laptop it is a small copy of the screen: each step slides towards the wired end and flashes there at the
  moment to step. About 4 beats show; sizes are `STRIP_*` in `app.h`.
- A miss is called as soon as the step's window closes (135 ms after it was due), not on the next beat.
- The start button also starts a round. If no web page has connected since the board was switched on,
  the speaker clicks every beat instead of the music: high on the "1" of each count and on the 4 beats
  before the first step. The hearing delay is then 0, as the speaker has none. In a battle the
  board that started the round tells the other one which way to run (`nolap` in `pstart`).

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
| audio_leds.c | LEDC PWM speaker: beat clicks, streak tones, jingles + WS2812B cue strip on RMT (`strip_test/` checks a strip on its own) | L8, L11, L13, L14 |
| dance.h, dance_cooleys.c | the steps and sevens as const data in flash | L4, L9 |
| protocol.c | line framing, CRC-16, ack/retry | L15 |
| host_link.c | UART rx/tx tasks on core 0 | L15 |
| peer_link.c | UART2 to the other board, ack/retry, heartbeat (prio 8/5, core 0) | L11, L12, L15 |
| battle.c | who won: pure function, host-tested | L9, L18 |
| monitor.c | watchdog supervisor, stats, stress test | L2, L8, L12 |
| cloud.c | optional MQTT leaderboard + ring buffer | L9, L16 |
