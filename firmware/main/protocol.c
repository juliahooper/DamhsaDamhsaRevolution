/*
 * protocol.c - encode events, decode commands. Pure C with no ESP-IDF calls,
 * so it can be unit-tested on a laptop with plain gcc (L15 practical).
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "protocol.h"
#include "dance.h"

/* CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF. Check: "123456789" -> 0x29B1 (L15) */
uint16_t crc16_ccitt(const uint8_t *d, size_t n)
{
    uint16_t crc = 0xFFFF;
    while (n--) {
        crc ^= (uint16_t)(*d++) << 8;
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
    }
    return crc;
}

line_result_t line_rx_push(line_rx_t *lr, char ch)
{
    if (ch == '\r') return LINE_NONE;
    if (ch != '\n') {                                /* still inside a frame */
        if (lr->len < PROTO_LINE_MAX - 1) lr->buf[lr->len++] = ch;
        else lr->overflow = true;                    /* too long: junk this frame */
        return LINE_NONE;
    }
    lr->buf[lr->len] = 0;                            /* end of frame */
    line_result_t r = lr->overflow ? LINE_TOO_LONG : LINE_OK;
    lr->len = 0;                                     /* next byte starts a new frame */
    lr->overflow = false;
    return r;
}

static const char *const STATE_NAMES[] = { "IDLE", "PLAYING", "RESULTS" };

/* Frame tail shared by every message we send: "*" + CRC of the payload + "\n".
 * n = payload length already in out. Returns the frame length, or 0 if it won't fit. */
static size_t add_crc(char *out, int n, size_t cap)
{
    if (n < 0 || (size_t)n + 7 > cap) return 0;          /* would not fit: drop it */
    uint16_t crc = crc16_ccitt((const uint8_t *)out, n);
    n += snprintf(out + n, cap - n, "*%04X\n", crc);
    return n;
}

/* Integrity check shared by every message we receive: split at the last '*'. */
static bool crc_ok(const char *line)
{
    const char *star = strrchr(line, '*');
    if (!star || strlen(star) < 5) return false;
    uint16_t want = (uint16_t)strtoul(star + 1, NULL, 16);
    return crc16_ccitt((const uint8_t *)line, star - line) == want;
}

size_t proto_encode_event(const event_t *e, uint32_t seq, char *out, size_t cap)
{
    if (cap < 8) return 0;   /* need room for "*XXXX\n" */
    int n;
    #define HDR "{\"t\":\"%s\",\"q\":%lu,\"ts\":%lu"
    #define H(name) name, (unsigned long)seq, (unsigned long)e->t_ms
    switch (e->type) {
    case EV_ACK:
        n = e->ack.ok
            ? snprintf(out, cap, HDR ",\"id\":%u,\"ok\":true}", H("ack"), e->ack.id)
            : snprintf(out, cap, HDR ",\"id\":%u,\"ok\":false,\"err\":\"%s\"}", H("ack"), e->ack.id, e->ack.err);
        break;
    case EV_STATE:
        n = snprintf(out, cap, HDR ",\"s\":\"%s\",\"song\":\"%s\",\"off\":%d,\"speed\":%u,\"pl\":%u}",
                     H("state"), STATE_NAMES[e->state.state], g_dance.id, e->state.offset_ms,
                     e->state.speed_pct, e->state.players);
        break;
    case EV_BEAT:
        n = snprintf(out, cap, HDR ",\"n\":%d,\"b\":%u}", H("beat"), e->beat.n, e->beat.b);
        break;
    case EV_CUE:
        n = snprintf(out, cap, HDR ",\"m\":%u,\"due\":%lu}", H("cue"), e->cue.mask, (unsigned long)e->cue.due_ms);
        break;
    case EV_HIT:
        n = snprintf(out, cap, HDR ",\"z\":%u,\"j\":\"%c\",\"dt\":%d,\"score\":%lu}",
                     H("hit"), e->hit.zone, e->hit.j, e->hit.dt_ms, (unsigned long)e->hit.score);
        break;
    case EV_MISS:
        n = snprintf(out, cap, HDR ",\"z\":%u}", H("miss"), e->miss.zone);
        break;
    case EV_END:
        /* why: "done" = the song ended, "stop" = stopped part-way (totals so far) */
        n = snprintf(out, cap, HDR ",\"score\":%lu,\"p\":%u,\"g\":%u,\"o\":%u,\"m\":%u,\"acc\":%u,\"why\":\"%s\"}",
                     H("end"), (unsigned long)e->end.score, e->end.perfect, e->end.good, e->end.ok,
                     e->end.miss, e->end.acc_pct, e->end.stopped ? "stop" : "done");
        break;
    case EV_FAULT:
        n = snprintf(out, cap, HDR ",\"code\":\"%s\",\"z\":%u}", H("fault"), e->fault.code, e->fault.zone);
        break;
    case EV_RAW:   /* monitor pre-builds the body: {"t":"stats", ...} without q/ts */
        n = snprintf(out, cap, "{\"q\":%lu,\"ts\":%lu,%s", (unsigned long)seq,
                     (unsigned long)e->t_ms, e->raw + 1);
        break;
    case EV_PEER:
        n = snprintf(out, cap, HDR ",\"up\":%d,\"good\":%lu,\"bad\":%lu}", H("peer"), e->peer.up,
                     (unsigned long)e->peer.good, (unsigned long)e->peer.bad);
        break;
    case EV_BATTLE:
        n = snprintf(out, cap, HDR ",\"me\":%lu,\"them\":%lu,\"res\":\"%s\"}", H("battle"),
                     (unsigned long)e->battle.me, (unsigned long)e->battle.them, e->battle.res);
        break;
    case EV_GO:    /* spec 7: MP3 position 0 is at device time t0 (in the past: the
                      page plays from "from" us into the MP3, at t0 + from). first =
                      slot of the first step, so the page can time the count-in bar */
        n = snprintf(out, cap, HDR ",\"t0\":%ld,\"from\":%lu,\"slot_us\":%lu,\"anchor_us\":%lu,\"off\":%d,\"speed\":%u,\"first\":%u}",
                     H("go"), (long)e->go.t0_ms, (unsigned long)PLAY_FROM_US, (unsigned long)e->go.slot_us,
                     (unsigned long)ANCHOR_US, e->go.offset_ms, e->go.speed_pct, e->go.first);
        break;
    case EV_POPUP: /* spec 4.4: the page owns the words; we only say which one */
        n = snprintf(out, cap, HDR ",\"k\":\"%s\"}", H("popup"), e->popup.kind);
        break;
    default:
        return 0;
    }
    #undef HDR
    #undef H
    return add_crc(out, n, cap);
}

