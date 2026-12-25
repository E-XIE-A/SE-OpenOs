#!/usr/bin/env python3
"""The virtual laboratory: boot the kernel on many machines, load it, break its hardware, and check what is left.

  python3 lab/run.py quick                under 5 minutes
  python3 lab/run.py long --minutes 60    new seeds until the time is up
  python3 lab/run.py --case io-error:17   one case again, as printed after a failure
  python3 lab/run.py matrix               all 576 mixes of memory, CPUs, screen, keyboard and disk (about half an hour)

Everything is written to lab-results/. The exit status is 0 only if every case passed and nothing got much worse
than in the previous run. Works on Linux and Windows; needs Python 3.10 and QEMU, nothing else.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
import platform
import subprocess
import sys
import time
import webbrowser
from dataclasses import asdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from lab import cases, report  # noqa: E402
from lab.machine import boots  # noqa: E402

RESULTS = ROOT / "lab-results"


def plan(mode: str, seed: int):
    """Names of cases, the most telling ones first. "long" never ends; the clock stops it."""
    if mode == "matrix":
        yield from (f"shape:{seed + i}" for i in range(576))
        return
    yield "measure:0"
    if mode == "quick":
        yield from (f"stress:{seed}:80", f"rights:{seed}:80", f"net:{seed}:80", f"hostile:{seed}:6", f"windows:{seed}:80", f"desktop:{seed}:10")
        yield from (f"program:{seed}:16", f"audit:{seed}:3", f"settings:{seed}", f"wild:{seed}:80")
        yield from (f"{kind}:{seed}" + (":40" if kind == "cut-log" else "") for kind in cases.FAULTS)
        yield "idle:0"
        yield from (f"shape:{seed + i}" for i in range(8))
        yield from (f"shortage:{seed}:40", f"refuse:{seed}")
        kind = cases.SLOW[seed % len(cases.SLOW)]           # half a minute to three minutes each: one of them, with every seed another
        yield f"{kind}:{seed}" + (":40" if kind == "bad-link" else "")
        return
    yield "idle:0"
    for turn in range(10 ** 6):
        s = seed + turn
        yield from (f"stress:{s}:400", f"rights:{s}:300", f"net:{s}:300", f"hostile:{s}:20", f"windows:{s}:200", f"desktop:{s}:30")
        yield from (f"wild:{s}:200", f"program:{s}:60", f"signed:{s}:40", f"audit:{s}:8", f"settings:{s}", f"lease:{s}", f"bad-link:{s}:120")
        if turn % 4 == 0:
            yield f"silent:{s}"
        yield from (f"shape:{seed + turn * 8 + i}" for i in range(8))
        yield from (f"{kind}:{s}" + (":300" if kind == "cut-log" else "") for kind in cases.FAULTS if kind != "stall" or turn % 4 == 0)
        yield f"shortage:{s}:200"
        if turn % 8 == 0:
            yield f"refuse:{s}"


def previous(out: Path) -> Path | None:
    """The newest earlier run that measured something and had no failures."""
    for path in sorted(RESULTS.glob("*/results.json"), reverse=True):
        if path.parent.resolve() == out.resolve():
            continue
        try:
            old = json.loads(path.read_text(encoding="utf-8"))
            if old["metrics"] and not old["failed"]:
                return path
        except (OSError, ValueError, KeyError):
            continue
    return None


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("mode", nargs="?", choices=("quick", "long", "matrix"), default="quick")
    parser.add_argument("--case", action="append", help="run only this case, such as shape:12 (may be repeated)")
    parser.add_argument("--seed", type=int, help="first seed (default: the date for quick, the time for long, 0 for matrix)")
    parser.add_argument("--minutes", type=float, help="start no new case after this long (quick 4, long 60, matrix 120)")
    parser.add_argument("--compare", type=Path, help="results.json to compare with (default: the newest run without failures)")
    parser.add_argument("--elf", type=Path, default=boots.ELF)
    parser.add_argument("--open", action="store_true", help="show the report in the browser at the end")
    parser.add_argument("--output", type=Path, help="folder for the results (default: a new one in lab-results/)")
    o = parser.parse_args(argv)
    qemu = boots.find_qemu()
    if not qemu:
        print("QEMU was not found. Install it from https://www.qemu.org/download/ and try again.")
        return 2
    seed = o.seed if o.seed is not None else {"quick": int(time.strftime("%Y%m%d")), "long": int(time.time()), "matrix": 0}[o.mode]
    mode = "case" if o.case else o.mode
    minutes = o.minutes or {"quick": 4, "long": 60, "matrix": 120, "case": 10 ** 6}[mode]
    out = (o.output or RESULTS / f"{time.strftime('%Y%m%d-%H%M%S')}-{mode}").resolve()
    out.mkdir(parents=True, exist_ok=True)
    built_in = o.elf.resolve().parent                       # its programs belong on the disk, if they are there
    lab = cases.Lab(qemu, o.elf.resolve(), out, built_in if (built_in / "bin").is_dir() else ROOT / "kernel")
    begin, results, skipped = time.monotonic(), [], []
    for name in o.case or plan(o.mode, seed):
        if time.monotonic() - begin > minutes * 60:
            if mode == "long":
                break
            skipped.append(name)
            continue
        result = lab.run(name)
        results.append(result)
        word = "FAIL" if not result.passed else "SKIP" if result.skipped else "PASS"
        print(f"{word}: {name} ({result.seconds}s) {'; '.join(filter(None, (result.skipped, result.details)))}", flush=True)
        if not result.passed:
            for problem in result.problems[:8]:
                print(f"      {problem}")
            elf = f" --elf {o.elf}" if o.elf != boots.ELF else ""
            print(f"      repeat: python3 lab/run.py --case {name}{elf}", flush=True)
    record = dict(
        schema=1, version=boots.VERSION, mode=mode, seed=seed, date=time.strftime("%Y-%m-%d %H:%M:%S"),
        minutes=round((time.monotonic() - begin) / 60, 1), kernel=hashlib.sha256(o.elf.read_bytes()).hexdigest()[:16],
        qemu=subprocess.run([qemu, "--version"], capture_output=True, text=True).stdout.splitlines()[0],
        host=f"{platform.system()} {platform.machine()}, {os.cpu_count()} CPUs",
        load=round(os.getloadavg()[0], 1) if hasattr(os, "getloadavg") else None,
        passed=sum(r.passed and not r.skipped for r in results), failed=sum(not r.passed for r in results), skipped=skipped,
        unchecked=[r.name for r in results if r.passed and r.skipped],
        boots=sum(r.boots for r in results), images=sum(r.images for r in results),
        metrics=next((r.metrics for r in results if r.name.startswith("measure:") and r.passed), {}),
        cases=[asdict(r) for r in results])
    old_path = o.compare or previous(out)
    old = json.loads(old_path.read_text(encoding="utf-8")) if old_path and record["metrics"] else None
    record["compared_with"] = dict(date=old["date"], version=old["version"], kernel=old["kernel"]) if old else None
    record["changes"] = report.compare(old["metrics"], record["metrics"]) if old else []
    worse = [c for c in record["changes"] if c["verdict"] == "fail"]
    (out / "results.json").write_text(json.dumps(record, indent=1) + "\n", encoding="utf-8")
    (out / "report.html").write_text(report.html(record), encoding="utf-8")
    for change in record["changes"]:
        if change["verdict"] in ("note", "fail"):
            print(f"{'WORSE' if change['verdict'] == 'fail' else 'note'}: {change['name']}: {change['old']} -> {change['new']} ({change['text']})")
    if skipped:
        print(f"NOT RUN, out of time: {' '.join(skipped)}")
    print(f"LAB: {record['passed']}/{len(results)} cases passed, {record['boots']} starts, {record['images']} disk images checked, "
          f"{len(worse)} regressions, {len(record['unchecked'])} could not be checked here, {len(skipped)} not run, {record['minutes']} minutes")
    print(f"Report: {out / 'report.html'}")
    if o.open:
        webbrowser.open((out / "report.html").as_uri())
    return 1 if record["failed"] or worse or not results else 0


if __name__ == "__main__":
    raise SystemExit(main())
