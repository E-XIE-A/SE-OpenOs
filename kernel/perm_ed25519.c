/* Ed25519 signature verification (RFC 8032), written for this kernel from the RFC. Not audited.
 *
 * Numbers modulo p = 2^255 - 19 are kept as five 51-bit limbs. Every function returns limbs
 * below 2^52, which leaves room for the sums inside a multiplication.
 * All inputs are public, so nothing here tries to hide its timing. Never use it to sign. */
#include "perm_crypto.h"
#include "kernel.h"

struct fe { uint64_t v[5]; };
struct point { struct fe x, y, z, t; };     /* x/z, y/z, and t = xy/z */
#define LOW51 ((1ul << 51) - 1)
__extension__ typedef unsigned __int128 wide;

static const struct fe curve_d = {{ 0x34dca135978a3ul, 0x1a8283b156ebdul, 0x5e7a26001c029ul, 0x739c663a03cbbul, 0x52036cee2b6fful }};
static const struct fe root_of_minus_1 = {{ 0x61b274a0ea0b0ul, 0x0d5a5fc8f189dul, 0x7ef5e9cbd0c60ul, 0x78595a6804c9eul, 0x2b8324804fc1dul }};
static const struct fe base_x = {{ 0x62d608f25d51aul, 0x412a4b4f6592aul, 0x75b7171a4b31dul, 0x1ff60527118feul, 0x216936d3cd6e5ul }};
static const struct fe base_y = {{ 0x6666666666658ul, 0x4ccccccccccccul, 0x1999999999999ul, 0x3333333333333ul, 0x6666666666666ul }};
static const uint64_t order[4] = { 0x5812631a5cf5d3edul, 0x14def9dea2f79cd6ul, 0, 0x1000000000000000ul };
static const struct fe one = {{ 1, 0, 0, 0, 0 }}, zero;

/* ---- arithmetic modulo p ---- */
static struct fe carry(struct fe a) {
    uint64_t c = 0;
    for (int i = 0; i < 5; i++) { a.v[i] += c; c = a.v[i] >> 51; a.v[i] &= LOW51; }
    a.v[0] += 19 * c;
    return a;
}
static struct fe add(struct fe a, struct fe b) {
    for (int i = 0; i < 5; i++) a.v[i] += b.v[i];
    return carry(a);
}
static struct fe sub(struct fe a, struct fe b) {    /* a + 4p - b, so that no limb goes below zero */
    for (int i = 0; i < 5; i++) a.v[i] += (i ? 4 * LOW51 : 4 * (LOW51 - 18)) - b.v[i];
    return carry(a);
}
static struct fe mul(struct fe a, struct fe b) {
    struct fe r;
    wide c = 0;
    uint64_t top = 0;
    for (int k = 0; k < 5; k++) {
        for (int i = 0; i < 5; i++) c += (wide)a.v[i] * (i <= k ? b.v[k - i] : 19 * b.v[5 + k - i]);
        r.v[k] = (uint64_t)c & LOW51;
        c >>= 51;
        top = (uint64_t)c;
    }
    r.v[0] += (uint64_t)((wide)top * 19 & LOW51);   /* top is below 2^61 */
    r.v[1] += (uint64_t)((wide)top * 19 >> 51);
    return carry(r);
}
static struct fe square(struct fe a) { return mul(a, a); }
/* a to the power 2^bits - minus: covers both exponents that are needed. */
static struct fe power(struct fe a, int bits, unsigned minus) {
    struct fe r = one;
    for (int i = bits - 1; i >= 0; i--) {
        r = square(r);
        /* 2^bits - minus has only ones above bit 4, because minus is at most 32 */
        if (i >= 5 || ((32u - minus) >> i & 1)) r = mul(r, a);
    }
    return r;
}
static struct fe invert(struct fe a) { return power(a, 255, 21); }          /* p - 2 = 2^255 - 21 */

static void encode_fe(uint8_t out[32], struct fe a) {       /* the one canonical form */
    a = carry(carry(a));
    uint64_t q = 19;
    for (int i = 0; i < 5; i++) q = (a.v[i] + q) >> 51;     /* 1 if a is p or more */
    a.v[0] += 19 * q;
    for (int i = 0; i < 4; i++) { a.v[i + 1] += a.v[i] >> 51; a.v[i] &= LOW51; }
    a.v[4] &= LOW51;
    for (int i = 0; i < 32; i++) {
        int bit = 8 * i, limb = bit / 51, shift = bit % 51;
        uint64_t v = a.v[limb] >> shift;
        if (shift > 43 && limb < 4) v |= a.v[limb + 1] << (51 - shift);
        out[i] = (uint8_t)v;
    }
}
static struct fe decode_fe(const uint8_t in[32]) {          /* the top bit is ignored */
    struct fe r = zero;
    for (int bit = 0; bit < 255; bit++) r.v[bit / 51] |= (uint64_t)(in[bit / 8] >> bit % 8 & 1) << bit % 51;
    return r;
}
static bool bytes_equal(const uint8_t *a, const uint8_t *b) {
    uint8_t d = 0;
    for (int i = 0; i < 32; i++) d |= a[i] ^ b[i];
    return !d;
}
static bool equal(struct fe a, struct fe b) {
    uint8_t x[32], y[32];
    encode_fe(x, a);
    encode_fe(y, b);
    return bytes_equal(x, y);
}

