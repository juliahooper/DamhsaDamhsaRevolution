/* Host test for the dance timing and scoring rules, no board needed (L18).
 * Run from firmware/:
 *   gcc -Wall -Itest/stub -Imain test/test_dance.c main/dance_cooleys.c main/score.c -o td && ./td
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

#define MP3_LEN_US 276000000LL   /* cooleys.mp3 is 276.0 s long */

static void test_timing(void)
{
    puts("-- timing: Cooley's Reel at 140 BPM, one slot = one beat, exact in microseconds");
    CHECK(SLOT(1, 0) == 0   && T(SLOT(1, 0))  ==  1715000);   /* count 1  "1": 1.715 s    */
    CHECK(SLOT(1, 1) == 1   && T(SLOT(1, 1))  ==  2143571);   /* count 1  "e": 2.1436 s   */
    CHECK(SLOT(2, 0) == 4   && T(SLOT(2, 0))  ==  3429284);   /* count 2  "1": 3.4293 s   */
    CHECK(SLOT(17, 0) == 64 && T(SLOT(17, 0)) == 29143544);   /* count 17 "1": 29.1435 s  */
    CHECK(SLOT(17, 2) == 66 && T(SLOT(17, 2)) == 30000686);   /* count 17 "&": 30.0007 s  */
    CHECK(SLOT(25, 0) == 96 && T(SLOT(25, 0)) == 42857816);   /* count 25 "1": 42.8578 s  */
    /* The last whole slot of the 276.0 s track (slot 639) must not overflow. */
    CHECK(T(639) == 275571869 && T(639) < MP3_LEN_US && T(640) > MP3_LEN_US);

    puts("-- speed (spec 6): slot length scales, v1 is 100 %");
    CHECK(slot_us_at(SLOT_US, 100) == 428571);
    CHECK(slot_us_at(SLOT_US, 50)  == 857142);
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
    CHECK(d->chart[0].slot == SLOT(9, 0) && d->chart[0].pads == RF);    /* first step: count 9 */
    CHECK(d->n_steps == 100 && d->chart[d->n_steps - 1].slot == SLOT(40, 2));   /* counts 9-40 */
    CHECK(strcmp(d->id, "cooleys") == 0);

    /* Every step is in the music: on or after count 1 (the band's first bar)
     * and before the end of the MP3, and so is the end of the dance, 1 count
     * after the last step. */
    uint16_t last = d->chart[d->n_steps - 1].slot;
    CHECK(T(d->chart[0].slot) >= ANCHOR_US);
    CHECK(T(last) <= MP3_LEN_US);
    CHECK(T(last + 4) <= MP3_LEN_US);
    printf("   %s: %u steps, last at slot %u (count %u, %.3f s); dance ends at %.3f s of %.1f s\n",
           d->id, d->n_steps, last, last / 4 + 1, T(last) / 1e6, T(last + 4) / 1e6, MP3_LEN_US / 1e6);

    int segs_ok = 1;
    for (int g = 0; g < d->n_segments; g++)
        if (d->segments[g].first > d->segments[g].last || d->segments[g].bonus != SEVENS_BONUS) segs_ok = 0;
    CHECK(d->n_segments == 2 && segs_ok);
    CHECK(d->segments[0].first == SLOT(17, 0) && d->segments[0].last == SLOT(18, 2));
    CHECK(d->segments[1].first == SLOT(21, 0) && d->segments[1].last == SLOT(22, 2));
    CHECK(T(d->segments[1].last) <= MP3_LEN_US);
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
