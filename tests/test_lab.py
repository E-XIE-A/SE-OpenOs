"""Tests of the virtual laboratory itself. lab/planted.py goes further: it plants real faults in the kernel."""
from pathlib import Path
import hashlib
import json
import random
import re
import socket
import struct
import sys
import time

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from lab import cases, content, machine, net, planted, report, run, town, user  # noqa: E402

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
    assert len(names) == len(set(names)) and set(cases.KINDS) - {n.split(":")[0] for n in names} < set(cases.SLOW)
    assert {n.split(":")[0] for seed in range(5, 5 + len(cases.SLOW)) for n in run.plan("quick", seed)} == set(cases.KINDS)
    long = run.plan("long", 5)
    assert {next(long).split(":")[0] for _ in range(60)} == set(cases.KINDS)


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
    """A line in DEVICES wakes up when its driver is there."""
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
    source = (ROOT / "kernel" / "user" / "lab_lib.h").read_text(encoding="utf-8")
    assert "(uint8_t)((key >> (at & 3) * 8) + at * 31 + (at >> 9) * 7)" in source


def audit_files(records: int, first: int = 1, before: bytes = bytes(32)) -> tuple[bytes, bytes, bytes]:
    """(log, head, last hash) as the kernel writes them (kernel/perm_audit.c)."""
    log, last = b"SEAUDIT1" + struct.pack("<Q32s80x", first, before), before
    for number in range(first, first + records):
        record = struct.pack("<QQIIQ64s", number, number * 3, 2, 0, 9, b"lab: no permission: network")
        last = hashlib.sha256(b"SEOS audit v1" + last + record).digest()
        log += record + last
    return log, b"SEAUDITH" + struct.pack("<QQ32s72x", first + records - 1, first, last), last


def with_audit(**files) -> content.sefs.Image:
    image = content.sefs.Image.create(1 << 20)
    image.mkdir("/audit")
    for name, data in files.items():
        image.write(f"/audit/{name}", data)
    return image


def test_a_changed_audit_log_is_found():
    log, head, last = audit_files(20)
    assert content.audit(with_audit(log=log, head=head)) == ([], [(n, 2, 9, "lab: no permission: network") for n in range(1, 21)])
    for name, data in (("log", log), ("head", head)):
        # Bytes 16 to 23 of the head say how old the oldest record may be, so a larger number is no contradiction.
        for at in [*range(48), *range(128, len(data), 11)] if name == "log" else [*range(16), *range(24, 56)]:
            bad = bytearray(data)
            bad[at] ^= 1
            assert content.audit(with_audit(**{"log": log, "head": head, name: bytes(bad)}))[0], (name, at)
    more, newer, _ = audit_files(5, 21, last)
    whole = struct.pack("<8sQQ32s72x", b"SEAUDITH", 25, 1, struct.unpack_from("<32s", newer, 24)[0])
    assert content.audit(with_audit(old=log, log=more, head=whole))[0] == []
    assert content.audit(with_audit(log=more, head=whole))[0]                       # the older file was removed
    assert content.audit(with_audit(old=log, head=whole))[0]                        # the newer one
    assert content.audit(with_audit(old=log, log=more, head=head))[0] == []         # a power cut: the log is ahead of its head
    assert content.audit(with_audit(log=log))[0] and content.audit(with_audit())[0] == []
    assert content.audit(with_audit(log=log, head=head, **{"bad.log": b""}))[0]
    seen = {}
    for seed in range(300):
        image = with_audit(old=log, log=more, head=whole)
        what = content.tamper(image, content.audit_files(image), random.Random(seed)).split(":")[0]
        assert image.check()[0] == []
        seen.setdefault(what, set()).add(bool(content.audit(image)[0]))
    assert len(seen) == 11 and seen["forged"] == seen["nothing"] == seen["older"] == {False}
    assert seen["noise"] == seen["removed"] == {True} and all(True in found for what, found in seen.items() if what not in ("forged", "nothing", "older"))


