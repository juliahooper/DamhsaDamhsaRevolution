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
size_t   proto_encode_event(const event_t *e, uint32_t seq, char *out, size_t cap);
/* Parse one received line (without '\n'). */
typedef enum { PROTO_BAD_FRAME, PROTO_BAD_CMD, PROTO_OK } proto_result_t;
/* BAD_FRAME: CRC or id wrong -> drop silently, host will retry.
 * BAD_CMD:   frame fine, command unknown/invalid -> out->id is set, reply err. */
proto_result_t proto_decode_cmd(const char *line, cmd_t *out);
