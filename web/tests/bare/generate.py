#!/usr/bin/env python3
"""Makes the instruction words for bare.c: for every group of integer instructions some hundred random
ones, including words of that group that are not instructions. The same seed always gives the same file.

  python3 generate.py > words.S

A slot is 12 words. Registers have fixed roles, so that nothing can destroy the test itself:
x0-x9 data, x10-x13 and sp addresses, x14-x15 distances, x16 status of a store, x17 the mark of a
taken branch. x18-x30 belong to bare.c. Every slot ends with br x21."""
from __future__ import annotations
import random

R = random.Random(20261224)
SLOT = 12
BACK, NOP = 0xD61F02A0, 0xD503201F                  # br x21
MARK = 0xD2800AB1                                   # mov x17, #0x55
DATA, ANY = list(range(10)), list(range(18)) + [31] * 3


def bits(value, mask):
    return value | R.getrandbits(32) & ~mask & 0xFFFFFFFF


def field(w, at, n, v):
    return w & ~(((1 << n) - 1) << at) | v << at


def often(p):
    return R.random() < p


def registers(w):
    """Safe registers in the four usual places."""
    for at in (0, 5, 16):
        w = field(w, at, 5, R.choice(ANY))
    return w


def pc_relative():
    return registers_01(bits(0x10000000, 0x1F000000))


def registers_01(w):
    return field(field(w, 0, 5, R.choice(ANY)), 5, 0, 0)


def add_immediate(): return field(field(bits(0x11000000, 0x1F800000), 0, 5, R.choice(ANY)), 5, 5, R.choice(ANY))
def logical_immediate(): return field(field(bits(0x12000000, 0x1F800000), 0, 5, R.choice(ANY)), 5, 5, R.choice(ANY))
def move_wide(): return field(bits(0x12800000, 0x1F800000), 0, 5, R.choice(ANY))


def bitfield():
    w = field(field(bits(0x13000000, 0x1F800000), 0, 5, R.choice(ANY)), 5, 5, R.choice(ANY))
    if often(.9):                                   # mostly valid: N like sf, small numbers for 32 bits
        w = field(w, 22, 1, w >> 31)
        if not w >> 31:
            w &= ~(1 << 21 | 1 << 15)
    return w


def extract():
    w = registers(bits(0x13800000, 0x1F800000))
    if often(.9):
        w = field(field(w, 29, 2, 0), 21, 1, 0)
        w = field(w, 22, 1, w >> 31)
        if not w >> 31:
            w &= ~(1 << 15)
    return w


def logical_shifted(): return registers(bits(0x0A000000, 0x1F000000))
def add_shifted(): return registers(bits(0x0B000000, 0x1F200000))


def add_extended():
    w = registers(bits(0x0B200000, 0x1F200000))
    return field(field(w, 22, 2, 0), 10, 3, R.randrange(5)) if often(.95) else w


def add_carry():
    w = registers(bits(0x1A000000, 0x1FE00000))
    return field(w, 10, 6, 0) if often(.95) else w


def compare_conditional():
    w = bits(0x1A400000, 0x1FE00000)
    if not w >> 11 & 1:
        w = field(w, 16, 5, R.choice(ANY))
    w = field(w, 5, 5, R.choice(ANY))
    return field(field(field(w, 29, 1, 1), 10, 1, 0), 4, 1, 0) if often(.95) else w


def select():
    w = registers(bits(0x1A800000, 0x1FE00000))
    return field(field(w, 29, 1, 0), 11, 1, 0) if often(.95) else w


def one_source():
    w = field(field(bits(0x5AC00000, 0x5FE00000), 0, 5, R.choice(ANY)), 5, 5, R.choice(ANY))
    return field(field(field(w, 29, 1, 0), 16, 5, 0), 10, 6, R.randrange(7)) if often(.97) else w


def two_source():
    w = registers(bits(0x1AC00000, 0x5FE00000))
    return field(field(w, 29, 1, 0), 10, 6, R.choice([2, 3, 8, 9, 10, 11, 16, 17, 18, 19, 20, 21, 22, 23])) if often(.97) else w


def three_source():
    w = field(registers(bits(0x1B000000, 0x1F000000)), 10, 5, R.choice(ANY))
    return field(field(w, 29, 2, 0), 21, 3, R.choice([0, 0, 1, 2, 5, 6])) if often(.95) else w


REGISTER_ONLY = [add_immediate, logical_immediate, move_wide, bitfield, extract, logical_shifted, add_shifted, add_extended,
                 add_carry, compare_conditional, select, one_source, two_source, three_source]


# ---- memory: data, address and distance registers never overlap, because then the result is not defined ----
def address(w): return field(w, 5, 5, R.choice([10, 11, 12, 13, 31]))
def data(w, at=0): return field(w, at, 5, R.choice(DATA + [31]))


def imm9():
    w = address(data(bits(0x38000000, 0x3F200000)))
    return field(w, 26, 1, 0)


def register_offset():
    w = field(address(data(bits(0x38200800, 0x3F200C00))), 16, 5, R.choice([14, 15, 31]))
    return field(w, 13, 3, R.choice([2, 3, 6, 7])) if often(.95) else w


def imm12(): return address(data(bits(0x39000000, 0x3F000000)))


def pairs():
    w = address(bits(0x28000000, 0x3E000000))
    a, b = R.sample(DATA, 2)
    w = field(field(w, 0, 5, a), 10, 5, b)
    if (w >> 30) == 1 and not w >> 22 & 1:          # STGP belongs to memory tagging
        w = field(w, 22, 1, 1)
    return w