/* ---- points on -x^2 + y^2 = 1 + d x^2 y^2 ---- */
/* These formulas work for every pair of points, including equal ones and the neutral one. */
static struct point point_add(const struct point *p, const struct point *q) {
    struct fe a = mul(sub(p->y, p->x), sub(q->y, q->x)), b = mul(add(p->y, p->x), add(q->y, q->x));
    struct fe c = mul(mul(p->t, q->t), add(curve_d, curve_d)), d = mul(p->z, add(q->z, q->z));
    struct fe e = sub(b, a), f = sub(d, c), g = add(d, c), h = add(b, a);
    return (struct point){ mul(e, f), mul(g, h), mul(f, g), mul(e, h) };
}
static struct point point_double(const struct point *p) {
    struct fe a = square(p->x), b = square(p->y), c = square(p->z);
    struct fe e = sub(sub(square(add(p->x, p->y)), a), b);
    struct fe g = sub(b, a), f = sub(g, add(c, c)), h = sub(zero, add(a, b));
    return (struct point){ mul(e, f), mul(g, h), mul(f, g), mul(e, h) };
}
static bool decode_point(struct point *p, const uint8_t in[32]) {
    uint8_t again[32], sign = in[31] >> 7;
    struct fe y = decode_fe(in), y2 = square(y), u = sub(y2, one), v = add(mul(curve_d, y2), one);
    encode_fe(again, y);
    again[31] |= (uint8_t)(sign << 7);
    if (!bytes_equal(again, in)) return false;              /* y was p or more */
    /* x = u v^3 (u v^7)^((p - 5) / 8), and (p - 5) / 8 = 2^252 - 3 */
    struct fe v3 = mul(square(v), v), v7 = mul(square(v3), v);
    struct fe x = mul(mul(u, v3), power(mul(u, v7), 252, 3)), check = mul(v, square(x));
    if (!equal(check, u)) {
        if (!equal(check, sub(zero, u))) return false;      /* not on the curve */
        x = mul(x, root_of_minus_1);
    }
    encode_fe(again, x);
    if (equal(x, zero) && sign) return false;               /* there is no negative zero */
    if ((again[0] & 1) != sign) x = sub(zero, x);
    *p = (struct point){ x, y, one, mul(x, y) };
    return true;
}
static void encode_point(uint8_t out[32], const struct point *p) {
    struct fe z = invert(p->z);
    uint8_t x[32];
    encode_fe(x, mul(p->x, z));
    encode_fe(out, mul(p->y, z));
    out[31] |= (uint8_t)((x[0] & 1) << 7);
}
static bool small_order(const struct point *p) {            /* 8p is the neutral point */
    struct point q = point_double(p);
    q = point_double(&q);
    q = point_double(&q);
    return equal(q.x, zero) && equal(q.y, q.z);
}

/* ---- numbers modulo the group order ---- */
static bool below_order(const uint64_t a[4]) {
    for (int i = 3; i >= 0; i--) if (a[i] != order[i]) return a[i] < order[i];
    return false;
}
static void reduce(uint64_t r[4], const uint8_t in[64]) {   /* long division, one bit at a time */
    for (int i = 0; i < 4; i++) r[i] = 0;
    for (int bit = 511; bit >= 0; bit--) {
        for (int i = 3; i > 0; i--) r[i] = r[i] << 1 | r[i - 1] >> 63;
        r[0] = r[0] << 1 | (in[bit / 8] >> bit % 8 & 1);
        if (below_order(r)) continue;
        wide borrow = 0;
        for (int i = 0; i < 4; i++) {
            wide d = (wide)r[i] - order[i] - borrow;
            r[i] = (uint64_t)d;
            borrow = d >> 64 & 1;
        }
    }
}

bool perm_ed25519_verify(const uint8_t signature[64], const void *message, size_t n, const uint8_t key[32]) {
    struct point a, sum = { zero, one, one, zero }, table[3];
    uint64_t s[4], h[4];
    uint8_t digest[64], r[32];
    for (int i = 0; i < 4; i++) {
        s[i] = 0;
        for (int k = 7; k >= 0; k--) s[i] = s[i] << 8 | signature[32 + 8 * i + k];
    }
    if (!below_order(s)) return false;                      /* otherwise S + order would work too */
    if (!decode_point(&a, key) || small_order(&a)) return false;

    struct perm_sha512 c;
    perm_sha512_init(&c);
    perm_sha512_add(&c, signature, 32);
    perm_sha512_add(&c, key, 32);
    perm_sha512_add(&c, message, n);
    perm_sha512_end(&c, digest);
    reduce(h, digest);

    /* The signature is right if R = sB - hA. Both multiplications share their doublings. */
    table[0] = (struct point){ base_x, base_y, one, mul(base_x, base_y) };
    table[1] = (struct point){ sub(zero, a.x), a.y, a.z, sub(zero, a.t) };
    table[2] = point_add(&table[0], &table[1]);
    for (int bit = 252; bit >= 0; bit--) {
        sum = point_double(&sum);
        unsigned which = (unsigned)(s[bit / 64] >> bit % 64 & 1) | (unsigned)(h[bit / 64] >> bit % 64 & 1) << 1;
        if (which) sum = point_add(&sum, &table[which - 1]);
    }
    encode_point(r, &sum);
    return bytes_equal(r, signature);
}
