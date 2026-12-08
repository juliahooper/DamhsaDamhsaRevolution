/*
 * songs.c - tunes and step charts, as lookup tables in flash (L4, L9).
 *
 * The melody has one entry per subdivision: a note, N_HOLD (keep sounding)
 * or N_REST. The chart lists the steps in time order. Both come from the
 * same beat clock, so the music and the judging can never drift apart.
 */
#include "songs.h"

const uint16_t g_note_hz[N_COUNT] = {
    [N_REST] = 0, [N_HOLD] = 0, [N_D4] = 294, [N_E4] = 330, [N_FS4] = 370,
    [N_G4] = 392, [N_A4] = 440, [N_B4] = 494, [N_C5] = 523, [N_D5] = 587, [N_E5] = 659,
};

/* ---- The Irish Washerwoman (trad. jig, A part twice). 6/8: 6 subs per bar ---- */
#define B_ N_B4
#define G_ N_G4
#define D_ N_D4
#define d_ N_D5
#define c_ N_C5
#define A_ N_A4
#define E_ N_E4
#define e_ N_E5
#define WASHERWOMAN_A \
    B_,G_,G_, D_,G_,G_,   B_,G_,B_, d_,c_,B_,   c_,A_,A_, E_,A_,A_,   c_,A_,c_, e_,d_,c_, \
    B_,G_,G_, D_,G_,G_,   B_,G_,B_, d_,c_,B_,   c_,B_,c_, A_,d_,c_,   B_,G_,G_, G_,N_HOLD,N_REST
static const uint8_t jig_melody[] = { WASHERWOMAN_A, WASHERWOMAN_A };

/* Chart building blocks, one bar each (6 subs). Macros keep the table const. */
#define J_BASIC(b)  {(b)*6+0, ZM_RT}, {(b)*6+3, ZM_LT}
#define J_BASIC2(b) {(b)*6+0, ZM_LT}, {(b)*6+3, ZM_RT}
#define J_BATTER(b) {(b)*6+0, ZM_RT}, {(b)*6+1, ZM_RH}, {(b)*6+2, ZM_RT}, \
                    {(b)*6+3, ZM_LT}, {(b)*6+4, ZM_LH}, {(b)*6+5, ZM_LT}
#define J_STAMP(b)  {(b)*6+0, ZM_RT | ZM_RH}, {(b)*6+3, ZM_LT | ZM_LH}
static const step_t jig_chart[] = {
    J_BASIC(0),  J_BASIC2(1),  J_BASIC(2),  J_BATTER(3),
    J_BASIC2(4), J_BASIC(5),   J_BASIC2(6), J_STAMP(7),
    J_BASIC(8),  J_BATTER(9),  J_BASIC2(10), J_BATTER(11),
    J_BASIC(12), J_BATTER(13), J_BASIC2(14), J_STAMP(15),
};

/* ---- Practice reel (simple original tune in D). 4/4, 2 subs per beat, 8 per bar ---- */
#define R_A  N_D4,N_FS4,N_A4,N_FS4, N_D4,N_FS4,N_A4,N_FS4
#define R_B  N_G4,N_B4,N_D5,N_B4,   N_A4,N_FS4,N_D4,N_FS4
#define R_C  N_E4,N_G4,N_B4,N_G4,   N_A4,N_FS4,N_E4,N_FS4
#define R_END N_D5,N_A4,N_FS4,N_D4, N_D4,N_HOLD,N_HOLD,N_REST
static const uint8_t reel_melody[] = { R_A, R_B, R_A, R_C, R_A, R_B, R_C, R_END };

#define R_BASIC(b)  {(b)*8+0, ZM_RT}, {(b)*8+2, ZM_LT}, {(b)*8+4, ZM_RT}, {(b)*8+6, ZM_LT}
#define R_TREBLE(b) {(b)*8+0, ZM_RT}, {(b)*8+1, ZM_RH}, {(b)*8+2, ZM_RT}, \
                    {(b)*8+4, ZM_LT}, {(b)*8+5, ZM_LH}, {(b)*8+6, ZM_LT}
#define R_STAMP(b)  {(b)*8+0, ZM_RT | ZM_RH}, {(b)*8+4, ZM_LT | ZM_LH}
static const step_t reel_chart[] = {
    R_BASIC(0), R_BASIC(1), R_TREBLE(2), R_STAMP(3),
    R_BASIC(4), R_TREBLE(5), R_TREBLE(6), R_STAMP(7),
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
const song_t g_songs[] = {
    { "jig",  "The Irish Washerwoman", 100, 3, COUNT(jig_melody),  jig_melody,  jig_chart,  COUNT(jig_chart) },
    { "reel", "Practice Reel",         112, 2, COUNT(reel_melody), reel_melody, reel_chart, COUNT(reel_chart) },
};
const int g_n_songs = COUNT(g_songs);
