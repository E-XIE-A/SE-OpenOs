#!/usr/bin/env python3
"""Writes sdk/SYSCALLS.md from kernel/syscall.h and the headers in kernel/user.

  make_syscalls.py            write the file
  make_syscalls.py --check    only compare; status 1 if the file is out of date
"""
from __future__ import annotations
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "sdk" / "SYSCALLS.md"
COMMENT = r"[ \t]*/\*(.*?)\*/"


def header(path: Path, seen=None) -> str:
    """The file with the project's own headers that it includes put in."""
    seen = set() if seen is None else seen
    if path in seen:
        return ""
    seen.add(path)
    return re.sub(r'(?m)^#include "([^"]+)".*$', lambda m: header(path.parent / m[1], seen), path.read_text(encoding="utf-8"))


def words(comment: str) -> str:
    return " ".join(re.sub(r"\n[ \t]*\*", " ", comment).split())


def cell(text: str) -> str:
    return text.replace("|", "\\|")


def body(text: str, name: str) -> str:
    found = re.search(rf"(?s)enum {name} \{{(.*?)\n\}};", text)
    if not found:
        raise SystemExit(f"enum {name} was not found in syscall.h")
    return found[1]


def calls(text: str) -> list:
    """(name, description) in the order of their numbers. Every name must have a comment."""
    inside = body(text, "syscall_number")
    names = re.findall(r"\bSYS_(\w+)\s*(?:,|=|$|/)", re.sub(r"(?s)/\*.*?\*/", "", inside) + "\n")
    described = dict(re.findall(rf"(?s)\bSYS_(\w+),{COMMENT}", inside))
    if names.pop() != "COUNT":
        raise SystemExit("SYS_COUNT must be last")
    if "=" in re.sub(r"(?s)/\*.*?\*/", "", inside):
        raise SystemExit("a system call with a fixed number: teach make_syscalls.py about it")
    missing = [n for n in names if n not in described]
    if missing:
        raise SystemExit(f"no description in syscall.h: {', '.join(missing)}")
    return [(n, words(described[n])) for n in names]


def wrappers(folder: Path) -> dict:
    found = {}
    for path in sorted(folder.glob("*.h")):
        for function, arguments, rest in re.findall(r"static inline int64_t (sys_\w+)\(([^)]*)\) \{([^}]*)\}", path.read_text(encoding="utf-8")):
            for number in re.findall(r"\bSYS_(\w+)", rest):
                found.setdefault(number, []).append(f"{function}({'' if arguments == 'void' else arguments})")
    return found


def make(source: Path = ROOT / "kernel" / "syscall.h", user: Path = ROOT / "kernel" / "user") -> str:
    text = header(source)
    functions = wrappers(user)
    out = ["# System calls", "", "Made from `kernel/syscall.h` by `sdk/make_syscalls.py`. Do not edit it by hand.", "",
           "The number goes in `x8` and the arguments in `x0` to `x3`; then `svc #0`. The result is in `x0`, and a negative one is an error. "
           "In C, use the functions from `openos.h`.", "", "| Number | Call | C functions |", "| --- | --- | --- |"]
    for number, (name, description) in enumerate(calls(text)):
        c = ", ".join(f"`{f}`" for f in functions.get(name, [])) or "none"
        out.append(f"| {number} | {cell(description)} | {cell(c)} |")
    out += ["", "## Errors", "", "| Name | Value | Meaning |", "| --- | --- | --- |"]
    errors = re.findall(rf"(?s)\b(E_\w+) = (-\d+),{COMMENT}", body(text, "syscall_error"))
    if len(errors) != len(re.findall(r"\bE_\w+ = ", body(text, "syscall_error"))):
        raise SystemExit("an error without a description in syscall.h")
    out += [f"| `{name}` | {value} | {cell(words(comment))} |" for name, value, comment in errors]
    out += ["", "## Limits and flags", "", "| Name | Value | Notes |", "| --- | --- | --- |"]
    for name, value, comment in re.findall(r"(?m)^#define ([A-Z]\w*)[ \t]+([^\n/]+?)[ \t]*(?:/\*([^\n]*?)\*/)?[ \t]*$", text):
        out.append(f"| `{name}` | `{cell(value)}` | {cell(words(comment))} |")
    out += ["", "## Structures", "", "```c"]
    out += [m[0] for m in re.finditer(r"(?ms)^struct \w+ \{.*?\};[^\n]*", text)]
    return "\n".join(out) + "\n```\n"


def main(arguments: list) -> int:
    text = make()
    if arguments == ["--check"]:
        if not OUTPUT.is_file() or OUTPUT.read_text(encoding="utf-8") != text:
            print("sdk/SYSCALLS.md is out of date: run python3 sdk/make_syscalls.py")
            return 1
        print("sdk/SYSCALLS.md is up to date")
        return 0
    if arguments:
        print(__doc__)
        return 2
    OUTPUT.write_bytes(text.encode("utf-8"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
