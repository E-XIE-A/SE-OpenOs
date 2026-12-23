"""The kernel's screen: font, drawing code and real screenshots. More scenarios: tests/run_kernel_qemu.py."""
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import run_kernel_qemu as runner  # noqa: E402
import screen_qemu  # noqa: E402


def test_font_table_is_built_from_the_drawn_letters():
    result = subprocess.run([sys.executable, str(ROOT / "tools" / "make_font.py"), "--check"], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout
    assert len(screen_qemu.LETTERS) == len(screen_qemu.FONT) == 95      # no two characters look the same


def test_drawing_stays_inside_the_picture_with_extreme_coordinates(tmp_path):
    if not (compiler := shutil.which("gcc")) or not sys.platform.startswith("linux"):
        pytest.skip("needs gcc with sanitizers on Linux")
    program = tmp_path / "fuzz_gfx"
    build = subprocess.run([compiler, "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                            "-Ikernel", "tests/fuzz_gfx.c", "kernel/gfx.c", "kernel/font.c", "-o", str(program)],
                           cwd=ROOT, capture_output=True, text=True)
    assert build.returncode == 0, build.stderr
    result = subprocess.run([str(program)], capture_output=True, text=True, timeout=300)
    assert result.returncode == 0, result.stdout + result.stderr


@pytest.mark.parametrize("name", ["screen-desktop", "screen-fault"])
def test_screenshots_show_the_right_pixels(name):
    qemu = runner.find_qemu()
    if not qemu:
        pytest.skip("QEMU is not installed")
    result, log = runner.run(qemu, next(s for s in runner.SCENARIOS if s["name"] == name))
    assert result["passed"], result["problems"] + [log]


def test_desktop_launcher_has_windows_line_endings():
    raw = (ROOT / "windows" / "Run-Desktop.bat").read_bytes()
    assert raw.count(b"\n") == raw.count(b"\r\n") > 3
    assert b"run_kernel_qemu.py --screen" in raw
