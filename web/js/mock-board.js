/*
 * mock-board.js - a pretend ESP32 for testing the page with no hardware.
 *
 * It speaks the real wire format (CRC frames, ids, acks, q, ts) and copies the
 * firmware's rules: the Cooley's Reel chart, slot timing, the 45/90/135 ms windows,
 * streak pop-ups, sevens segments and the battle tie-break. Its clock starts at
 * a random number, like a board that booted a while ago, so the page's clock
 * mapping is tested too. Lines arrive 1-6 ms late, like USB.
 *
 * Dance on the keyboard: A S K L = LB LF RF RB. A bot board (bot: true) dances
 * by itself with a bit of human wobble; that is player 2 in the demo.
 */
(function () {
  'use strict';
  const DDR = (window.DDR = window.DDR || {});

  /* firmware/main/app.h */
  /* firmware/main/app.h: 140 BPM, one slot = one beat, count 1 after the click bar.
   * The music starts PLAY_FROM_US into the MP3 (count 5), START_LEAD_MS after start. */
  const SLOT_US = 428571, ANCHOR_US = 1715000, START_LEAD_MS = 700;
  const PLAY_FROM_US = ANCHOR_US + 4 * 4 * SLOT_US;     /* app.h: the music starts at count 5 */
  const WIN = [45, 90, 135], PTS = { P: 3, G: 2, O: 1 };
  const STREAK_GREAT = 4, STREAK_BAD = 3, SEVENS_BONUS = 20;
  const CUE_AHEAD_SLOTS = 16;

  /* firmware/main/dance_cooleys.c: the full dance, counts 9-40, 100 steps.
   * [count, sub, pads] with sub 0-3 = "1 e & a". */
  const LB = 1, LF = 2, RF = 4, RB = 8;
  const AT = (count, sub) => (count - 1) * 4 + sub;
  const CHART = [
    [9,0,RF], [9,1,LF], [9,2,RB], [10,0,LF], [10,1,RF], [10,2,LB], [11,0,RF], [11,1,LF],
    [11,2,RB], [12,0,LF], [12,1,RF], [12,2,LB], [13,0,RF], [13,1,LF], [13,2,RB], [14,0,LF],
    [14,1,RF], [14,2,LB], [15,0,RF], [15,1,LF], [15,2,RB], [16,0,LF], [16,1,RF], [16,2,LB],
    [17,0,LB], [17,1,RF], [17,2,LB], [17,3,RF], [18,0,LB], [18,1,RF], [18,2,LB], [19,0,RF],
    [19,1,LF], [19,2,RB], [20,0,LF], [20,1,RF], [20,2,LB], [21,0,RF], [21,1,LF], [21,2,RB],
    [21,3,LF], [22,0,RB], [22,1,LF], [22,2,RB], [23,0,LF], [23,1,RF], [23,2,LB], [24,0,RF],
    [24,1,LF], [24,2,RB], [25,0,LB], [25,1,RF], [25,2,LB], [26,0,RB], [26,1,LF], [26,2,RB],
    [27,0,LF], [27,1,RF], [27,2,LB], [28,0,RF], [28,1,LF], [28,2,RB], [29,0,LF], [29,1,RF],
    [29,2,LB], [29,3,RF], [30,0,LB], [30,1,RF], [30,2,LB], [31,0,RF], [31,1,LF], [31,2,RB],
    [32,0,LF], [32,1,RF], [32,2,LB], [33,0,LB], [33,1,RF], [33,2,LB], [34,0,RB], [34,1,LF],
    [34,2,RB], [35,0,LF], [35,1,RF], [35,2,LB], [36,0,RF], [36,1,LF], [36,2,RB], [37,0,LF],
    [37,1,RF], [37,2,LB], [37,3,RF], [38,0,LB], [38,1,RF], [38,2,LB], [39,0,RF], [39,1,LF],
    [39,2,RB], [40,0,LF], [40,1,RF], [40,2,LB],
  ].map(([c, s, pads]) => ({ slot: AT(c, s), pads }));
  const SEGMENTS = [                  /* the two sevens */
    { first: AT(17, 0), last: AT(18, 2) },
    { first: AT(21, 0), last: AT(22, 2) },
  ];

  function rate(dtMs) {
    const a = Math.abs(dtMs);
    return a <= WIN[0] ? 'P' : a <= WIN[1] ? 'G' : a <= WIN[2] ? 'O' : 'M';
  }

  /* battle.c: score, then more perfects, then fewer misses. */
  function battleWinner(a, b) {
    if (a.score !== b.score) return a.score > b.score ? 1 : -1;
    if (a.p !== b.p) return a.p > b.p ? 1 : -1;
    if (a.m !== b.m) return a.m < b.m ? 1 : -1;
    return 0;
  }

  class MockBoard {
    /* opts: { bot } */
    constructor(opts) {
      this.opts = opts || {};
      this.onLine = () => {};
      this.bootPerf = performance.now() - (20000 + Math.random() * 600000);
      this.q = 0;
      this.state = 'IDLE';
      this.offset = 50;
      this.players = 1;
      this.peer = null;
      this.seenIds = new Map();      /* id -> the answer given (null = ok) */
      this.timers = [];
      this.chart = CHART;
      this.lastSlot = this.chart[this.chart.length - 1].slot;
      setInterval(() => this._stats(), 1000);
      this._emit({ t: 'boot', reset: 'poweron' });
      this._state();
    }

    now() { return performance.now() - this.bootPerf; }   /* device ms */

    /* ---------- wire ---------- */

    _emit(obj, tsMs) {
      const msg = Object.assign({ t: obj.t, q: this.q++, ts: Math.floor(tsMs !== undefined ? tsMs : this.now()) }, obj);
      const text = DDR.frame(msg);
      /* 1-6 ms of USB delay, but always in order, like a real cable: one queue,
       * one timer (browsers stretch nested timers, which could reorder lines). */
      this.outQ = this.outQ || [];
      this.outQ.push({ at: performance.now() + 1 + Math.random() * 5, text });
      if (!this.pump) this._pump();
    }

    _pump() {
      const now = performance.now();
      while (this.outQ.length && this.outQ[0].at <= now) this.onLine(this.outQ.shift().text);
      this.pump = this.outQ.length ? setTimeout(() => this._pump(), Math.max(0, this.outQ[0].at - now)) : null;
    }

    receive(text) {
      const line = text.replace(/\n$/, '');
      const c = DDR.parseLine(line);
      if (!c || !c.id) return;                         /* bad frame: drop, page retries */
      if (this.seenIds.has(c.id)) {                    /* a retry: the same answer again, ok or err */
        const was = this.seenIds.get(c.id);
        this._emit(was ? { t: 'ack', id: c.id, ok: false, err: was } : { t: 'ack', id: c.id, ok: true });
        return;
      }
      const err = this._handle(c);
      this.seenIds.set(c.id, err);
      if (this.seenIds.size > 64) this.seenIds.delete(this.seenIds.keys().next().value);
      this._emit(err ? { t: 'ack', id: c.id, ok: false, err } : { t: 'ack', id: c.id, ok: true });
    }

    _handle(c) {
      switch (c.cmd) {
        case 'hello':                                   /* like game.c: resend the result on reconnect */
          this._state();
          if (this.state === 'RESULTS' && this.lastEnd) this._emit(Object.assign({ t: 'end' }, this.lastEnd));
          return null;
        case 'start':
          if (c.song && c.song !== 'cooleys') return 'bad_song';
          if (this.state === 'PLAYING') return 'busy';
          this.startRound();
          return null;
        case 'stop': this._end(true); return null;
        case 'set':
          if (c.key !== 'offset_ms') return 'bad_cmd';
          if (this.state === 'PLAYING') return 'busy';
          if (c.val < -200 || c.val > 200) return 'range';
          this.offset = c.val; this._state(); return null;
        case 'mode':
          if (this.state === 'PLAYING') return 'busy';
          if (c.players !== 1 && c.players !== 2) return 'range';
          this.players = c.players; this._state(); return null;
        case 'stress': return null;
        default: return 'bad_cmd';
      }
    }

    _state() {
      this._emit({ t: 'state', s: this.state, song: 'cooleys', off: this.offset, speed: 100, pl: this.players });
    }

    _stats() {
      this._emit({ t: 'stats', lat: [38, 61, 12], drop: [0, 0], rx: [this.seenIds.size, 0], hwm: [1820, 1640], heap: 231044, stress: 0 });
      if (this.peer) this._emit({ t: 'peer', up: 1, good: Math.floor(this.now() / 1000), bad: 0 });
    }

    /* ---------- a round ---------- */

    startRound(t0) {
      const leader = t0 === undefined;
      if (leader) t0 = this.now() + START_LEAD_MS - PLAY_FROM_US / 1000;   /* music starts at count 5 */
      this.battle = this.players === 2 && this.peer;
      if (leader && this.battle) this.peer.startRound(t0 + this.bootPerf - this.peer.bootPerf);   /* pstart: same moment, their clock */
      this.t0 = t0;
      this.state = 'PLAYING';
      this.score = 0;
      this.tot = { p: 0, g: 0, o: 0, m: 0 };
      this.streak = { hits: 0, misses: 0 };
      this.judged = this.chart.map((s) => s.pads);        /* pads still to land per step */
      this.failedSeg = SEGMENTS.map(() => false);
      this.segDone = SEGMENTS.map(() => false);
      this.theirScore = 0;
      this.mine = this.theirs = null;
      this._state();
      this._emit({ t: 'go', t0: Math.floor(t0), from: PLAY_FROM_US, slot_us: SLOT_US, anchor_us: ANCHOR_US, off: this.offset, speed: 100,
                   first: this.chart[0].slot });
      /* like seq_start: tick from the first slot still to come, negative during the click bar */
      this.slot = Math.ceil((this.now() - this.slotMs(0)) / (SLOT_US / 1000));
      this.cueNext = 0;
      this.sweep = 0;
      this._tick();
      /* like judge.c: call a miss as soon as the step's window closes, not on the next beat */
      this.chart.forEach((_, i) => this._later(this._expected(i) + WIN[2] + 1, () => this._sweepMisses()));
      if (this.opts.bot) this._botPlan();
    }

    slotMs(slot) { return this.t0 + (ANCHOR_US + slot * SLOT_US) / 1000; }

    _later(devMs, fn) {
      const id = setTimeout(fn, Math.max(0, devMs - this.now()));
      this.timers.push(id);
    }

    _tick() {
      if (this.state !== 'PLAYING') return;
      const slot = this.slot;
      this._later(this.slotMs(slot), () => {
        if (this.state !== 'PLAYING') return;
        const tick = this.slotMs(slot);
        if (slot >= 0) this._emit({ t: 'beat', n: Math.floor(slot / 4) + 1, b: slot % 4 }, tick);   /* every beat */
        while (this.cueNext < this.chart.length && this.chart[this.cueNext].slot <= slot + CUE_AHEAD_SLOTS) {
          const st = this.chart[this.cueNext++];
          this._emit({ t: 'cue', m: st.pads, due: Math.floor(this.slotMs(st.slot)) }, tick);
        }
        this._sweepMisses();
        if (slot >= this.lastSlot + 4) { this._end(false); return; }
        this.slot++;
        this._tick();
      });
    }

    _expected(i) { return this.slotMs(this.chart[i].slot) + this.offset; }

    _sweepMisses() {
      const now = this.now();
      while (this.sweep < this.chart.length && now > this._expected(this.sweep) + WIN[2]) {
        const left = this.judged[this.sweep];
        for (let z = 0; z < 4; z++) {
          if (left & (1 << z)) {
            this.tot.m++;
            this._emit({ t: 'miss', z });
            this._streak(false);
            this._segMiss(this.chart[this.sweep].slot);
          }
        }
        this.judged[this.sweep] = 0;
        this.sweep++;
        this._segCheck();
      }
    }

    _segMiss(slot) {
      SEGMENTS.forEach((s, i) => { if (slot >= s.first && slot <= s.last) this.failedSeg[i] = true; });
    }

    _segCheck() {
      const passed = this.sweep < this.chart.length ? this.chart[this.sweep].slot : Infinity;
      SEGMENTS.forEach((s, i) => {
        if (this.segDone[i] || passed <= s.last) return;
        this.segDone[i] = true;
        const has = this.chart.some((st) => st.slot >= s.first && st.slot <= s.last);
        if (has && !this.failedSeg[i]) {
          this.score += SEVENS_BONUS;
          this._emit({ t: 'popup', k: 'sevens' });
        }
      });
    }

    _streak(hit) {
      const s = this.streak;
      if (hit) {
        s.misses = 0;
        if (++s.hits >= STREAK_GREAT) { s.hits = 0; this._emit({ t: 'popup', k: 'great' }); }
      } else {
        s.hits = 0;
        if (++s.misses >= STREAK_BAD) { s.misses = 0; this._emit({ t: 'popup', k: 'bad' }); }
      }
    }

    /* A foot lands on square z (0..3) now. */
    pad(z) {
      if (this.state !== 'PLAYING') return;
      const now = this.now();
      let best = -1, bestDt = Infinity;
      for (let i = this.sweep; i < this.chart.length; i++) {
        const dt = now - this._expected(i);
        if (dt < -WIN[2]) break;
        if ((this.judged[i] & (1 << z)) && Math.abs(dt) <= WIN[2] && Math.abs(dt) < Math.abs(bestDt)) { best = i; bestDt = dt; }
      }
      if (best < 0) { this._emit({ t: 'hit', z, j: 'S', dt: 0, score: this.score }); return; }
      this.judged[best] &= ~(1 << z);
      const j = rate(bestDt);
      this.score += PTS[j];
      this.tot[j.toLowerCase()]++;
      this._emit({ t: 'hit', z, j, dt: Math.round(bestDt), score: this.score });
      this._streak(true);
      if (this.battle && this.peer) {
        this.peer.theirScore = this.score;
        this.peer._emit({ t: 'battle', me: this.peer.score, them: this.score, res: 'live' });
        this._emit({ t: 'battle', me: this.score, them: this.theirScore, res: 'live' });
      }
    }

    _end(stopped) {
      if (this.state !== 'PLAYING') return;
      this.timers.forEach(clearTimeout);
      this.timers = [];
      this.state = 'RESULTS';
      /* like judge.c on_end: accuracy out of the steps that were due, so a
       * stopped round counts only the part that was danced */
      const due = this.tot.p + this.tot.g + this.tot.o + this.tot.m;
      const pts = this.tot.p * 3 + this.tot.g * 2 + this.tot.o;
      const res = { score: this.score, p: this.tot.p, g: this.tot.g, o: this.tot.o, m: this.tot.m,
                    acc: due ? Math.floor((100 * pts) / (3 * due)) : 0, why: stopped ? 'stop' : 'done' };
      this.lastEnd = res;
      this._emit(Object.assign({ t: 'end' }, res));
      this._state();
      if (stopped) {
        if (this.battle && this.peer) this.peer._end(true);
        if (this.battle) this._emit({ t: 'battle', me: this.score, them: this.theirScore, res: 'none' });
        return;
      }
      this.mine = res;
      if (this.battle && this.peer) { this.peer.theirs = res; this.peer._finish(); this._finish(); }
    }

    _finish() {
      if (!this.mine || !this.theirs) return;
      const w = battleWinner(this.mine, this.theirs);
      this._emit({ t: 'battle', me: this.mine.score, them: this.theirs.score, res: w > 0 ? 'win' : w < 0 ? 'lose' : 'draw' });
    }

    /* ---------- the bot: steps on every square, a bit early or late ---------- */
    _botPlan() {
      this.chart.forEach((st) => {
        for (let z = 0; z < 4; z++) {
          if (!(st.pads & (1 << z))) continue;
          if (Math.random() < 0.08) continue;                       /* forgets one sometimes */
          const wobble = (Math.random() + Math.random() + Math.random() - 1.5) * 70;
          this._later(this.slotMs(st.slot) + this.offset + wobble, () => this.pad(z));
        }
      });
    }
  }

  DDR.MockBoard = MockBoard;
  DDR.battleWinner = battleWinner;
})();
