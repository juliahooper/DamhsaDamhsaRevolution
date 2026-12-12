/*
 * battle.c - the two-player result, as one pure function (L9, L18).
 *
 * Each board judges ONLY its own dancer, with its own ISR timestamps. Nothing
 * is judged over the link: the boards just swap final results and both run
 * this same function, so both boards always agree on the winner.
 */
#include "battle.h"

/* -1, 0 or +1, like strcmp: which of two numbers is bigger. */
static int cmp(uint32_t x, uint32_t y) { return (x > y) - (x < y); }

int battle_winner(const round_result_t *a, const round_result_t *b)
{
    int r = cmp(a->score, b->score);
    if (r == 0) r = cmp(a->perfect, b->perfect);       /* tie-break 1: more perfects */
    if (r == 0) r = cmp(b->miss, a->miss);             /* tie-break 2: FEWER misses  */
    return r;
}
