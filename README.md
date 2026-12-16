# Damhsa, Damhsa Revolution

An Irish-dancing rhythm game. You dance on four foil pads on the floor to a Cooley's Reel
backing track (140 BPM). A Firebeetle ESP32 keeps time, judges every step and lights a WS2812B
cue strip. A web page on the laptop plays the music and draws the steps coming down a highway.
Two boards can be wired together for a two-player "Feis Battle".

## How it fits together

```
 foil pads ──► ESP32 board ◄── USB serial (115200) ──► web page (Chrome/Edge)
 start button   timing, judging,                       music, highway, results
                cue strip, speaker
                     ▲
                     └── 3-wire UART ──► second board (two-player)
```

The board does all the timing and scoring. The page only plays the music and shows what the
board reports. With no laptop connected, the board still runs a round: the speaker clicks the
beat and the LED strip shows the steps.

## Repository layout

| Folder | What's in it |
|---|---|
| [firmware/](firmware/) | ESP-IDF + FreeRTOS firmware in C, host tests, and a standalone LED strip test. See [firmware/README.md](firmware/README.md). |
| [web/](web/) | The laptop page: Web Serial link, highway, music, results, engineer panel and a demo mode with pretend boards. See [web/README.md](web/README.md). |
| [Damhsa-captures/](Damhsa-captures/) | Logic-analyser captures (VCD) of pad bounce, latency, beat jitter and two-board start, plus `analyse_captures.py`, which summarises them into `summary.csv`. |

## Quick start

**Try it without hardware**

```
cd web
python -m http.server 8000
```

Open http://localhost:8000/?demo in Chrome or Edge. Keys `A S K L` are the four pads.

**With the board**

```
cd firmware
idf.py set-target esp32
idf.py build flash
```

Close `idf.py monitor` so the port is free, then start the web server as above, open
http://localhost:8000 and press **Connect board**.

**Host tests (no board needed)**

Run these from `firmware/`. Each one prints `ALL PASS`.

```
gcc -Itest/stub -Imain test/test_protocol.c main/protocol.c main/dance_cooleys.c -o t && ./t
gcc -Wall -Itest/stub -Imain test/test_peer.c main/protocol.c main/dance_cooleys.c main/battle.c -o tp && ./tp
gcc -Wall -Itest/stub -Imain test/test_dance.c main/dance_cooleys.c main/score.c -o td && ./td
```

**Analyse captures**

```
python Damhsa-captures/analyse_captures.py Damhsa-captures
```

## Hardware

| Part | ESP32 pin |
|---|---|
| Foil pads: left back, left front, right front, right back | GPIO 25, 26, 27, 13 (pull-up) |
| WS2812B cue strip (data, through 220 Ω) | GPIO 16 |
| Speaker module (LEDC PWM) | GPIO 14 |
| Start/stop button | GPIO 21 |
| Peer link TX / RX (two-player, crossed over, plus GND) | GPIO 22 / GPIO 35 |
| Scope probes: pad ISR, judge, beat | GPIO 18, 19, 23 |

All pins are set in [firmware/main/app.h](firmware/main/app.h), together with every timing and
scoring number.

## Scoring

Each step is rated by how close the landing is to the beat: Perfect within 45 ms (3 points),
Good within 90 ms (2), OK within 135 ms (1), and anything later is a Miss.
