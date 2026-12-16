/*
 * serial.js - the laptop end of the board link.
 *
 * Same wire format as firmware/main/protocol.h:
 *     {"t":"hit","q":57,"ts":18234,"z":2,"j":"P","dt":-12,"score":41}*3F2A\n
 * - '\n' ends a frame; a line that is too long or has a bad CRC is dropped.
 * - CRC-16/CCITT-FALSE of the JSON payload, 4 hex digits after '*'.
 * - Every command carries an "id"; the board answers {"t":"ack","id":..}.
 *   No ack in 300 ms -> send the same frame again (the board ignores repeats by id).
 * - "q" counts device messages, so a gap means a lost line.
 * - "ts" is device time in ms. clock maps it onto performance.now() so the page
 *   can draw notes and start the MP3 at the board's moments.
 */
(function () {
  'use strict';
  const DDR = (window.DDR = window.DDR || {});

  const LINE_MAX = 160;          /* PROTO_LINE_MAX in the firmware */
  const RETRY_MS = 300;
  const RETRIES = 5;
  const LOST_MS = 3000;          /* no line for this long -> "board lost" */
  const CLOCK_WINDOW_MS = 10000; /* clock estimate uses the last 10 s of lines */

  const enc = new TextEncoder();

  /* CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF. "123456789" -> 0x29B1. */
  function crc16(str) {
    let crc = 0xffff;
    for (const b of enc.encode(str)) {
      crc ^= b << 8;
      for (let i = 0; i < 8; i++) crc = crc & 0x8000 ? ((crc << 1) ^ 0x1021) & 0xffff : (crc << 1) & 0xffff;
    }
    return crc;
  }

  function frame(obj) {
    const payload = JSON.stringify(obj);
    return payload + '*' + crc16(payload).toString(16).toUpperCase().padStart(4, '0') + '\n';
  }

  /* One received line (without '\n') -> object, or null if the CRC or JSON is bad. */
  function parseLine(line) {
    const star = line.lastIndexOf('*');
    if (star < 0 || line.length - star < 5) return null;
    const payload = line.slice(0, star);
    if (crc16(payload) !== parseInt(line.slice(star + 1, star + 5), 16)) return null;
    try { return JSON.parse(payload); } catch (e) { return null; }
  }

  /*
   * Link: one board. Works over Web Serial (open) or a pretend board (attachMock).
   * Events: 'msg' (detail = parsed object), 'status' (detail = off|ok|retry|lost),
   *         'line' (detail = {dir:'rx'|'tx'|'bad', text}) for the engineer panel.
   */
  class Link extends EventTarget {
    constructor(name) {
      super();
      this.name = name;
      this.port = null;
      this.mock = null;
      this.status = 'off';
      /* Random first id, 1..65535: after a page reload our ids don't start
       * again at 1, so the board can't mistake a new command for a retry of
       * the last one it saw (same idea as the board's peer ids, game.c). */
      this.nextId = 1 + Math.floor(Math.random() * 65535);
      this.pending = new Map();      /* id -> {frame, tries, timer, resolve} */
      this.lastQ = null;
      this.stats = { rx: 0, bad: 0, gaps: 0, retries: 0, failed: 0 };
      this.clockSamples = [];        /* {at, k} with k = perfNow - ts */
      this.clockK = null;
      this.lastRx = 0;
      this.rxBuf = '';
      this.watchdog = setInterval(() => this._checkAlive(), 250);
    }

    get connected() { return this.status === 'ok' || this.status === 'retry'; }

    /* ---------- transports ---------- */

    async open(port) {
      this.port = port;
      await port.open({ baudRate: 115200 });
      this._setStatus('ok');
      this.lastRx = performance.now();
      this._readLoop();
      this.send('hello').catch(() => {});
    }

    async _readLoop() {
      const dec = new TextDecoder();
      while (this.port && this.port.readable) {
        const reader = this.port.readable.getReader();
        this.reader = reader;
        try {
          for (;;) {
            const { value, done } = await reader.read();
            if (done) break;
            this._feed(dec.decode(value, { stream: true }));
          }
        } catch (e) {
          /* unplugged or a framing error from the USB chip: fall through */
        } finally {
          reader.releaseLock();
        }
        if (!this.port || !this.port.readable) break;
      }
      this._setStatus('lost');
    }

    /* The board was plugged back in: open the same port again. */
    async reopen() {
      if (!this.port) return;
      try { await this.port.close(); } catch (e) { /* already closed */ }
      try {
        await this.port.open({ baudRate: 115200 });
        this._setStatus('ok');
        this.lastRx = performance.now();
        this.clockSamples = [];
        this._readLoop();
        this.send('hello').catch(() => {});
      } catch (e) {
        this._setStatus('lost');
      }
    }

    attachMock(mock) {
      this.mock = mock;
      mock.onLine = (text) => this._feed(text);
      this._setStatus('ok');
      this.lastRx = performance.now();
      this.send('hello').catch(() => {});
    }

    async _write(text) {
      this.dispatchEvent(new CustomEvent('line', { detail: { dir: 'tx', text: text.trim() } }));
      if (this.mock) { this.mock.receive(text); return; }
      if (!this.port || !this.port.writable) return;
      const w = this.port.writable.getWriter();
      try { await w.write(enc.encode(text)); } finally { w.releaseLock(); }
    }

    /* ---------- receive ---------- */

    _feed(chunk) {
      for (const ch of chunk) {
        if (ch === '\r') continue;
        if (ch !== '\n') {
          if (this.rxBuf.length < LINE_MAX) this.rxBuf += ch;
          else this.rxBuf = '\u0000';     /* overflow marker: drop this line */
          continue;
        }
        const line = this.rxBuf;
        this.rxBuf = '';
        if (line.length) this._onLine(line);
      }
    }

    _onLine(line) {
      const now = performance.now();
      const msg = line.includes('\u0000') ? null : parseLine(line);
      if (!msg) {
        this.stats.bad++;
        this.dispatchEvent(new CustomEvent('line', { detail: { dir: 'bad', text: line } }));
        return;
      }
      this.stats.rx++;
      this.lastRx = now;
      if (this.status !== 'ok' && this.status !== 'retry') this._setStatus('ok');
      this.dispatchEvent(new CustomEvent('line', { detail: { dir: 'rx', text: line } }));

      if (typeof msg.q === 'number') {
        if (this.lastQ !== null && msg.q > this.lastQ + 1) this.stats.gaps += msg.q - this.lastQ - 1;
        if (this.lastQ !== null && msg.q < this.lastQ) this.clockSamples = [];   /* board rebooted */
        this.lastQ = msg.q;
      }
      if (typeof msg.ts === 'number') this._clockSample(now, msg.ts);

      if (msg.t === 'ack') {
        const p = this.pending.get(msg.id);
        if (p) {
          clearTimeout(p.timer);
          this.pending.delete(msg.id);
          this._refreshRetry();
          p.resolve({ ok: msg.ok, err: msg.err });
        }
      }
      this.dispatchEvent(new CustomEvent('msg', { detail: msg }));
    }

    /* ---------- clock: device ms -> performance.now() ms ----------
     * Every line leaves the board a little after its ts, so perfNow - ts is the
     * true offset plus a delay that is never negative. The smallest one seen
     * lately is the closest to the true offset. */
    _clockSample(now, ts) {
      const k = now - ts;
      this.clockSamples.push({ at: now, k });
      while (this.clockSamples.length && now - this.clockSamples[0].at > CLOCK_WINDOW_MS) this.clockSamples.shift();
      let min = Infinity;
      for (const s of this.clockSamples) if (s.k < min) min = s.k;
      this.clockK = min;
    }

    devToPerf(ms) { return this.clockK === null ? null : ms + this.clockK; }
    perfToDev(p) { return this.clockK === null ? null : p - this.clockK; }

    /* ---------- commands with ack + retry ---------- */

    send(cmd, fields) {
      const id = this.nextId;
      this.nextId = this.nextId >= 65535 ? 1 : this.nextId + 1;
      const text = frame(Object.assign({ cmd, id }, fields || {}));
      return new Promise((resolve, reject) => {
        const p = { text, tries: 0, timer: null, resolve, reject };
        this.pending.set(id, p);
        const attempt = () => {
          if (p.tries >= RETRIES) {
            this.pending.delete(id);
            this.stats.failed++;
            this._refreshRetry();
            reject(new Error('no ack for ' + cmd));
            return;
          }
          if (p.tries > 0) this.stats.retries++;
          p.tries++;
          this._refreshRetry();
          this._write(text);
          p.timer = setTimeout(attempt, RETRY_MS);
        };
        attempt();
      });
    }

    _refreshRetry() {
      if (this.status !== 'ok' && this.status !== 'retry') return;
      let retrying = false;
      for (const p of this.pending.values()) if (p.tries > 1) retrying = true;
      this._setStatus(retrying ? 'retry' : 'ok');
    }

    _checkAlive() {
      if (this.status === 'off') return;
      if (this.status !== 'lost' && performance.now() - this.lastRx > LOST_MS) this._setStatus('lost');
    }

    _setStatus(s) {
      if (s === this.status) return;
      this.status = s;
      this.dispatchEvent(new CustomEvent('status', { detail: s }));
    }
  }

  DDR.crc16 = crc16;
  DDR.frame = frame;
  DDR.parseLine = parseLine;
  DDR.Link = Link;
})();
