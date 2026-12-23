#!/usr/bin/env python3
"""The SE OpenOS screen font: an original 8x16 bitmap face, drawn here by hand.

Thin one-pixel strokes, corners cut by a single pixel, and a crossed zero. Capitals sit on
rows 3-12, small letters on rows 6-12, and tails use rows 13-15. Most letters are six pixels
wide with a clear column on each side; M, T, V, W and Y are seven.

  python3 tools/make_font.py             write kernel/font.c
  python3 tools/make_font.py --check     fail if kernel/font.c is out of date
  python3 tools/make_font.py --show Ag   draw some letters in the terminal
"""
from __future__ import annotations
import sys
from pathlib import Path

OUT = Path(__file__).resolve().parents[1] / "kernel" / "font.c"
FIRST, LAST, WIDTH, HEIGHT = 32, 126, 8, 16

# character  first-row  first-column  rows ("*n" repeats a row n times)
GLYPHS = r"""
A 3 1 ..##.. ..##.. .#..#.*3 #....# ###### #....#*3
B 3 1 #####. #....#*3 #####. #....#*4 #####.
C 3 1 .####. #....# #.....*6 #....# .####.
D 3 1 ####.. #...#. #....#*6 #...#. ####..
E 3 1 ###### #.....*3 #####. #.....*4 ######
F 3 1 ###### #.....*3 #####. #.....*5
G 3 1 .####. #....# #.....*3 #..### #....#*3 .####.
H 3 1 #....#*4 ###### #....#*5
I 3 1 ##### ..#..*8 #####
J 3 1 ..#### ....#.*6 #...#.*2 .###..
K 3 1 #....# #...#. #..#.. #.#... ##....*2 #.#... #..#.. #...#. #....#
L 3 1 #.....*9 ######
M 3 0 #.....# ##...##*2 #.#.#.#*2 #..#..#*2 #.....#*3
N 3 1 #....# ##...#*2 #.#..#*2 #..#.#*2 #...##*2 #....#
O 3 1 .####. #....#*8 .####.
P 3 1 #####. #....#*4 #####. #.....*4
Q 3 1 .####. #....#*6 #..#.# #...#. .###.#
R 3 1 #####. #....#*4 #####. #.#... #..#.. #...#. #....#
S 3 1 .####. #....# #.....*2 .##... ...##. .....#*2 #....# .####.
T 3 0 ####### ...#...*9
U 3 1 #....#*9 .####.
V 3 0 #.....#*3 .#...#.*3 ..#.#..*2 ...#...*2
W 3 0 #.....#*3 #..#..#*3 #.#.#.#*2 .#...#.*2
X 3 1 #....#*2 .#..#.*2 ..##..*2 .#..#.*2 #....#*2
Y 3 0 #.....#*2 .#...#.*2 ..#.#.. ...#...*5
Z 3 1 ###### .....# ....#.*2 ...#.. ..#... .#....*2 #..... ######
a 6 1 .####. .....#*2 .##### #....#*2 .#####
b 3 1 #.....*3 #.###. ##...# #....#*3 ##...# #.###.
c 6 1 .####. #....# #.....*3 #....# .####.
d 3 1 .....#*3 .###.# #...## #....#*3 #...## .###.#
e 6 1 .####. #....#*2 ###### #.....*2 .#####
f 3 1 ...## ..#..*2 ##### ..#..*6
g 6 1 .###.# #...## #....#*3 #...## .###.# .....# #....# .####.
h 3 1 #.....*3 #.###. ##...# #....#*5
i 3 1 ..#..*2 ..... ###.. ..#..*5 #####
j 3 1 ....#*2 ..... ..### ....#*7 #...# .###.
k 3 1 #.....*3 #...#. #..#.. #.#... ##.... #.#... #..#.. #...#.
l 3 1 ###.. ..#..*8 #####
m 6 0 ###.##. #..#..#*6
n 6 1 #.###. ##...# #....#*5
o 6 1 .####. #....#*5 .####.
p 6 1 #.###. ##...# #....#*3 ##...# #.###. #.....*3
q 6 1 .###.# #...## #....#*3 #...## .###.# .....#*3
r 6 1 #.###. ##...# #.....*5
s 6 1 .##### #.....*2 .####. .....#*2 #####.
t 4 1 .#...*2 ##### .#...*5 ..###
u 6 1 #....#*5 #...## .###.#
v 6 0 #.....#*2 .#...#.*2 ..#.#..*2 ...#...
w 6 0 #.....#*2 #..#..#*2 #.#.#.#*2 .#...#.
x 6 1 #....# .#..#.*2 ..##.. .#..#.*2 #....#
y 6 1 #....#*5 #...## .###.# .....# #....# .####.
z 6 1 ###### ....#. ...#.. ..#... .#.... #..... ######
0 3 1 .####. #....#*2 #...## #..#.# #.#..# ##...# #....#*2 .####.
1 3 1 ..#.. .##.. #.#.. ..#..*6 #####
2 3 1 .####. #....# .....#*2 ....#. ...#.. ..#... .#.... #..... ######
3 3 1 .####. #....# .....#*2 ..###. .....#*3 #....# .####.
4 3 1 ....#. ...##. ..#.#. .#..#. #...#.*2 ###### ....#.*3
5 3 1 ###### #.....*2 #####. .....#*4 #....# .####.
6 3 1 ..###. .#.... #.....*2 #####. #....#*4 .####.
7 3 1 ###### .....#*2 ....#.*2 ...#..*2 ..#...*3
8 3 1 .####. #....#*3 .####. #....#*4 .####.
9 3 1 .####. #....#*4 .##### .....#*2 ....#. .###..
! 3 3 #*7 . #*2
" 3 2 #..#*3
# 4 1 .#..#.*2 ###### .#..#.*3 ###### .#..#.*2
$ 2 0 ...#... .#####. #..#..# #..#...*2 .#####. ...#..#*2 #..#..# .#####. ...#...
% 3 0 .##...# #..#..# #..#.#. .##..#. ...#...*2 .#..##. .#.#..# #..#..# #...##.
& 3 0 ..##... .#..#..*2 ..##... .##.... #..#..# #...#.# #....#. #...##. .###..#
' 3 3 #*3
( 2 2 ...# ..#. .#..*2 #...*4 .#..*2 ..#. ...#
) 2 2 #... .#.. ..#.*2 ...#*4 ..#.*2 .#.. #...
* 5 0 ...#... #..#..# .#.#.#. ..###.. .#.#.#. #..#..# ...#...
+ 6 1 ..#..*2 ##### ..#..*2
, 11 2 ##*2 .# #.
- 8 1 #####
. 11 3 ##*2
/ 2 1 .....#*2 ....#.*2 ...#..*2 ..#...*2 .#....*2 #.....*2
: 6 3 ##*2 ..*3 ##*2
; 6 3 ##*2 ..*3 ##*2 .# #.
< 4 1 ....# ...#. ..#.. .#... #.... .#... ..#.. ...#. ....#
= 7 1 ###### ......*2 ######
> 4 1 #.... .#... ..#.. ...#. ....# ...#. ..#.. .#... #....
? 3 1 .####. #....# .....#*2 ....#. ...#.. ..#... ...... ..#...*2
@ 3 0 .#####. #.....# #..##.# #.#.#.#*3 #..###. #......*2 .#####.
[ 2 2 #### #...*10 ####
\ 2 1 #.....*2 .#....*2 ..#...*2 ...#..*2 ....#.*2 .....#*2
] 2 2 #### ...#*10 ####
^ 3 1 ..#.. .#.#. #...#
_ 14 0 ########
` 3 2 #.. .#. ..#
{ 2 1 ...## ..#..*4 ##... ..#..*5 ...##
| 2 3 #*12
} 2 1 ##... ..#..*4 ...## ..#..*5 ##...
~ 8 1 .##..# #..##.
"""


