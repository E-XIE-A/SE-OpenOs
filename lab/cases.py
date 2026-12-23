"""Every kind of case. A case is a name like "io-error:17": the kind, then a seed that decides everything
else, so that name is all it takes to run it again. Some kinds take one more number for their length.
"""
from __future__ import annotations
import random
import re
import signal
import tempfile
import threading
import time
from contextlib import contextmanager
from dataclasses import dataclass, field
from pathlib import Path

from . import content, disk as faulty, machine
from .machine import Machine, Trouble

RAM = (64, 96, 128, 256, 512, 1024, 2048, 3072, 4096)
CPUS = ("cortex-a76", "max", "neoverse-n1", "cortex-a55", "cortex-a710", "neoverse-v1", "cortex-a35", "neoverse-n2")
NO_16K = ("cortex-a72", "a64fx", "cortex-a53")          # the kernel must refuse these politely
BROKEN = r"LAB-FAIL.*|LAB-BROKEN.*"


@dataclass
class Result:
    name: str
    passed: bool = True
    problems: list = field(default_factory=list)
    details: str = ""
    seconds: float = 0.0
    boots: int = 0
    images: int = 0                                     # disk images examined on the host
    metrics: dict = field(default_factory=dict)
    shape: dict = field(default_factory=dict)


class Lab:
    """What the cases share: where QEMU and the kernel are, and where logs go."""

    def __init__(self, qemu: str, elf: Path, out: Path):
        self.qemu, self.elf, self.out = qemu, Path(elf), Path(out)
        self.folder = tempfile.TemporaryDirectory()
        self.scratch = Path(self.folder.name)               # disk images; one case runs at a time
        self.result: Result | None = None
        self.logs: list[str] = []

    @contextmanager
    def machine(self, args="", **options):
        self.result.boots += 1
        m = Machine(self.qemu, self.elf, args, **options)
        self.logs.append(f"\n##### {' '.join(m.command[1:])}\n")
        with m:
            try:
                yield m
            finally:
                m.kill()
                self.logs.append(m.text())

    def run(self, name: str) -> Result:
        kind, *numbers = name.split(":")
        if kind not in KINDS or not numbers or not all(n.isdigit() for n in numbers):
            raise SystemExit(f"unknown case {name!r}. Kinds: {', '.join(KINDS)}. Example: stress:7:200")
        self.result, self.logs = Result(name), []
        start = time.monotonic()
        try:
            KINDS[kind](self, *map(int, numbers))
        except Trouble as trouble:
            self.result.problems.append(str(trouble))
        except OSError as error:
            self.result.problems.append(f"the lab itself failed: {error}")
        self.result.passed = not self.result.problems
        self.result.seconds = round(time.monotonic() - start, 1)
        self.out.mkdir(parents=True, exist_ok=True)
        (self.out / f"{name.replace(':', '-')}.log").write_text("".join(self.logs), encoding="utf-8")
        return self.result

    def keep(self, data: bytes, what: str) -> None:
        """Keep the disk of a failure next to its log."""
        self.out.mkdir(parents=True, exist_ok=True)
        (self.out / f"{self.result.name.replace(':', '-')}-{what}.img").write_bytes(data)

    def guest(self, args: str, seconds: float = 300, during=None, **options) -> str:
        """Run a boot argument to its end. during(machine) may disturb it."""
        with self.machine(args, **options) as m:
            if during:
                during(m)
            return m.finish(seconds)


def need(text: str, *patterns: str) -> None:
    if bad := re.search(BROKEN, text):
        raise Trouble(bad[0])
    for p in patterns:
        if not re.search(p, text):
            raise Trouble(f"the output lacks {p!r}")


