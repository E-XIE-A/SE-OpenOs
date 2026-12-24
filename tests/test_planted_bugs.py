"""The lists of planted bugs still fit the source. Planting them takes hours; that is a job for a branch called planted/..."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import tool_planted_bugs  # noqa: E402


def test_every_planted_bug_in_the_kernel_fits_the_source():
    done = subprocess.run([sys.executable, str(ROOT / "tests" / "kernel_planted_bugs.py"), "--check"], capture_output=True, text=True, cwd=ROOT / "tests")
    assert done.returncode == 0, done.stdout + done.stderr


def test_every_planted_bug_in_the_commands_fits_the_source():
    assert [name for name, file, old, *_ in tool_planted_bugs.BUGS if old not in (ROOT / file).read_text(encoding="utf-8")] == []
