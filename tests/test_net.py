"""Network protocol code on the host with memory checks (needs gcc). QEMU scenarios: tests/net_scenarios.py."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import net_scenarios  # noqa: E402
import run_kernel_qemu as runner  # noqa: E402

COUNT = int(os.environ.get("NET_FUZZ_FACTOR", "1"))      # 10 or 100 for a long run


@pytest.fixture(scope="module")
def program(tmp_path_factory):
    gcc = shutil.which("gcc")
    if not gcc or not sys.platform.startswith("linux"):
        pytest.skip("needs gcc on Linux")
    out = tmp_path_factory.mktemp("net") / "fuzz_net"
    parts = [str(ROOT / "kernel" / f"net_{name}.c") for name in ("eth", "udp", "dhcp", "dns", "tcp")]
    build = subprocess.run([gcc, "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                            "-I", str(ROOT / "kernel"), str(ROOT / "tests" / "fuzz_net.c"), *parts, "-o", str(out)], capture_output=True, text=True, timeout=180)
    assert build.returncode == 0, build.stderr
    return out


def run(program, *args):
    result = subprocess.run([str(program), *map(str, args)], capture_output=True, text=True, timeout=300 * COUNT)
    assert result.returncode == 0, result.stdout[-2000:] + result.stderr[-4000:]
    assert "no memory errors" in result.stdout


def test_exact_answers_to_exact_packets(program):
    run(program, "rules")


@pytest.mark.parametrize("seed", [1, 2, 3])
def test_transfers_over_a_bad_link_stay_right(program, seed):
    run(program, "link", 500 * COUNT, seed)


@pytest.mark.parametrize("seed", [1, 2, 3])
def test_hostile_packets_do_no_harm(program, seed):
    run(program, "packets", 150000 * COUNT, seed)


def test_user_starts_open_no_port_to_the_guest():
    """--interactive and --screen: outbound only. Tests forward on 127.0.0.1 only."""
    assert "hostfwd" not in " ".join(net_scenarios.USER_NETWORK) and "user,id=net0" in net_scenarios.USER_NETWORK
    assert "hostfwd" not in (ROOT / "tests" / "run_kernel_qemu.py").read_text(encoding="utf-8")
    source = (ROOT / "tests" / "net_scenarios.py").read_text(encoding="utf-8")
    assert source.count("hostfwd=") == source.count("hostfwd=tcp:127.0.0.1:") == 2


@pytest.mark.parametrize("name", ["net-fetch", "net-serve"])
def test_real_connections_in_qemu(name):
    qemu = runner.find_qemu()
    if not qemu:
        pytest.skip("QEMU is not installed")
    result, log = runner.run(qemu, next(s for s in runner.SCENARIOS if s["name"] == name))
    assert result["passed"], result["problems"] + [log]
