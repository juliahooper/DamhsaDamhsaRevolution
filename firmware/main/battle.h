#pragma once
#include "app.h"
/*
 * Who won a Feis Battle? A pure function: no tasks, no hardware, no clock,
 * so it is unit-tested on the laptop (L18: design for testability).
 *
 * Returns +1 if a won, -1 if b won, 0 for a draw.
 * Rule: higher score wins; tie -> higher accuracy; tie -> longer max combo.
 */
int battle_winner(const round_result_t *a, const round_result_t *b);
