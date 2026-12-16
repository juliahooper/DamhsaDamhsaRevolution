/* Host test for the two-player link, no board needed (L15, L18).
 * Run from firmware/:
 *   gcc -Wall -Itest/stub -Imain test/test_peer.c main/protocol.c main/dance_cooleys.c main/battle.c -o tp && ./tp
 * Prints one line per check and "ALL PASS" at the end; exit code = number of failures. */
#include <stdio.h>
#include <string.h>
#include "protocol.h"
#include "battle.h"
#include "dance.h"
QueueHandle_t g_event_q, g_peer_q; volatile uint32_t g_drops_rt;

static int fails;
#define CHECK(cond) do { int ok_ = (cond); printf("%s  %s\n", ok_ ? "pass" : "FAIL", #cond); \
                         if (!ok_) fails++; } while (0)

/* Encode m, then strip the '\n' the way the receiver's line framing does. */
static char *frame(const peer_msg_t *m)
{
    static char out[PROTO_LINE_MAX];
    size_t n = proto_encode_peer(m, out, sizeof out);
    if (n) out[n - 1] = 0;
    return out;
}

/* Feed a string through the framing byte by byte; decode each complete line.
 * Returns how many lines decoded OK; *last gets the last good message. */
static int feed(line_rx_t *lr, const char *bytes, peer_msg_t *last)
{
    int good = 0;
    for (const char *p = bytes; *p; p++) {
        line_result_t r = line_rx_push(lr, *p);
        if (r == LINE_OK && proto_decode_peer(lr->buf, last) == PROTO_OK) good++;
    }
    return good;
}

static void test_round_trips(void)
{
    puts("-- every peer message survives encode -> decode");
    peer_msg_t in, out;

    in = (peer_msg_t){ .type = PM_START, .id = 812, .speed_pct = 100, .no_laptop = true, .in_us = 994771 };
    printf("   %s\n", frame(&in));
    CHECK(proto_decode_peer(frame(&in), &out) == PROTO_OK);
    CHECK(out.type == PM_START && out.id == 812 && out.speed_pct == 100 && out.no_laptop && out.in_us == 994771);

    in = (peer_msg_t){ .type = PM_ACK, .id = 812, .ok = true };
    CHECK(proto_decode_peer(frame(&in), &out) == PROTO_OK && out.type == PM_ACK && out.id == 812 && out.ok);
    in.ok = false;
    CHECK(proto_decode_peer(frame(&in), &out) == PROTO_OK && !out.ok);

    in = (peer_msg_t){ .type = PM_SCORE, .score = 123456 };
    CHECK(proto_decode_peer(frame(&in), &out) == PROTO_OK && out.type == PM_SCORE && out.score == 123456);

    in = (peer_msg_t){ .type = PM_END, .id = 9,
                       .res = { .score = 88, .perfect = 20, .good = 5, .ok = 4, .miss = 3, .acc_pct = 81 } };
    printf("   %s\n", frame(&in));
    CHECK(proto_decode_peer(frame(&in), &out) == PROTO_OK && out.type == PM_END && out.id == 9);
    CHECK(memcmp(&in.res, &out.res, sizeof in.res) == 0);

    in = (peer_msg_t){ .type = PM_STOP, .id = 65535 };
    CHECK(proto_decode_peer(frame(&in), &out) == PROTO_OK && out.type == PM_STOP && out.id == 65535);

    in = (peer_msg_t){ .type = PM_HELLO };
    CHECK(proto_decode_peer(frame(&in), &out) == PROTO_OK && out.type == PM_HELLO);
}

