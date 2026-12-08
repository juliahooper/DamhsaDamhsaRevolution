/*
 * protocol.c - encode events, decode commands. Pure C with no ESP-IDF calls,
 * so it can be unit-tested on a laptop with plain gcc (L15 practical).
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "protocol.h"
#include "songs.h"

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

static const char *const STATE_NAMES[] = { "IDLE", "PLAYING", "RESULTS" };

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
        n = snprintf(out, cap, HDR ",\"s\":\"%s\",\"song\":\"%s\",\"bpm\":%u,\"off\":%d}", H("state"),
                     STATE_NAMES[e->state.state], g_songs[e->state.song].id, e->state.bpm, e->state.offset_ms);
        break;
    case EV_BEAT:
        n = snprintf(out, cap, HDR ",\"n\":%d}", H("beat"), e->beat.n);
        break;
    case EV_CUE:
        n = snprintf(out, cap, HDR ",\"m\":%u,\"due\":%lu}", H("cue"), e->cue.mask, (unsigned long)e->cue.due_ms);
        break;
    case EV_HIT:
        n = snprintf(out, cap, HDR ",\"z\":%u,\"j\":\"%c\",\"dt\":%d,\"score\":%lu,\"combo\":%u,\"stamp\":%d}",
                     H("hit"), e->hit.zone, e->hit.j, e->hit.dt_ms, (unsigned long)e->hit.score,
                     e->hit.combo, e->hit.stamp);
        break;
    case EV_MISS:
        n = snprintf(out, cap, HDR ",\"z\":%u}", H("miss"), e->miss.zone);
        break;
    case EV_END:
        n = snprintf(out, cap, HDR ",\"score\":%lu,\"p\":%u,\"g\":%u,\"m\":%u,\"mc\":%u,\"acc\":%u}", H("end"),
                     (unsigned long)e->end.score, e->end.perfect, e->end.good, e->end.miss,
                     e->end.max_combo, e->end.acc_pct);
        break;
    case EV_FAULT:
        n = snprintf(out, cap, HDR ",\"code\":\"%s\",\"z\":%u}", H("fault"), e->fault.code, e->fault.zone);
        break;
    case EV_RAW:   /* monitor pre-builds the body: {"t":"stats", ...} without q/ts */
        n = snprintf(out, cap, "{\"q\":%lu,\"ts\":%lu,%s", (unsigned long)seq,
                     (unsigned long)e->t_ms, e->raw + 1);
        break;
    default:
        return 0;
    }
    if (n < 0 || (size_t)n + 7 > cap) return 0;          /* would not fit: drop it */
    uint16_t crc = crc16_ccitt((const uint8_t *)out, n);
    n += snprintf(out + n, cap - n, "*%04X\n", crc);
    return n;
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
    /* 1. Integrity: split at the last '*', check the CRC. */
    const char *star = strrchr(line, '*');
    if (!star || strlen(star) < 5) return PROTO_BAD_FRAME;
    uint16_t want = (uint16_t)strtoul(star + 1, NULL, 16);
    if (crc16_ccitt((const uint8_t *)line, star - line) != want) return PROTO_BAD_FRAME;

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
        out->type = CMD_START;
        out->arg = -1;                               /* game task rejects -1 */
        if (get_str(line, "song", s, sizeof s))
            for (int i = 0; i < g_n_songs; i++)
                if (!strcmp(s, g_songs[i].id)) out->arg = i;
        return PROTO_OK;
    }
    if (!strcmp(cmd, "set") && get_str(line, "key", s, sizeof s) && get_int(line, "val", &v)) {
        if (!strcmp(s, "bpm"))       { out->type = CMD_SET_BPM;    out->arg = v; return PROTO_OK; }
        if (!strcmp(s, "offset_ms")) { out->type = CMD_SET_OFFSET; out->arg = v; return PROTO_OK; }
        return PROTO_BAD_CMD;
    }
    if (!strcmp(cmd, "stress") && get_int(line, "on", &v)) {
        out->type = CMD_STRESS; out->arg = v; return PROTO_OK;
    }
    return PROTO_BAD_CMD;
}
