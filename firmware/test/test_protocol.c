/* Host test, no board needed (L15 practical B step 1):
 *   gcc -Itest/stub -Imain test/test_protocol.c main/protocol.c main/dance_cooleys.c -o t && ./t */
#include <stdio.h>
#include <string.h>
#include "protocol.h"
#include "dance.h"
QueueHandle_t g_event_q, g_peer_q; volatile uint32_t g_drops_rt;
static int fails;
#define CHECK(cond) do { int ok_ = (cond); printf("%s  %s\n", ok_ ? "pass" : "FAIL", #cond); \
                         if (!ok_) fails++; } while (0)
int main(void){
  CHECK(crc16_ccitt((const uint8_t*)"123456789",9) == 0x29B1);           /* CRC-16/CCITT check value */
  char out[256]; event_t e={.type=EV_HIT,.t_ms=1234,.hit={2,'P',-12,56}};
  size_t n=proto_encode_event(&e,57,out,sizeof out); printf("   %s",out);
  CHECK(n > 0 && strstr(out, "\"j\":\"P\"") && strstr(out, "\"dt\":-12"));
  e=(event_t){.type=EV_RAW,.t_ms=5}; strcpy(e.raw,"{\"t\":\"stats\",\"x\":1}"); proto_encode_event(&e,58,out,sizeof out); printf("   %s",out);
  CHECK(strstr(out, "\"t\":\"stats\"") != NULL);
  e=(event_t){.type=EV_STATE,.state={1,100,50,1}}; proto_encode_event(&e,59,out,sizeof out); printf("   %s",out);
  CHECK(strstr(out, "\"song\":\"cooleys\"") != NULL);
  const char *body="{\"cmd\":\"start\",\"song\":\"cooleys\",\"id\":7}"; char line[128];
  sprintf(line,"%s*%04X",body,crc16_ccitt((const uint8_t*)body,strlen(body)));
  cmd_t c; int r=proto_decode_cmd(line,&c);
  CHECK(r == PROTO_OK && c.type == CMD_START && c.arg == 0 && c.id == 7);   /* our song: accepted */
  line[3]^=1;
  CHECK(proto_decode_cmd(line,&c) == PROTO_BAD_FRAME);                       /* one bit flipped */
  body="{\"cmd\":\"bogus\",\"id\":9}"; sprintf(line,"%s*%04X",body,crc16_ccitt((const uint8_t*)body,strlen(body)));
  r=proto_decode_cmd(line,&c);
  CHECK(r == PROTO_BAD_CMD && c.id == 9);                                    /* still acked, with an error */
  printf("   dance %s steps=%u segments=%u\n", g_dance.id, g_dance.n_steps, g_dance.n_segments);
  printf(fails ? "%d FAILED\n" : "ALL PASS\n", fails);
  return fails;
}
