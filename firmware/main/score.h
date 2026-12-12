#pragma once
#include <stdint.h>
/*
 * score.h - the scoring RULES as pure functions: no tasks, no clock, no
 * hardware. The judge calls them; the laptop tests them (L18: pass the
 * time in, so every boundary can be tested without dancing).
 */

typedef enum { R_MISS = 0, R_OK, R_GOOD, R_PERFECT } rating_t;

/* dt = landing time - step time (offset already applied), in microseconds. */
rating_t rate(int64_t dt_us);
int      points(rating_t r);          /* 3 / 2 / 1 / 0 */
char     rating_char(rating_t r);     /* 'P' 'G' 'O' 'M' for the protocol */

/* Streaks (spec 4.3): STREAK_GREAT hits in a row -> great, STREAK_BAD misses in
 * a row -> bad. Each counter restarts after it fires, so it repeats. */
typedef enum { POP_NONE = 0, POP_GREAT, POP_BAD, POP_SEVENS } popup_t;
typedef struct { uint8_t hits, misses; } streak_t;
popup_t  streak_update(streak_t *s, int hit);   /* hit: 1 = OK or better, 0 = miss */
const char *popup_name(popup_t p);              /* "great", "bad", "sevens" */
