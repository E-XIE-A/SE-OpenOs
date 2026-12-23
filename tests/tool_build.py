"""Builds the programs of kernel/user for Linux, with memory checks. Used by the tests of the programs."""
from __future__ import annotations
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import sefs  # noqa: E402

BUILT_IN = ("cat", "wc", "echo", "sh")
FLAGS = ["-O1", "-g", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-builtin"]


def names(root=ROOT):
    """The programs for the disk, as the Makefile has them."""
    return re.search(r"(?m)^TOOLS = (.*)$", (root / "kernel" / "Makefile").read_text())[1].split()


class Programs:
    def __init__(self, folder: Path, only=None):
        self.folder = folder
        gcc = shutil.which("gcc")
        source = folder / "source"
        shutil.copytree(ROOT / "kernel" / "user", source / "user", ignore=shutil.ignore_patterns("*.o", "*.elf"))
        for header in (ROOT / "kernel").glob("*.h"):
            shutil.copy(header, source)
        api = source / "user" / "openos.h"
        text, changed = re.subn(r"(?s)static inline int64_t syscall4\(([^)]*)\) \{.*?\n\}\n",
                                r"int64_t host_syscall(\1);\n#define syscall4 host_syscall\n", api.read_text())
        assert changed == 1, "openos.h has a new shape: look at tests/tool_build.py"
        api.write_text(text)
        real_heap = (source / "user" / "lib" / "tool_heap.h").read_text()
        host = folder / "host.o"
        subprocess.run([gcc, "-O1", "-g", "-w", "-fsanitize=address,undefined", "-include", "string.h", "-c", str(ROOT / "tests" / "tool_host.c"), "-o", str(host)], check=True)

        def build(name):
            where = source / "user" / (f"{name}.c" if name in BUILT_IN else f"bin/{name}.c")
            subprocess.run([gcc, *FLAGS, "-Dmain=program_main", str(where), str(host), "-o", str(folder / name)], check=True)
        chosen = [n for n in list(BUILT_IN) + names() if not only or n in only]
        if "tooltest" in chosen:                        # the only one with the real heap
            build("tooltest")
            chosen.remove("tooltest")
        (source / "user" / "lib" / "tool_heap.h").write_text((ROOT / "tests" / "tool_host_heap.h").read_text())
        with ThreadPoolExecutor(2) as pool:
            list(pool.map(build, chosen))
        (source / "user" / "lib" / "tool_heap.h").write_text(real_heap)

    def run(self, name, arg="", stdin=b"", image=None, timeout=60, **env):
        """(status, standard output, standard error). Fails if a memory check or the harness complains."""
        if isinstance(stdin, str):
            stdin = stdin.encode()
        r = subprocess.run([str(self.folder / name), str(image or "/none"), arg], input=stdin, capture_output=True, timeout=timeout,
                           env={**os.environ, **{k: str(v) for k, v in env.items()}})
        errors = r.stderr.decode("utf-8", "replace")
        assert r.returncode >= 0 and not re.search(r"runtime error|Sanitizer|HOST:|LEAK", errors), f"{name} {arg!r}: {r.returncode}\n{errors[-3000:]}"
        assert r.returncode != 98, "the harness was used wrongly"
        return r.returncode, r.stdout, errors


class Disk:
    """A small image in a temporary folder."""

    def __init__(self, path: Path, files=(), size_mb=1):
        self.path = path
        image = sefs.Image.create(size_mb << 20)
        for name, content in dict(files).items():
            if content is None:
                image.mkdir(name)
            else:
                image.write(name, content if isinstance(content, bytes) else content.encode())
        image.save(path)

    def tree(self):
        """Every path with its contents, None for a directory; fails if the filesystem is damaged."""
        image = sefs.Image.load(self.path)
        problems, _ = image.check()
        assert problems == []
        found, todo = {}, [""]
        while todo:
            folder = todo.pop()
            for name, kind, _ in image.listing(folder or "/"):
                path = f"{folder}/{name}"
                found[path] = None if kind == sefs.DIRECTORY else image.read(path)
                if kind == sefs.DIRECTORY:
                    todo.append(path)
        return found


if __name__ == "__main__":                              # tool_build.py PROGRAM IMAGE [ARGUMENT]: try one by hand
    with tempfile.TemporaryDirectory() as folder:
        programs = Programs(Path(folder), [sys.argv[1]])
        raise SystemExit(subprocess.call([str(programs.folder / sys.argv[1]), sys.argv[2], " ".join(sys.argv[3:])]))