static void test_bad_frames(void)
{
    puts("-- corrupted and invalid frames are refused, never obeyed");
    peer_msg_t in = { .type = PM_START, .id = 5, .speed_pct = 100, .in_us = 300000 }, out;
    char line[PROTO_LINE_MAX];

    strcpy(line, frame(&in));
    line[10] ^= 1;                                         /* one bit flipped on the wire */
    CHECK(proto_decode_peer(line, &out) == PROTO_BAD_FRAME);
    CHECK(proto_decode_peer("{\"t\":\"phello\"}", &out) == PROTO_BAD_FRAME);   /* no CRC */
    CHECK(proto_decode_peer("", &out) == PROTO_BAD_FRAME);

    /* Good CRC but bad contents: BAD_CMD (a bug in the sender, not noise). */
    in.speed_pct = 10;  CHECK(proto_decode_peer(frame(&in), &out) == PROTO_BAD_CMD);  /* too slow */
    in.speed_pct = 255; CHECK(proto_decode_peer(frame(&in), &out) == PROTO_BAD_CMD);  /* too fast */
    in.speed_pct = 100; in.in_us = 5000000; CHECK(proto_decode_peer(frame(&in), &out) == PROTO_BAD_CMD); /* stale */
    in.in_us = 300000; in.id = 0; CHECK(proto_decode_peer(frame(&in), &out) == PROTO_BAD_CMD);  /* no id */
    peer_msg_t e = { .type = PM_END, .id = 1, .res = { .acc_pct = 101 } };
    CHECK(proto_decode_peer(frame(&e), &out) == PROTO_BAD_CMD);                  /* acc > 100 % */
}

static void test_framing(void)
{
    puts("-- framing: split frames, garbage, overflow");
    line_rx_t lr = { 0 };
    peer_msg_t m = { .type = PM_SCORE, .score = 777 }, out;
    char good[PROTO_LINE_MAX + 2];
    snprintf(good, sizeof good, "%s\n", frame(&m));

    /* One frame arriving in two UART reads. */
    char a[64], b[64];
    size_t half = strlen(good) / 2;
    memcpy(a, good, half); a[half] = 0;
    strcpy(b, good + half);
    CHECK(feed(&lr, a, &out) == 0);                        /* nothing yet ...        */
    CHECK(feed(&lr, b, &out) == 1 && out.score == 777);    /* ... then the whole one */

    /* Junk line (e.g. a floating RX pin) then a good frame: junk dropped, frame kept. */
    char buf[2 * PROTO_LINE_MAX + 8];                      /* room for two whole frames */
    snprintf(buf, sizeof buf, "\x55\xAA#junk*FFFF\n%s", good);
    CHECK(feed(&lr, buf, &out) == 1 && out.score == 777);

    /* Junk with NO newline glued to the front: that frame is lost (CRC), the next is fine.
     * This is why frames that matter are acked and retried. */
    snprintf(buf, sizeof buf, "\x55\xAA%s%s", good, good);
    CHECK(feed(&lr, buf, &out) == 1);

    /* \r\n line endings are accepted too. */
    snprintf(buf, sizeof buf, "%.*s\r\n", (int)strlen(good) - 1, good);
    CHECK(feed(&lr, buf, &out) == 1);

    /* A line longer than the buffer is junked as a whole, then we are back in sync. */
    for (int i = 0; i < 200; i++) line_rx_push(&lr, 'x');
    CHECK(line_rx_push(&lr, '\n') == LINE_TOO_LONG);
    CHECK(feed(&lr, good, &out) == 1);
}

static void test_battle(void)
{
    puts("-- battle_winner: score, then more perfects, then fewer misses");
    round_result_t a = { .score = 50, .perfect = 10, .miss = 4 };
    round_result_t b = a;
    CHECK(battle_winner(&a, &b) == 0);                     /* identical -> draw */
    b.score = 49;   CHECK(battle_winner(&a, &b) == 1 && battle_winner(&b, &a) == -1);
    b.score = 50; b.perfect = 11;  CHECK(battle_winner(&a, &b) == -1);     /* tie-break 1 */
    b.perfect = 10; b.miss = 5;    CHECK(battle_winner(&a, &b) == 1);      /* tie-break 2: fewer wins */
    b.miss = 3;                    CHECK(battle_winner(&a, &b) == -1);
    round_result_t z = { 0 };
    CHECK(battle_winner(&z, &z) == 0);                     /* nobody danced */
    round_result_t big = { .score = 0xFFFFFFFF };          /* no overflow in the compare */
    CHECK(battle_winner(&big, &z) == 1 && battle_winner(&z, &big) == -1);
}

