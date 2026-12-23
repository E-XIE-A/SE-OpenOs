/* An example that is not part of the kernel: copy app_clock.elf to the disk and run it from there. */
#include "app.h"
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    struct app a;
    if (!app_open(&a, "clock", 328, 132, 0)) return 1;
    while (app_next(&a, 20) && !a.closing) {
        uint64_t t = (uint64_t)sys_ticks() / 100;
        struct app_str s = {0};
        app_add_number(&s, t / 3600, 2, '0'); app_add(&s, ":");
        app_add_number(&s, t / 60 % 60, 2, '0'); app_add(&s, ":");
        app_add_number(&s, t % 60, 2, '0');
        gfx_text(&a.s, 36, 22, s.s, C_BRIGHT, 4);
        gfx_fill(&a.s, (struct rect){ 36, 92, (int)(256 * (t % 60) / 60), 2 }, a.look.colour);
        app_text(&a, 36, 102, "since the system started", C_DIM);
    }
    app_shut(&a);
    return 0;
}