def load() -> dict[str, list[int]]:
    """Every printable character as 16 bytes, one per row; bit 7 is the left pixel."""
    font = {" ": [0] * HEIGHT}
    for line in GLYPHS.strip().splitlines():
        char, top, left, *parts = line.split()
        rows = []
        for part in parts:
            row, _, count = part.rpartition("*") if "*" in part else (part, "", "1")
            rows += [row] * int(count)
        if char in font or len({len(r) for r in rows}) != 1 or int(top) + len(rows) > HEIGHT:
            raise SystemExit(f"glyph {char!r} is repeated, ragged or too tall")
        if int(left) + len(rows[0]) > WIDTH or set("".join(rows)) - set(".#"):
            raise SystemExit(f"glyph {char!r} is too wide or has a stray mark")
        cell = [0] * HEIGHT
        for i, row in enumerate(rows):
            cell[int(top) + i] = sum(0x80 >> (int(left) + x) for x, dot in enumerate(row) if dot == "#")
        font[char] = cell
    missing = [chr(c) for c in range(FIRST, LAST + 1) if chr(c) not in font]
    if missing:
        raise SystemExit(f"no glyph for {missing}")
    return font


def source() -> str:
    font = load()
    out = ["/* Made by tools/make_font.py, where the letters are drawn. Do not edit. */",
           '#include "gfx.h"', "", "const uint8_t font_glyphs[FONT_COUNT][FONT_H] = {"]
    for code in range(FIRST, LAST + 1):
        out.append("    {" + ",".join(f"0x{b:02x}" for b in font[chr(code)]) + f"}}, /* 0x{code:02x} */")
    return "\n".join(out + ["};", ""])


def main() -> int:
    if sys.argv[1:2] == ["--show"]:
        for char in "".join(sys.argv[2:]):
            print("\n".join(f"{b:08b}".replace("0", ".").replace("1", "#") for b in load()[char]), end="\n\n")
        return 0
    if sys.argv[1:] == ["--check"]:
        same = OUT.is_file() and OUT.read_text(encoding="utf-8") == source()
        print("kernel/font.c is up to date" if same else "kernel/font.c is out of date: run tools/make_font.py")
        return 0 if same else 1
    OUT.write_text(source(), encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
