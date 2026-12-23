/* Lantern: a small cave, a rope to climb out, three crystals and a lamp that is running dry.
 * Every cave can be finished: the oil is measured from the shortest possible tour. */
#include "game.h"
#define W 31
#define H 13
#define CRYSTALS 3
#define FAR 0xffff
enum { ROCK, FLOOR };
static uint8_t cave[H][W];
static bool seen[H][W];
static int crystal[CRYSTALS], left, me, oil, best;     /* places are y * W + x; a taken crystal is -1 */
static const int ways[4] = { -W, W, 1, -1 };  /* n s e w */

static bool open_at(int p) { return p >= 0 && p < W * H && cave[p / W][p % W] == FLOOR; }
static void distances(int from, uint16_t out[W * H]) {
    static int queue[W * H];
    int head = 0, tail = 0;
    for (int i = 0; i < W * H; i++) out[i] = FAR;
    out[from] = 0;
    queue[tail++] = from;
    while (head < tail) {
        int p = queue[head++];
        for (int d = 0; d < 4; d++) {
            int q = p + ways[d];                /* the edge of the cave is rock, so this never wraps */
            if (open_at(q) && out[q] == FAR) { out[q] = (uint16_t)(out[p] + 1); queue[tail++] = q; }
        }
    }
}
static int tour(void) {                         /* steps of the shortest way to all crystals and back */
    static uint16_t d[CRYSTALS + 1][W * H];
    int at[CRYSTALS + 1] = { crystal[0], crystal[1], crystal[2], me }, least = INT32_MAX;
    for (int i = 0; i <= CRYSTALS; i++) distances(at[i], d[i]);
    for (int a = 0; a < CRYSTALS; a++) for (int b = 0; b < CRYSTALS; b++) {
        int c = CRYSTALS - a - b;
        if (a == b) continue;
        int n = d[CRYSTALS][at[a]] + d[a][at[b]] + d[b][at[c]] + d[c][me];
        if (n < least) least = n;
    }
    return least;
}
static void look(void) {                        /* light falls on everything up to 2 steps away */
    for (int y = me / W - 2; y <= me / W + 2; y++) for (int x = me % W - 2; x <= me % W + 2; x++)
        if (y >= 0 && y < H && x >= 0 && x < W) seen[y][x] = true;
}
static void dig(uint64_t number) {
    static int trail[W * H];
    int length = 0;
    game_seed(number);
    tool_fill(cave, ROCK, sizeof cave);
    tool_fill(seen, false, sizeof seen);
    me = W + 1;
    trail[length++] = me;
    cave[1][1] = FLOOR;
    while (length) {                            /* a tunnel that turns back whenever it is stuck */
        int p = trail[length - 1], choice[4], n = 0;
        for (int d = 0; d < 4; d++) {
            int x = p % W + 2 * (d == 2) - 2 * (d == 3), y = p / W + 2 * (d == 1) - 2 * (d == 0);
            if (x > 0 && x < W && y > 0 && y < H && cave[y][x] == ROCK) choice[n++] = d;
        }
        if (!n) { length--; continue; }
        int d = choice[game_random((unsigned)n)], q = p + 2 * ways[d];
        cave[(p + ways[d]) / W][(p + ways[d]) % W] = cave[q / W][q % W] = FLOOR;
        trail[length++] = q;
    }
    for (int i = 0; i < 20; i++) {              /* a few holes, so that there is more than one way */
        int x = 1 + (int)game_random(W - 2), y = 1 + (int)game_random(H - 2);
        if ((x + y) % 2) cave[y][x] = FLOOR;
    }
    left = CRYSTALS;
    for (int i = 0; i < CRYSTALS; i++) {
        do crystal[i] = (1 + 2 * (int)game_random(H / 2)) * W + 1 + 2 * (int)game_random(W / 2);
        while (crystal[i] % W + crystal[i] / W < 8 || (i > 0 && crystal[i] == crystal[0]) || (i > 1 && crystal[i] == crystal[1]));
    }
    best = tour();
    oil = best + best / 2 + 15;
    look();
}
static void draw(void) {
    for (int y = 0; y < H; y++) {
        char row[W + 2];
        for (int x = 0; x < W; x++) {
            int p = y * W + x;
            row[x] = !seen[y][x] ? ' ' : cave[y][x] == ROCK ? '#' : p == W + 1 ? 'R' : '.';
            for (int i = 0; i < CRYSTALS; i++) if (seen[y][x] && crystal[i] == p) row[x] = '*';
            if (p == me) row[x] = '@';
        }
        row[W] = '\n';
        tool_put(&tool_out, row, W + 1);
    }
    tool_printf("Oil %d, crystals to find %d\n", oil, left);
}
static void listen(void) {
    static uint16_t d[W * H];
    int near = FAR;
    distances(me, d);
    for (int i = 0; i < CRYSTALS; i++) if (crystal[i] >= 0 && d[crystal[i]] < near) near = d[crystal[i]];
    oil = oil > 3 ? oil - 3 : 0;
    if (near == FAR) tool_printf("Silence. You have them all.\n");
    else tool_printf("A crystal hums %d steps away.\n", near);
}
/* One step: 'n', 's', 'e' or 'w'. True when the game has been won. */
static bool step(char way) {
    int d = way == 'n' ? 0 : way == 's' ? 1 : way == 'e' ? 2 : 3;
    if (!open_at(me + ways[d])) { tool_printf("Rock.\n"); return false; }
    me += ways[d];
    oil--;
    look();
    for (int i = 0; i < CRYSTALS; i++) if (crystal[i] == me) { crystal[i] = -1; left--; tool_printf("You pick up a crystal.\n"); }
    return !left && me == W + 1;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    static struct tool_reader in;
    char line[256];
    uint64_t number;
    if (!game_number(arg, &number)) return tool_usage("lantern [NUMBER OF THE CAVE]");
    dig(number);
    tool_reader_init(&in, 0);
    tool_printf("LANTERN, cave %lu. Find the three crystals (*) and return to the rope (R) before the oil is gone.\n"
                "Type n s e w to walk, several at once if you like: eess. l listens (3 oil), q gives up.\n", number);
    for (;;) {
        draw();
        tool_printf("> ");
        if (!tool_ask(&in, line, sizeof line)) { tool_printf("\n"); break; }
        for (const char *p = line; *p; p++) {
            char c = tool_lower(*p);
            if (c == 'q') { tool_printf("You climb out with %d of %d crystals.\n", CRYSTALS - left, CRYSTALS); return tool_done(1); }
            if (c == 'l') listen();
            else if (tool_find("nsew", c)) {
                if (step(c)) { draw(); tool_printf("You are out! Oil left: %d. The shortest tour is %d steps.\n", oil, best); return tool_done(0); }
            } else if (!tool_blank(c)) { tool_printf("n, s, e, w, l or q.\n"); break; }
            if (oil <= 0) { tool_printf("The flame dies. It is very dark. Cave %lu keeps its crystals.\n", number); return tool_done(1); }
        }
    }
    return tool_done(1);
}
