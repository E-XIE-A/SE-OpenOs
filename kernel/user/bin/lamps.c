/* Lamps: nine lamps and nine switches, wired up by somebody who left no plan. Each switch changes
 * its own lamp and some others. Find out which, and put every lamp out. */
#include "game.h"
#define LAMPS 9
#define ROOMS 4
static unsigned wiring[LAMPS], lit, tried, fewest;

static unsigned count(unsigned v) { unsigned n = 0; for (; v; v &= v - 1) n++; return n; }
static unsigned press_all(unsigned switches) {
    unsigned v = 0;
    for (int i = 0; i < LAMPS; i++) if (switches >> i & 1) v ^= wiring[i];
    return v;
}
static void build(unsigned room) {              /* the lamps come from real presses, so there is a solution */
    do {
        for (int i = 0; i < LAMPS; i++) {
            wiring[i] = 1u << i;
            while (count(wiring[i]) < 2 + room / 2) wiring[i] |= 1u << game_random(LAMPS);
        }
        lit = press_all(1 + game_random((1u << LAMPS) - 1));
        fewest = LAMPS + 1;
        for (unsigned s = 0; s < 1u << LAMPS; s++) if (press_all(s) == lit && count(s) < fewest) fewest = count(s);
    } while (fewest < 2 + room / 2);
    tried = 0;
}
static void draw(void) {
    tool_printf("\nswitch ");
    for (int i = 0; i < LAMPS; i++) tool_printf(" %d", i + 1);
    tool_printf("\nlamp   ");
    for (int i = 0; i < LAMPS; i++) tool_printf(" %c", lit >> i & 1 ? 'O' : '.');
    tool_printf("\n");
}
static void notes(void) {
    for (int i = 0; i < LAMPS; i++) {
        if (!(tried >> i & 1)) continue;
        tool_printf("%d changes", i + 1);
        for (int k = 0; k < LAMPS; k++) if (wiring[i] >> k & 1) tool_printf(" %d", k + 1);
        tool_printf("\n");
    }
    if (!tried) tool_printf("Nothing yet: try a switch.\n");
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    static struct tool_reader in;
    char line[128];
    uint64_t number;
    unsigned extra = 0;
    if (!game_number(arg, &number)) return tool_usage("lamps [NUMBER OF THE HOUSE]");
    game_seed(number);
    tool_reader_init(&in, 0);
    tool_printf("LAMPS, house %lu. Put out every lamp in %d rooms. Type the numbers of switches, such as 3 or 1 4 9.\n"
                "n shows what you have found out, q goes home.\n", number, ROOMS);
    for (unsigned room = 0; room < ROOMS; room++) {
        unsigned presses = 0;
        build(room);
        tool_printf("\nRoom %u. It can be done with %u switches.\n", room + 1, fewest);
        while (lit) {
            draw();
            tool_printf("> ");
            if (!tool_ask(&in, line, sizeof line)) { tool_printf("\n"); return tool_done(1); }
            for (const char *p = line; *p && lit; p++) {
                if (*p >= '1' && *p <= '9') { lit ^= wiring[*p - '1']; tried |= 1u << (*p - '1'); presses++; }
                else if (*p == 'n') notes();
                else if (*p == 'q') { tool_printf("You go home. It is still bright in room %u.\n", room + 1); return tool_done(1); }
                else if (!tool_blank(*p)) { tool_printf("1 to 9, n or q.\n"); break; }
            }
        }
        tool_printf("\nDark. You used %u switches.\n", presses);
        if (presses > fewest) extra += presses - fewest;
    }
    tool_printf("The house is dark. %u more than needed.\n", extra);
    return tool_done(0);
}
