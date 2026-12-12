/*
 * score.c - Perfect / Good / OK / Miss, points and streaks (DANCE_SPEC 4).
 * Every number comes from the config block in app.h (spec 5).
 */
#include "score.h"
#include "app.h"

rating_t rate(int64_t dt_us)
{
    int64_t a = dt_us < 0 ? -dt_us : dt_us;          /* early and late count the same */
    if (a <= WIN_PERFECT_MS * 1000LL) return R_PERFECT;
    if (a <= WIN_GOOD_MS    * 1000LL) return R_GOOD;
    if (a <= WIN_OK_MS      * 1000LL) return R_OK;
    return R_MISS;
}

int points(rating_t r)
{
    static const int PTS[] = { [R_MISS] = 0, [R_OK] = PTS_OK,          /* lookup table (L9) */
                               [R_GOOD] = PTS_GOOD, [R_PERFECT] = PTS_PERFECT };
    return PTS[r];
}

char rating_char(rating_t r)
{
    return "MOGP"[r];
}

popup_t streak_update(streak_t *s, int hit)
{
    if (hit) {
        s->misses = 0;                                /* a hit breaks a miss run ... */
        if (++s->hits >= STREAK_GREAT) { s->hits = 0; return POP_GREAT; }
    } else {
        s->hits = 0;                                  /* ... and a miss breaks a hit run */
        if (++s->misses >= STREAK_BAD) { s->misses = 0; return POP_BAD; }
    }
    return POP_NONE;
}

const char *popup_name(popup_t p)
{
    static const char *const NAMES[] = { "", "great", "bad", "sevens" };
    return NAMES[p];
}