def test_signed_programs_are_right_and_forged_ones_are_not():
    rng, key, stranger = random.Random(4), bytes(range(32)), bytes(32)
    good = (ROOT / "kernel" / "bin" / "calc").read_bytes()
    made = [content.signed_program(rng, key, good) for _ in range(12)]
    public = content.sign.public_key(key)
    for name, data, _ in made:
        assert len(name) <= 31 and content.sign.verify(data, public)
        files, kib, one, bits, count, *pairs = map(int, name[3:].split("-"))
        assert one == 1 and len(pairs) == 2 * count and struct.unpack_from("<IIII", data, len(data) - 488) == (bits, count, files, kib)
    must = set()
    for i in range(120):
        kind, data = content.forged_program(rng, made[i % 12][1], made[(i + 5) % 12][1], stranger)
        must.add(kind)
        if data != made[i % 12][1]:
            assert kind == "un" or not content.sign.verify(data, public)
    assert must == {"no", "un"}


def test_both_ends_of_the_network_speak_the_same_language():
    """One partner calls the other, without a guest in between. Whatever is asked for, no byte is wrong."""
    one, two = net.Partner(1), net.Partner(2)
    try:
        ended = [one.visit(two.port, 20000) for _ in range(25)]
        assert ended.count(True) >= 12 and one.count["whole"] == ended.count(True)
        assert one.wrong == [] and two.wrong == [] and two.count["calls"] == 25
        with socket.create_connection(("127.0.0.1", two.port)) as liar:         # wrong data is never overlooked
            liar.sendall(net.HEAD.pack(net.MAGIC, 0, 77, 100, 10) + bytes(100))
            time.sleep(0.3)
        assert len(two.wrong) == 1 and "wrong data at byte 0 of 100" in two.wrong[0]
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.settimeout(5)
            s.sendto(b"\x00\x01\xff", ("127.0.0.1", two.port))
            assert s.recv(100) == b"\xff\xfe\x00"
    finally:
        one.close()
        two.close()
    source = (ROOT / "kernel" / "user" / "lab_net.c").read_text(encoding="utf-8")
    assert "enum { FINISH = 1, SLOW = 2, MUTE = 4, BREAK = 8, EARLY = 16 };" in source and "MAGIC 0x3142414cu" in source


def test_a_bad_cable_does_what_it_says():
    frame = b"\x02" * 12 + b"\x08\x00" + bytes(9) + b"\x06" + bytes(100)
    arp = b"\x02" * 12 + b"\x08\x06" + bytes(50)
    for rates, dark, expected in (((0, 0, 0, 0), (), "passed"), ((1, 0, 0, 0), (), "lost"), ((0, 1, 0, 0), (), "repeated"), ((0, 0, 1, 0), (), "late"),
                                  ((0, 0, 0, 1), (), "damaged"), ((0, 0, 0, 0), ((0, 99),), "lost")):
        cable = net.Cable(3, rates, dark)
        guest = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        far = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            guest.bind(cable.ends[0][1])
            far.bind(cable.ends[1][1])
            far.settimeout(0.5)
            got = []
            for data in (frame, arp):
                guest.sendto(data, cable.ends[0][0].getsockname())
            try:
                while True:
                    got.append(far.recv(2000))
            except TimeoutError:
                pass
            assert cable.count[expected] == (1 if expected == "damaged" else 2)
            if expected == "damaged":
                assert arp in got and frame not in got and sum(bin(a ^ b).count("1") for a, b in zip(frame, next(g for g in got if g != arp))) == 1
            else:
                assert sorted(got) == sorted([frame, arp] * {"lost": 0, "repeated": 2}.get(expected, 1))
        finally:
            cable.close()
            guest.close()
            far.close()