size_t proto_encode_peer(const peer_msg_t *m, char *out, size_t cap)
{
    if (cap < 8) return 0;
    int n;
    switch (m->type) {
    case PM_HELLO:
        n = snprintf(out, cap, "{\"t\":\"phello\"}");
        break;
    case PM_ACK:
        n = snprintf(out, cap, "{\"t\":\"pack\",\"id\":%u,\"ok\":%d}", m->id, m->ok);
        break;
    case PM_START:
        n = snprintf(out, cap, "{\"t\":\"pstart\",\"id\":%u,\"speed\":%u,\"nolap\":%d,\"in\":%ld}",
                     m->id, m->speed_pct, m->no_laptop, (long)m->in_us);
        break;
    case PM_SCORE:
        n = snprintf(out, cap, "{\"t\":\"pscore\",\"score\":%lu}", (unsigned long)m->score);
        break;
    case PM_END:
        n = snprintf(out, cap, "{\"t\":\"pend\",\"id\":%u,\"score\":%lu,\"p\":%u,\"g\":%u,\"o\":%u,"
                     "\"m\":%u,\"acc\":%u}", m->id, (unsigned long)m->res.score, m->res.perfect,
                     m->res.good, m->res.ok, m->res.miss, m->res.acc_pct);
        break;
    case PM_STOP:
        n = snprintf(out, cap, "{\"t\":\"pstop\",\"id\":%u}", m->id);
        break;
    default:
        return 0;
    }
    return add_crc(out, n, cap);
}

/* --- tiny field readers: good enough for our flat, known messages --- */
static const char *find_key(const char *json, const char *key)
{
    char pat[24];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(json, pat);
    return p ? p + strlen(pat) : NULL;
}

static bool get_int(const char *json, const char *key, long *out)
{
    const char *p = find_key(json, key);
    if (!p) return false;
    char *end;
    *out = strtol(p, &end, 10);
    return end != p;
}

static bool get_str(const char *json, const char *key, char *out, size_t cap)
{
    const char *p = find_key(json, key);
    if (!p || *p != '"') return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) out[i++] = *p++;
    out[i] = 0;
    return *p == '"';
}

