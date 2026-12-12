/*
 * dance_reel1.c - Reel 1 (music: "Reel 1 - Dean Crouch.mp3"). DATA ONLY.
 *
 * One entry per slot, sorted by slot. Two squares at the same moment are one
 * entry (RF | LB). The host test checks the order, so a typo is caught on the
 * laptop, not on the dance floor (L18).
 */
#include "dance.h"
#include "app.h"            /* SEVENS_BONUS */

enum { ON = 0, E = 1, AND = 2, A = 3 };                 /* "1", "e", "&", "a" */
#define AT(count, sub)  (((count) - 1) * 4 + (sub))

static const step_t reel1_chart[] = {
    /* First step, counts 17-24 */
    { AT(17, ON), RF }, { AT(17, E), LF }, { AT(17, AND), RB },
    { AT(18, ON), LF }, { AT(18, E), RF }, { AT(18, AND), LB },
    { AT(19, ON), RF }, { AT(19, E), LF }, { AT(19, AND), RB },
    { AT(20, ON), LF }, { AT(20, E), RF }, { AT(20, AND), LB },
    { AT(21, ON), RF }, { AT(21, E), LF }, { AT(21, AND), RB },
    { AT(22, ON), LF }, { AT(22, E), RF }, { AT(22, AND), LB },
    { AT(23, ON), RF }, { AT(23, E), LF }, { AT(23, AND), RB },
    { AT(24, ON), LF }, { AT(24, E), RF }, { AT(24, AND), LB },

    /* Counts 25 onwards, including the sevens: STEPS TO BE ADDED from the step recorder */
};

/* A segment with no steps yet never gives a bonus (judge.c). */
static const segment_t reel1_segments[] = {
    { "Sevens 1", AT(25, ON), AT(26, AND), SEVENS_BONUS },
    { "Sevens 2", AT(29, ON), AT(30, AND), SEVENS_BONUS },
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
const dance_t g_dance = {
    .id = "reel1", .name = "Reel 1",
    .chart = reel1_chart,       .n_steps = COUNT(reel1_chart),
    .segments = reel1_segments, .n_segments = COUNT(reel1_segments),
};
