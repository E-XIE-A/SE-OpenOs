from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
KERNEL = ROOT / 'kernel' / 'kernel.elf'


def test_kernel_elf_is_present_and_structurally_valid():
    assert KERNEL.is_file()
    result = subprocess.run(
        [sys.executable, str(ROOT / 'kernel' / 'verify_elf.py'), str(KERNEL)],
        text=True, capture_output=True, check=False,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'PASS: ELF64 little-endian' in result.stdout
    assert 'PASS: executable entry point' in result.stdout
    assert 'not a runtime or iPhone test' in result.stdout


def test_kernel_boots_and_passes_its_self_tests_in_qemu():
    """Real execution, not a source check. Every other scenario: tests/run_kernel_qemu.py."""
    sys.path.insert(0, str(ROOT / 'tests'))
    import run_kernel_qemu as runner
    qemu = runner.find_qemu()
    if not qemu:
        pytest.skip('QEMU is not installed')
    result, log = runner.run(qemu, runner.SCENARIOS[0])
    assert result['passed'], result['problems'] + [log]


def test_kernel_explicitly_disclaims_iphone_firmware():
    for name in ('main.c', 'kernel.h'):
        source = (ROOT / 'kernel' / name).read_text(encoding='utf-8')
        assert 'NOT iPhone firmware' in source or 'NOT an iPhone kernel' in source