def atomics():
    w = field(address(data(bits(0x38200000, 0x3F200C00))), 16, 5, R.choice(DATA + [31]))
    if w >> 15 & 1:                                 # only SWP and LDAPR; the 64-byte ones are newer
        w = field(w, 12, 3, 0) if often(.6) else field(field(field(w, 12, 3, 4), 22, 2, 2), 16, 5, 31)
    return w


def ordered():                                      # LDAR, STLR and the older kind, CAS, CASP
    w = address(data(bits(0x08800000, 0x3F800000)))
    if w >> 21 & 1:
        if often(.3):                               # CASP: pairs of registers
            w = field(field(field(w, 30, 2, R.randrange(2)), 23, 1, 0), 0, 5, R.choice([0, 2, 4]))
            return field(field(w, 16, 5, R.choice([6, 8])), 10, 5, 31)
        s = R.choice([r for r in DATA if r != w & 31])
        return field(field(w, 16, 5, s), 10, 5, 31)
    return field(field(w, 16, 5, 31), 10, 5, 31)


def exclusive_pair():                               # LDXR and STXR of the same kind to the same place, then the other way round
    size, base, pair = R.randrange(4), R.choice([10, 11, 12, 13]), 0
    if size >= 2 and often(.4):
        pair = 1
    a, b, c, d = R.sample(DATA, 4)
    load = 0x085F7C00 | size << 30 | pair << 21 | R.randrange(2) << 15 | base << 5 | a
    store = 0x08007C00 | size << 30 | pair << 21 | 16 << 16 | R.randrange(2) << 15 | base << 5 | c
    if pair:
        load, store = field(load, 10, 5, b), field(store, 10, 5, d)
    middle = R.choice([NOP, NOP, 0xD5033F5F])       # CLREX: the store must fail
    return [load, middle, store, 0x9A901210, load, store, store]    # csel x16: keeps the status in play


def literal():                                      # from the slot itself
    w = data(bits(0x18000000, 0x3F000000))
    return field(w, 5, 19, R.randrange(-2, 3) & 0x7FFFF)


def zero_block(): return 0xD50B7420 | R.choice([10, 11, 12, 13])
def barriers(): return R.choice([0xD503201F, 0xD503203F, 0xD503209F, 0xD50320BF, 0xD5033F5F, 0xD5033FBF, 0xD5033F9F, 0xD5033FDF, 0xD503233F, 0xD50324DF, 0xD5033B9F, 0xF9800140 | R.randrange(32)])


# ---- branches: the third word is where a taken one goes; it sets the mark ----
def skip(w, at, n): return [field(w, at, n, 2), BACK, MARK]


def branch_condition(): return skip(0x54000000 | R.randrange(16), 5, 19)
def branch_zero(): return skip(field(bits(0x34000000, 0x7E000000), 0, 5, R.choice(ANY)), 5, 19)
def branch_bit(): return skip(field(bits(0x36000000, 0x7E000000), 0, 5, R.choice(ANY)), 5, 14)


def branch_plain():
    kind = R.randrange(5)
    if kind == 0:
        return [0x14000002, BACK, MARK]
    if kind == 1:
        return [0x94000002, BACK, MARK, 0xAA1E03E0]                 # bl, then mov x0, x30
    skip_two = 0x10000060 | 9                                       # adr x9, +12
    return [skip_two, {2: 0xD61F0120, 3: 0xD63F0120, 4: 0xD65F0120}[kind], BACK, MARK, 0xAA1E03E0]


def compare_and_branch():                           # what the emulator does in one step
    w = R.choice([add_immediate, add_shifted, logical_shifted, logical_immediate, add_extended])()
    w |= 1 << 29                                    # with flags
    if often(.7):
        w = field(w, 0, 5, 31)
    if often(.7):
        w = field(w, 10, 6, 0) if w >> 24 & 0x1F == 0x0B and not w >> 21 & 1 else w
    return [w, *branch_condition()]


def program():                                      # ten in a row: flags and results are used by later ones
    return [R.choice(REGISTER_ONLY)() for _ in range(10)]


GROUPS = [(f, 400, "r") for f in [pc_relative, *REGISTER_ONLY]] + [
    (branch_condition, 120, "r"), (branch_zero, 200, "r"), (branch_bit, 300, "r"), (branch_plain, 60, "r"), (compare_and_branch, 800, "r"), (program, 1500, "r"),
    (imm9, 900, "m"), (register_offset, 700, "m"), (imm12, 700, "m"), (pairs, 700, "m"), (atomics, 900, "m"), (ordered, 700, "m"),
    (exclusive_pair, 300, "m"), (literal, 200, "r"), (zero_block, 20, "m"), (barriers, 60, "m")]


def main():
    out = [".section .words, \"ax\"", ".balign 16384", ".global words", "words:"]
    table, at = [], 0
    for make, count, kind in GROUPS:
        table.append(f"    .quad words + {at * SLOT * 4}, {count}, {1 if kind == 'm' else 0}, name_{make.__name__}")
        for _ in range(count):
            w = make()
            w = [w] if isinstance(w, int) else list(w)
            w.append(BACK)
            w += [NOP] * (SLOT - 1 - len(w)) + [BACK]
            assert len(w) == SLOT
            out.append("    .inst " + ", ".join(f"{x:#x}" for x in w))
            at += 1
    out += [".section .rodata", ".balign 8", ".global groups", "groups:", *table, "    .quad 0, 0, 0, 0"]
    out += [f"name_{make.__name__}: .asciz \"{make.__name__}\"" for make, *_ in GROUPS]
    print("\n".join(out))


if __name__ == "__main__":
    main()