class Street:
    """Stands in for the town: whatever a neighbour sends is kept here."""

    def __init__(self):
        self.guest, self.vanish, self.people, self.sent, self.count = town.FIRST, 0.0, {}, [], {}

    def dice(self):
        return random.Random(1)

    def ip(self, src, protocol, body, dst=None):
        self.sent.append(body)


def test_neighbours_hold_the_guest_to_the_rules():
    """A guest that breaks a rule of TCP is caught by the first segment that does so."""
    def called(**changes):
        """A call from the guest that has just begun: (neighbour, a function that lets the guest send something)."""
        street = Street()
        n = town.Neighbour(street, town.ROUTER, 7000, 50000, b"")
        n.inbox.get()
        n.loss, n.iss, n.mss, n.buffer, n.edge, n.generous = 0, 4000, 1000, 5000, 5000, False
        for name, value in changes.items():
            setattr(n, name, value)

        def say(at, ack, flags, data=b"", window=16384):
            n.take(town.tcp(50000, 7000, 9001 + at, 4001 + ack, flags, data, window))
        n.take(town.tcp(50000, 7000, 9000, 0, town.SYN, window=16384, options=b"\x02\x04\x05\xb4"))
        assert struct.unpack_from(">IIBB", street.sent[-1], 4)[3] == town.SYN | town.ACK and n.their_mss == 1460
        return n, say
    head = net.HEAD.pack(net.MAGIC, net.FINISH, 5, 3000, 2000)
    data = head + content.pattern(5, 3000)
    n, say = called()
    say(100, 0, town.ACK, data[100:1000])                                       # out of order, overlapping, twice: all fine
    say(0, 0, town.ACK, data[:300])
    say(0, 0, town.ACK, data[:300])
    for at in range(1000, len(data), 1000):
        say(at, 0, town.ACK | (town.FIN if at + 1000 >= len(data) else 0), data[at:at + 1000])
    assert n.got == len(data) == n.their_end and n.end == len(n.out) == 2008 and bytes(n.out[:2000]) == content.pattern(6, 2000)
    A = town.ACK
    for reason, segments in {
        "wrong data": [(0, 0, A, data[:500]), (500, 0, A, b"?" * 10)],
        "confirmed 1 bytes, but only 0 were sent": [(0, 1, A)],
        "took back room": [(0, 0, A, b"", 9000), (0, 0, A, b"", 8999)],
        "bytes in one segment": [(0, 0, A, data[:1001])],
        "but only 5000 was allowed": [(4999, 0, A, b"ab")],
        "without ACK": [(0, 0, 0, data[:5])],
        "ended twice": [(24, 0, A | town.FIN, data[24:30]), (24, 0, A | town.FIN, data[24:40])],
        "asked for nonsense": [(0, 0, A, bytes(24))],
    }.items():
        n, say = called()
        with pytest.raises(net.Wrong, match=reason):
            for segment in segments:
                say(*segment)
    n, say = called()
    n.out, n.said = bytearray(100), 100
    say(0, 60, A)
    with pytest.raises(net.Wrong, match="took back a confirmation"):
        say(0, 59, A)
    n, say = called()                                   # a reset counts only at the exact place; anywhere else we ask first
    before = len(n.town.sent)
    say(7, 0, town.RST | A)
    assert not n.reset and len(n.town.sent) == before + 1
    say(0, 0, town.RST | A)
    assert n.reset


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
    good = set(content.programs().values())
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
    assert {n.split(":")[0] for n in names} >= {"leak", "hang", "crash", "corrupted disk", "slow", "window", "devices", "program", "settings", "rights", "signed", "audit", "network"}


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


