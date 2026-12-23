/* Shared by the games: random numbers that repeat for the same start number. */
#ifndef OPENOS_GAME_H
#define OPENOS_GAME_H
#include "../lib/tool.h"
static uint64_t game_state = 1;
static inline void game_seed(uint64_t n) { game_state = (n + 1) * 0x9e3779b97f4a7c15u | 1; }
static inline unsigned game_random(unsigned below) {
    game_state ^= game_state << 13;
    game_state ^= game_state >> 7;
    game_state ^= game_state << 17;
    return (unsigned)((game_state >> 32) % below);
}
/* The game's number, from the argument or from the time since the start. */
static inline bool game_number(const char *arg, uint64_t *n) {
    *n = (uint64_t)sys_ticks() % 10000;
    return !*arg || tool_number(arg, 1000000000, n);
}
#endif
