/* Unpacks deflate data (RFC 1951) for the page, because older browsers cannot do it themselves. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static const uint8_t *in, *in_end;
static uint8_t *out_start, *out, *out_end;
static uint32_t held, held_n;               /* bits read but not used yet */
static bool bad;

static uint32_t bits(unsigned n) {
    while (held_n < n) {
        if (in == in_end) { bad = true; return 0; }
        held |= (uint32_t)*in++ << held_n;
        held_n += 8;
    }
    uint32_t v = held & ((1u << n) - 1);
    held >>= n;
    held_n -= n;
    return v;
}
struct code { uint16_t count[16], symbol[288]; };           /* symbols by length, then by value */
static void make(struct code *c, const uint8_t *length, unsigned n) {
    uint16_t at[16];
    for (unsigned i = 0; i < 16; i++) c->count[i] = 0;
    for (unsigned i = 0; i < n; i++) c->count[length[i]]++;
    c->count[0] = 0;
    at[1] = 0;
    for (unsigned i = 1; i < 15; i++) at[i + 1] = (uint16_t)(at[i] + c->count[i]);
    for (unsigned i = 0; i < n; i++) if (length[i]) c->symbol[at[length[i]]++] = (uint16_t)i;
    int left = 1;
    for (unsigned i = 1; i < 16; i++) { left = left * 2 - c->count[i]; if (left < 0) bad = true; }      /* more codes than can be */
}
static unsigned symbol(const struct code *c) {
    int code = 0, first = 0, index = 0;
    for (unsigned n = 1; n < 16; n++) {
        code |= (int)bits(1);
        int count = c->count[n];
        if (code - count < first) return c->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    bad = true;
    return 256;
}
static void compressed(const struct code *literals, const struct code *distances) {
    static const uint16_t base[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const uint8_t extra[] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const uint16_t far[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    while (!bad) {
        unsigned s = symbol(literals);
        if (s == 256) return;
        if (s < 256) {
            if (out == out_end) { bad = true; return; }
            *out++ = (uint8_t)s;
            continue;
        }
        if ((s -= 257) >= 29) { bad = true; return; }
        unsigned n = base[s] + bits(extra[s]), d = symbol(distances);
        if (d >= 30) { bad = true; return; }
        unsigned back = far[d] + bits(d < 4 ? 0 : d / 2 - 1);
        if (bad || back > (size_t)(out - out_start) || n > (size_t)(out_end - out)) { bad = true; return; }
        for (; n; n--, out++) *out = out[-(ptrdiff_t)back];
    }
}

/* Returns how many bytes it made, or 0 when the data is damaged or does not fit. */
__attribute__((export_name("inflate"))) uint32_t inflate(const uint8_t *from, uint32_t n, uint8_t *to, uint32_t room) {
    static struct code a, b;
    static uint8_t length[320];
    in = from;
    in_end = from + n;
    out = out_start = to;
    out_end = to + room;
    held = held_n = 0;
    bad = false;
    for (bool last = false; !last && !bad;) {
        last = bits(1);
        unsigned kind = bits(2);
        if (kind == 0) {
            held = held_n = 0;
            if (in_end - in < 4) return 0;
            unsigned size = in[0] | in[1] << 8;
            in += 4;
            if (size > (size_t)(in_end - in) || size > (size_t)(out_end - out)) return 0;
            for (; size; size--) *out++ = *in++;
        } else if (kind == 1) {
            for (unsigned i = 0; i < 288; i++) length[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            make(&a, length, 288);
            for (unsigned i = 0; i < 30; i++) length[i] = 5;
            make(&b, length, 30);
            compressed(&a, &b);
        } else if (kind == 2) {
            static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
            unsigned literals = bits(5) + 257, distances = bits(5) + 1, lengths = bits(4) + 4;
            if (literals > 286 || distances > 30) return 0;
            for (unsigned i = 0; i < 19; i++) length[order[i]] = i < lengths ? (uint8_t)bits(3) : 0;
            make(&a, length, 19);
            for (unsigned i = 0; i < literals + distances && !bad;) {
                unsigned s = symbol(&a), repeat = 1;
                uint8_t v = (uint8_t)s;
                if (s == 16) { if (!i) return 0; v = length[i - 1]; repeat = 3 + bits(2); }
                else if (s == 17) { v = 0; repeat = 3 + bits(3); }
                else if (s == 18) { v = 0; repeat = 11 + bits(7); }
                else if (s > 18) return 0;
                if (i + repeat > literals + distances) return 0;
                while (repeat--) length[i++] = v;
            }
            if (bad) return 0;
            make(&b, length + literals, distances);
            make(&a, length, literals);
            compressed(&a, &b);
        } else return 0;
    }
    return bad ? 0 : (uint32_t)(out - to);
}
