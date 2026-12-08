#pragma once
#include <stdint.h>
/* Songs and step charts. All const, so they live in flash (.rodata), not RAM (L4). */

#define ZM_LH (1 << 0)   /* zone masks: which pads a step needs */
#define ZM_LT (1 << 1)
#define ZM_RT (1 << 2)
#define ZM_RH (1 << 3)

typedef struct {
    uint16_t sub;        /* when: subdivision number from the start of the song */
    uint8_t  mask;       /* where: one bit per pad; heel+toe of one foot = stamp */
} step_t;

typedef struct {
    const char    *id;             /* "jig", "reel" (used in the protocol) */
    const char    *name;
    uint16_t       bpm;            /* default tempo */
    uint8_t        subs_per_beat;  /* 3 for a jig (6/8), 2 for a reel */
    uint16_t       len_subs;       /* song length */
    const uint8_t *melody;         /* one note index per subdivision */
    const step_t  *chart;
    uint16_t       n_steps;
} song_t;

enum { N_REST = 0, N_HOLD, N_D4, N_E4, N_FS4, N_G4, N_A4, N_B4, N_C5, N_D5, N_E5, N_COUNT };
extern const uint16_t g_note_hz[N_COUNT];
extern const song_t   g_songs[];
extern const int      g_n_songs;

static inline uint32_t song_period_us(const song_t *s, uint16_t bpm)
{
    return 60000000UL / bpm / s->subs_per_beat;
}
