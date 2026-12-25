"""Builds the programs of kernel/user for Linux, with memory checks. Used by the tests of the programs."""
from __future__ import annotations
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import sefs  # noqa: E402

BUILT_IN = ("cat", "wc", "echo", "sh")
FLAGS = ["-O1", "-g", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-builtin"]


def names(root=ROOT):
    """The programs for /bin, as the build has them."""
    return re.search(r"(?m)^TOOLS = (.*)$", (root / "kernel" / "tools.mk").read_text())[1].split()


def addons(root=ROOT):
    return re.search(r"(?m)^ADDONS = (.*)$", (root / "kernel" / "tools.mk").read_text())[1].split()


class Programs:
    """Each program is built when it is first used."""

    def __init__(self, folder: Path):
        self.folder, self.built = folder, set()
        self.gcc = shutil.which("gcc")
        source, real = folder / "source", folder / "source-real-heap"
        shutil.copytree(ROOT / "kernel" / "user", source / "user", ignore=shutil.ignore_patterns("*.o", "*.elf"))
        for header in (ROOT / "kernel").glob("*.h"):
            shutil.copy(header, source)
        api = source / "user" / "openos.h"
        text, changed = re.subn(r"(?s)static inline int64_t syscall4\(([^)]*)\) \{.*?\n\}\n",
                                r"int64_t host_syscall(\1);\n#define syscall4 host_syscall\n", api.read_text())
        assert changed == 1, "openos.h has a new shape: look at tests/tool_build.py"
        api.write_text(text)
        shutil.copytree(source, real)
        shutil.copy(ROOT / "tests" / "tool_host_heap.h", source / "user" / "lib" / "tool_heap.h")
        self.compile("-w", "-include", "string.h", "-c", ROOT / "tests" / "tool_host.c", "-o", folder / "host.o")

    def compile(self, *arguments):
        result = subprocess.run([self.gcc, *FLAGS, *map(str, arguments)], capture_output=True, text=True)
        assert result.returncode == 0, "DOES NOT COMPILE\n" + result.stderr

    def build_window(self, name):
        """A program with a window (kernel/user/app_NAME.c), with tests/app_host.c for its window."""
        user, own = self.folder / "source" / "user", ["-Dmemset=app_memset", "-Dmemcpy=app_memcpy"]     # applib.c brings its own
        shared = [self.folder / f"{part}.o" for part in ("applib", "apptouch", "app_gfx", "app_font", "app_host")]
        if not shared[-1].exists():
            for part, source in zip(shared, (user / "applib.c", user / "apptouch.c", ROOT / "kernel" / "gfx.c", ROOT / "kernel" / "font.c")):
                self.compile(*own, "-c", source, "-o", part)
            self.compile("-w", "-c", ROOT / "tests" / "app_host.c", "-o", shared[-1])
        self.compile(*own, "-Dmain=program_main", user / f"app_{name}.c", *shared, self.folder / "host.o", "-o", self.folder / f"app_{name}")
        self.built.add(f"app_{name}")

    def window(self, name, script, arg="", image=None, timeout=120, **env):
        """Runs a script (see tests/app_host.c) and returns what the program asked for, one line each."""
        if f"app_{name}" not in self.built:
            self.build_window(name)
        path = self.folder / "script"
        path.write_text(script if isinstance(script, str) else "\n".join(script) + "\n")
        return self.run(f"app_{name}", arg, image=image, timeout=timeout, SPAWN=1, SCRIPT=path, **env)[2].splitlines()

    def build(self, name):
        test = ROOT / "tests" / f"{name}.c"             # tests that are written in C come from there
        real_heap = name in ("tooltest", "tool_fuzz")
        user = self.folder / ("source-real-heap" if real_heap else "source") / "user"
        source = test if test.is_file() else user / (f"{name}.c" if name in BUILT_IN else f"bin/{name}.c")
        rename = [] if test.is_file() else ["-Dmain=program_main"]
        self.compile(*rename, "-I", user, "-include", "errno.h", source, self.folder / "host.o", "-o", self.folder / name)
        self.built.add(name)

    def run(self, name, arg="", stdin=b"", image=None, timeout=60, **env):
        """(status, standard output, standard error). Fails if a memory check or the harness complains."""
        if name not in self.built:
            self.build(name)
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
        programs = Programs(Path(folder))
        programs.build(sys.argv[1])
        raise SystemExit(subprocess.call([str(programs.folder / sys.argv[1]), sys.argv[2], " ".join(sys.argv[3:])]))
