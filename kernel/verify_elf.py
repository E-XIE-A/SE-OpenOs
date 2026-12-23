#!/usr/bin/env python3
"""Dependency-free structural checks for the generic AArch64 QEMU ELF.

This verifies ELF structure only. It does not execute code or validate Apple A13 firmware.
"""
from __future__ import annotations
import argparse
import struct
from pathlib import Path

ELF_HEADER = struct.Struct('<16sHHIQQQIHHHHHH')
PROGRAM_HEADER = struct.Struct('<IIQQQQQQ')
PT_LOAD = 1
PF_X = 1
PF_W = 2
EM_AARCH64 = 183
ET_EXEC = 2


def verify(path: Path) -> list[str]:
    data = path.read_bytes()
    if len(data) < ELF_HEADER.size:
        raise ValueError('ELF file is shorter than its header')
    hdr = ELF_HEADER.unpack_from(data)
    ident = hdr[0]
    elf_type, machine = hdr[1], hdr[2]
    entry, phoff = hdr[4], hdr[5]
    ehsize, phentsize, phnum = hdr[8], hdr[9], hdr[10]

    checks: list[str] = []
    if ident[:4] != b'\x7fELF':
        raise ValueError('missing ELF magic')
    if ident[4] != 2 or ident[5] != 1:
        raise ValueError('expected ELF64 little-endian')
    checks.append('ELF64 little-endian')
    if elf_type != ET_EXEC or machine != EM_AARCH64:
        raise ValueError(f'expected ET_EXEC/EM_AARCH64, got type={elf_type}, machine={machine}')
    checks.append('ET_EXEC / AArch64 machine')
    if ehsize != ELF_HEADER.size or phentsize != PROGRAM_HEADER.size:
        raise ValueError('unexpected ELF header or program-header size')
    if phnum == 0 or phoff + phentsize * phnum > len(data):
        raise ValueError('program-header table is empty or out of range')

    loads = []
    for index in range(phnum):
        ph = PROGRAM_HEADER.unpack_from(data, phoff + index * phentsize)
        p_type, flags, offset, vaddr, paddr, filesz, memsz, align = ph
        if p_type != PT_LOAD:
            continue
        if offset + filesz > len(data):
            raise ValueError(f'LOAD segment {index} extends past file')
        if memsz < filesz:
            raise ValueError(f'LOAD segment {index} has memsz < filesz')
        if align and (align & (align - 1)):
            raise ValueError(f'LOAD segment {index} alignment is not a power of two')
        if align and (offset % align) != (vaddr % align):
            raise ValueError(f'LOAD segment {index} offset/address alignment mismatch')
        if (flags & (PF_W | PF_X)) == (PF_W | PF_X):
            raise ValueError(f'LOAD segment {index} is writable and executable')
        if vaddr - paddr != 0xfffffff000000000:
            raise ValueError(f'LOAD segment {index} is not linked in the kernel half')
        loads.append((paddr, paddr + memsz, flags, filesz, memsz))
    if not loads:
        raise ValueError('no PT_LOAD segments')
    checks.append(f'{len(loads)} loadable segments; no W+X segment')

    if not any(start <= entry < end and flags & PF_X for start, end, flags, _, _ in loads):
        raise ValueError('entry point is not inside an executable load segment')
    checks.append(f'executable entry point 0x{entry:x}')

    if not any(memsz > filesz and flags & PF_W for _, _, flags, filesz, memsz in loads):
        raise ValueError('no writable zero-fill/BSS region')
    checks.append('writable zero-fill region present')

    qemu_ram_start = 0x40000000
    qemu_ram_end = 0x80000000
    if not all(qemu_ram_start <= start < end <= qemu_ram_end for start, end, *_ in loads):
        raise ValueError('load segment lies outside configured generic QEMU virt RAM window')
    checks.append('load segments fit generic QEMU virt RAM window')

    required = [
        b'SE OpenOS generic AArch64 kernel',
        b'This is a generic QEMU kernel, not iPhone firmware.',
    ]
    for marker in required:
        if marker not in data:
            raise ValueError(f'missing boot marker: {marker.decode()}')
    checks.append('required diagnostic strings are present')
    return checks


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('elf', type=Path)
    args = parser.parse_args()
    try:
        checks = verify(args.elf)
    except (OSError, ValueError, struct.error) as exc:
        print(f'FAIL: {exc}')
        return 1
    for item in checks:
        print(f'PASS: {item}')
    print('PASS: ELF structural verification completed (not a runtime or iPhone test).')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
