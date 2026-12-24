"""The developer kit in sdk/, the programs in kernel/bin and the images made from them."""
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tests"), str(ROOT / "sdk"), str(ROOT / "tools")]
import build  # noqa: E402
import make_syscalls  # noqa: E402
import run_kernel_qemu as runner  # noqa: E402
import sefs  # noqa: E402
import tool_build  # noqa: E402
import new_disk  # noqa: E402

BUILD = [sys.executable, str(ROOT / "sdk" / "build.py")]


def has_llvm():
    return shutil.which("clang") and shutil.which("ld.lld")


@pytest.mark.parametrize("path", [".", os.pathsep])
def test_a_compiler_in_the_current_folder_is_never_started(tmp_path, monkeypatch, path):
    """Python's own search looks there first on Windows, and people build examples in the folder they came in."""
    for name in ("clang", "clang.exe"):
        (tmp_path / name).write_text("not a compiler")
        (tmp_path / name).chmod(0o755)
    monkeypatch.chdir(tmp_path)
    for name in ("CLANG", "ProgramFiles", "ProgramW6432"):
        monkeypatch.delenv(name, raising=False)
    monkeypatch.setenv("PATH", path)
    with pytest.raises(SystemExit):
        build.find("clang", "CLANG")
    monkeypatch.setenv("PATH", str(tmp_path))               # a folder that the user put there on purpose is fine
    assert Path(build.find("clang", "CLANG")).parent == tmp_path


def test_system_call_reference_is_up_to_date():
    assert make_syscalls.OUTPUT.read_text(encoding="utf-8") == make_syscalls.make(), "run python3 sdk/make_syscalls.py"


def test_system_call_reference_has_the_numbers_of_the_compiler(tmp_path):
    if not (gcc := shutil.which("gcc")) or not sys.platform.startswith("linux"):
        pytest.skip("needs gcc on Linux")
    names = [name for name, _ in make_syscalls.calls(make_syscalls.header(ROOT / "kernel" / "syscall.h"))]
    source = tmp_path / "numbers.c"
    source.write_text('#include <stdio.h>\n#include "syscall.h"\nint main(void) {' + "".join(f'printf("%d ", SYS_{n});' for n in names) + 'printf("%d", SYS_COUNT); }')
    subprocess.run([gcc, "-I", str(ROOT / "kernel"), str(source), "-o", str(tmp_path / "numbers")], check=True)
    out = subprocess.run([str(tmp_path / "numbers")], capture_output=True, text=True, check=True).stdout
    assert out.split() == [str(i) for i in range(len(names) + 1)]


def test_a_change_makes_the_reference_out_of_date(tmp_path):
    text = (ROOT / "kernel" / "syscall.h").read_text()
    header = tmp_path / "syscall.h"
    shutil.copy(ROOT / "kernel" / "perm_abi.h", tmp_path)       # syscall.h includes it

    def made(old, new):
        assert old in text
        header.write_text(text.replace(old, new, 1))
        return make_syscalls.make(header)
    now = make_syscalls.make()
    header.write_text(text)
    assert make_syscalls.make(header) == now
    assert "| new(thing \\| other): two lines |" in made("    SYS_COUNT\n", "    SYS_NEW,        /* new(thing | other): two\n                     * lines */\n    SYS_COUNT\n")
    assert made("#define IO_MAX    4096", "#define IO_MAX    8192") != now
    assert made("E_PIPE = -14,", "E_PIPE = -15,") != now
    assert made("struct dirent {", "struct dirent { int x;") != now
    for old, new in (("    SYS_COUNT\n", "    SYS_NEW,\n    SYS_COUNT\n"), ("    SYS_COUNT\n", "    SYS_NEW = 77, /* new() */\n    SYS_COUNT\n"), ("    SYS_COUNT\n", "    SYS_COUNT,\n    SYS_LATE, /* late() */\n")):
        with pytest.raises(SystemExit):
            made(old, new)


def test_every_program_is_in_the_folder_and_in_the_table():
    names = tool_build.names()
    assert sorted(p.name for p in (ROOT / "kernel" / "bin").iterdir()) == sorted(names)
    assert [p.name for p in (ROOT / "kernel" / "apps").iterdir()] == ["clock"]                   # user/app_clock.c
    assert sorted(p.stem for p in (ROOT / "kernel" / "user" / "bin").glob("*.c")) == sorted([*names, *tool_build.addons()])
    assert sorted(p.name for p in (ROOT / "kernel" / "addons").iterdir()) == sorted(tool_build.addons())
    assert (ROOT / "kernel" / "kernel.elf").stat().st_size < 2 << 20


