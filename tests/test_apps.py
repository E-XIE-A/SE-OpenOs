"""Windows and programs with real input. More scenarios: tests/app_scenarios.py."""
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import run_kernel_qemu as runner  # noqa: E402


@pytest.mark.parametrize("name", ["app-files", "app-editor", "app-pointer", "app-from-disk"])
def test_programs_with_real_keys_and_pointer(name):
    qemu = runner.find_qemu()
    if not qemu:
        pytest.skip("QEMU is not installed")
    result, log = runner.run(qemu, next(s for s in runner.SCENARIOS if s["name"] == name))
    assert result["passed"], result["problems"] + [log]
