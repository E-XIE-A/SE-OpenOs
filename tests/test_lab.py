"""Tests of the virtual laboratory itself. lab/planted.py goes further: it plants real faults in the kernel."""
from pathlib import Path
import random
import re
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from lab import cases, content, machine, planted, report, run, user  # noqa: E402

BOOT = 'print("LAB-SAVED: 1 7 100", flush=True)\n'
FAKES = {                                               # what a broken machine does -> what the lab must say
    "good": (BOOT + 'print("LAB-COUNT: started 9, clean 5\\nLAB-RESULT: PASS")', None),
    "hang": (BOOT + "time.sleep(60)", "hang: no output"),
    "endless noise": ("while True: print('x', flush=True); time.sleep(0.01)", "hang: did not switch itself off"),
    "crash": (BOOT + 'print("KERNEL PANIC: unrecoverable fault")', "crash: KERNEL PANIC"),
    "leak": (BOOT + 'print("LAB-FAIL: memory pages lost (1)\\nLAB-RESULT: FAIL")', "memory pages lost"),
    "quiet end": (BOOT, "lacks"),
    "QEMU fails": ("sys.exit(3)", "status 3"),
}


@pytest.mark.skipif(sys.platform == "win32", reason="the fake QEMU is a script")
@pytest.mark.parametrize("name", FAKES)
def test_every_bad_end_is_noticed(name, tmp_path, monkeypatch):
    code, reason = FAKES[name]
    fake = tmp_path / "qemu"
    fake.write_text(f"#!{sys.executable}\nimport sys, time\n{code}\n", encoding="utf-8")
    fake.chmod(0o755)
    monkeypatch.setattr(machine, "SILENCE", 1.5)
    lab = cases.Lab(str(fake), ROOT / "kernel" / "kernel.elf", tmp_path / "out")

    def body(lab, _seed):
        cases.need(lab.guest("x", 2 if name == "endless noise" else 30), "LAB-RESULT: PASS")
    monkeypatch.setitem(cases.KINDS, "fake", body)
    result = lab.run("fake:1")
    assert result.passed == (reason is None), result.problems
    if reason:
        assert reason in result.problems[0]
    assert (tmp_path / "out" / "fake-1.log").is_file()


def test_case_names_are_all_it_takes_to_repeat_one():
    assert cases.shape_of(17) == cases.shape_of(17)
    lab = cases.Lab("none", Path("none"), Path("none"))
    for bad in ("", "shape", "shape:x", "nothing:1", "shape:1:"):
        with pytest.raises(SystemExit):
            lab.run(bad)
    names = list(run.plan("quick", 5))
    assert len(names) == len(set(names)) and {n.split(":")[0] for n in names} == set(cases.KINDS)


def test_shapes_cover_every_mix():
    mixes = [cases.shape_of(s) for s in range(1000, 1576)]
    three = [d.name for d in machine.DEVICES[:3]]
    assert three == ["screen", "keyboard", "disk"]
    assert len({(m["ram"], m["cpus"], *(d in m["devices"] for d in three)) for m in mixes}) == 9 * 8 * 8
    assert {m["cpu"] for m in mixes} == set(cases.CPUS) and {m["exact"] for m in mixes} == {True, False}
    known = len(machine.known_devices())
    assert len({tuple(cases.shape_of(s)["devices"]) for s in range(70, 70 + 64)}) == 2 ** known
    assert len({tuple(d in cases.shape_of(s)["devices"] for d in three) for s in range(70, 78)}) == 8


def test_a_device_is_used_only_if_the_kernel_knows_it(monkeypatch, tmp_path):
    """The hooks for Alpha 3.5: a line in DEVICES wakes up when its driver is there."""
    assert {d.name for d in machine.known_devices()} >= {"screen", "keyboard", "disk", "pointer"}
    monkeypatch.setattr(machine, "ROOT", tmp_path)
    assert {d.name for d in machine.known_devices()} == {"screen", "keyboard", "disk", "pointer"}
    (tmp_path / "kernel").mkdir()
    for d in machine.DEVICES:
        if d.needs:
            (tmp_path / "kernel" / d.needs).touch()
    assert machine.known_devices() == machine.DEVICES
    m = machine.Machine("qemu", Path("k.elf"), devices=[d.name for d in machine.DEVICES], disk=Path("d,1.img"))
    line = " ".join(m.command)
    assert "virtio-net-device" in line and "restrict=on" in line and "virtio-rng-device" in line and "file=d,,1.img" in line
    m.folder.cleanup()


