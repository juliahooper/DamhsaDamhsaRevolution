#pragma once
#include <stdint.h>
/*
 * dance.h - the dance as data (L4: const, lives in flash; L9: lookup tables).
 *
 * Time is counted in SLOTS. The dancer counts "1 e & a" on every beat, so a
 * count has 4 slots. Slot 0 is count 1 "1" of the MP3:
 *
 *     slot = (count - 1) * 4 + sub           sub: 0 = "1", 1 = "e", 2 = "&", 3 = "a"
 *     time in MP3 = ANCHOR_US + slot * SLOT_US
 *
 * Steps only ever say WHICH slot, never a time, so retiming the music or a
 * slower Easy mode (v2) never touches the step data.
 */

/* The four squares, seen by the dancer facing the front. The index is the
 * position in PAD_PINS / LED_PINS (app.h), so the wiring is unchanged.      */
enum { PAD_LB = 0,   /* left back,   pink   - pad D2 (IO25), LED IO16 */
       PAD_LF = 1,   /* left front,  blue   - pad D3 (IO26), LED IO17 */
       PAD_RF = 2,   /* right front, orange - pad D4 (IO27), LED IO4  */
       PAD_RB = 3 }; /* right back,  green  - pad D7 (IO13), LED IO5  */
#define LB (1 << PAD_LB)       /* masks: which squares a step needs */
#define LF (1 << PAD_LF)
#define RF (1 << PAD_RF)
#define RB (1 << PAD_RB)

typedef struct { uint16_t slot; uint8_t pads; } step_t;      /* pads: LB|LF|RF|RB bits */
typedef struct { const char *name; uint16_t first, last; uint8_t bonus; } segment_t;

typedef struct {
    const char      *id;          /* "reel1": used in the protocol */
    const char      *name;
    const step_t    *chart;       /* sorted by slot, one entry per slot */
    uint16_t         n_steps;
    const segment_t *segments;    /* bonus segments (the sevens) */
    uint8_t          n_segments;
} dance_t;

extern const dance_t g_dance;     /* v1 has one dance: Reel 1 */
#define DANCE_MAX_STEPS 512       /* judge's per-step table size; host test checks the chart fits */

/* Slot length at a playback speed (spec 6). v1: speed_pct = 100. */
static inline uint32_t slot_us_at(uint32_t slot_us, uint8_t speed_pct)
{
    return (uint32_t)((uint64_t)slot_us * 100 / speed_pct);
}

/* Where a slot falls in the MP3, from position 0. int64: no overflow (L4). */
/* How far into the MP3 count `count` begins, less the anchor: where we start the
 * music so it lands a little before that count's beat. */
static inline int64_t count_skip_us(uint16_t count, uint32_t slot_us)
{
    return (int64_t)(count - 1) * 4 * slot_us;
}

static inline int64_t slot_time_us(uint16_t slot, int64_t anchor_us, uint32_t slot_us)
{
    return anchor_us + (int64_t)slot * slot_us;
}
