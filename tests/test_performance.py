"""The comparison in tests/performance.py. The measurement itself runs QEMU and is not part of the test suite."""
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import performance  # noqa: E402

LOG = "".join(f"{name} {number} things/s\n" for number, name in enumerate(["calculate", "copy", "system-call", "memory", "pipe", "talk", "start", "write", "read", "files"], 1000))
UPTIMES = "up 0 days 00:00:10.00\ngot it\nup 0 days 00:00:12.50\nup 1 days 00:00:12.50\n"


def test_numbers_are_read_from_the_console():
    found = performance.numbers("[ok] noise 5\n" + LOG + UPTIMES)
    assert found["calculate"] == 1000 and found["files"] == 1009
    assert found["download"] == round(performance.SIZE / 1024 / 2.5, 1) and found["upload"] == round(performance.SIZE / 1024 / 86400, 1)
    assert "download" not in performance.numbers(LOG + "up 0 days 00:00:10.00\n")


def test_only_a_much_slower_system_fails():
    before = {name: 1000.0 for name in performance.UNITS}
    assert performance.compare(before, before) == []
    slow_pc = {name: 100.0 for name in performance.UNITS}
    assert performance.compare(slow_pc, before) == []
    assert performance.compare({**before, "pipe": 340.0}, before) == [] and performance.compare({**before, "pipe": 320.0}, before) == ["pipe: 3.1 times slower than before"]
    assert performance.compare({**before, "write": 110.0}, before) == [] and len(performance.compare({**before, "write": 90.0}, before)) == 1
    assert performance.compare({**before, "talk": 0.0}, before) == ["talk: not measured"]
    assert performance.compare({name: value for name, value in before.items() if name != "read"}, before) == ["read: not measured"]


def test_the_baseline_has_every_number():
    before = json.loads(performance.BASELINE.read_text(encoding="utf-8"))
    assert set(before) == set(performance.UNITS) and all(value > 0 for value in before.values())
    source = (ROOT / "kernel/user/bin/bench.c").read_text(encoding="utf-8")
    assert set(re.findall(r'report\("([a-z-]+)"', source)) == set(performance.UNITS) - {"download", "upload"}
    assert "calculate" in performance.table(before, before)


def test_an_incomplete_measurement_never_becomes_the_baseline(tmp_path, monkeypatch, capsys):
    baseline = tmp_path / "baseline.json"
    complete = {name: 1000.0 for name in performance.UNITS}
    baseline.write_text(json.dumps(complete))
    monkeypatch.setattr(performance, "BASELINE", baseline)
    monkeypatch.setattr(sys, "argv", ["performance.py", "--new-baseline"])
    monkeypatch.setattr(performance, "measure", lambda times, ticks: {"calculate": 5.0})
    assert performance.main() == 1 and json.loads(baseline.read_text()) == complete
    monkeypatch.setattr(performance, "measure", lambda times, ticks: {**complete, "read": 7.0})
    assert performance.main() == 0 and json.loads(baseline.read_text())["read"] == 7.0