@pytest.mark.skipif(sys.platform == "win32", reason="the fake QEMU is a script")
@pytest.mark.parametrize("then, reason", [("", None), ("time.sleep(60)", "did not switch itself off"), ("print('openos> ')", "went on")])
def test_a_refusal_is_one_message_and_then_off(then, reason, tmp_path, monkeypatch):
    fake = tmp_path / "qemu"
    fake.write_text(f"#!{sys.executable}\nimport time\nprint('KERNEL PANIC: CPU has no 16K page support', flush=True)\n{then}\n", encoding="utf-8")
    fake.chmod(0o755)
    monkeypatch.setattr(machine, "SILENCE", 1.5)
    result = cases.Lab(str(fake), ROOT / "kernel" / "kernel.elf", tmp_path / "out").run("refuse:1")
    assert result.passed == (reason is None) and (not reason or reason in result.problems[0])


def test_what_was_not_checked_never_counts_as_passed(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(run.boots, "find_qemu", lambda: sys.executable)                 # none of these cases starts it
    monkeypatch.setattr(machine, "CAN_FREEZE", False)
    monkeypatch.setattr(cases.shutil, "which", lambda name: None)
    monkeypatch.setitem(cases.KINDS, "easy", lambda lab, seed: None)

    def lab(*names, more=()):
        out = tmp_path / f"out{len(list(tmp_path.iterdir()))}"
        status = run.main([*(word for n in names for word in ("--case", n)), "--output", str(out), *more])
        return status, capsys.readouterr().out, json.loads((out / "results.json").read_text()), (out / "report.html").read_text()
    status, said, record, page = lab("easy:1", "freeze:1", "signed:1")
    assert "PASS: easy:1" in said and "SKIP: freeze:1" in said and "SKIP: signed:1" in said and status == 0
    assert "LAB: 1/3 cases passed" in said and "2 could not be checked here" in said
    assert record["passed"] == 1 and record["unchecked"] == ["freeze:1", "signed:1"]
    assert "all passed" not in page and "1 passed, 2 not checked" in page
    status, said, record, page = lab("easy:1", "easy:2", more=("--minutes", "1e-12"))    # no time for anything
    assert status == 1 and "all passed" not in page and record["skipped"] == ["easy:1", "easy:2"]
    status, said, record, page = lab("easy:1")
    assert status == 0 and "all passed" in page and "LAB: 1/1 cases passed" in said


def test_visitors_that_nobody_served_prove_nothing(tmp_path, monkeypatch):
    class Nobody:
        served, tried, running = 0, 9, True

        def __init__(self, *_):
            pass
    monkeypatch.setattr(net, "Visitors", Nobody)

    def guest(_lab, _args, _seconds, during, **_):
        during(None)
        return "[ok] network\nLAB-COUNT: started 9, clean 5\nLAB-RESULT: PASS\n"
    monkeypatch.setattr(cases.Lab, "guest", guest)
    monkeypatch.setattr(cases, "after_load", lambda *_: None)
    lab = cases.Lab("no qemu", ROOT / "kernel" / "kernel.elf", tmp_path)
    assert "nobody" in lab.run("net:1:40").skipped
    monkeypatch.setattr(Nobody, "served", 3)
    result = lab.run("net:1:40")
    assert result.passed and not result.skipped


def test_a_fault_that_never_came_proves_nothing(tmp_path, monkeypatch):
    monkeypatch.setattr(cases.Lab, "guest", lambda *_a, **_k: "LAB-RESULT: PASS")
    monkeypatch.setattr(cases, "recover", lambda *_a, **_k: None)
    result = cases.Lab("no qemu", ROOT / "kernel" / "kernel.elf", tmp_path).run("io-error:1")
    assert result.passed and "too late" in result.skipped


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
    for name, starts in (("missing:1", 2), ("io-error:1", 2), ("cut-log:1:8", 3), ("program:1:12", 1), ("windows:1:40", 1), ("desktop:1:4", 1),
                         ("net:1:40", 1), ("rights:1:40", 1), ("audit:1:2", 3), ("hostile:1:4", 1)):
        result = lab.run(name)
        assert result.passed, (name, result.problems)
        assert result.boots >= starts and result.images >= 1
