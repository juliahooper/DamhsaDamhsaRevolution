/* Host test for the dance timing and scoring rules, no board needed (L18).
 * Run from firmware/:
 *   gcc -Wall -Itest/stub -Imain test/test_dance.c main/dance_reel1.c main/score.c -o td && ./td
 * Prints one line per check and "ALL PASS" at the end; exit code = number of failures. */
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "dance.h"
#include "score.h"
QueueHandle_t g_event_q, g_peer_q; volatile uint32_t g_drops_rt;

static int fails;
#define CHECK(cond) do { int ok_ = (cond); printf("%s  %s\n", ok_ ? "pass" : "FAIL", #cond); \
                         if (!ok_) fails++; } while (0)

/* Same formula as the chart file: slot = (count - 1) * 4 + sub. */
#define SLOT(count, sub)  (((count) - 1) * 4 + (sub))
#define T(slot)           slot_time_us((slot), ANCHOR_US, SLOT_US)

static void test_timing(void)
{
    puts("-- timing: the spec's example table (DANCE_SPEC 1), exact in microseconds");
    CHECK(SLOT(1, 0) == 0  && T(SLOT(1, 0))  ==   121600);   /* count 1  "1": 0.1216 s  */
    CHECK(SLOT(17, 0) == 64 && T(SLOT(17, 0)) == 16963200);  /* count 17 "1": 16.9632 s */
    CHECK(SLOT(17, 1) == 65 && T(SLOT(17, 1)) == 17226350);  /* count 17 "e": 17.2264 s */
    CHECK(SLOT(17, 2) == 66 && T(SLOT(17, 2)) == 17489500);  /* count 17 "&": 17.4895 s */
    CHECK(SLOT(18, 0) == 68 && T(SLOT(18, 0)) == 18015800);  /* count 18 "1": 18.0158 s */
    CHECK(SLOT(25, 0) == 96 && T(SLOT(25, 0)) == 25384000);  /* count 25 "1": 25.3840 s */
    /* The last whole slot of the 382.9 s track (slot 1454) must not overflow. */
    CHECK(T(1454) == 382741700);

    puts("-- speed (spec 6): slot length scales, v1 is 100 %");
    CHECK(slot_us_at(SLOT_US, 100) == 263150);
    CHECK(slot_us_at(SLOT_US, 50)  == 526300);
    /* the music starts at count 13: 12 counts (48 slots) into the MP3 */
    CHECK(count_skip_us(13, SLOT_US) == 12631200);
    CHECK(count_skip_us(9, SLOT_US) == 8420800);
    CHECK(count_skip_us(1, SLOT_US) == 0);
}

static void test_chart(void)
{
    puts("-- the chart (spec 8): sorted, one entry per slot, valid squares");
    const dance_t *d = &g_dance;
    int sorted = 1, pads_ok = 1;
    for (int i = 0; i < d->n_steps; i++) {
        if (i > 0 && d->chart[i].slot <= d->chart[i - 1].slot) sorted = 0;
        if (d->chart[i].pads == 0 || (d->chart[i].pads & ~0x0F)) pads_ok = 0;
    }
    CHECK(d->n_steps > 0);
    CHECK(sorted);
    CHECK(pads_ok);
    CHECK(d->n_steps <= DANCE_MAX_STEPS);
    CHECK(d->chart[0].slot == SLOT(17, 0) && d->chart[0].pads == RF);   /* first step: count 17 */
    printf("   %s: %u steps, last at slot %u (count %u)\n", d->id, d->n_steps,
           d->chart[d->n_steps - 1].slot, d->chart[d->n_steps - 1].slot / 4 + 1);

    int segs_ok = 1;
    for (int g = 0; g < d->n_segments; g++)
        if (d->segments[g].first > d->segments[g].last || d->segments[g].bonus != SEVENS_BONUS) segs_ok = 0;
    CHECK(d->n_segments == 2 && segs_ok);
    CHECK(d->segments[0].first == SLOT(25, 0) && d->segments[0].last == SLOT(26, 2));
    CHECK(d->segments[1].first == SLOT(29, 0) && d->segments[1].last == SLOT(30, 2));
}

static void test_rating(void)
{
    puts("-- rating windows (spec 4.1): early and late count the same");
    CHECK(rate(0) == R_PERFECT);
    CHECK(rate(45000) == R_PERFECT && rate(-45000) == R_PERFECT);    /* edge is inside */
    CHECK(rate(45001) == R_GOOD    && rate(-45001) == R_GOOD);
    CHECK(rate(90000) == R_GOOD    && rate(90001) == R_OK);
    CHECK(rate(135000) == R_OK     && rate(-135000) == R_OK);
    CHECK(rate(135001) == R_MISS   && rate(-1000000) == R_MISS);
    CHECK(points(R_PERFECT) == 3 && points(R_GOOD) == 2 && points(R_OK) == 1 && points(R_MISS) == 0);
    CHECK(rating_char(R_PERFECT) == 'P' && rating_char(R_GOOD) == 'G' && rating_char(R_OK) == 'O');
}

static void test_streaks(void)
{
    puts("-- streaks (spec 4.3): great every 4 hits, bad every 3 misses");
    streak_t s = { 0 };
    int greats = 0, bads = 0;
    for (int i = 0; i < 3; i++) greats += streak_update(&s, 1) == POP_GREAT;
    CHECK(greats == 0);                                   /* 3 hits: not yet */
    CHECK(streak_update(&s, 1) == POP_GREAT);             /* 4th hit */
    for (int i = 0; i < 4; i++) greats += streak_update(&s, 1) == POP_GREAT;
    CHECK(greats == 1);                                   /* 8 hits = 2 greats in total */

    s = (streak_t){ 0 };
    CHECK(streak_update(&s, 0) == POP_NONE && streak_update(&s, 0) == POP_NONE);
    CHECK(streak_update(&s, 0) == POP_BAD);               /* 3rd miss */
    for (int i = 0; i < 3; i++) bads += streak_update(&s, 0) == POP_BAD;
    CHECK(bads == 1);                                     /* repeats every 3 */

    s = (streak_t){ 0 };
    int any = 0;
    for (int i = 0; i < 20; i++) any |= streak_update(&s, i % 2) != POP_NONE;
    CHECK(!any);                                          /* hit, miss, hit...: nothing */

    s = (streak_t){ 0 };
    streak_update(&s, 1); streak_update(&s, 1); streak_update(&s, 1);
    streak_update(&s, 0);                                 /* a miss resets the hit run */
    CHECK(streak_update(&s, 1) == POP_NONE);
    CHECK(strcmp(popup_name(POP_GREAT), "great") == 0 && strcmp(popup_name(POP_SEVENS), "sevens") == 0);
}

int main(void)
{
    test_timing();
    test_chart();
    test_rating();
    test_streaks();
    printf(fails ? "%d FAILED\n" : "ALL PASS\n", fails);
    return fails;
}