def test_patterns_match_the_guest():
    def slow(key, at):                                  # as written in kernel/user/lab_work.c
        return (key >> (at & 3) * 8) + at * 31 + (at >> 9) * 7 & 255
    for key in (0, 0xDEADBEEF, 0x01020304):
        assert content.pattern(key, 140000) == bytes(slow(key, at) for at in range(140000))
    assert content.save_content(2, 30, 32) == b"2 30 32".ljust(32)
    source = (ROOT / "kernel" / "user" / "lab_work.c").read_text(encoding="utf-8")
    assert "(uint8_t)((key >> (at & 3) * 8) + at * 31 + (at >> 9) * 7)" in source


def test_damaged_and_missing_files_are_found():
    image, held = content.new_disk(1, 3, 8)
    data = bytes(image.data)
    assert content.examine(data) == ([], [], held)
    slot, (version, size) = max(held.items(), key=lambda kv: kv[1][1])
    block = image.inode(image.lookup(f"/save/s{slot}")[3])[3][0]
    program = image.inode(image.lookup("/bin/ls")[3])[3][0]
    for offset, whole in ((block * 4096 + 40, True), (program * 4096 + 900, True), (image._inode_at(2) + 9, False), (image.bitmap * 4096 + 5, False)):
        bad = bytearray(data)
        bad[offset] ^= 16
        assert content.examine(bad)[0], offset
        assert bool(content.examine(bad, touched=True)[0]) != whole     # a user may change contents, never the structure
    saves = cases.Saves(3, held)
    assert saves.problems(held) == []
    assert saves.problems({k: v for k, v in held.items() if k != slot})
    assert saves.problems({**held, slot: (version - 1, size)})
    saves.hear("LAB-LOST: 0 9 212\nLAB-SAVED: 1 10 77\n")
    assert saves.held[1] == (10, 77) and saves.problems({**held, 1: (10, 77)}) == []
    after_lost, lost_size = content.choice(3, 9)
    if after_lost != 1:                                 # a save that was tried but not confirmed may be there
        assert saves.problems({**held, 1: (10, 77), after_lost: (9, lost_size)}) == []


def test_odd_files_are_odd_and_repeatable():
    made = [content.damaged_program(random.Random(seed)) for seed in range(300)]
    assert made == [content.damaged_program(random.Random(seed)) for seed in range(300)]
    good = {p.read_bytes() for p in content.programs()}
    assert len({kind for kind, _ in made}) == 9 and sum(data in good for _, data in made) < 15
    noise = [content.noisy_settings(random.Random(seed)) for seed in range(200)]
    assert len({kind for kind, _ in noise}) == 7 and any(data is None for _, data in noise)


class Fingers:
    """Stands in for QEMU and watches what the user does."""

    def __init__(self):
        self.down, self.events = set(), 0

    def run(self, command, events):
        assert command == "input-send-event"
        for e in events:
            self.events += 1
            if e["type"] == "abs":
                assert e["data"]["axis"] in ("x", "y") and 0 <= e["data"]["value"] <= 32767
                continue
            what = e["data"]["key"]["data"] if e["type"] == "key" else e["data"]["button"]
            assert isinstance(what, str) and " " not in what
            if e["data"]["down"]:
                assert what not in self.down, f"{what} went down twice"
                self.down.add(what)
            else:
                self.down.remove(what)


def test_the_user_is_repeatable_and_lets_go_of_everything(monkeypatch):
    monkeypatch.setattr(user.time, "sleep", lambda _: None)
    counts = []
    for _ in range(2):
        hands = Fingers()
        someone = user.User(hands, 5)
        for _ in range(150):
            someone.act()
        someone.let_go()
        assert not hands.down and hands.events > 1000
        counts.append((hands.events, someone.at))
    assert counts[0] == counts[1]


def test_planted_faults_still_fit_the_source():
    names = [f[0] for f in planted.FAULTS]
    assert len(set(names)) == len(names) > 30
    kinds = set()
    for name, file, old, new, tries, reason in planted.FAULTS:
        assert old in (ROOT / "kernel" / file).read_text(encoding="utf-8"), name
        assert old != new and tries and re.compile(reason)
        kinds |= {t.split(":")[0] for t in tries}
    assert kinds <= set(cases.KINDS)
    assert {n.split(":")[0] for n in names} >= {"leak", "hang", "crash", "corrupted disk", "slow", "window", "devices", "program", "settings"}


