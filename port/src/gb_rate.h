/* gb_rate.h - what the game counts in steps, at step rates above 60 (gb_rate.c). */
#pragma once
#include <stdint.h>

typedef void (*recomp_func_t)(void);

/* Once a step, when the game has handed its picture over. */
void gb_rate_step(void);

/* The function to call in place of the one at this guest address, or NULL.
 * Always NULL at 60 and below. */
recomp_func_t gb_rate_lookup(uint32_t va);
