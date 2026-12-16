/*
 * dance_cooleys.c - the Beginners Reel, danced to Cooley's Reel (music:
 * web/audio/cooleys.mp3, a 140 BPM backing track). DATA ONLY.
 *
 * One count = one bar = 4 beats, so "1 e & a" are the 4 beats of the bar.
 * Count 1 is the band's first bar (1.715 s, after the 4 clicks). The band
 * plays 8 bars first; the dancer starts on count 9, and the page counts
 * "5 6 7 8" over count 8.
 *
 * One entry per slot, sorted by slot. Two squares at the same moment are one
 * entry (RF | LB). The host test checks the order, so a typo is caught on the
 * laptop, not on the dance floor (L18).
 */
#include "dance.h"
#include "app.h"            /* SEVENS_BONUS */

enum { ON = 0, E = 1, AND = 2, A = 3 };                 /* "1", "e", "&", "a" */
#define AT(count, sub)  (((count) - 1) * 4 + (sub))

static const step_t cooleys_chart[] = {
    /* Counts 1-8: the band plays 8 bars before the dancer starts (no steps).
     * Counts 9-40: the full dance, 100 steps, as tapped to the track. */
    { AT(9, ON), RF }, { AT(9, E), LF }, { AT(9, AND), RB },
    { AT(10, ON), LF }, { AT(10, E), RF }, { AT(10, AND), LB },
    { AT(11, ON), RF }, { AT(11, E), LF }, { AT(11, AND), RB },
    { AT(12, ON), LF }, { AT(12, E), RF }, { AT(12, AND), LB },
    { AT(13, ON), RF }, { AT(13, E), LF }, { AT(13, AND), RB },
    { AT(14, ON), LF }, { AT(14, E), RF }, { AT(14, AND), LB },
    { AT(15, ON), RF }, { AT(15, E), LF }, { AT(15, AND), RB },
    { AT(16, ON), LF }, { AT(16, E), RF }, { AT(16, AND), LB },
    { AT(17, ON), LB }, { AT(17, E), RF }, { AT(17, AND), LB }, { AT(17, A), RF },
    { AT(18, ON), LB }, { AT(18, E), RF }, { AT(18, AND), LB },
    { AT(19, ON), RF }, { AT(19, E), LF }, { AT(19, AND), RB },
    { AT(20, ON), LF }, { AT(20, E), RF }, { AT(20, AND), LB },
    { AT(21, ON), RF }, { AT(21, E), LF }, { AT(21, AND), RB }, { AT(21, A), LF },
    { AT(22, ON), RB }, { AT(22, E), LF }, { AT(22, AND), RB },
    { AT(23, ON), LF }, { AT(23, E), RF }, { AT(23, AND), LB },
    { AT(24, ON), RF }, { AT(24, E), LF }, { AT(24, AND), RB },
    { AT(25, ON), LB }, { AT(25, E), RF }, { AT(25, AND), LB },
    { AT(26, ON), RB }, { AT(26, E), LF }, { AT(26, AND), RB },
    { AT(27, ON), LF }, { AT(27, E), RF }, { AT(27, AND), LB },
    { AT(28, ON), RF }, { AT(28, E), LF }, { AT(28, AND), RB },
    { AT(29, ON), LF }, { AT(29, E), RF }, { AT(29, AND), LB }, { AT(29, A), RF },
    { AT(30, ON), LB }, { AT(30, E), RF }, { AT(30, AND), LB },
    { AT(31, ON), RF }, { AT(31, E), LF }, { AT(31, AND), RB },
    { AT(32, ON), LF }, { AT(32, E), RF }, { AT(32, AND), LB },
    { AT(33, ON), LB }, { AT(33, E), RF }, { AT(33, AND), LB },
    { AT(34, ON), RB }, { AT(34, E), LF }, { AT(34, AND), RB },
    { AT(35, ON), LF }, { AT(35, E), RF }, { AT(35, AND), LB },
    { AT(36, ON), RF }, { AT(36, E), LF }, { AT(36, AND), RB },
    { AT(37, ON), LF }, { AT(37, E), RF }, { AT(37, AND), LB }, { AT(37, A), RF },
    { AT(38, ON), LB }, { AT(38, E), RF }, { AT(38, AND), LB },
    { AT(39, ON), RF }, { AT(39, E), LF }, { AT(39, AND), RB },
    { AT(40, ON), LF }, { AT(40, E), RF }, { AT(40, AND), LB },
};

/* The two sevens: 4 beats then 3 (1 e & a, 1 e &), as in the old Reel 1
 * (its counts 25-26 and 29-30, 8 counts after its first step). */
static const segment_t cooleys_segments[] = {
    { "Sevens 1", AT(17, ON), AT(18, AND), SEVENS_BONUS },
    { "Sevens 2", AT(21, ON), AT(22, AND), SEVENS_BONUS },
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
const dance_t g_dance = {
    .id = "cooleys", .name = "Beginners Reel",   /* id: protocol name of the track */
    .chart = cooleys_chart,       .n_steps = COUNT(cooleys_chart),
    .segments = cooleys_segments, .n_segments = COUNT(cooleys_segments),
};
