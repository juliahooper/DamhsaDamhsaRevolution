/* Host test, no board needed (L15 practical B step 1):
 *   gcc -Itest/stub -Imain test/test_protocol.c main/protocol.c main/songs.c -o t && ./t */
#include <stdio.h>
#include <string.h>
#include "protocol.h"
#include "songs.h"
QueueHandle_t g_event_q; volatile uint32_t g_drops_rt;
int main(void){
  printf("crc %04X (want 29B1)\n", crc16_ccitt((const uint8_t*)"123456789",9));
  char out[256]; event_t e={.type=EV_HIT,.t_ms=1234,.hit={2,'P',-12,5600,13,true}};
  size_t n=proto_encode_event(&e,57,out,sizeof out); printf("%zu %s",n,out);
  e=(event_t){.type=EV_RAW,.t_ms=5}; strcpy(e.raw,"{\"t\":\"stats\",\"x\":1}"); proto_encode_event(&e,58,out,sizeof out); printf("%s",out);
  e=(event_t){.type=EV_STATE,.state={1,0,100,-20,1}}; proto_encode_event(&e,59,out,sizeof out); printf("%s",out);
  const char *body="{\"cmd\":\"start\",\"song\":\"reel\",\"id\":7}"; char line[128];
  sprintf(line,"%s*%04X",body,crc16_ccitt((const uint8_t*)body,strlen(body)));
  cmd_t c; int r=proto_decode_cmd(line,&c); printf("%s -> r=%d type=%d arg=%ld id=%u\n",line,r,c.type,(long)c.arg,c.id);
  line[3]^=1; printf("corrupt r=%d\n",proto_decode_cmd(line,&c));
  body="{\"cmd\":\"bogus\",\"id\":9}"; sprintf(line,"%s*%04X",body,crc16_ccitt((const uint8_t*)body,strlen(body)));
  r=proto_decode_cmd(line,&c); printf("bogus r=%d id=%u\n",r,c.id);
  for(int s=0;s<g_n_songs;s++){const song_t*g=&g_songs[s]; int ok=1; for(int i=1;i<g->n_steps;i++) if(g->chart[i].sub<=g->chart[i-1].sub) ok=0;
    printf("%s len=%u steps=%u sorted=%d last=%u period=%lu\n",g->id,g->len_subs,g->n_steps,ok,g->chart[g->n_steps-1].sub,(unsigned long)song_period_us(g,g->bpm));}
}
