#!/usr/bin/env python3
"""How fast is SE OpenOS in QEMU?

Runs /bin/bench and a transfer over QEMU's network a few times, keeps the best of each, and compares
them with tests/performance-baseline.json. Every number is divided by the speed of plain calculation
in the same run, so that a slower computer does not look like a slower system. This is meant to
notice when a change makes something several times slower, not to compare with other systems.

  python3 tests/performance.py --output FOLDER      writes performance.json and performance.txt there
  python3 tests/performance.py --new-baseline       after a change that is meant to be slower or faster
"""
from __future__ import annotations
import argparse
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_kernel_qemu as runner  # noqa: E402
import net_scenarios  # noqa: E402
import new_disk  # noqa: E402

BASELINE = Path(__file__).with_name("performance-baseline.json")
MEASURE = "calculate"                       # everything else is compared with this one
LIMIT = 3.0                                 # times slower than the baseline
LOOSE = {"write": 10.0, "files": 10.0}      # depends mostly on the disk of the PC
SIZE = len(net_scenarios.BIG)
UNITS = {"calculate": "thousand steps/s", "copy": "KiB/s", "system-call": "calls/s", "memory": "pages/s", "pipe": "KiB/s", "talk": "answers/s",
         "start": "programs/s", "write": "KiB/s", "read": "KiB/s", "files": "files/s", "download": "KiB/s", "upload": "KiB/s"}


def numbers(log: str) -> dict[str, float]:
    """What one start of the system measured."""
    found = {name: float(value) for name, value in re.findall(r"^([a-z-]+) (\d+) [a-zA-Z-]+/s$", log, re.M)}
    clock = [((int(d) * 24 + int(h)) * 60 + int(m)) * 60 + float(s) for d, h, m, s in re.findall(r"^up (\d+) days (\d\d):(\d\d):(\d\d\.\d\d)$", log, re.M)]
    if len(clock) == 3:
        for name, begin, end in (("download", clock[0], clock[1]), ("upload", clock[1], clock[2])):
            found[name] = round(SIZE / 1024 / max(end - begin, 0.01), 1)
    return found


def compare(now: dict[str, float], before: dict[str, float]) -> list[str]:
    """Problems; empty if nothing is much slower than it was."""
    problems = [f"{name}: not measured" for name in UNITS if not now.get(name)]
    if problems:
        return problems
    for name in UNITS:
        if name != MEASURE:
            slower = (before[name] / before[MEASURE]) / (now[name] / now[MEASURE])
            if slower > LOOSE.get(name, LIMIT):
                problems.append(f"{name}: {slower:.1f} times slower than before")
    return problems


def measure(times: int, ticks: int) -> dict[str, float]:
    qemu = runner.find_qemu()
    if not qemu:
        raise SystemExit("QEMU is not installed")
    best: dict[str, float] = {}
    here = "10.0.2.2"
    for _ in range(times):
        test = runner.scenario("performance", disk=lambda path: new_disk.image(16).save(path), net=lambda q: net_scenarios.Slirp(q), patience=90, limit=300,
                               send=[f"run /bin/bench {ticks}", "run sh", "uptime", f"nettest get {here} {{GET}} {SIZE}", "uptime", f"nettest put {here} {{PUT}} {SIZE}", "uptime", "exit 0", "off"],
                               want=[f"got {SIZE} bytes, all right", f"partner says: OK {SIZE} bytes"], forbid=["KERNEL PANIC", "KERNEL FAULT", "bench: "])
        result, log = runner.run(qemu, test)
        if not result["passed"]:
            raise SystemExit("the measurement itself failed: " + "; ".join(result["problems"]))
        for name, value in numbers(log).items():
            best[name] = max(best.get(name, 0), value)
    return best


def table(now: dict[str, float], before: dict[str, float]) -> str:
    lines = [f"{'':12} {'measured':>12}  {'unit':<17} compared with the baseline"]
    for name, unit in UNITS.items():
        ratio = (now[name] / now[MEASURE]) / (before[name] / before[MEASURE]) if name != MEASURE else 1
        lines.append(f"{name:12} {now[name]:12,.0f}  {unit:<17} " + ("(the measure for the others)" if name == MEASURE else f"{ratio:.2f} times as fast"))
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--times", type=int, default=3)
    parser.add_argument("--ticks", type=int, default=50, help="hundredths of a second for each part")
    parser.add_argument("--new-baseline", action="store_true")
    args = parser.parse_args()
    now = measure(args.times, args.ticks)
    if args.new_baseline and not compare(now, now):         # only if everything was measured
        BASELINE.write_text(json.dumps(now, indent=2) + "\n", encoding="utf-8")
    before = json.loads(BASELINE.read_text(encoding="utf-8"))
    problems = compare(now, before)
    text = "not everything was measured\n" if any("not measured" in p for p in problems) else table(now, before)
    print(text, end="")
    if args.output:
        args.output.mkdir(parents=True, exist_ok=True)
        (args.output / "performance.json").write_text(json.dumps({"version": runner.VERSION, "measured": now, "baseline": before, "problems": problems}, indent=2) + "\n", encoding="utf-8")
        (args.output / "performance.txt").write_text(text, encoding="utf-8")
    for problem in problems:
        print("FAIL:", problem)
    print("PERFORMANCE:", "FAIL" if problems else "PASS")
    return bool(problems)


if __name__ == "__main__":
    raise SystemExit(main())