def test_the_kernel_accepts_the_program_files(tmp_path):
    if not (gcc := shutil.which("gcc")) or not has_llvm() or not sys.platform.startswith("linux"):
        pytest.skip("needs gcc, clang and lld on Linux")
    subprocess.run([*BUILD, str(ROOT / "sdk" / "template" / "greet.c"), "-o", str(tmp_path / "greet")], check=True)
    check = tmp_path / "check.c"
    check.write_text('''#include <stdio.h>
#include <string.h>
#include "kernel.h"
int main(int n, char **names) {
    static uint8_t data[1 << 20];
    for (int i = 1; i < n; i++) {
        FILE *f = fopen(names[i], "rb");
        size_t size = fread(data, 1, sizeof data, f);
        struct elf_image image;
        fclose(f);
        if (!elf_parse(data, size, &image)) return printf("%s was refused\\n", names[i]), 1;
        for (int k = 0; k < image.count; k++) if (image.seg[k].exec != !k) return printf("%s: code is not first\\n", names[i]), 1;
    }
    return 0;
}''')
    subprocess.run([gcc, "-w", "-I", str(ROOT / "kernel"), "-include", "string.h", str(check), str(ROOT / "kernel" / "elf.c"), "-o", str(tmp_path / "check")], check=True)
    files = [str(p) for folder in ("bin", "apps") for p in (ROOT / "kernel" / folder).iterdir()] + [str(tmp_path / "greet")]
    result = subprocess.run([str(tmp_path / "check"), *files], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout


def test_build_and_install(tmp_path):
    image = tmp_path / "disk.img"
    sefs.Image.create(1 << 20).save(image)
    source = tmp_path / "mine.c"
    source.write_text('#include "lib/tool.h"\n#include "more.h"\nint main(const char *arg, uint64_t x) { (void)x; tool_printf("%s", more(arg)); return tool_done(0); }\n')
    (tmp_path / "more.h").write_text("const char *more(const char *s);\n")
    (tmp_path / "more.c").write_text('#include "more.h"\nconst char *more(const char *s) { return s; }\n')

    def build(*arguments):
        return subprocess.run([*BUILD, *map(str, arguments)], capture_output=True, text=True, cwd=tmp_path)
    assert build("none.c").returncode and build("disk.img").returncode
    if not has_llvm():
        pytest.skip("needs clang and lld")
    result = build(source, tmp_path / "more.c", "--install", image)
    assert result.returncode == 0, result.stderr
    program = (tmp_path / "build" / "mine").read_bytes()
    disk = sefs.Image.load(image)
    assert disk.read("/bin/mine") == program and disk.check() == ([], [])
    assert build(source, tmp_path / "more.c", "--install", image).returncode == 0       # again: replaced
    before = image.read_bytes()
    assert build(source, tmp_path / "more.c", "--install", image, "--path", "/none/mine").returncode
    source.write_text("int main(void) { return 1 }\n")
    assert build(source, "--install", image).returncode
    assert image.read_bytes() == before


def test_scripts_for_both_systems():
    raw = (ROOT / "sdk" / "build.bat").read_bytes()
    assert raw.count(b"\n") == raw.count(b"\r\n") > 3 and b'"%~dp0build.py" %*' in raw
    if shutil.which("bash") and not sys.platform.startswith("win"):
        result = subprocess.run(["bash", str(ROOT / "sdk" / "build.sh"), "--help"], capture_output=True, text=True, cwd="/")
        assert result.returncode == 0 and "--install" in result.stdout


def test_new_disks_have_the_programs(tmp_path):
    path = tmp_path / "disk.img"
    assert new_disk.main([str(path)]) == 0 and new_disk.main([str(path)]) == 1          # never replaces a disk
    image = sefs.Image.load(path)
    assert image.check() == ([], []) and path.stat().st_size == 16 << 20
    assert [name for name, _, _ in image.listing("/bin")] == sorted(tool_build.names()) and [name for name, _, _ in image.listing("/apps")] == ["clock"]
    assert [name for name, _, _ in image.listing("/addons")] == [*sorted(tool_build.addons()), "on"]
    assert image.read("/home/welcome") == new_disk.WELCOME and image.read("/bin/ls") == (ROOT / "kernel" / "bin" / "ls").read_bytes()
    # An older disk gets them with putdir; what is there already stays.
    old = sefs.Image.create(1 << 20)
    old.mkdir("/bin")
    old.write("/bin/mine", b"mine")
    old.write("/bin/ls", b"old")
    old.write("/file", b"x")
    old.save(path)
    assert sefs.main(["putdir", str(path), str(ROOT / "kernel" / "bin"), "/bin"]) == 0
    image = sefs.Image.load(path)
    assert image.check() == ([], []) and image.read("/bin/mine") == b"mine" and image.read("/bin/ls")[:4] == b"\x7fELF"
    before = path.read_bytes()
    assert sefs.main(["putdir", str(path), str(ROOT / "kernel" / "bin"), "/file"]) == 1
    assert sefs.main(["putdir", str(path), str(ROOT / "kernel" / "bin"), "/none/bin"]) == 1
    assert sefs.main(["putdir", str(path), str(tmp_path / "missing"), "/bin"]) == 1
    (tmp_path / "nothing").mkdir()                      # not even an empty folder can become a file
    assert sefs.main(["putdir", str(path), str(tmp_path / "nothing"), "/file"]) == 1
    assert path.read_bytes() == before


@pytest.mark.parametrize("name", ["tools-from-disk", "tools-files", "tools-shell"])
def test_programs_in_qemu(name):
    qemu = runner.find_qemu()
    if not qemu:
        pytest.skip("QEMU is not installed")
    result, log = runner.run(qemu, next(s for s in runner.SCENARIOS if s["name"] == name))
    assert result["passed"], result["problems"] + [log]
