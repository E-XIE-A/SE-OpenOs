/* Can every game be won? Plays the best way through many caves and houses. Built by tests/test_tools.py. */
#define main lantern_main
#define draw lantern_draw
#include "bin/lantern.c"
#undef main
#undef draw
#define main lamps_main
#define draw lamps_draw
#include "bin/lamps.c"
#undef main

#define FAILED(text, n) do { tool_printf("%s, number %lu\n", text, (uint64_t)(n)); return tool_done(1); } while (0)
static bool walk_to(int goal, bool *won) {      /* by the shortest way */
    static uint16_t d[W * H];
    distances(goal, d);
    while (me != goal) {
        int way = 0;
        while (way < 4 && !(open_at(me + ways[way]) && d[me + ways[way]] + 1 == d[me])) way++;
        if (way == 4) return false;
        *won = step("nsew"[way]);
    }
    return true;
}
int program_main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    static const int orders[6][3] = {{0,1,2},{0,2,1},{1,0,2},{1,2,0},{2,0,1},{2,1,0}};
    for (uint64_t n = 0; n < 3000; n++) {
        int least = INT32_MAX, first_oil = 0;
        for (int o = 0; o < 6; o++) {
            dig(n);
            for (int x = 0; x < W; x++) if (cave[0][x] != ROCK || cave[H - 1][x] != ROCK) FAILED("the edge is open", n);
            for (int y = 0; y < H; y++) if (cave[y][0] != ROCK || cave[y][W - 1] != ROCK) FAILED("the edge is open", n);
            int goal[3] = {crystal[0], crystal[1], crystal[2]};
            bool won = false;
            first_oil = oil;
            for (int i = 0; i < 3; i++) if (!walk_to(goal[orders[o][i]], &won)) FAILED("a crystal cannot be reached", n);
            if (!won && !walk_to(W + 1, &won)) FAILED("no way back", n);
            if (!won || left) FAILED("not won", n);
            if (first_oil - oil < least) least = first_oil - oil;
        }
        if (least != best) FAILED("the shortest tour is wrong", n);
        if (least + 10 > first_oil) FAILED("too little oil", n);
    }
    for (uint64_t n = 0; n < 300; n++) {
        game_seed(n);
        for (unsigned room = 0; room < ROOMS; room++) {
            build(room);
            unsigned solution = 0;
            while (solution < 1u << LAMPS && !(press_all(solution) == lit && count(solution) == fewest)) solution++;
            if (solution == 1u << LAMPS || !lit || fewest < 2) FAILED("a room cannot be done", n);
            for (int i = 0; i < LAMPS; i++) if (solution >> i & 1) lit ^= wiring[i];
            if (lit) FAILED("the lamps stay on", n);
        }
    }
    tool_out.used = 0;                          /* what the steps printed is of no interest */
    tool_out.error = 0;
    print("games: passed\n");
    return 0;
}