proto_result_t proto_decode_cmd(const char *line, cmd_t *out)
{
    memset(out, 0, sizeof *out);                     /* no stale fields, e.g. from_peer */

    /* 1. Integrity: split at the last '*', check the CRC. */
    if (!crc_ok(line)) return PROTO_BAD_FRAME;

    /* 2. Every command must carry an id so its ack can be matched. */
    long v;
    if (!get_int(line, "id", &v) || v < 1 || v > 65535) return PROTO_BAD_FRAME;
    out->id = (uint16_t)v;
    out->arg = 0;

    /* 3. Fields. Unknown or malformed -> err reply, never a crash (L15). */
    char cmd[12], s[12];
    if (!get_str(line, "cmd", cmd, sizeof cmd)) return PROTO_BAD_CMD;

    if (!strcmp(cmd, "hello")) { out->type = CMD_HELLO; return PROTO_OK; }
    if (!strcmp(cmd, "stop"))  { out->type = CMD_STOP;  return PROTO_OK; }
    if (!strcmp(cmd, "start")) {
        /* v1 has one dance: no "song", or "song":"cooleys". Anything else -> -1,
         * which the game task refuses with "bad_song". */
        out->type = CMD_START;
        out->arg = (!get_str(line, "song", s, sizeof s) || !strcmp(s, g_dance.id)) ? 0 : -1;
        return PROTO_OK;
    }
    if (!strcmp(cmd, "set") && get_str(line, "key", s, sizeof s) && get_int(line, "val", &v)) {
        if (!strcmp(s, "offset_ms")) { out->type = CMD_SET_OFFSET; out->arg = v; return PROTO_OK; }
        return PROTO_BAD_CMD;
    }
    if (!strcmp(cmd, "stress") && get_int(line, "on", &v)) {
        out->type = CMD_STRESS; out->arg = v; return PROTO_OK;
    }
    if (!strcmp(cmd, "mode") && get_int(line, "players", &v)) {
        out->type = CMD_MODE; out->arg = v; return PROTO_OK;    /* game checks 1 or 2 */
    }
    return PROTO_BAD_CMD;
}

/* A field that must be there and must be in range, or the frame is refused. */
static bool get_range(const char *json, const char *key, long lo, long hi, long *out)
{
    return get_int(json, key, out) && *out >= lo && *out <= hi;
}

proto_result_t proto_decode_peer(const char *line, peer_msg_t *out)
{
    memset(out, 0, sizeof *out);
    if (!crc_ok(line)) return PROTO_BAD_FRAME;       /* noise or a floating RX pin */

    char t[8];
    long v;
    if (!get_str(line, "t", t, sizeof t)) return PROTO_BAD_CMD;

    /* Messages that need an ack carry an id 1..65535, the same rule as the host. */
    bool needs_id = !strcmp(t, "pstart") || !strcmp(t, "pend") || !strcmp(t, "pstop") ||
                    !strcmp(t, "pack");
    if (needs_id) {
        if (!get_range(line, "id", 1, 65535, &v)) return PROTO_BAD_CMD;
        out->id = (uint16_t)v;
    }

    if (!strcmp(t, "phello")) { out->type = PM_HELLO; return PROTO_OK; }
    if (!strcmp(t, "pstop"))  { out->type = PM_STOP;  return PROTO_OK; }
    if (!strcmp(t, "pack")) {
        if (!get_range(line, "ok", 0, 1, &v)) return PROTO_BAD_CMD;
        out->type = PM_ACK; out->ok = v;
        return PROTO_OK;
    }
    if (!strcmp(t, "pstart")) {
        long speed, nolap, in;
        /* Validate everything (L15): never start at a speed we can't play.
         * "in" is at most 3 s: a stale start from long ago is refused, not obeyed. */
        if (!get_range(line, "speed", 25, 200, &speed) || !get_range(line, "nolap", 0, 1, &nolap) ||
            !get_range(line, "in", 0, 3000000, &in)) return PROTO_BAD_CMD;
        out->type = PM_START; out->speed_pct = speed; out->no_laptop = nolap; out->in_us = in;
        return PROTO_OK;
    }
    if (!strcmp(t, "pscore")) {
        long score;
        if (!get_range(line, "score", 0, 0x7FFFFFFF, &score)) return PROTO_BAD_CMD;
        out->type = PM_SCORE; out->score = score;
        return PROTO_OK;
    }
    if (!strcmp(t, "pend")) {
        long s, p, g, o, m, acc;
        if (!get_range(line, "score", 0, 0x7FFFFFFF, &s) ||
            !get_range(line, "p", 0, 65535, &p) || !get_range(line, "g", 0, 65535, &g) ||
            !get_range(line, "o", 0, 65535, &o) || !get_range(line, "m", 0, 65535, &m) ||
            !get_range(line, "acc", 0, 100, &acc)) return PROTO_BAD_CMD;
        out->type = PM_END;
        out->res = (round_result_t){ .score = s, .perfect = p, .good = g, .ok = o, .miss = m,
                                     .acc_pct = acc };
        return PROTO_OK;
    }
    return PROTO_BAD_CMD;
}