# ---- machine shapes ----
def shape_of(seed: int) -> dict:
    """Any 576 seeds in a row cover every mix of memory, CPU count, screen, keyboard and disk; 8 cover every mix of devices."""
    rng = random.Random(f"shape {seed}")
    shape = dict(ram=RAM[seed % len(RAM)], cpus=1 + (seed * 3 + seed // 72) % 8, screen=bool(seed & 1), keyboard=bool(seed & 2),
                 disk=bool(seed & 4), cpu=CPUS[seed // 3 % len(CPUS)], exact=rng.random() < 0.15, work="prompt")
    if rng.random() < 0.3:
        shape["work"] = "selftest"
    return shape


def free_host_memory() -> int:
    try:
        return int(re.search(r"MemAvailable:\s+(\d+)", Path("/proc/meminfo").read_text())[1]) // 1024
    except (OSError, TypeError):
        return 4096


def shape(lab: Lab, seed: int) -> None:
    s = shape_of(seed)
    if s["work"] == "selftest" and s["ram"] + 1024 > free_host_memory():    # the self-tests touch every page
        s["work"] = "prompt"
        s["note"] = "the host has too little free memory for the self-tests"
    lab.result.shape = s
    have = [w for w in ("screen", "keyboard", "disk") if s[w]]
    lab.result.details = f"{s['ram']} MB, {s['cpus']} CPU, {s['cpu']}, {' + '.join(have) or 'no devices'}" \
                         f"{', exact timing' if s['exact'] else ''}: {s['work']}"
    image = None
    if s["disk"]:
        image = lab.scratch / "disk.img"
        content.new_disk(2, seed, 3)[0].save(image)
    options = dict(ram=s["ram"], cpus=s["cpus"], cpu=s["cpu"], screen=s["screen"], keyboard=s["keyboard"], disk=image, exact=s["exact"])
    if s["work"] == "selftest":
        text = lab.guest("test=all", 900, **options)
        need(text, r"SELFTEST: \d{2,} passed, 0 failed", "RESULT: PASS", *(["PASS: files: no disk block"] if image else []))
    else:
        prompt(lab, seed, s, options)
    if image:
        problems, notes, _ = content.examine(image.read_bytes())
        lab.result.images += 1
        lab.result.problems += problems + notes


def prompt(lab: Lab, seed: int, s: dict, options: dict) -> None:
    with lab.machine("", **options) as m:
        m.qmp.connect()
        m.wait(rf"\[ok\] memory: {s['ram']} MiB")
        m.wait("openos> ")
        lab.result.metrics["prompt_seconds"] = round(time.monotonic() - m.started, 2)
        type_line = (lambda line: m.press(line + "\n")) if s["keyboard"] else m.send
        type_line("version")
        m.wait(r"SE OpenOS Alpha [\d.]+")
        m.wait("openos> ")
        if s["screen"]:
            patience = time.monotonic() + 20
            while problem := machine.screen_qemu.frame_problem(m.picture(), machine.boots.VERSION):
                if time.monotonic() > patience:
                    raise Trouble(f"screen: {problem}")
                time.sleep(0.2)
        if s["disk"]:
            type_line(f"write /note seed {seed}")
            m.wait("openos> ")
            type_line("cat /note")
            m.wait(rf"\nseed {seed}\n(?s:.*)openos> ")
        type_line("run hello lab")
        m.wait("Finished with status 0")
        m.wait("openos> ")
        type_line("off")
        m.wait("Shutting down")
        m.finish(60)


def refuse(lab: Lab, seed: int) -> None:
    """A processor without 16 KiB pages gets a clear message and nothing else."""
    cpu = NO_16K[seed % len(NO_16K)]
    lab.result.details = f"{cpu} has no 16 KiB pages: one clear message, then off"
    with lab.machine("", ram=RAM[seed % len(RAM)], cpus=1 + seed % 8, cpu=cpu) as m:
        m.wait("KERNEL PANIC: CPU has no 16K page support")


# ---- measuring ----
def measure(lab: Lab, _seed: int = 0) -> None:
    """Always the same machine. With exact timing the results do not depend on how busy the host is."""
    text = lab.guest("test=lab-measure", 900, ram=128, cpus=1, exact=True)
    need(text, "LAB-RESULT: PASS")
    metrics = {f"time: {name}": int(value) for name, value in re.findall(r"LAB-TIME: (.+) (\d+)\n", text)}
    metrics |= {f"size: {name}": int(value) for name, value in re.findall(r"LAB-SIZE: (\w+) (\d+)\n", text)}
    metrics["size: kernel.elf bytes"] = lab.elf.stat().st_size
    metrics["count: self-tests"] = int(re.search(r"SELFTEST: (\d+) passed", text)[1])
    starts = []
    for _ in range(3):
        with lab.machine("", ram=512, cpus=4) as m:
            m.wait("openos> ")
            starts.append(time.monotonic() - m.started)
            m.send("off")
            m.finish(60)
    metrics["wall: seconds to the prompt"] = round(min(starts), 2)
    lab.result.metrics = metrics
    lab.result.details = f"boot {metrics.get('time: boot', 0) / 1000:.1f} ms, self-tests {metrics.get('time: selftest', 0) / 1e6:.2f} s of guest time"


def idle(lab: Lab, _seed: int = 0) -> None:
    """A machine with nothing to do must cost the host next to nothing, also after its second core was started and parked."""
    with lab.machine("", ram=128, cpus=2) as m:
        m.wait("openos> ")
        m.send("selftest")
        m.wait(r"SELFTEST: \d+ passed, 0 failed", 600)
        m.wait("openos> ")
        before = m.cpu_seconds()
        if before is None:
            lab.result.details = "skipped: needs Linux"
        else:
            time.sleep(4)
            share = (m.cpu_seconds() - before) / 4
            lab.result.metrics["idle_host_cpu"] = round(share, 3)
            lab.result.details = f"an idle machine uses {share:.1%} of one host core"
            if share > 0.12:                            # measured: 1 to 2 percent; one spinning core on a crowded host: 30 and more
                lab.result.problems.append(f"an idle machine uses {share:.0%} of a host core")
        m.send("off")
        m.finish(60)


# ---- stress ----
def stress(lab: Lab, seed: int, steps: int = 200, mode: str = "stress", during=None, with_disk: bool | None = None) -> None:
    rng = random.Random(f"{mode} {seed}")
    has_disk = rng.random() < 0.75 if with_disk is None else with_disk
    options = dict(ram=rng.choice((64, 64, 96, 128, 256)), cpus=rng.choice((1, 2, 4)), screen=rng.random() < 0.3,
                   exact=during is None and rng.random() < 0.15)
    base = content.new_disk(rng.choice((1, 2, 4)), seed, 4)
    path = lab.scratch / "disk.img"
    if has_disk:
        base[0].save(path)
        options["disk"] = path
    lab.result.details = f"{steps} steps, {options['ram']} MB, {options['cpus']} CPU, {'with' if has_disk else 'without'} disk"
    text = lab.guest(f"test=lab-{mode}-{seed}-{steps}", 60 + steps * 4, during, **options)
    counts = re.search(r"LAB-COUNT: (.*)", text)
    need(text, "LAB-RESULT: PASS", "LAB-COUNT: started [1-9]")
    lab.result.details += f"; {counts[1]}"
    if steps >= 80 and re.search(r"clean 0,", counts[1]):
        lab.result.problems.append("no program finished its work, so this proves nothing")
    if has_disk:
        problems, notes, held = content.examine(path.read_bytes())
        lab.result.images += 1
        lab.result.problems += problems + notes + ([] if held == base[1] else ["files saved before the run changed"])
        if lab.result.problems:
            lab.keep(path.read_bytes(), "disk")


def shortage(lab: Lab, seed: int, steps: int = 100) -> None:
    stress(lab, seed, steps, "shortage")


# ---- faults and recovery ----
class Saves:
    """What the guest promised, and what may therefore be on the disk."""

    def __init__(self, seed: int, held: dict):
        self.seed, self.held = seed, dict(held)
        self.before = max((v for v, _ in held.values()), default=0)
        self.newest, self.lost = self.before, []

    def hear(self, text: str) -> "Saves":
        for word, slot, version, last in re.findall(r"LAB-(SAVED|LOST): (\d+) (\d+) (\d+)\n", text):
            self.newest = int(version)
            if word == "SAVED":
                self.held[int(slot)] = (int(version), int(last))
            else:
                self.lost.append(int(version))
        return self

    def problems(self, found: dict) -> list[str]:
        """Each slot holds the last save that was confirmed, or a later one that was tried but not confirmed."""
        out = []
        tried = {}
        for version in [*self.lost, self.newest + 1]:
            slot, size = content.choice(self.seed, version)
            tried.setdefault(slot, []).append((version, size))
        for slot, saved in self.held.items():
            later = [t for t in tried.get(slot, []) if t[0] > saved[0]]
            if found.get(slot) != saved and found.get(slot) not in later:
                out.append(f"/save/s{slot}: version {saved[0]} was saved, found {found.get(slot, ('nothing',))[0]}")
        out += [f"/save/s{slot}: version {value[0]} appeared from nowhere" for slot, value in found.items()
                if slot not in self.held and value not in tried.get(slot, [])]
        return out


def recover(lab: Lab, data: bytes, saves: Saves | None, seed: int, keep: str = "after-fault") -> None:
    """The next start: it must work, find every promised file, save more, and leave a clean disk."""
    problems, _, found = content.examine(data)
    lab.result.images += 1
    if not problems and saves:
        problems = saves.problems(found)
    path = lab.scratch / "disk.img"
    try:
        if not problems:
            path.write_bytes(data)
            text = lab.guest(f"test=lab-save-{seed + 1}-4", disk=path)
            need(text, "LAB-SAVE: status 0", "LAB-RESULT: PASS")
            seen = {int(s): (int(v), int(n)) for s, v, n in re.findall(r"LAB-FOUND: (\d+) (\d+) (\d+)\n", text)}
            if seen != found:
                problems.append(f"the guest found {seen}, the host {found}")
            again, notes, now = content.examine(path.read_bytes())
            lab.result.images += 1
            problems += again + notes + Saves(seed + 1, found).hear(text).problems(now)
    except Trouble as trouble:
        problems.append(str(trouble))
    if problems:
        lab.keep(data, keep)
        lab.result.problems += [f"next start: {p}" for p in problems]


def start_disk(rng: random.Random, seed: int) -> tuple[bytes, dict]:
    """A disk with files. One in three was left by an earlier power cut, with a finished change still in its journal."""
    image, held = content.new_disk(rng.choice((1, 2, 4)), seed, rng.randrange(1, 9))
    if rng.random() < 0.67:
        return bytes(image.data), held
    before = content.sefs.Image(bytearray(image.data))
    slot, version, size = content.put_save(image, seed, max(v for v, _ in held.values()) + 1)
    held[slot] = (version, size)
    return bytes(content.interrupted(before, image)), held


def with_faulty_disk(lab: Lab, seed: int, plan, count: int = 14, expect_all: bool = False, during=None) -> str:
    rng = random.Random(f"disk {seed}")
    data, held = start_disk(rng, seed)
    with faulty.FaultDisk(data, plan) as disk:
        text = lab.guest(f"test=lab-save-{seed}-{count}", 300, during, disk=disk.address, ram=rng.choice((64, 128)))
        need(text, "LAB-RESULT: PASS")
        if expect_all and (len(re.findall("LAB-SAVED", text)) != count or not disk.faults):
            raise Trouble(f"{len(re.findall('LAB-SAVED', text))} of {count} saves worked; faults: {disk.faults}")
        shown = ", ".join(disk.faults[:3]) + (f" and {len(disk.faults) - 3} more" if len(disk.faults) > 3 else "")
        lab.result.details = f"{shown or 'the fault came too late'}; {len(re.findall('LAB-SAVED', text))} saves worked"
        after = bytes(disk.data)
    recover(lab, after, Saves(seed, held).hear(text), seed)
    return text


def pick(rng: random.Random) -> tuple[str, int]:
    """One request. The workload makes about 10 to 100 reads, 300 to 900 writes and 90 flushes."""
    kind = rng.choice(("read", "write", "write", "flush"))
    return kind, rng.randrange({"read": 16, "write": 350, "flush": 90}[kind])


def io_error(lab: Lab, seed: int) -> None:
    rng = random.Random(f"io-error {seed}")
    (kind, at), last, code = pick(rng), rng.random() < 0.5, rng.choice((faulty.EIO, faulty.EIO, faulty.ENOSPC))
    with_faulty_disk(lab, seed, lambda k, n, *_: ("error", code) if k == kind and (n >= at if last else n == at) else None)


def short_io(lab: Lab, seed: int) -> None:
    """Only the beginning of a write reaches the disk, and the device reports an error."""
    rng = random.Random(f"short-io {seed}")
    at = rng.randrange(350)

    def plan(kind, number, _offset, length):
        return ("short", rng.randrange(length // 512) * 512, faulty.EIO) if kind == "write" and number == at else None
    with_faulty_disk(lab, seed, plan)


def slow_io(lab: Lab, seed: int) -> None:
    """Late answers, but no errors: everything must work."""
    rng = random.Random(f"slow-io {seed}")
    with_faulty_disk(lab, seed, lambda *_: ("delay", round(rng.uniform(0.02, 0.6), 2)) if rng.random() < 0.03 else None, expect_all=True)


def stall(lab: Lab, seed: int) -> None:
    """One answer takes 12 seconds. The kernel gives up after 10, turns the disk off and carries on without it."""
    rng = random.Random(f"stall {seed}")
    kind, at = rng.choice((("write", rng.randrange(20, 200)), ("flush", rng.randrange(5, 60))))
    text = with_faulty_disk(lab, seed, lambda k, n, *_: ("delay", 12.5) if k == kind and n == at else None)
    if "no answer, disk turned off" not in text:
        lab.result.problems.append("the kernel did not notice that the disk had stopped answering")


def vanish(lab: Lab, seed: int) -> None:
    """The disk is unplugged while it is in use."""
    kind, at = pick(random.Random(f"vanish {seed}"))
    with_faulty_disk(lab, seed, lambda k, n, *_: ("vanish",) if k == kind and n == at else None)


def shrink(lab: Lab, seed: int) -> None:
    """The image is cut short. At the start: refused and not changed. Later: errors past the new end."""
    rng = random.Random(f"shrink {seed}")
    data, held = start_disk(rng, seed)
    length = rng.randrange(len(data) // 512) * 512
    if rng.random() < 0.5:
        at, writes = rng.randrange(200), []

        def plan(kind, _number, offset, n):
            writes.extend([1] * (kind == "write"))
            return ("error", faulty.EIO) if kind != "flush" and offset + n > length and len(writes) > at else None
        with_faulty_disk(lab, seed, plan)
        lab.result.details = f"cut to {length // 1024} KiB while running; " + lab.result.details
        return
    path = lab.scratch / "disk.img"
    path.write_bytes(data[:length] or bytes(1))
    text = lab.guest(f"test=lab-save-{seed}-3", disk=path)
    need(text, "LAB-SAVE: status 100")
    if path.read_bytes().rstrip(b"\0") != data[:length].rstrip(b"\0"):      # QEMU may round the length up
        lab.result.problems.append("the kernel wrote to a disk that is cut short")
    lab.result.details = f"cut to {length // 1024} of {len(data) // 1024} KiB before the start; refused, then the whole disk came back"
    recover(lab, data, Saves(seed, held), seed)


def missing(lab: Lab, seed: int) -> None:
    """One start without the disk, then it is back."""
    data, held = start_disk(random.Random(f"missing {seed}"), seed)
    need(lab.guest(f"test=lab-save-{seed}-3"), "no disk; files are off", "LAB-SAVE: status 100", "LAB-RESULT: PASS")
    lab.result.details = "one start without the disk, one with it again"
    recover(lab, data, Saves(seed, held), seed)


def damage(lab: Lab, seed: int) -> None:
    """Noise in the metadata. Files may be lost, but the kernel must not crash, hang or write outside the disk."""
    rng = random.Random(f"damage {seed}")
    image, held = content.new_disk(1, seed, 6)
    good, bad = bytes(image.data), bytearray(image.data)
    end = image.first * content.sefs.BLOCK
    for _ in range(rng.choice((1, 3, 30))):
        at = rng.randrange(image.bitmap * content.sefs.BLOCK, end + 40 * content.sefs.BLOCK) if rng.random() < 0.9 else rng.randrange(end)
        bad[at] ^= 1 << rng.randrange(8)
    path = lab.scratch / "disk.img"
    path.write_bytes(bad)
    text = lab.guest(f"test=lab-save-{seed}-6", disk=path)
    if "LAB-SAVE: status" not in text:
        raise Trouble("the program did not finish")
    # Status 50 means that it noticed a damaged file. Anything it did not notice, the host must not find either.
    lab.result.details = f"noise in the metadata; {re.search('LAB-SAVE: status .*', text)[0][10:]}, " \
                         f"{len(re.findall('LAB-SAVED', text))} saves worked"
    if path.stat().st_size != len(good):
        lab.result.problems.append("the image changed its size")
    recover(lab, good, Saves(seed, held), seed)


def cut_kill(lab: Lab, seed: int) -> None:
    """The machine is killed at a random moment. Everything it had written is on the disk."""
    rng = random.Random(f"cut-kill {seed}")
    data, held = start_disk(rng, seed)
    path, after, moment = lab.scratch / "disk.img", rng.randrange(20), rng.random() * 0.15
    path.write_bytes(data)
    with lab.machine(f"test=lab-save-{seed}-1000", disk=path) as m:
        for _ in range(after):
            m.wait(r"LAB-SAVED.*\n")
        time.sleep(moment)
        m.kill()
        text = m.text()
        need(text)
        torn = path.read_bytes()
    saves = Saves(seed, held).hear(text[:text.rfind("\n") + 1])
    lab.result.details = f"killed after {saves.newest - saves.before} saves"
    recover(lab, torn, saves, seed)


def cut_log(lab: Lab, seed: int, images: int = 60) -> None:
    """One run, then many power cuts at random points of its write log, losing any of the sectors that were
    not flushed yet. Every image is examined on the host; two are started."""
    rng = random.Random(f"cut-log {seed}")
    data, held = start_disk(rng, seed)
    busy = rng.random() < 0.3                           # a mixed load instead of saves
    with faulty.FaultDisk(data) as disk:
        text = lab.guest(f"test=lab-stress-{seed}-40" if busy else f"test=lab-save-{seed}-25", 400, disk=disk.address)
        need(text, "LAB-RESULT: PASS")
        log = list(disk.log)
    saves = Saves(seed, held).hear(text)
    lab.result.details = f"{images} power cuts in a log of {len(log)} writes and flushes, {'mixed load' if busy else 'saves'}"
    started = set(rng.sample(range(images), min(2, images)))
    for i in range(images):
        torn, safe, full, at = content.lost_power(log, data, rng)
        problems, _, found = content.examine(torn)
        problems_safe, _, least = content.examine(safe)
        _, _, most = content.examine(full)
        lab.result.images += 3
        problems += [f"what was flushed is not consistent: {p}" for p in problems_safe]
        for slot in {*least, *most, *found}:
            if found.get(slot) not in (least.get(slot), most.get(slot)):
                problems.append(f"/save/s{slot} holds {found.get(slot)}, neither {least.get(slot)} nor {most.get(slot)}")
        if problems:
            lab.keep(torn, f"cut-{at}")
            lab.result.problems += [f"cut after entry {at}: {p}" for p in problems[:5]]
            return
        if i in started:
            recover(lab, bytes(torn), None, seed + i, f"cut-{at}")
    # Whatever the guest confirmed must have been flushed by then.
    flushed = max((i for i, entry in enumerate(log) if entry[0] == "flush"), default=-1) + 1
    final = bytearray(data)
    for entry in log[:flushed]:
        if entry[0] == "write":
            final[entry[1]:entry[1] + len(entry[2])] = entry[2]
    _, _, found = content.examine(final)
    lab.result.problems += [] if busy else saves.problems(found)


def disturb(lab: Lab, seed: int, stop, go, what: str) -> None:
    rng = random.Random(f"{what} {seed}")
    count, done = rng.randrange(10, 25), []

    def during(m: Machine) -> None:
        m.qmp.connect()
        m.wait("LAB-|Type 'help'|disk")

        def work():
            for _ in range(count):
                time.sleep(rng.uniform(0.02, 0.4))
                pause = rng.choice((0.005, 0.03, 0.2, 1.0))
                try:
                    stop(m)
                    time.sleep(pause)
                    go(m)
                except (Trouble, OSError, ValueError):
                    return                              # the machine has already finished
                done.append(pause)
        thread = threading.Thread(target=work, daemon=True)
        thread.start()
        m.finish(400)
        thread.join(5)
    stress(lab, seed, 80, during=during, with_disk=True)
    lab.result.details = f"{what} {len(done)} times, up to {max(done, default=0)} s; {lab.result.details}"
    if not done:
        lab.result.problems.append("the machine was never disturbed")


def pause(lab: Lab, seed: int) -> None:
    """Stopped and continued through QMP. The guest's clock stands still too, but the disk does not."""
    disturb(lab, seed, lambda m: m.qmp.run("stop"), lambda m: m.qmp.run("cont"), "paused")


def freeze(lab: Lab, seed: int) -> None:
    """The whole QEMU process is frozen. The guest's clock jumps ahead and its timer interrupts come late."""
    if not machine.CAN_FREEZE:
        lab.result.details = "skipped: Windows cannot freeze a process"
        return
    disturb(lab, seed, lambda m: m.process.send_signal(signal.SIGSTOP), lambda m: m.process.send_signal(signal.SIGCONT), "frozen")


KINDS = {
    "measure": measure, "idle": idle, "shape": shape, "refuse": refuse, "stress": stress, "shortage": shortage, "io-error": io_error, "short-io": short_io,
    "slow-io": slow_io, "stall": stall, "vanish": vanish, "shrink": shrink, "missing": missing, "damage": damage, "cut-kill": cut_kill,
    "cut-log": cut_log, "pause": pause, "freeze": freeze,
}
FAULTS = ("io-error", "short-io", "slow-io", "vanish", "shrink", "missing", "damage", "cut-kill", "cut-log", "pause", "freeze", "stall")
