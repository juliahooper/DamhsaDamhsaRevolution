#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "app.h"
/*
 * Wire format (one message per line, L15 framing):
 *
 *     {"t":"hit","q":57,"ts":18234,"z":2,"j":"P","dt":-12,...}*3F2A\n
 *     \______________ JSON payload ____________________/ \CRC/ \end
 *
 * - Framing: '\n' ends a frame. A receiver that joins mid-stream throws away
 *   bytes up to the next '\n' and is back in sync.
 * - Integrity: '*' + CRC-16/CCITT-FALSE of the payload in hex (the same idea
 *   as NMEA 0183 GPS sentences). Bad CRC = drop the line silently.
 * - Sequence: every device message has "q", a counter, so the host can see gaps.
 * - Reliability: every command has an "id"; the device answers ack/err with that id;
 *   the host retries if no ack in 300 ms. Repeats are detected by id (idempotent).
 */
uint16_t crc16_ccitt(const uint8_t *d, size_t n);

/* Framing, receive side: feed bytes in one at a time as they arrive, in any
 * chunks. Returns LINE_NONE until a '\n' ends the frame, then LINE_OK with the
 * frame (without '\n') in buf, or LINE_TOO_LONG if it overflowed (junk it).
 * Pure C, so split and garbage frames are tested on the laptop (L18). */
#define PROTO_LINE_MAX 160          /* not LINE_MAX: newer libc already defines it */
typedef struct { char buf[PROTO_LINE_MAX]; size_t len; bool overflow; } line_rx_t;
typedef enum { LINE_NONE, LINE_OK, LINE_TOO_LONG } line_result_t;
line_result_t line_rx_push(line_rx_t *lr, char ch);
size_t   proto_encode_event(const event_t *e, uint32_t seq, char *out, size_t cap);
/* Parse one received line (without '\n'). */
typedef enum { PROTO_BAD_FRAME, PROTO_BAD_CMD, PROTO_OK } proto_result_t;
/* BAD_FRAME: CRC or id wrong -> drop silently, host will retry.
 * BAD_CMD:   frame fine, command unknown/invalid -> out->id is set, reply err. */
proto_result_t proto_decode_cmd(const char *line, cmd_t *out);

/*
 * Board-to-board messages (two-player). SAME framing, SAME CRC, SAME ack/retry
 * idea as the host link: only the message names are new.
 *
 *   {"t":"pstart","id":812,"speed":100,"nolap":0,"in":994771}*1A2B   start: MP3 position 0 in X us
 *   {"t":"pack","id":812,"ok":1}*....                              ack (ok 0 = refused)
 *   {"t":"pscore","score":24}*....                             live score, no ack
 *   {"t":"pend","id":813,"score":..,"p":..,"g":..,"o":..,"m":..,"acc":..}*....
 *   {"t":"pstop","id":814}*....                                    stop both boards
 *   {"t":"phello"}*....                                            heartbeat, 1 Hz
 *
 * pscore has no ack: it carries the WHOLE score, not a change, so a lost one is
 * simply replaced by the next (idempotent state, L15).
 */
size_t         proto_encode_peer(const peer_msg_t *m, char *out, size_t cap);
proto_result_t proto_decode_peer(const char *line, peer_msg_t *out);
