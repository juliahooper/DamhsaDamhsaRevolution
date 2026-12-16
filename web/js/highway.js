/*
 * highway.js - one tilted highway on a canvas (design brief 6C, 8C, 9A).
 *
 * The lanes are a trapezoid: narrow at the top, wide at the receptors (88% of
 * the height). A note's x, y and size come from mixing the top edge and the
 * bottom edge by t = 1 - (due - now) / LEAD_MS, so it slides towards the dancer.
 * Notes are filled shamrocks in the lane colour, receptors are outlines.
 *
 * The board does the judging; this file only shows it:
 *   cue  -> add a note        hit  -> remove it, stamp the word, fly shamrocks
 *   miss -> red lane + shake  popup -> great / bad / sevens banner
 */
(function () {
  'use strict';
  const DDR = (window.DDR = window.DDR || {});

  const LEAD_MS = 2200;          /* how long a note is on screen before its moment */
  const TOP_Y = 0.07, RECV_Y = 0.88;
  const TOP_W = 0.34;            /* top edge width as a share of the bottom edge */
  const STAMP_MS = 700, POPUP_MS = 1100, FLY_MS = 500, BURST_MS = 1200, MISS_MS = 260;

  /* Lane order on screen = square index from the board (dance.h): LB LF RF RB. */
  const LANES = [
    { key: 'LB', name: 'Left back',   colorName: 'Blue',   color: '#3f8cff' },
    { key: 'LF', name: 'Left front',  colorName: 'Pink',   color: '#ff5fb0' },
    { key: 'RF', name: 'Right front', colorName: 'Purple', color: '#a35cff' },
    { key: 'RB', name: 'Right back',  colorName: 'Yellow', color: '#fff04a' },
  ];

  /* The board's judgement letters -> the big stamp. Change the words here. */
  const STAMP = {
    P: { text: 'Ar fheabhas!', color: '#ffd23f' },
    G: { text: 'Go maith',      color: '#ffd23f' },
    O: { text: 'Ceart go leor', color: '#ffd23f' },
    M: { text: 'Caillte',       color: '#9aa0a6' },
  };

  /* Spec 4.4: the board only says which pop-up; the words live here. */
  const POPUP_TEXT = {
    great:  'Maith thú!',
    bad:    'Ó, a thiarcais!',
    sevens: 'Sevens bonus! +20',
  };

  const reduceMotion = () => window.matchMedia('(prefers-reduced-motion: reduce)').matches;

  /* ---------- sprites: the Canva shamrock, trimmed and tinted ---------- */

  function trimBox(img, w, h) {
    const c = document.createElement('canvas');
    c.width = w; c.height = h;
    const g = c.getContext('2d');
    g.drawImage(img, 0, 0, w, h);
    try {
      const d = g.getImageData(0, 0, w, h).data;
      let x0 = w, y0 = h, x1 = -1, y1 = -1;
      for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
        if (d[(y * w + x) * 4 + 3] > 8) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
      }
      if (x1 < 0) return { x: 0, y: 0, w, h };
      return { x: x0, y: y0, w: x1 - x0 + 1, h: y1 - y0 + 1 };
    } catch (e) {
      return { x: 0, y: 0, w, h };     /* canvas tainted (page opened as a file): no trim */
    }
  }

  /* Draw the image trimmed to its own shape, square, size px, in one colour. */
  function tinted(img, color, size) {
    const W = 600, H = Math.round(600 * (img.naturalHeight || 750) / (img.naturalWidth || 600));
    const box = trimBox(img, W, H);
    const c = document.createElement('canvas');
    c.width = c.height = size;
    const g = c.getContext('2d');
    const s = (size * 0.94) / Math.max(box.w, box.h);
    const dw = box.w * s, dh = box.h * s;
    const src = document.createElement('canvas');
    src.width = W; src.height = H;
    src.getContext('2d').drawImage(img, 0, 0, W, H);
    g.drawImage(src, box.x, box.y, box.w, box.h, (size - dw) / 2, (size - dh) / 2, dw, dh);
    g.globalCompositeOperation = 'source-in';
    g.fillStyle = color;
    g.fillRect(0, 0, size, size);
    return c;
  }

  DDR.makeSprites = function (filledImg, outlineImg) {
    const sp = { note: [], recv: [], white: tinted(filledImg, '#ffffff', 128) };
    LANES.forEach((l) => {
      sp.note.push(tinted(filledImg, l.color, 128));
      sp.recv.push(tinted(outlineImg, l.color, 128));
    });
    sp.gold = tinted(filledImg, '#ffd23f', 128);
    sp.lime = tinted(filledImg, '#7cb82f', 256);
    return sp;
  };

  const lerp = (a, b, t) => a + (b - a) * t;
  const easeOut = (t) => 1 - Math.pow(1 - t, 3);

  class Highway {
    /* link: whose clock the due times are on. player: {label, color}. */
    constructor(sprites, player) {
      this.sp = sprites;
      this.player = player;
      this.link = null;
      this.reset();
    }

    reset() {
      this.notes = [];       /* {z, due} due in device ms */
      this.fx = [];          /* short-lived effects */
      this.score = 0;
      this.combo = 0;
      this.stamp = null;
      this.popup = null;
      this.missAt = [-1e9, -1e9, -1e9, -1e9];
      this.hitAt = [-1e9, -1e9, -1e9, -1e9];
      this.shakeAt = -1e9;
      this.plan = null;      /* from the go event: times the count-in */
      this.ended = false;
      this.beatAt = -1e9;
      this.shown = 0;          /* the score on screen rolls towards the real one */
      this.scoreAt = -1e9;
      this.comboAt = -1e9;
      this.lastDraw = null;
    }

    /* The board's beat: every beat of the music (one slot). n = count, b = beat
     * in the count (0 = its "1"). at = when the board ticked, on our clock. */
    onBeat(n, b, at) {
      this.beatAt = at;
    }

    /* go: MP3 position 0 is at device ms t0. Remember what the count-in needs:
     * the slot length, the anchor, and the "1" of the first step's count. */
    onGo(m) {
      this.plan = {
        t0: m.t0,
        slotMs: m.slot_us / 1000,
        anchorMs: m.anchor_us / 1000,
        start: Math.floor((m.first || 0) / 4) * 4,
      };
    }

    /* ---------- messages from the board ---------- */

    onCue(m, due) {
      for (let z = 0; z < 4; z++) if (m & (1 << z)) this.notes.push({ z, due });
    }

    /* The nearest note on that lane that hasn't been dealt with. */
    _take(z, nowDev) {
      let best = -1, bestD = Infinity;
      this.notes.forEach((n, i) => {
        if (n.z !== z) return;
        const d = Math.abs(n.due - nowDev);
        if (d < bestD) { bestD = d; best = i; }
      });
      return best >= 0 ? this.notes.splice(best, 1)[0] : null;
    }

    /* A miss is always the oldest note on its lane: the board judges in order. The
     * nearest one could be a note that hasn't reached the line yet. */
    _takeOldest(z) {
      let best = -1;
      this.notes.forEach((n, i) => { if (n.z === z && (best < 0 || n.due < this.notes[best].due)) best = i; });
      if (best >= 0) this.notes.splice(best, 1);
    }

    onHit(msg, now) {
      if (typeof msg.score === 'number' && msg.score !== this.score) { this.score = msg.score; this.scoreAt = now; }
      if (msg.j === 'S') return;                       /* stray: engineer panel only */
      const nowDev = this.link ? this.link.perfToDev(now) : 0;
      this._take(msg.z, nowDev);
      this.combo++;
      this.comboAt = now;
      this.hitAt[msg.z] = now;
      this.stamp = { j: msg.j, at: now, combo: this.combo };
      const p = this._lanePos(msg.z, 1);
      [[-1, -0.6], [0, -1], [1, -0.6]].forEach(([dx, dy]) => this.fx.push({ kind: 'fly', z: msg.z, x: p.x, y: p.y, dx, dy, at: now }));
      this.fx.push({ kind: 'ring', z: msg.z, x: p.x, y: p.y, at: now, gold: msg.j === 'P' });
      if (msg.j === 'P') {
        /* perfect: gold four-point stars, the poster's sparkles, thrown out of the receptor */
        for (let i = 0; i < 6; i++) {
          const a = -Math.PI / 2 + (i - 2.5) * 0.42 + (Math.random() - 0.5) * 0.2;
          this.fx.push({ kind: 'star', x: p.x, y: p.y, a, v: 0.8 + Math.random() * 0.5, at: now });
        }
      }
      if (this.combo > 0 && this.combo % 25 === 0) this.fx.push({ kind: 'burst', n: this.combo, at: now });
    }

    onMiss(msg, now) {
      this._takeOldest(msg.z);
      if (this.combo > 0) this.comboAt = now;
      this.combo = 0;
      this.missAt[msg.z] = now;
      this.shakeAt = now;
      this.stamp = { j: 'M', at: now, combo: 0 };
    }

    onPopup(k, now) { this.popup = { text: POPUP_TEXT[k] || k, k, at: now }; }

    /* ---------- drawing ---------- */

    /* rect: {x, y, w, h} in css px. Geometry is worked out per frame so resizes just work. */
    _geom() {
      const r = this.rect;
      const bottomW = Math.min(r.w * 0.86, r.h * 0.95);
      const cx = r.x + r.w / 2;
      return {
        cx, topY: r.y + r.h * TOP_Y, recvY: r.y + r.h * RECV_Y,
        bottomW, topW: bottomW * TOP_W, laneBottom: bottomW / 4,
      };
    }

    /* Point at the centre of lane z, a share t of the way from top (0) to receptor (1). */
    _lanePos(z, t) {
      const g = this._geom();
      const w = lerp(g.topW, g.bottomW, t);
      return { x: g.cx - w / 2 + (w / 4) * (z + 0.5), y: lerp(g.topY, g.recvY, t), lane: w / 4 };
    }

    draw(ctx, now) {
      if (!this.rect) return;
      const g = this._geom();
      const r = this.rect;

      ctx.save();
      const shake = now - this.shakeAt;
      if (shake < MISS_MS && !reduceMotion()) {
        const a = (1 - shake / MISS_MS) * 7;
        ctx.translate(Math.sin(shake / 18) * a, 0);
      }

      /* the dark column behind the lanes (brief 3A: 55% black) */
      const over = 0.12;
      const tw = g.topW * (1 + over * 1.4);
      const yEnd = r.y + r.h;
      const bwEnd = lerp(g.topW, g.bottomW, (yEnd - g.topY) / (g.recvY - g.topY)) * (1 + over);
      ctx.beginPath();
      ctx.moveTo(g.cx - tw / 2, g.topY - 14);
      ctx.lineTo(g.cx + tw / 2, g.topY - 14);
      ctx.lineTo(g.cx + bwEnd / 2, yEnd);
      ctx.lineTo(g.cx - bwEnd / 2, yEnd);
      ctx.closePath();
      ctx.fillStyle = 'rgba(0,0,0,0.55)';
      ctx.fill();

      /* lane lines and lane tint, fading into the distance */
      for (let z = 0; z < 4; z++) {
        const a = this._edge(z, 0), b = this._edge(z + 1, 0), c = this._edge(z + 1, 1.12), d = this._edge(z, 1.12);
        const grad = ctx.createLinearGradient(0, g.topY, 0, g.recvY);
        const col = LANES[z].color;
        const miss = now - this.missAt[z];
        const hit = now - this.hitAt[z];
        if (miss < MISS_MS * 1.4) {
          const k = 1 - miss / (MISS_MS * 1.4);
          grad.addColorStop(0, `rgba(255,40,40,${0.1 * k})`);
          grad.addColorStop(1, `rgba(255,40,40,${0.55 * k})`);
        } else {
          const boost = hit < 220 ? (1 - hit / 220) * 0.25 : 0;
          grad.addColorStop(0, hexA(col, 0));
          grad.addColorStop(1, hexA(col, 0.16 + boost));
        }
        ctx.beginPath();
        ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.lineTo(c.x, c.y); ctx.lineTo(d.x, d.y);
        ctx.closePath();
        ctx.fillStyle = grad;
        ctx.fill();
      }
      ctx.strokeStyle = 'rgba(255,255,255,0.18)';
      ctx.lineWidth = 1.5;
      for (let i = 0; i <= 4; i++) {
        const a = this._edge(i, 0), b = this._edge(i, 1.12);
        ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
      }
      /* the line the notes land on */
      const beatK = Math.max(0, 1 - (now - this.beatAt) / 260);
      ctx.strokeStyle = `rgba(255,255,255,${0.35 + 0.5 * beatK})`;
      ctx.lineWidth = 2 + 3 * beatK;
      ctx.beginPath();
      ctx.moveTo(g.cx - g.bottomW / 2, g.recvY); ctx.lineTo(g.cx + g.bottomW / 2, g.recvY);
      ctx.stroke();

      /* receptors: outline shamrocks, they pulse when stepped */
      for (let z = 0; z < 4; z++) {
        const p = this._lanePos(z, 1);
        const hit = now - this.hitAt[z];
        const pop = hit < 160 ? 1 + 0.14 * (1 - hit / 160) : 1;
        const beat = now - this.beatAt;
        const pulse = beat < 220 && !reduceMotion() ? 1 + 0.07 * (1 - beat / 220) : 1;
        const s = p.lane * 0.78 * pop * pulse;
        ctx.globalAlpha = 0.95;
        ctx.drawImage(this.sp.recv[z], p.x - s / 2, p.y - s / 2, s, s);
        ctx.globalAlpha = 1;
      }

      /* notes, far ones first so near ones sit on top */
      const nowDev = this.link ? this.link.perfToDev(now) : null;
      if (nowDev !== null) {
        const keep = [];
        const list = this.notes.slice().sort((a, b) => b.due - a.due);
        for (const n of list) {
          const t = 1 - (n.due - nowDev) / LEAD_MS;
          if (t > 1.25) continue;                         /* long past: the miss will clear it */
          keep.push(n);
          if (t < 0) continue;
          const p = this._lanePos(n.z, t);
          const s = p.lane * 0.74 * lerp(0.55, 1, t);
          ctx.globalAlpha = Math.min(1, t * 5) * (t > 1 ? Math.max(0, 1 - (t - 1) * 4) : 1);
          /* upright all the way down: a still shape in its own lane colour is
           * the easiest thing to read at a glance (spinning made it harder) */
          ctx.drawImage(this.sp.note[n.z], p.x - s / 2, p.y - s / 2, s, s);
        }
        ctx.globalAlpha = 1;
        this.notes = this.notes.filter((n) => keep.includes(n));
      }
      ctx.restore();

      this._drawFx(ctx, now, g);
      this._drawHud(ctx, now, g);
    }

    _edge(i, t) {
      const g = this._geom();
      const w = lerp(g.topW, g.bottomW, t);
      return { x: g.cx - w / 2 + (w / 4) * i, y: lerp(g.topY, g.recvY, t) };
    }

    _drawFx(ctx, now, g) {
      const u = this.rect.h / 1080;
      this.fx = this.fx.filter((f) => {
        const age = now - f.at;
        if (f.kind === 'fly') {
          if (age > FLY_MS) return false;
          const k = age / FLY_MS;
          const dist = easeOut(k) * 95 * u;
          const s = 30 * u * (1 - k * 0.4);
          ctx.globalAlpha = 1 - k;
          ctx.drawImage(this.sp.note[f.z], f.x + f.dx * dist - s / 2, f.y + f.dy * dist - s / 2, s, s);
          ctx.globalAlpha = 1;
          return true;
        }
        if (f.kind === 'ring') {
          const dur = 420;
          if (age > dur) return false;
          const k = easeOut(age / dur);
          ctx.globalAlpha = 1 - age / dur;
          ctx.strokeStyle = f.gold ? '#ffd23f' : LANES[f.z].color;
          ctx.lineWidth = (6 - 4 * k) * u;
          ctx.beginPath();
          ctx.ellipse(f.x, f.y, (40 + 70 * k) * u, (16 + 28 * k) * u, 0, 0, Math.PI * 2);
          ctx.stroke();
          ctx.globalAlpha = 1;
          return true;
        }
        if (f.kind === 'star') {
          const dur = 560;
          if (age > dur) return false;
          const k = age / dur;
          const d = easeOut(k) * 150 * u * f.v;
          ctx.globalAlpha = 1 - k * k;
          star(ctx, f.x + Math.cos(f.a) * d, f.y + Math.sin(f.a) * d, (16 - 8 * k) * u, '#ffd23f');
          ctx.globalAlpha = 1;
          return true;
        }
        if (f.kind === 'burst') {
          if (age > BURST_MS) return false;
          const k = age / BURST_MS;
          const cy = lerp(g.topY, g.recvY, 0.45);
          ctx.save();
          ctx.globalAlpha = 1 - k;
          ctx.strokeStyle = '#ffffff';
          for (let i = 0; i < 4; i++) {
            const rr = (40 + i * 34 + easeOut(k) * 160) * u;
            ctx.lineWidth = (3 - i * 0.5) * u;
            ctx.beginPath(); ctx.arc(g.cx, cy, rr, 0, Math.PI * 2); ctx.stroke();
          }
          const s = (110 + 30 * Math.sin(k * Math.PI)) * u;
          ctx.drawImage(this.sp.gold, g.cx - s / 2, cy - s / 2, s, s);
          ctx.font = `800 ${44 * u}px Fraunces, serif`;
          ctx.textAlign = 'center';
          ctx.textBaseline = 'middle';
          ctx.fillStyle = '#1b1b1b';
          ctx.fillText(String(f.n), g.cx, cy + 4 * u);
          ctx.restore();
          return true;
        }
        return false;
      });

      /* the big Irish stamp: scale 0.4 -> 1.12 -> 1, then fade over 700 ms */
      if (this.stamp) {
        const age = now - this.stamp.at;
        if (age > STAMP_MS) this.stamp = null;
        else {
          const st = STAMP[this.stamp.j];
          const k = age / STAMP_MS;
          let sc = 1;
          if (age < 110) sc = lerp(0.4, 1.12, age / 110);
          else if (age < 200) sc = lerp(1.12, 1, (age - 110) / 90);
          const y = lerp(g.topY, g.recvY, 0.52);
          ctx.save();
          ctx.translate(g.cx, y);
          ctx.scale(sc, sc);
          ctx.globalAlpha = k < 0.55 ? 1 : 1 - (k - 0.55) / 0.45;
          ctx.textAlign = 'center';
          ctx.textBaseline = 'middle';
          ctx.font = `900 ${52 * u}px Fraunces, serif`;
          ctx.lineJoin = 'round';
          ctx.lineWidth = 9 * u;
          ctx.strokeStyle = '#1b1b1b';
          ctx.strokeText(st.text, 0, 0);
          ctx.fillStyle = st.color;
          ctx.fillText(st.text, 0, 0);
          if (this.stamp.combo > 1) {
            ctx.font = `700 ${22 * u}px "Source Sans 3", sans-serif`;
            ctx.lineWidth = 5 * u;
            ctx.strokeText(this.stamp.combo + ' combo', 0, 46 * u);
            ctx.fillStyle = '#ffffff';
            ctx.fillText(this.stamp.combo + ' combo', 0, 46 * u);
          }
          ctx.restore();
        }
      }

      /* great / bad / sevens banner, about 1 s */
      if (this.popup) {
        const age = now - this.popup.at;
        if (age > POPUP_MS) this.popup = null;
        else {
          const k = age / POPUP_MS;
          const y = lerp(g.topY, g.recvY, 0.24);
          const sc = age < 140 ? lerp(0.6, 1, easeOut(age / 140)) : 1;
          ctx.save();
          ctx.translate(g.cx, y);
          ctx.scale(sc, sc);
          ctx.globalAlpha = k < 0.7 ? 1 : 1 - (k - 0.7) / 0.3;
          ctx.font = `800 italic ${40 * u}px Fraunces, serif`;
          ctx.textAlign = 'center';
          ctx.textBaseline = 'middle';
          const w = ctx.measureText(this.popup.text).width + 56 * u;
          const h = 70 * u;
          const bg = this.popup.k === 'bad' ? '#5a5f66' : this.popup.k === 'sevens' ? '#ffd23f' : '#7cb82f';
          roundRect(ctx, -w / 2, -h / 2, w, h, h / 2);
          ctx.fillStyle = bg;
          ctx.fill();
          ctx.lineWidth = 4 * u;
          ctx.strokeStyle = '#ffffff';
          ctx.stroke();
          ctx.fillStyle = this.popup.k === 'sevens' ? '#1b1b1b' : '#ffffff';
          ctx.fillText(this.popup.text, 0, 2 * u);
          ctx.restore();
        }
      }
    }

    _drawHud(ctx, now, g) {
      const r = this.rect, u = r.h / 1080;
      const pad = 34 * u;
      const dt = this.lastDraw === null ? 16 : now - this.lastDraw;
      this.lastDraw = now;
      this.shown += (this.score - this.shown) * Math.min(1, dt / 90);
      if (Math.abs(this.score - this.shown) < 0.5) this.shown = this.score;
      const bump = (at) => (reduceMotion() ? 1 : 1 + 0.18 * Math.max(0, 1 - (now - at) / 200));

      ctx.save();
      ctx.textBaseline = 'top';
      /* score top left */
      ctx.textAlign = 'left';
      ctx.fillStyle = 'rgba(255,255,255,0.8)';
      ctx.font = `600 ${18 * u}px "Source Sans 3", sans-serif`;
      ctx.fillText(this.player && this.player.showName ? this.player.label : 'Score', r.x + pad, r.y + pad);
      ctx.fillStyle = this.player ? this.player.color : '#ffffff';
      ctx.font = `800 ${48 * u}px Fraunces, serif`;
      drawScaled(ctx, String(Math.round(this.shown)), r.x + pad, r.y + pad + 22 * u, bump(this.scoreAt), 'left');
      /* combo top right */
      ctx.textAlign = 'right';
      ctx.fillStyle = 'rgba(255,255,255,0.8)';
      ctx.font = `600 ${18 * u}px "Source Sans 3", sans-serif`;
      ctx.fillText('Combo', r.x + r.w - pad, r.y + pad);
      ctx.fillStyle = this.combo ? '#ffffff' : 'rgba(255,255,255,0.45)';
      ctx.font = `800 ${48 * u}px Fraunces, serif`;
      drawScaled(ctx, String(this.combo), r.x + r.w - pad, r.y + pad + 22 * u, bump(this.comboAt), 'right');
      ctx.restore();

      this._drawCountIn(ctx, now, g, u);
    }

    /* Where we are in the count-in: the 4 beats (slots) before the count that
     * holds the first step. On Cooley's Reel the first step is on count 9, so this
     * is the 4 beats of count 8 (12.71-14.14 s into the MP3).
     * Worked out from the go event's t0 on the board's clock, so it lands on the
     * clicks themselves, not on when a message arrived. Returns {k, age}:
     * k = 1..4 for "5, 6, 7, 8", k = 5 for "Damhsa!", or null. */
    _countInAt(now) {
      const p = this.plan;
      const nowDev = p && this.link ? this.link.perfToDev(now) : null;
      if (nowDev === null) return null;
      const s = (nowDev - p.t0 - p.anchorMs) / p.slotMs;     /* slot number, fractional */
      if (s >= p.start) {
        const age = (s - p.start) * p.slotMs;
        return age <= 900 ? { k: 5, age } : null;
      }
      const k = Math.floor(s) - (p.start - 4) + 1;
      if (k < 1) return null;
      return { k, age: (s - Math.floor(s)) * p.slotMs };
    }

    /* The lead-in, counted like a teacher: a big gold "5, 6, 7, 8" with a ring
     * of 4 dots filling up, then "Damhsa!" (dance!) on the first step's count. */
    _drawCountIn(ctx, now, g, u) {
      const c = this._countInAt(now);
      if (!c) return;
      const age = c.age;
      const cx = g.cx, cy = lerp(g.topY, g.recvY, 0.42);
      ctx.save();
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';

      if (c.k === 5) {
        if (age > 900) { ctx.restore(); return; }
        const k = age / 900;
        const sc = age < 140 ? lerp(0.5, 1.15, age / 140) : lerp(1.15, 1, Math.min(1, (age - 140) / 160));
        ctx.globalAlpha = k < 0.6 ? 1 : 1 - (k - 0.6) / 0.4;
        ctx.translate(cx, lerp(g.topY, g.recvY, 0.22));     /* above the stamp */
        ctx.scale(sc, sc);
        ctx.font = `900 italic ${110 * u}px Fraunces, serif`;
        ctx.lineJoin = 'round';
        ctx.lineWidth = 12 * u;
        ctx.strokeStyle = '#1b1b1b';
        ctx.strokeText('Damhsa!', 0, 0);
        ctx.fillStyle = '#ffd23f';
        ctx.fillText('Damhsa!', 0, 0);
        ctx.restore();
        return;
      }

      /* the ring: one dot per count, filled up to this one */
      const R = 120 * u, k = c.k;                   /* 1..4 */
      for (let i = 0; i < 4; i++) {
        const a = -Math.PI / 2 + (i / 4) * Math.PI * 2;
        const on = i < k;
        const fresh = i === k - 1 ? Math.max(0, 1 - age / 300) : 0;
        ctx.beginPath();
        ctx.arc(cx + Math.cos(a) * R, cy + Math.sin(a) * R, (on ? 10 + 7 * fresh : 7) * u, 0, Math.PI * 2);
        ctx.fillStyle = on ? '#ffd23f' : 'rgba(255,255,255,0.22)';
        ctx.fill();
      }

      const last4 = true;                           /* every count is a gold 5-8 */
      const label = String(k + 4);
      const sc = reduceMotion() ? 1 : age < 120 ? lerp(last4 ? 1.6 : 1.25, 1, easeOut(age / 120)) : 1;
      ctx.translate(cx, cy);
      ctx.scale(sc, sc);
      ctx.font = `900 ${(last4 ? 120 : 64) * u}px Fraunces, serif`;
      ctx.fillStyle = last4 ? '#ffd23f' : 'rgba(255,255,255,0.9)';
      ctx.fillText(label, 0, 4 * u);
      ctx.restore();

      ctx.save();
      ctx.textAlign = 'center';
      ctx.fillStyle = 'rgba(255,255,255,0.85)';
      ctx.font = `600 ${22 * u}px "Source Sans 3", sans-serif`;
      ctx.fillText('Get ready', cx, cy + R + 44 * u);
      ctx.restore();
    }
  }

  /* Text drawn at a scale around its own baseline corner (for the bumps). */
  function drawScaled(ctx, text, x, y, sc, align) {
    ctx.save();
    ctx.translate(x, y);
    ctx.scale(sc, sc);
    ctx.textAlign = align;
    ctx.fillText(text, 0, 0);
    ctx.restore();
  }

  /* The poster's four-point sparkle star. */
  function star(ctx, x, y, r, color) {
    ctx.beginPath();
    for (let i = 0; i < 8; i++) {
      const a = (i / 8) * Math.PI * 2 - Math.PI / 2;
      const rr = i % 2 === 0 ? r : r * 0.28;
      ctx.lineTo(x + Math.cos(a) * rr, y + Math.sin(a) * rr);
    }
    ctx.closePath();
    ctx.fillStyle = color;
    ctx.fill();
  }

  function hexA(hex, a) {
    const n = parseInt(hex.slice(1), 16);
    return `rgba(${n >> 16},${(n >> 8) & 255},${n & 255},${a})`;
  }

  function roundRect(ctx, x, y, w, h, r) {
    ctx.beginPath();
    ctx.moveTo(x + r, y);
    ctx.arcTo(x + w, y, x + w, y + h, r);
    ctx.arcTo(x + w, y + h, x, y + h, r);
    ctx.arcTo(x, y + h, x, y, r);
    ctx.arcTo(x, y, x + w, y, r);
    ctx.closePath();
  }

  DDR.Highway = Highway;
  DDR.LANES = LANES;
  DDR.STAMP = STAMP;
  DDR.POPUP_TEXT = POPUP_TEXT;
})();