def test_power_cuts_keep_flushed_writes_only():
    base = bytes(4096)
    log = [("write", 0, b"a" * 512), ("flush",), ("write", 512, b"b" * 1024), ("flush",)]
    seen = set()
    for seed in range(60):
        torn, safe, full, at = content.lost_power(log, base, random.Random(seed), at=3)
        assert torn[:512] == safe[:512] == b"a" * 512 and safe[512:1536] == bytes(1024) and full[512:1536] == b"b" * 1024
        seen.add((torn[512], torn[1024]))
    assert seen == {(0, 0), (98, 0), (0, 98), (98, 98)}
    # The second flush is entry 3. A cut right after it keeps everything that was written before.
    assert content.lost_power(log, base, random.Random(1), at=4)[0][512:1536] == b"b" * 1024


def test_interrupted_change_is_finished_by_the_journal():
    image, held = content.new_disk(1, 9, 5)
    before = content.sefs.Image(bytearray(image.data))
    slot, version, size = content.put_save(image, 9, 6)
    problems, notes, found = content.examine(content.interrupted(before, image))
    assert problems == [] and "journal" in notes[0] and found == {**held, slot: (version, size)}


def test_thresholds():
    old = {"time: boot": 2500, "time: 200000 calls": 60000, "time: selftest": 4500000, "size: pages_used": 225, "wall: seconds to the prompt": 0.3,
           "count: self-tests": 100}

    def verdict(name, value, **more):
        return next((c["verdict"] for c in report.compare(old, {**old, name: value, **more}) if c["name"] == name), None)
    assert verdict("time: 200000 calls", 60100) == "same"
    assert verdict("time: 200000 calls", 66000) == "note"
    assert verdict("time: 200000 calls", 80000) == "fail"
    assert verdict("time: 200000 calls", 40000) == "better"
    assert verdict("time: boot", 12000) == "same"           # one clock tick more or less
    assert verdict("time: boot", 60000) == "fail"
    assert verdict("size: pages_used", 500) == "fail"
    assert verdict("wall: seconds to the prompt", 30) == "note"     # a busy host never fails a run
    assert verdict("time: selftest", 9000000) == "fail"
    assert verdict("time: selftest", 9000000, **{"count: self-tests": 160}) == "note"
    assert verdict("desktop: boot", 50000) == "new"
    assert [c["text"] for c in report.compare({"time: x": 1}, {})] == ["no longer measured"]


def test_report_is_one_file_and_escapes_what_a_guest_printed():
    bad = cases.Result("io-error:3", passed=False, problems=["<script>alert(1)</script>"], seconds=1.0)
    metrics = {"time: boot": 100000, "size: pages_used": 200}
    record = dict(version="x", date="d", mode="quick", seed=1, kernel="k", qemu="q", host="h", load=1.0, minutes=1, passed=0, failed=1, skipped=["a:1"],
                  boots=1, images=0, metrics=metrics, cases=[vars(bad)], compared_with=dict(version="w", date="d", kernel="k"),
                  changes=report.compare({"time: boot": 1000, "size: pages_used": 200}, metrics))
    page = report.html(record)
    assert "<script" not in page and "&lt;script&gt;" in page
    assert not re.search(r"https?:|src=|<link|@import|url\(", page)
    assert "python3 lab/run.py --case io-error:3" in page and "1 failed, 1 got worse" in page
    assert not re.search(r"\b(DESK|PANEL|EDGE|BRIGHT|DIM|ACCENT|ALERT)\b", page)


def test_faults_recovery_and_a_user_in_qemu(tmp_path):
    qemu = machine.boots.find_qemu()
    if not qemu:
        pytest.skip("QEMU is not installed")
    lab = cases.Lab(qemu, ROOT / "kernel" / "kernel.elf", tmp_path)
    for name, starts in (("missing:1", 2), ("io-error:1", 2), ("cut-log:1:8", 3), ("program:1:12", 1), ("windows:1:40", 1), ("desktop:1:4", 1)):
        result = lab.run(name)
        assert result.passed, (name, result.problems)
        assert result.boots >= starts and result.images >= 1