static void test_host_additions(void)
{
    puts("-- host protocol additions: mode command, peer + battle events");
    const char *body = "{\"cmd\":\"mode\",\"players\":1,\"id\":4}";
    char line[128];
    snprintf(line, sizeof line, "%s*%04X", body, crc16_ccitt((const uint8_t *)body, strlen(body)));
    cmd_t c;
    CHECK(proto_decode_cmd(line, &c) == PROTO_OK && c.type == CMD_MODE && c.arg == 1 && c.id == 4 && !c.from_peer);

    char out[256];
    event_t e = { .type = EV_BATTLE, .t_ms = 5, .battle = { 3000, 2500, "win" } };
    CHECK(proto_encode_event(&e, 1, out, sizeof out) > 0 && strstr(out, "\"res\":\"win\""));
    printf("   %s", out);
    e = (event_t){ .type = EV_PEER, .peer = { true, 10, 2 } };
    CHECK(proto_encode_event(&e, 2, out, sizeof out) > 0 && strstr(out, "\"up\":1"));
    e = (event_t){ .type = EV_STATE, .state = { .state = 1, .speed_pct = 100, .offset_ms = 50, .players = 2 } };
    CHECK(proto_encode_event(&e, 3, out, sizeof out) > 0 && strstr(out, "\"pl\":2") &&
          strstr(out, "\"song\":\"cooleys\"") && strstr(out, "\"off\":50"));

    puts("-- dance messages: go, beat, popup, end, start");
    e = (event_t){ .type = EV_GO, .t_ms = 1000, .go = { .t0_ms = 2000, .slot_us = 428571,
                                                       .speed_pct = 100, .offset_ms = 50, .first = 0 } };
    CHECK(proto_encode_event(&e, 4, out, sizeof out) > 0 && strstr(out, "\"t0\":2000") &&
          strstr(out, "\"slot_us\":428571") && strstr(out, "\"anchor_us\":1715000") &&
          strstr(out, "\"first\":0") && strstr(out, "\"from\":8572136"));   /* music starts at count 5 */
    CHECK(strlen(out) < PROTO_LINE_MAX);                     /* the page drops longer lines */
    printf("   %s", out);
    e = (event_t){ .type = EV_BEAT, .t_ms = 3715, .beat = { .n = 1, .b = 2 } };   /* count 1, "&" */
    CHECK(proto_encode_event(&e, 4, out, sizeof out) > 0 && strstr(out, "\"n\":1,\"b\":2"));
    e = (event_t){ .type = EV_POPUP, .popup = { "sevens" } };
    CHECK(proto_encode_event(&e, 5, out, sizeof out) > 0 && strstr(out, "\"k\":\"sevens\""));
    e = (event_t){ .type = EV_END, .end = { .score = 70, .perfect = 9, .good = 3, .ok = 2, .miss = 1, .acc_pct = 88 } };
    CHECK(proto_encode_event(&e, 6, out, sizeof out) > 0 && strstr(out, "\"o\":2") && strstr(out, "\"m\":1") &&
          strstr(out, "\"why\":\"done\""));
    printf("   %s", out);
    e.end.stopped = true;                                          /* stop pressed part-way */
    CHECK(proto_encode_event(&e, 7, out, sizeof out) > 0 && strstr(out, "\"why\":\"stop\""));

    const char *ok_starts[]  = { "{\"cmd\":\"start\",\"id\":5}", "{\"cmd\":\"start\",\"song\":\"cooleys\",\"id\":5}" };
    for (int i = 0; i < 2; i++) {
        snprintf(line, sizeof line, "%s*%04X", ok_starts[i], crc16_ccitt((const uint8_t *)ok_starts[i], strlen(ok_starts[i])));
        CHECK(proto_decode_cmd(line, &c) == PROTO_OK && c.type == CMD_START && c.arg == 0);
    }
    body = "{\"cmd\":\"start\",\"song\":\"jig\",\"id\":5}";        /* gone: game says bad_song */
    snprintf(line, sizeof line, "%s*%04X", body, crc16_ccitt((const uint8_t *)body, strlen(body)));
    CHECK(proto_decode_cmd(line, &c) == PROTO_OK && c.arg == -1);
    body = "{\"cmd\":\"set\",\"key\":\"bpm\",\"val\":100,\"id\":6}";  /* bpm setting removed */
    snprintf(line, sizeof line, "%s*%04X", body, crc16_ccitt((const uint8_t *)body, strlen(body)));
    CHECK(proto_decode_cmd(line, &c) == PROTO_BAD_CMD);
}

int main(void)
{
    test_round_trips();
    test_bad_frames();
    test_framing();
    test_battle();
    test_host_additions();
    printf(fails ? "%d FAILED\n" : "ALL PASS\n", fails);
    return fails;
}
