/* GICv2 interrupt controller with one processor and 256 lines for devices. */
#include "cpu.h"

#define IDS 288u
static uint8_t enabled[IDS], latched[IDS], level[IDS], active[IDS], priority[IDS], target[IDS], edge[IDS], group[IDS];
static uint32_t gicd_ctlr, gicc_ctlr, pmr, bpr, abpr;
static uint16_t stack[IDS];                 /* interrupts being handled, the last one on top */
static unsigned depth;

static bool pending(unsigned id) { return latched[id] || (level[id] && !edge[id]); }
static uint32_t running(void) { return depth ? priority[stack[depth - 1]] & (0xfffffffeu << (bpr & 7)) & 0xff : 0x100; }
static unsigned best(void) {                /* the most urgent interrupt that may be delivered, or 1023 */
    unsigned found = 1023, urgency = 0x100;
    for (unsigned id = 0; id < IDS; id++)
        if (enabled[id] && pending(id) && !active[id] && priority[id] < urgency && gicd_ctlr >> group[id] & 1 && gicc_ctlr >> group[id] & 1) {
            found = id;
            urgency = priority[id];
        }
    return found < IDS && urgency < pmr && urgency < running() ? found : 1023;
}
static void update(void) {
    bool now = best() != 1023;
    if (now && !cpu.irq) cpu_attention();
    cpu.irq = now;
}
void gic_line(unsigned id, bool high) {
    if (id >= IDS || level[id] == high) return;
    level[id] = high;
    if (high && edge[id]) latched[id] = 1;
    update();
}
void gic_reset(void) {
    memset(enabled, 0, sizeof enabled);
    memset(latched, 0, sizeof latched);
    memset(level, 0, sizeof level);
    memset(active, 0, sizeof active);
    memset(priority, 0, sizeof priority);
    memset(target, 1, sizeof target);
    memset(edge, 0, sizeof edge);
    memset(group, 0, sizeof group);
    memset(enabled, 1, 16);                 /* software interrupts are always on */
    memset(edge, 1, 16);
    gicd_ctlr = gicc_ctlr = pmr = bpr = 0;
    abpr = 1;
    depth = 0;
}

/* ---- distributor ---- */
/* Registers with one bit for each interrupt: which array, and what a written 1 does. */
static uint8_t *bits_at(uint32_t offset, bool *clears, bool *plain) {
    *clears = offset >> 7 & 1;
    *plain = false;
    switch (offset >> 7) {
    case 1: *plain = true; *clears = false; return group;
    case 2: case 3: return enabled;
    case 4: case 5: return latched;
    case 6: case 7: return active;
    }
    return NULL;
}
static uint8_t read_byte(uint32_t offset) {
    static const uint8_t names[] = { 0x04, 0, 0, 0, 0, 0, 0, 0, 0x90, 0xb4, 0x2b, 0, 0x0d, 0xf0, 0x05, 0xb1 };   /* from 0xfd0, every fourth byte */
    if (offset >= 0x80 && offset < 0x400) {
        bool clears, plain;
        const uint8_t *a = bits_at(offset, &clears, &plain);
        unsigned id = (offset & 0x7f) * 8;
        uint8_t v = 0;
        for (unsigned i = 0; i < 8 && id + i < IDS; i++) v |= (uint8_t)((a == latched ? pending(id + i) : a[id + i]) << i);
        return v;
    }
    if (offset >= 0x400 && offset < 0x400 + IDS) return priority[offset - 0x400];
    if (offset >= 0x800 && offset < 0x800 + IDS) return offset - 0x800 < 32 ? 1 : target[offset - 0x800];
    if (offset >= 0xc00 && offset < 0xc00 + IDS / 4) {
        uint8_t v = 0;
        for (unsigned i = 0; i < 4; i++) v |= (uint8_t)(edge[(offset - 0xc00) * 4 + i] << (2 * i + 1));
        return v;
    }
    if (offset >= 0xfd0 && offset < 0x1000 && !(offset & 3)) return names[(offset - 0xfd0) / 4 % sizeof names];
    return 0;
}
uint32_t gicd_read(uint32_t offset, unsigned size) {
    if (offset == 0) return gicd_ctlr;
    if (offset == 4) return IDS / 32 - 1;   /* one processor */
    if (offset == 8) return 0;
    uint32_t v = 0;
    for (unsigned i = 0; i < size; i++) v |= (uint32_t)read_byte(offset + i) << 8 * i;
    return v;
}
static void write_byte(uint32_t offset, uint8_t v) {
    if (offset >= 0x80 && offset < 0x400) {
        bool clears, plain;
        uint8_t *a = bits_at(offset, &clears, &plain);
        unsigned id = (offset & 0x7f) * 8;
        for (unsigned i = 0; i < 8 && id + i < IDS; i++) {
            if (a == enabled && id + i < 16) continue;
            if (plain) a[id + i] = v >> i & 1;
            else if (v >> i & 1) a[id + i] = !clears;
        }
    } else if (offset >= 0x400 && offset < 0x400 + IDS) priority[offset - 0x400] = v;
    else if (offset >= 0x820 && offset < 0x800 + IDS) target[offset - 0x800] = v & 1;
    else if (offset >= 0xc04 && offset < 0xc00 + IDS / 4)
        for (unsigned i = 0; i < 4; i++) edge[(offset - 0xc00) * 4 + i] = v >> (2 * i + 1) & 1;
}
void gicd_write(uint32_t offset, unsigned size, uint32_t value) {
    if (offset == 0) gicd_ctlr = value & 3;
    else if (offset == 0xf00) {             /* a software interrupt: to this processor or nobody */
        unsigned filter = value >> 24 & 3;
        if (filter == 2 || (filter == 0 && value >> 16 & 1)) latched[value & 15] = 1;
    } else if (offset >= 0x80) for (unsigned i = 0; i < size; i++) write_byte(offset + i, (uint8_t)(value >> 8 * i));
    update();
}

/* ---- what the processor sees ---- */
uint32_t gicc_read(uint32_t offset) {
    switch (offset) {
    case 0x00: return gicc_ctlr;
    case 0x04: return pmr;
    case 0x08: return bpr;
    case 0x0c: {                            /* which interrupt is it? It is active from now on */
        unsigned id = best();
        if (id == 1023 || depth == IDS) return 1023;
        if (group[id] && !(gicc_ctlr & 4)) return 1022;
        active[id] = 1;
        latched[id] = 0;
        stack[depth++] = (uint16_t)id;
        update();
        return id;
    }
    case 0x14: return depth ? running() : 0xff;
    case 0x18: { unsigned id = best(); return id < IDS && group[id] && !(gicc_ctlr & 4) ? 1022 : id; }
    case 0x1c: return abpr;
    case 0xfc: return 0x0002043b;
    }
    return 0;
}
void gicc_write(uint32_t offset, uint32_t value) {
    switch (offset) {
    case 0x00: gicc_ctlr = value & 0x61f; break;
    case 0x04: pmr = value & 0xff; break;
    case 0x08: bpr = value & 7; break;
    case 0x1c: abpr = value & 7; break;
    case 0x10: {                            /* done with it */
        unsigned id = value & 0x3ff;
        if (id >= IDS || !active[id]) return;
        for (unsigned i = depth; i-- > 0;) if (stack[i] == id) {
            for (depth--; i < depth; i++) stack[i] = stack[i + 1];
            break;
        }
        if (!(gicc_ctlr & 0x200)) active[id] = 0;
        break;
    }
    case 0x1000: if ((value & 0x3ff) < IDS && (gicc_ctlr & 0x200)) active[value & 0x3ff] = 0; break;
    }
    update();
}
