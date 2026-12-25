/* The device tree: what QEMU's "virt" board tells a kernel, cut down to what is emulated. */
#include "cpu.h"

static uint8_t *at, *end;
static bool full;
static char names[512];
static size_t names_used;

static size_t length(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static void raw(const void *p, size_t n) {
    if ((size_t)(end - at) < ((n + 3) & ~(size_t)3)) { full = true; return; }
    memcpy(at, p, n);
    at += (n + 3) & ~(size_t)3;             /* the memory is zeroed already */
}
static void word(uint32_t v) { v = __builtin_bswap32(v); raw(&v, 4); }
static uint32_t name_at(const char *s) {
    size_t n = length(s) + 1, i = 0;
    while (i < names_used) {
        size_t k = 0;
        while (k < n && names[i + k] == s[k]) k++;
        if (k == n) return (uint32_t)i;
        i += length(names + i) + 1;
    }
    if (names_used + n > sizeof names) { full = true; return 0; }
    memcpy(names + names_used, s, n);
    names_used += n;
    return (uint32_t)i;
}
static void node(const char *name) { word(1); raw(name, length(name) + 1); }
static void done(void) { word(2); }
static void bytes(const char *name, const void *p, size_t n) { word(3); word((uint32_t)n); word(name_at(name)); raw(p, n); }
static void text(const char *name, const char *s) { bytes(name, s, length(s) + 1); }
static void numbers(const char *name, const uint32_t *v, unsigned n) {
    word(3); word(n * 4); word(name_at(name));
    for (unsigned i = 0; i < n; i++) word(v[i]);
}
#define NUMBERS(name, ...) numbers(name, (const uint32_t[]){ __VA_ARGS__ }, sizeof (const uint32_t[]){ __VA_ARGS__ } / 4)
enum { GIC = 1, CLOCK = 2 };

size_t fdt_build(uint8_t *out, size_t room, const struct emu_config *config) {
    if (room < 128) return 0;
    at = out + 56;                          /* after the header and an empty list of reserved memory */
    end = out + room;
    full = false;
    names_used = 0;
    uint8_t seed[32];
    host_random(seed, sizeof seed);

    node("");
    text("compatible", "linux,dummy-virt");
    text("model", "linux,dummy-virt");
    NUMBERS("#address-cells", 2);
    NUMBERS("#size-cells", 2);
    NUMBERS("interrupt-parent", GIC);
    node("chosen");
    if (config->append && *config->append) text("bootargs", config->append);
    text("stdout-path", "/pl011@9000000");
    bytes("rng-seed", seed, sizeof seed);
    done();
    node("memory@40000000");
    text("device_type", "memory");
    NUMBERS("reg", 0, RAM_BASE, (uint32_t)(config->ram_size >> 32), (uint32_t)config->ram_size);
    done();
    node("cpus");
    NUMBERS("#address-cells", 1);
    NUMBERS("#size-cells", 0);
    node("cpu@0");
    text("device_type", "cpu");
    text("compatible", "arm,armv8");
    NUMBERS("reg", 0);
    done();
    done();
    node("psci");
    bytes("compatible", "arm,psci-1.0\0arm,psci-0.2\0arm,psci", 35);
    text("method", "hvc");
    done();
    node("timer");
    text("compatible", "arm,armv8-timer");
    NUMBERS("interrupts", 1, 13, 0x104, 1, 14, 0x104, 1, 11, 0x104, 1, 10, 0x104);
    bytes("always-on", "", 0);
    done();
    node("apb-pclk");
    text("compatible", "fixed-clock");
    NUMBERS("#clock-cells", 0);
    NUMBERS("clock-frequency", 24000000);
    NUMBERS("phandle", CLOCK);
    done();
    node("intc@8000000");
    text("compatible", "arm,cortex-a15-gic");
    NUMBERS("#interrupt-cells", 3);
    bytes("interrupt-controller", "", 0);
    NUMBERS("reg", 0, 0x08000000, 0, 0x10000, 0, 0x08010000, 0, 0x10000);
    NUMBERS("phandle", GIC);
    done();
    node("pl011@9000000");
    bytes("compatible", "arm,pl011\0arm,primecell", 24);
    NUMBERS("reg", 0, 0x09000000, 0, 0x1000);
    NUMBERS("interrupts", 0, 1, 4);
    NUMBERS("clocks", CLOCK, CLOCK);
    bytes("clock-names", "uartclk\0apb_pclk", 17);
    done();
    node("pl031@9010000");
    bytes("compatible", "arm,pl031\0arm,primecell", 24);
    NUMBERS("reg", 0, 0x09010000, 0, 0x1000);
    NUMBERS("interrupts", 0, 2, 4);
    NUMBERS("clocks", CLOCK);
    text("clock-names", "apb_pclk");
    done();
    node("fw-cfg@9020000");
    text("compatible", "qemu,fw-cfg-mmio");
    NUMBERS("reg", 0, 0x09020000, 0, 0x18);
    done();
    for (unsigned i = 0; i < 32; i++) {
        char name[] = "virtio_mmio@a000000";
        for (unsigned k = 0, v = 0x0a000000u + i * 0x200; k < 6; k++, v >>= 4) name[sizeof name - 2 - k] = "0123456789abcdef"[v & 15];
        node(name);
        text("compatible", "virtio,mmio");
        NUMBERS("reg", 0, 0x0a000000u + i * 0x200, 0, 0x200);
        NUMBERS("interrupts", 0, 16 + i, 1);
        done();
    }
    done();
    word(9);
    uint32_t structure = (uint32_t)(at - out) - 56;
    uint32_t strings = (uint32_t)(at - out);
    raw(names, names_used);
    if (full) return 0;
    uint32_t total = (uint32_t)(at - out);
    const uint32_t head[] = { 0xd00dfeed, total, 56, strings, 40, 17, 16, 0, (uint32_t)names_used, structure };
    at = out;
    for (unsigned i = 0; i < 10; i++) word(head[i]);
    return total;
}
