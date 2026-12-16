/*
 * app.js - screens and glue: Connect -> 1P/2P -> Song -> How to Play -> Play (count-in, then
 * the dance) -> Results. The board decides everything that is timing or
 * scoring; the page shows it and plays the MP3 so position 0 lands on the
 * board's t0 (DANCE_SPEC section 7).
 */
(function () {
  'use strict';
  const DDR = window.DDR;
  const $ = (id) => document.getElementById(id);
  const body = document.body;

  const PLAYERS = [
    { label: 'Player 1', color: '#ffd23f' },   /* gold */
    { label: 'Player 2', color: '#ffffff' },   /* white */
  ];
  const KEYS = { a: 0, s: 1, k: 2, l: 3 };          /* demo: LB LF RF RB */
  const TALLY = [
    ['P', 'p', 'Ar fheabhas', 'Perfect'],
    ['G', 'g', 'Go maith', 'Good'],
    ['O', 'o', 'Ceart go leor', 'OK'],
    ['M', 'm', 'Caillte', 'Miss'],
  ];

  const links = [new DDR.Link('Board 1'), new DDR.Link('Board 2')];
  const mocks = [null, null];
  let demo = false;
  let players = 1;
  let screen = 'connect';
  let sprites = null;
  let highways = [];
  const ends = [null, null];
  let battle = null;
  let resultsTimer = null;
  const dtLog = [];
  let confettiPieces = [];
  const reduceMotion = () => window.matchMedia('(prefers-reduced-motion: reduce)').matches;
  const wireLog = [];

  /* ---------------- audio: the MP3 on the board's clock ---------------- */

  const audio = {
    ctx: null, buf: null, src: null, gain: null, el: null,
    state: 'none',      /* none | loading | ready | missing */
    pending: null,      /* a playAt that came in while the MP3 was still decoding */
    /* Download the MP3 as soon as the page opens: decoding needs the AudioContext,
     * which only exists after a click, but the bytes can be here already. */
    bytes: fetch('audio/cooleys.mp3').catch(() => null),

    unlock() {
      if (!this.ctx) {
        this.ctx = new (window.AudioContext || window.webkitAudioContext)();
        this.load();
      }
      if (this.ctx.state !== 'running') this.ctx.resume();
    },

    async load() {
      this.state = 'loading';
      updateMusicNote();
      try {
        const r = await this.bytes;
        if (!r) throw new Error('fetch failed');
        if (r.status === 404) { this.state = 'missing'; this.pending = null; updateMusicNote(); return; }   /* not added yet */
        if (!r.ok) throw new Error(r.status);
        this.buf = await this.ctx.decodeAudioData(await r.arrayBuffer());
        this.state = 'ready';
      } catch (e) {
        /* Opened as a file, or the MP3 isn't in web/audio yet. Try a plain <audio>. */
        this.el = new Audio('audio/cooleys.mp3');
        this.el.preload = 'auto';
        this.state = await new Promise((res) => {
          this.el.addEventListener('canplaythrough', () => res('ready'), { once: true });
          this.el.addEventListener('error', () => res('missing'), { once: true });
        });
        if (this.state === 'missing') this.el = null;
      }
      updateMusicNote();
      /* A round started while we were decoding: start the music now, joining part-way. */
      const p = this.pending;
      this.pending = null;
      if (p && this.state === 'ready') this.playAt(p.at, p.rate, p.from);
    },

    /* MP3 position 0 is at performance.now() time `at` (it may be in the past);
     * play from `from` seconds into the MP3, which is heard at at + from / rate. */
    playAt(at, rate, from = 0) {
      this.stop(0);
      if (this.state === 'loading') { this.pending = { at, rate, from }; return; }
      if (this.buf && this.ctx) {
        let when, ts = this.ctx.getOutputTimestamp ? this.ctx.getOutputTimestamp() : null;
        if (ts && ts.performanceTime > 0) when = ts.contextTime + (at - ts.performanceTime) / 1000;
        else when = this.ctx.currentTime + (at - performance.now()) / 1000;
        let offset = from;
        when += from / rate;                                                  /* when `from` plays */
        const nowC = this.ctx.currentTime;
        const late = when < nowC;
        if (late) { offset += (nowC - when) * rate; when = nowC; }            /* late: join part-way */
        this.gain = this.ctx.createGain();
        this.gain.connect(this.ctx.destination);
        if (offset > 0) {                 /* starting mid-file: a quick fade, not a click */
          this.gain.gain.setValueAtTime(0, when);
          this.gain.gain.linearRampToValueAtTime(1, when + (late ? 0.1 : 0.02));
        }
        this.src = this.ctx.createBufferSource();
        this.src.buffer = this.buf;
        this.src.playbackRate.value = rate;
        this.src.connect(this.gain);
        this.src.start(when, offset);
      } else if (this.el) {
        const el = this.el;
        el.playbackRate = rate;
        const wait = at + (from * 1000) / rate - performance.now();
        el.currentTime = from + Math.max(0, -wait / 1000) * rate;
        this.elTimer = setTimeout(() => el.play(), Math.max(0, wait));
      }
    },

    stop(fadeMs) {
      clearTimeout(this.elTimer);
      this.pending = null;
      if (this.src) {
        const src = this.src, g = this.gain, t = this.ctx.currentTime;
        g.gain.setValueAtTime(g.gain.value, t);
        g.gain.linearRampToValueAtTime(0, t + fadeMs / 1000);
        try { src.stop(t + fadeMs / 1000 + 0.05); } catch (e) { /* not started */ }
        this.src = null;
      }
      if (this.el && !this.el.paused) {
        const el = this.el;
        if (fadeMs) setTimeout(() => el.pause(), fadeMs); else el.pause();
      }
    },

    /* No MP3 yet: a little tick on each count so the demo still has a beat. */
    click(accent) {
      if (!this.ctx || this.state === 'ready') return;
      const o = this.ctx.createOscillator(), g = this.ctx.createGain(), t = this.ctx.currentTime;
      o.frequency.value = accent ? 1320 : 880;
      g.gain.setValueAtTime(0.18, t);
      g.gain.exponentialRampToValueAtTime(0.001, t + 0.07);
      o.connect(g); g.connect(this.ctx.destination);
      o.start(t); o.stop(t + 0.08);
    },
  };

  function updateMusicNote() {
    const n = $('music-note');
    n.textContent = audio.state === 'missing' ? 'No music file yet: add web/audio/cooleys.mp3. You will hear ticks instead.'
      : audio.state === 'loading' ? 'Loading the music…' : '';
    const len = audio.buf ? audio.buf.duration : audio.el ? audio.el.duration : NaN;   /* the player's track length */
    if (isFinite(len)) $('lcd-len').textContent = `${Math.floor(len / 60)}:${String(Math.floor(len % 60)).padStart(2, '0')}`;
  }

  /* ---------------- images: trim Canva's empty space ---------------- */

  function loadImg(src) {
    return new Promise((res, rej) => {
      const i = new Image();
      i.onload = () => res(i);
      i.onerror = rej;
      i.src = src;
    });
  }

  /* Crop a set of images to the box around everything they draw (one box for
   * all, so the two dancer poses stay lined up). Returns data URLs. */
  function cropTogether(imgs, w) {
    const h = Math.round(w * imgs[0].naturalHeight / imgs[0].naturalWidth);
    const cs = imgs.map((img) => {
      const c = document.createElement('canvas');
      c.width = w; c.height = h;
      c.getContext('2d').drawImage(img, 0, 0, w, h);
      return c;
    });
    let x0 = w, y0 = h, x1 = -1, y1 = -1;
    try {
      cs.forEach((c) => {
        const d = c.getContext('2d').getImageData(0, 0, w, h).data;
        for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
          if (d[(y * w + x) * 4 + 3] > 8) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
        }
      });
    } catch (e) {
      return imgs.map((i) => i.src);          /* tainted canvas (file://): use as is */
    }
    if (x1 < 0) return imgs.map((i) => i.src);
    const m = 4;
    x0 = Math.max(0, x0 - m); y0 = Math.max(0, y0 - m); x1 = Math.min(w - 1, x1 + m); y1 = Math.min(h - 1, y1 + m);
    return cs.map((c) => {
      const o = document.createElement('canvas');
      o.width = x1 - x0 + 1; o.height = y1 - y0 + 1;
      o.getContext('2d').drawImage(c, x0, y0, o.width, o.height, 0, 0, o.width, o.height);
      return o.toDataURL('image/png');
    });
  }

  /* dancersv2.svg is three poses side by side: high front kick, standing,
   * back kick. Cut it at the empty columns between the dancers, then put each
   * pose on the same size of frame with its standing foot in the same place,
   * so swapping poses doesn't make the dancer jump sideways. */
  function splitPoses(img) {
    const W = 1672, H = Math.round(W * img.naturalHeight / img.naturalWidth);
    const c = document.createElement('canvas');
    c.width = W; c.height = H;
    const g = c.getContext('2d');
    g.drawImage(img, 0, 0, W, H);
    let d;
    try { d = g.getImageData(0, 0, W, H).data; } catch (e) { return null; }
    const solid = (x, y) => d[(y * W + x) * 4 + 3] > 40;

    /* columns with any ink, then runs of them = one dancer each */
    const ink = new Uint8Array(W);
    for (let x = 0; x < W; x++) for (let y = 0; y < H; y += 2) if (solid(x, y)) { ink[x] = 1; break; }
    const runs = [];
    for (let x = 0; x < W; x++) {
      if (ink[x] && (x === 0 || !ink[x - 1])) runs.push([x, x]);
      if (ink[x]) runs[runs.length - 1][1] = x;
    }
    const figs = runs.filter((r) => r[1] - r[0] > 40);
    if (figs.length !== 3) return null;

    /* each dancer's box and the x of the foot she stands on (the lowest ink) */
    const boxes = figs.map(([x0, x1]) => {
      let y0 = H, y1 = 0;
      for (let x = x0; x <= x1; x++) for (let y = 0; y < H; y++) if (solid(x, y)) { if (y < y0) y0 = y; if (y > y1) y1 = y; }
      let sum = 0, n = 0;
      for (let y = y1 - Math.round(H * 0.06); y <= y1; y++) for (let x = x0; x <= x1; x++) if (solid(x, y)) { sum += x; n++; }
      return { x0, x1, y0, y1, foot: n ? sum / n : (x0 + x1) / 2 };
    });

    /* one frame for all: wide enough for the longest reach either side of the foot */
    const left = Math.max(...boxes.map((b) => b.foot - b.x0));
    const right = Math.max(...boxes.map((b) => b.x1 - b.foot));
    const top = Math.min(...boxes.map((b) => b.y0));
    const bottom = Math.max(...boxes.map((b) => b.y1));
    const fw = Math.ceil(left + right) + 8, fh = bottom - top + 8;
    return boxes.map((b) => {
      const o = document.createElement('canvas');
      o.width = fw; o.height = fh;
      const dx = Math.round(4 + left - (b.foot - b.x0));
      const dy = 4 + (bottom - b.y1);               /* feet on the same floor */
      o.getContext('2d').drawImage(c, b.x0, b.y0, b.x1 - b.x0 + 1, b.y1 - b.y0 + 1, dx, b.y0 - top + dy, b.x1 - b.x0 + 1, b.y1 - b.y0 + 1);
      return o.toDataURL('image/png');
    });
  }

  async function loadArt() {
    const [filled, outline, down, kick, logo] = await Promise.all(
      ['img/shamrock-filled.svg', 'img/shamrock-outline.svg', 'img/dancer-down.svg', 'img/dancer-kick.svg', 'img/logo.svg'].map(loadImg));
    sprites = DDR.makeSprites(filled, outline);
    const [d, k] = cropTogether([down, kick], 768);
    document.documentElement.style.setProperty('--dancer-down', `url(${d})`);
    document.documentElement.style.setProperty('--dancer-kick', `url(${k})`);
    document.querySelectorAll('.dancer .down').forEach((i) => (i.src = d));
    document.querySelectorAll('.dancer .kick').forEach((i) => (i.src = k));
    loadImg('img/dancersv2.svg').then((sheet) => {
      const poses = splitPoses(sheet);
      if (!poses) return;
      ['front', 'stand', 'back'].forEach((name, i) =>
        document.querySelectorAll('.hero-dancer .' + name).forEach((img) => (img.src = poses[i])));
      /* The poses share a frame anchored on the standing foot, so the dancer
       * isn't in the middle of it. Find where she is, so the CSS can stand her
       * in the centre of the spotlight. */
      loadImg(poses[1]).then((stand) => {
        const c = document.createElement('canvas');
        c.width = stand.naturalWidth; c.height = stand.naturalHeight;
        const x = c.getContext('2d');
        x.drawImage(stand, 0, 0);
        const d = x.getImageData(0, 0, c.width, c.height).data;
        let sum = 0, n = 0;
        for (let y = 0; y < c.height; y += 2)
          for (let i = 0; i < c.width; i += 2)
            if (d[(y * c.width + i) * 4 + 3] > 128) { sum += i; n++; }
        if (n) document.querySelector('.hero').style.setProperty('--ink-x', (sum / n / c.width).toFixed(3));
        document.querySelector('.hero').classList.add('ready');
      });
    });
    const [l] = cropTogether([logo], 1000);
    document.querySelectorAll('.logo').forEach((i) => (i.src = l));
    document.documentElement.style.setProperty('--logo', `url(${l})`);   /* the shine's mask */
    highways = [new DDR.Highway(sprites, PLAYERS[0]), new DDR.Highway(sprites, PLAYERS[1])];
    document.querySelector('#tug .knot').src = sprites.lime.toDataURL();
    document.querySelector('#wipe img').src = sprites.lime.toDataURL();
    confettiPieces = [sprites.gold, sprites.white, ...sprites.note].map((c) => c.toDataURL());
  }

  /* ---------------- screens ---------------- */

  /* Change screen behind a shamrock wipe: a gold iris closes on a spinning
   * shamrock, the screen swaps underneath, and the iris opens again. */
  let wipeRun = 0;
  async function go(name, after) {
    const run = ++wipeRun;
    const w = $('wipe');
    if (reduceMotion() || !w.animate || screen === name) { show(name); if (after) after(); return; }
    w.style.visibility = 'visible';
    const img = w.querySelector('img');
    const ease = 'cubic-bezier(.7,0,.3,1)';
    img.animate([{ transform: 'rotate(-120deg) scale(0.2)' }, { transform: 'rotate(0) scale(1)' }], { duration: 340, easing: ease, fill: 'forwards' });
    await w.animate([{ clipPath: 'circle(0% at 50% 50%)' }, { clipPath: 'circle(80% at 50% 50%)' }], { duration: 340, easing: ease, fill: 'forwards' }).finished;
    if (run !== wipeRun) return;
    show(name);
    if (after) after();
    await new Promise((r) => setTimeout(r, 90));
    img.animate([{ transform: 'rotate(0) scale(1)' }, { transform: 'rotate(120deg) scale(2.4)' }], { duration: 380, easing: ease, fill: 'forwards' });
    await w.animate([{ clipPath: 'circle(80% at 50% 50%)' }, { clipPath: 'circle(0% at 50% 50%)' }], { duration: 380, easing: ease, fill: 'forwards' }).finished;
    if (run === wipeRun) w.style.visibility = 'hidden';
  }

  function show(name) {
    screen = name;
    ['connect', 'mode', 'song', 'howto', 'results'].forEach((s) => ($('s-' + s).hidden = s !== name));
    const stage = name === 'play' || name === 'results';
    body.classList.toggle('stage', stage);
    body.classList.toggle('menu', !stage);
    body.classList.toggle('duo', players === 2);
    $('tug').hidden = !(name === 'play' && players === 2);
    $('hw').style.visibility = name === 'play' ? 'visible' : 'hidden';
    $('bot-row').hidden = !demo;
    const first = document.querySelector('#s-' + name + ' button');
    if (first && name !== 'play') first.focus({ preventScroll: true });
    renderStatus();
  }

  function toast(text) {
    const t = $('toast');
    t.textContent = text;
    t.hidden = false;
    clearTimeout(toast.timer);
    toast.timer = setTimeout(() => (t.hidden = true), 3200);
  }

  /* Which half of the screen a board drives. */
  function sideOf(i) {
    if (players === 1) return i === 0 ? 0 : -1;
    return i;
  }
  const hasBoard2 = () => links[1].status !== 'off';

  /* ---------------- messages from the boards ---------------- */

  function onMsg(i, m) {
    const now = performance.now();
    const side = sideOf(i);
    const hw = side >= 0 ? highways[side] : null;

    switch (m.t) {
      case 'boot':                        /* the board has just (re)started */
        links[i].bootReason = m.reset;
        if (roundRunning(i)) roundLost(i, m.reset);
        break;

      case 'state':
        links[i].boardState = m;
        /* IDLE mid-dance with no result: the board restarted (stop goes to
         * RESULTS, never IDLE). Catches it even if the boot line was lost. */
        if (m.s === 'IDLE' && roundRunning(i)) roundLost(i, links[i].bootReason);
        if (i === 0 && document.activeElement !== $('off')) { $('off').value = m.off; $('off-val').textContent = m.off + ' ms'; }
        break;

      case 'go':
        if (side < 0) break;
        if (screen !== 'play') enterPlay();
        hw.reset();
        hw.link = links[i];
        hw.onGo(m);                       /* times the count-in bar from t0 */
        ends[i] = null;
        lost[i] = false;
        if (i === 0) {
          battle = null;
          const at = links[0].devToPerf(m.t0);
          if (at !== null) audio.playAt(at, (m.speed || 100) / 100, (m.from || 0) / 1e6);   /* from count 5 */
        }
        break;

      case 'beat': {
        /* One per beat of the music (every slot); b = 0 is the "1" of a count.
         * Pulse at the board's tick time, not when the line arrived over USB. */
        const at = links[i].devToPerf(m.ts);
        if (hw) hw.onBeat(m.n, m.b || 0, at === null ? now : Math.min(at, now));
        if (i === 0) {
          body.classList.toggle('kick', ((m.n - 1) * 4 + (m.b || 0)) % 2 === 1);
          audio.click(!m.b);
        }
        break;
      }

      case 'cue':  if (hw) hw.onCue(m.m, m.due); break;
      case 'hit':
        if (hw) hw.onHit(m, now);
        logDt(i, m);
        break;
      case 'miss':  if (hw) hw.onMiss(m, now); break;
      case 'popup': if (hw) hw.onPopup(m.k, now); break;

      case 'end':
        ends[i] = m;
        if (hw) { hw.score = m.score; hw.ended = true; }
        if (i === 0) audio.stop(1500);
        maybeResults();
        break;

      case 'battle':
        if (i !== 0) break;                    /* board 1's view: me = P1, them = P2 */
        battle = m;
        if (!hasBoard2() && highways[1]) highways[1].score = m.them;
        if (m.res !== 'live') maybeResults();
        break;

      case 'stats': links[i].lastStats = m; break;
      case 'peer':  links[i].lastPeer = m; break;
      case 'fault': {
        /* The board says which fault; the words live here (like POPUP_TEXT). */
        const who = players === 2 ? `${links[i].name}: ` : '';
        const lane = DDR.LANES[m.z];
        toast(m.code === 'PAD_STUCK' && lane ? `${who}${lane.colorName} PAD STUCK. Lift off!` : `${links[i].name}: ${m.code}`);
        break;
      }
    }
  }

  /* ---------------- when a round ends unexpectedly ----------------
   * The rule: show real results whenever a board has them, never make one up,
   * and say clearly when there isn't one.
   *  - Stop pressed:          the board sends results so far ("why":"stop").
   *  - Cable pulled:          the board keeps judging; on reconnect we send
   *                           hello and it sends the result again (game.c).
   *  - Board restarted:       the round was in its memory and is gone: below.
   *  - Other board lost:      it plays on solo; the battle is "no contest". */
  const lost = [false, false];
  const RESET_WORDS = { TASK_WDT: 'watchdog', INT_WDT: 'watchdog', WDT: 'watchdog', PANIC: 'crash',
                        BROWNOUT: 'power dip', POWERON: 'power cut', SW: 'software reset' };

  /* Is board i dancing a round that hasn't ended yet? */
  function roundRunning(i) {
    return screen === 'play' && sideOf(i) >= 0 && !ends[i] && !lost[i];
  }

  function roundLost(i, reason) {
    lost[i] = true;
    const why = RESET_WORDS[reason] || 'reset';
    if (i === 0) {                         /* the board the music follows: the round is over */
      clearTimeout(resultsTimer);
      audio.stop(300);
      toast(`${links[0].name} restarted (${why}): that round was lost. Start again when you're ready.`);
      go('song');
    } else {                               /* player 2's board: player 1 dances on */
      toast(`${links[1].name} restarted (${why}): Player 2's round was lost.`);
    }
  }

  function enterPlay() {
    clearTimeout(resultsTimer);
    highways.forEach((h) => h.reset());
    go('play');
  }

  /* Results when the round is really over: solo needs our end; a battle also
   * waits for the board's win/lose/draw (or gives up after 4 s). */
  function maybeResults() {
    if (screen !== 'play' || !ends[0]) return;
    clearTimeout(resultsTimer);
    if (players === 2 && (!battle || battle.res === 'live')) {
      resultsTimer = setTimeout(showResults, 4000);
      return;
    }
    resultsTimer = setTimeout(showResults, 1400);   /* let the last stamp finish */
  }

  function tallyHtml(r) {
    return TALLY.map(([cls, key, ga, en]) => `<div class="${cls}"><b>${r ? r[key] : '–'}</b><span>${ga}<br><small>${en}</small></span></div>`).join('');
  }

  function showResults() {
    clearTimeout(resultsTimer);
    const solo = players === 1;
    $('r-solo').hidden = !solo;
    $('r-duo').hidden = solo;
    if (solo) {
      const r = ends[0];
      const acc = r ? r.acc : 0;
      $('r-banner').textContent = acc >= 85 ? 'Ar fheabhas!' : acc >= 60 ? 'Go maith!' : 'Lean ort!';
      $('r-score').dataset.count = r ? r.score : 0;
      $('r-tally').innerHTML = tallyHtml(r);
      /* Stopped part-way is fine: the totals and accuracy cover the steps danced. */
      $('r-acc').textContent = !r ? '' : r.why === 'stop' ? `Stopped early · accuracy ${r.acc}% on the steps danced` : `Accuracy ${r.acc}%`;
    } else {
      const p1 = ends[0], p2 = ends[1];
      /* The board's verdict; if it never came, work it out the same way (battle.c). */
      let res = battle && battle.res !== 'live' ? battle.res : 'none';
      if (res === 'none' && p1 && p2) {
        const w = DDR.battleWinner(p1, p2);
        res = w > 0 ? 'win' : w < 0 ? 'lose' : 'draw';
      }
      const s1 = p1 ? p1.score : battle ? battle.me : 0;
      const s2 = p2 ? p2.score : battle ? battle.them : 0;
      const cls = (me) => res === 'draw' ? 'draw' : res === 'none' ? 'draw' : (res === 'win') === (me === 0) ? 'win' : 'lose';
      const half = (n, score, r) => {
        const c = cls(n);
        const line = c === 'win' ? `${PLAYERS[n].label} wins` : res === 'draw' ? "It's a draw" : res === 'none' ? 'No contest' : '';
        return `<div class="who">${PLAYERS[n].label}</div><div class="wins">${line || '&nbsp;'}</div>` +
          `<div class="pts" data-count="${score}">${score}</div><div class="tally">${r ? tallyHtml(r) : ''}</div>`;
      };
      $('r-p1').className = 'half p1 ' + cls(0);
      $('r-p2').className = 'half p2 ' + cls(1);
      $('r-p1').innerHTML = half(0, s1, p1);
      $('r-p2').innerHTML = half(1, s2, p2);
    }
    go('results', () => {
      const r = $('s-results');
      r.classList.remove('enter');
      void r.offsetWidth;                         /* restart the entrance */
      r.classList.add('enter');
      r.querySelectorAll('[data-count]').forEach(countUp);
      const res = solo ? null : $('r-p1').classList.contains('win') ? 0 : $('r-p2').classList.contains('win') ? 1 : -1;
      $('confetti').innerHTML = '';
      if (solo && ends[0] && ends[0].acc >= 60) confetti($('confetti'));
      else if (res === 0 || res === 1) {
        const box = document.createElement('div');
        box.className = 'confetti-in';
        $(res === 0 ? 'r-p1' : 'r-p2').prepend(box);
        confetti(box);
      }
    });
  }

  /* Score counts up from 0, fast then settling, like a scoreboard. */
  function countUp(el) {
    const to = Number(el.dataset.count) || 0;
    if (reduceMotion()) { el.textContent = to; return; }
    const t0 = performance.now(), dur = 1100;
    const step = (now) => {
      const k = Math.min(1, (now - t0) / dur);
      el.textContent = Math.round(to * (1 - Math.pow(1 - k, 3)));
      if (k < 1) requestAnimationFrame(step);
    };
    el.textContent = 0;
    requestAnimationFrame(step);
  }

  /* Shamrocks fall through a box: the whole screen, or the winner's half. */
  function confetti(box) {
    if (reduceMotion() || !confettiPieces.length) return;
    for (let i = 0; i < 46; i++) {
      const img = document.createElement('img');
      img.src = confettiPieces[i % confettiPieces.length];
      img.alt = '';
      img.style.left = (Math.random() * 100).toFixed(1) + '%';
      img.style.setProperty('--turn', (Math.random() * 720 - 360).toFixed(0) + 'deg');
      img.style.animationDuration = (2.2 + Math.random() * 2.2).toFixed(2) + 's';
      img.style.animationDelay = (0.4 + Math.random() * 1.6).toFixed(2) + 's';
      img.style.scale = (0.6 + Math.random() * 0.8).toFixed(2);
      box.appendChild(img);
    }
    setTimeout(() => { if (screen !== 'results') box.innerHTML = ''; }, 6500);
  }

  /* ---------------- drawing loop ---------------- */

  const canvas = $('hw');
  const ctx = canvas.getContext('2d');

  function frame() {
    requestAnimationFrame(frame);
    if (screen !== 'play') return;
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const W = window.innerWidth, H = window.innerHeight;
    if (canvas.width !== Math.round(W * dpr) || canvas.height !== Math.round(H * dpr)) {
      canvas.width = Math.round(W * dpr);
      canvas.height = Math.round(H * dpr);
    }
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, W, H);
    const now = performance.now();
    PLAYERS.forEach((p) => (p.showName = players === 2));   /* 2P: name instead of 'Score' */
    if (players === 1) {
      const w = Math.min(W, H * 1.25);
      highways[0].rect = { x: (W - w) / 2, y: 0, w, h: H };
      highways[0].draw(ctx, now);
    } else {
      const top = H * 0.04;
      highways[0].rect = { x: 0, y: top, w: W / 2, h: H - top };
      highways[1].rect = { x: W / 2, y: top, w: W / 2, h: H - top };
      highways[0].draw(ctx, now);
      if (hasBoard2()) highways[1].draw(ctx, now);
      else drawRemote(highways[1], now);
      ctx.fillStyle = 'rgba(255,255,255,0.25)';
      ctx.fillRect(W / 2 - 1, top, 2, H - top);
      const a = highways[0].score, b = highways[1].score;
      const share = a + b > 0 ? a / (a + b) : 0.5;
      document.querySelector('#tug .fill').style.width = share * 100 + '%';
      const knot = document.querySelector('#tug .knot');
      knot.style.left = share * 100 + '%';
      const lead = Math.sign(a - b);
      if (lead !== frame.lead) {
        frame.lead = lead;
        knot.classList.remove('wobble');
        void knot.offsetWidth;
        knot.classList.add('wobble');
      }
    }
  }

  /* Player 2's board is on another laptop: we only know their score. */
  function drawRemote(hw, now) {
    const r = hw.rect, u = r.h / 1080;
    ctx.save();
    ctx.fillStyle = 'rgba(0,0,0,0.35)';
    ctx.fillRect(r.x, r.y, r.w, r.h);
    ctx.textAlign = 'center';
    ctx.textBaseline = 'middle';
    ctx.fillStyle = PLAYERS[1].color;
    ctx.font = `800 ${150 * u}px Fraunces, serif`;
    ctx.fillText(String(hw.score), r.x + r.w / 2, r.y + r.h * 0.45);
    ctx.fillStyle = 'rgba(255,255,255,0.8)';
    ctx.font = `600 ${22 * u}px "Source Sans 3", sans-serif`;
    ctx.fillText('PLAYER 2 · dancing on the other mat', r.x + r.w / 2, r.y + r.h * 0.45 + 110 * u);
    ctx.restore();
  }

  /* ---------------- link status (brief 10B) ---------------- */

  function renderStatus() {
    const el = $('status');
    const shown = links.filter((l) => l.status !== 'off');
    el.innerHTML = shown.map((l) => {
      const pill = l.status === 'retry' ? '<span class="pill">retrying</span>'
        : l.status === 'lost' ? '<span class="pill">board lost, plug back in</span>' : '';
      const tag = shown.length > 1 || demo ? `<span class="tag">${demo ? 'demo ' : ''}${l.name.toLowerCase()}</span>` : '';
      return `<div class="link ${l.status}">${pill}${tag}<span class="dot" title="${l.name}: ${l.status}"></span></div>`;
    }).join('');
    $('b2state').textContent = links[1].status === 'off' ? '' : links[1].status === 'lost' ? 'board 2 lost' : 'board 2 connected ✓';
  }

  links.forEach((l, i) => {
    l.addEventListener('msg', (e) => onMsg(i, e.detail));
    l.addEventListener('status', renderStatus);
    l.addEventListener('line', (e) => {
      wireLog.push({ i, ...e.detail });
      if (wireLog.length > 40) wireLog.shift();
    });
  });

  /* ---------------- connecting ---------------- */

  async function connectBoard(i) {
    if (!('serial' in navigator)) return;
    try {
      const port = await navigator.serial.requestPort();
      await links[i].open(port);
      return true;
    } catch (e) {
      if (e.name !== 'NotFoundError') toast('Could not open the board: ' + e.message);
      return false;
    }
  }

  /* Plugged back in: reopen whichever link had that port. */
  if ('serial' in navigator) {
    navigator.serial.addEventListener('connect', (e) => {
      links.forEach((l) => { if (l.port === e.target && !l.mock) l.reopen(); });
    });
  }

  function startDemo() {
    demo = true;
    mocks[0] = new DDR.MockBoard({});
    links[0].attachMock(mocks[0]);
  }

  /* In the demo, player 2 is a bot board wired to board 1. */
  function demoBoard2(on) {
    if (!demo) return;
    if (on && !mocks[1]) {
      mocks[1] = new DDR.MockBoard({ bot: true });
      mocks[0].peer = mocks[1];
      mocks[1].peer = mocks[0];
      links[1].attachMock(mocks[1]);
    }
  }

  function sendAll(cmd, fields) {
    return Promise.all(links.filter((l) => l.connected).map((l) =>
      l.send(cmd, fields).then((r) => { if (!r.ok) toast(`${l.name} said no: ${r.err}`); return r; })
        .catch(() => toast(`${l.name} didn't answer`))));
  }

  /* ---------------- buttons and keys ---------------- */

  $('b-connect').onclick = async () => {
    audio.unlock();
    if (await connectBoard(0)) go('mode');
  };
  $('b-demo').onclick = () => { audio.unlock(); startDemo(); go('mode'); };
  $('b-connect2').onclick = async () => {
    if (demo) { demoBoard2(true); renderStatus(); return; }
    await connectBoard(1);
  };
  $('b-1p').onclick = () => { players = 1; sendAll('mode', { players: 1 }); go('song'); };
  $('b-2p').onclick = () => { players = 2; demoBoard2(true); sendAll('mode', { players: 2 }); go('song'); };
  $('b-back').onclick = () => go('mode');
  $('b-hub').onclick = () => $('b-start').click();   /* the player's centre button = Next */
  $('b-start').onclick = () => go('howto');          /* pick a dance -> how to play -> start */
  $('b-howto-back').onclick = () => go('song');
  $('b-dance').onclick = async () => {
    audio.unlock();
    if (mocks[0]) mocks[0].opts.bot = $('bot').checked;
    const r = await links[0].send('start', { song: 'cooleys' }).catch(() => null);
    if (!r) toast("Board 1 didn't answer. Check the cable.");
    else if (!r.ok) toast('Board 1 said no: ' + r.err);
  };
  $('b-again').onclick = () => go('song');
  $('b-menu').onclick = () => go('mode');

  /* Offset (spec: settable at runtime): send when the slider is let go. */
  $('off').oninput = () => ($('off-val').textContent = $('off').value + ' ms');
  $('off').onchange = () => sendAll('set', { key: 'offset_ms', val: Number($('off').value) });
  $('stress').onchange = () => sendAll('stress', { on: $('stress').checked ? 1 : 0 });

  document.addEventListener('keydown', (e) => {
    if (e.repeat || e.ctrlKey || e.metaKey || e.altKey) return;
    const k = e.key.toLowerCase();
    if (k === 'd' && e.target.tagName !== 'INPUT') { $('eng').hidden = !$('eng').hidden; return; }
    if (k in KEYS && mocks[0]) { mocks[0].pad(KEYS[k]); return; }
    if (e.key === 'Escape' && screen === 'play') sendAll('stop');
  });

  /* ---------------- engineer panel ---------------- */

  function logDt(i, m) {
    dtLog.unshift({ i, j: m.j, dt: m.dt, z: m.z });
    if (dtLog.length > 24) dtLog.pop();
  }

  setInterval(() => {
    if ($('eng').hidden) return;
    $('eng-links').innerHTML = links.filter((l) => l.status !== 'off').map((l) => {
      const st = l.lastStats, bs = l.boardState;
      return `<div class="eng-link"><b>${l.name}</b> ${l.mock ? '(pretend)' : ''} · ${l.status}
state ${bs ? bs.s : '?'} · players ${bs ? bs.pl : '?'} · offset ${bs ? bs.off : '?'} ms
rx ${l.stats.rx} · bad CRC ${l.stats.bad} · lost lines ${l.stats.gaps} · retries ${l.stats.retries} · failed ${l.stats.failed}
clock: page = board + ${l.clockK === null ? '?' : l.clockK.toFixed(1)} ms${st ? `
judge latency avg ${st.lat[0]} max ${st.lat[1]} µs (${st.lat[2]} hits) · drops ${st.drop.join('/')}
stack free ${st.hwm.join('/')} · heap ${st.heap}` : ''}${l.lastPeer ? `
peer wire up ${l.lastPeer.up} · good ${l.lastPeer.good} · bad ${l.lastPeer.bad}` : ''}</div>`;
    }).join('');
    $('eng-dt').innerHTML = dtLog.map((d) => `<span class="${d.j}">${d.i ? 'P2 ' : ''}${DDR.LANES[d.z].key} ${d.j} ${d.dt > 0 ? '+' : ''}${d.dt}</span>`).join('');
    $('eng-log').innerHTML = wireLog.slice().reverse().map((w) =>
      `<span class="${w.dir}">${w.i + 1}${w.dir === 'tx' ? '→' : w.dir === 'bad' ? '✗' : '←'} ${escapeHtml(w.text)}</span>`).join('\n');
  }, 250);

  /* ?demo&screen=results: made-up totals, to look at the results screen quickly */
  function fakeResults() {
    ends[0] = { score: 66, p: 20, g: 3, o: 0, m: 1, acc: 92 };
    ends[1] = { score: 58, p: 15, g: 6, o: 1, m: 2, acc: 81 };
    battle = { res: 'win', me: 66, them: 58 };
    screen = 'play';
    showResults();
  }

  function escapeHtml(s) {
    return s.replace(/[&<>]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;' }[c]));
  }

  /* ---------------- boot ---------------- */

  if (!('serial' in navigator)) {
    $('b-connect').disabled = true;
    $('no-serial').hidden = false;
  }

  Promise.all([loadArt(), document.fonts.ready]).then(() => {
    requestAnimationFrame(frame);
    /* ?demo&screen=play opens straight into a screen, for screenshots */
    const q = new URLSearchParams(location.search);
    if (q.has('eng')) $('eng').hidden = false;
    if (q.has('demo')) {
      startDemo();
      if (q.get('players') === '2') { players = 2; demoBoard2(true); }
      sendAll('mode', { players });
      if (q.has('bot')) { $('bot').checked = true; mocks[0].opts.bot = true; }
      show(q.get('screen') || 'mode');
      if (q.get('screen') === 'results') { players = q.get('players') === '2' ? 2 : 1; fakeResults(); }
      if (q.get('screen') === 'play') setTimeout(() => $('b-dance').click(), 300);
    } else {
      show('connect');
    }
  });
})();
