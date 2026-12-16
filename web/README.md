# Damhsa, Damhsa Revolution: web page

The laptop screen for the game. It plays the music, draws the notes and shows the
board's judgements. The board does all the timing and scoring: the page only shows them.

## Run it

1. The song is `web/audio/cooleys.mp3` (Cooley's Reel backing track, 140 BPM).
2. From the `web` folder, start a small local server:
   ```
   python -m http.server 8000
   ```
3. Open **http://localhost:8000** in **Chrome or Edge**. Web Serial only works in those browsers.

Opening `index.html` straight from the folder works too, but then the music and the
picture trimming are less reliable. Use the server.

## Screens

Connect → Who's dancing? (1P / 2P) → Pick a dance → Play (8 bars of music, then "5, 6, 7, 8" on
the bar before the first step, "Damhsa!" and the dance, counts 9-40) → Results.

Lane colours, left to right: blue (left back), pink (left front), purple (right front),
yellow (right back). They are `LANES` in `js/highway.js`; the board's LED strip matches them.

- **Connect board** asks for the USB port, then talks to the board at 115200 baud.
- **Play demo** uses pretend boards (`js/mock-board.js`). They follow the same rules as the firmware,
  so you can test everything without the hardware. Keys `A S K L` = left back, left front,
  right front, right back. In two-player the demo's player 2 is a bot.
- **2P:** wire the boards together. Plug board 2 into this laptop as well to see both highways,
  or leave it on another laptop and only its score is shown.
- **D** opens the engineer panel: hearing offset slider, link counters, the clock offset, each step's `dt`, and the raw wire log.
- **Esc** during a dance sends `stop`.

Handy links for testing: `?demo`, `?demo&screen=play&bot`, `?demo&screen=play&bot&players=2`,
and add `&eng` to open the engineer panel.

## Files

| File | What it does |
|---|---|
| `index.html`, `style.css` | screens and look (lime field, Fraunces + Source Sans 3) |
| `js/serial.js` | wire format: CRC-16 frames, line framing, ack + retry, seq gaps, board-clock → page-clock |
| `js/mock-board.js` | pretend boards for the demo |
| `js/highway.js` | the tilted highway, shamrock notes, stamps, pop-ups, bursts |
| `js/app.js` | screens, music timing, results, link status, engineer panel |

Words on screen live in one place each: `STAMP` and `POPUP_TEXT` in `js/highway.js`.

## Fonts

Fraunces and Source Sans 3 are saved in `fonts/` so the page works without internet.
Both are free under the SIL Open Font License (`fonts/OFL-*.txt`).
