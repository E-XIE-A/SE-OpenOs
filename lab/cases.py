"""Every kind of case. A case is a name like "io-error:17": the kind, then a seed that decides everything
else, so that name is all it takes to run it again. Some kinds take one more number for their length.
"""
from __future__ import annotations
import random
import re
import secrets
import shutil
import signal
import subprocess
import tempfile
import threading
import time
import traceback
from contextlib import contextmanager
from dataclasses import dataclass, field
from pathlib import Path

from . import content, disk as faulty, machine, net, town
from .machine import DESKTOP, Machine, Trouble, app_scenarios as look, screen_qemu
from .user import User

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
    skipped: str = ""                                   # why nothing was proven, though nothing went wrong
    seconds: float = 0.0
    boots: int = 0
    images: int = 0                                     # disk images examined on the host
    metrics: dict = field(default_factory=dict)
    shape: dict = field(default_factory=dict)


class Lab:
    """What the cases share: where QEMU and the kernel are, and where logs go."""

    def __init__(self, qemu: str, elf: Path, out: Path, source: Path = content.KERNEL):
        self.qemu, self.elf, self.out = qemu, Path(elf), Path(out)
        self.source = Path(source)                          # the folder that the kernel was built in, with bin/ and apps/
        self.folder = tempfile.TemporaryDirectory()
        self.scratch = Path(self.folder.name)               # disk images; one case runs at a time
        self.result: Result | None = None
        self.logs: list[str] = []
        self.keyed: tuple[Path, bytes] | None = None        # a kernel that trusts a key of our own, and that key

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
        except Exception as error:                          # one broken case must not cost the report of all the others
            self.result.problems.append(f"the laboratory itself failed: {type(error).__name__}: {error}")
            self.logs.append(traceback.format_exc())
        self.result.passed = not self.result.problems
        self.result.seconds = round(time.monotonic() - start, 1)
        self.out.mkdir(parents=True, exist_ok=True)
        (self.out / f"{name.replace(':', '-')}.log").write_text("".join(self.logs), encoding="utf-8")
        return self.result

    def with_key(self) -> tuple[Path, bytes] | None:
        """(folder of a kernel that trusts a key made for this run, the key). None: there is no compiler here."""
        if not self.keyed and shutil.which("clang") and shutil.which("make"):
            place, key = self.scratch / "keyed", secrets.token_bytes(32)
            shutil.copytree(self.source, place / "kernel", ignore=shutil.ignore_patterns("*.o", "*.elf", "*.map", "*.stamp"))
            shutil.copytree(self.source.parent / "tools", place / "tools", ignore=shutil.ignore_patterns("__pycache__"))
            shutil.copy(self.source.parent / "VERSION", place)
            built = subprocess.run(["make", "-s", "-C", str(place / "kernel"), "all", f"PERM_TRUSTED_KEY={content.sign.public_key(key).hex()}"],
                                   capture_output=True, text=True)
            if built.returncode:
                raise Trouble(f"the kernel with a key does not build: {built.stderr[-300:]}")
            self.keyed = place / "kernel", key
        return self.keyed

    def new_disk(self, size_mb: int, seed: int, saves: int, files=()):
        return content.new_disk(size_mb, seed, saves, files, self.source)

    def examine(self, data, touched: bool = False):
        self.result.images += 1
        return content.examine(data, touched, self.source)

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


AUDIT_TROUBLE = r"\[!!\] audit log.*|audit: the log cannot be written.*"       # only a disk that fails is an excuse


def need(text: str, *patterns: str, audit: bool = True) -> None:
    if bad := re.search(BROKEN + ("|" + AUDIT_TROUBLE if audit else ""), text):
        raise Trouble(bad[0])
    for p in patterns:
        if not re.search(p, text):
            raise Trouble(f"the output lacks {p!r}")


# ---- machine shapes ----
def shape_of(seed: int) -> dict:
    """Any 576 seeds in a row cover every mix of memory, CPU count, screen, keyboard and disk; 8 cover every mix
    of those three devices, and 64 every mix of six (machine.DEVICES)."""
    rng = random.Random(f"shape {seed}")
    known = [d.name for d in machine.known_devices()]
    devices = [d.name for i, d in enumerate(machine.DEVICES) if seed >> i & 1 and d.name in known]
    return dict(ram=RAM[seed % len(RAM)], cpus=1 + (seed * 3 + seed // 72) % 8, devices=devices, cpu=CPUS[seed // 3 % len(CPUS)],
                exact=rng.random() < 0.15, work="selftest" if rng.random() < 0.3 else "prompt")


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
    has_disk = "disk" in s["devices"]
    lab.result.details = f"{s['ram']} MB, {s['cpus']} CPU, {s['cpu']}, {' + '.join(s['devices']) or 'no devices'}" \
                         f"{', exact timing' if s['exact'] else ''}: {s['work']}" + (f" ({s['note']})" if "note" in s else "")
    image = lab.scratch / "disk.img" if has_disk else None
    if image:
        lab.new_disk(2, seed, 3)[0].save(image)
    options = dict(ram=s["ram"], cpus=s["cpus"], cpu=s["cpu"], devices=s["devices"], disk=image, exact=s["exact"])
    if s["work"] == "selftest":
        text = lab.guest("test=all", 900, **options)
        need(text, r"SELFTEST: \d{2,} passed, 0 failed", "RESULT: PASS", *(["PASS: files: no disk block"] if image else []))
        found(text, s["devices"])
    else:
        prompt(lab, seed, s, options)
    if image:
        problems, notes, _ = lab.examine(image.read_bytes())
        lab.result.problems += problems + notes


def found(text: str, devices) -> None:
    """The kernel has found exactly what is plugged in."""
    for d in machine.known_devices():
        there = d.name in devices and (d.name != "pointer" or "screen" in devices)
        if there != bool(re.search(d.ready, text)):
            raise Trouble(f"the kernel {'did not find' if there else 'reports'} a {d.name}")


def prompt(lab: Lab, seed: int, s: dict, options: dict) -> None:
    screen, keyboard, disk = (name in s["devices"] for name in ("screen", "keyboard", "disk"))
    with lab.machine("", **options) as m:
        m.qmp.connect()
        m.wait(rf"\[ok\] memory: {s['ram']} MiB")
        m.wait("openos> ")
        lab.result.metrics["prompt_seconds"] = round(time.monotonic() - m.started, 2)
        found(m.text(), s["devices"])
        type_line = (lambda line: m.press(line + "\n")) if keyboard else m.send
        type_line("version")
        m.wait(r"SE OpenOS Alpha [\d.]+")
        m.wait("openos> ")
        if screen:
            m.follow([("see", screen_qemu.frame_problem)])
        if screen and keyboard:
            m.follow([*look.launch("files"), look.tabs("1 console 2 files"), look.combo("alt", "w"), look.tabs("1 console")])
        if screen and "pointer" in s["devices"]:
            m.follow([look.move(1100, 700), look.pointer_at(1100, 700)])
        if disk:
            type_line(f"write /note seed {seed}")
            m.wait("openos> ")
            type_line("cat /note")
            m.wait(rf"\nseed {seed}\n(?s:.*)openos> ")
            type_line("run /bin/calc 6*7")
            m.wait(r"\n42\nFinished with status 0")
            m.wait("openos> ")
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
        try:
            m.process.wait(machine.SILENCE)
        except subprocess.TimeoutExpired:
            raise Trouble("it did not switch itself off") from None
        m.reader.join(5)
        if more := re.search(r"openos>.*|\[ok\] scheduler.*", m.text()):
            raise Trouble(f"it went on: {more[0]}")


# ---- measuring ----
def measure(lab: Lab, _seed: int = 0) -> None:
    """Always the same two machines. With exact timing the results do not depend on how busy the host is."""
    text = lab.guest("test=lab-measure", 900, ram=128, cpus=1, exact=True)
    need(text, "LAB-RESULT: PASS")
    metrics = {f"time: {name}": int(value) for name, value in re.findall(r"LAB-TIME: (.+) (\d+)\n", text)}
    metrics |= {f"size: {name}": int(value) for name, value in re.findall(r"LAB-SIZE: (\w+) (\d+)\n", text)}
    metrics["size: kernel.elf bytes"] = lab.elf.stat().st_size
    metrics["count: self-tests"] = int(re.search(r"SELFTEST: (\d+) passed", text)[1])
    image = lab.scratch / "disk.img"
    lab.new_disk(2, 0, 0)[0].save(image)
    text = lab.guest("test=lab-measure", 900, ram=128, cpus=1, exact=True, devices=DESKTOP, disk=image)
    need(text, "LAB-RESULT: PASS", "LAB-TIME: 5 windows")
    metrics |= {f"desktop: {name}": int(value) for name, value in re.findall(r"LAB-TIME: (.+) (\d+)\n", text)}
    metrics |= {f"size: {name} with a screen": int(value) for name, value in re.findall(r"LAB-SIZE: (pages_used) (\d+)\n", text)}
    starts = []
    for _ in range(3):
        with lab.machine("", ram=512, cpus=4) as m:
            m.wait("openos> ")
            starts.append(time.monotonic() - m.started)
            m.send("off")
            m.finish(60)
    metrics["wall: seconds to the prompt"] = round(min(starts), 2)
    lab.result.metrics = metrics
    lab.result.details = f"boot {metrics['time: boot'] / 1000:.1f} ms, self-tests {metrics['time: selftest'] / 1e6:.2f} s of guest time, " \
                         f"desktop ready after {metrics['desktop: boot'] / 1000:.0f} ms"


def idle(lab: Lab, _seed: int = 0) -> None:
    """A machine with nothing to do must cost the host next to nothing, also after its second core was started and parked."""
    with lab.machine("", ram=128, cpus=2) as m:
        m.wait("openos> ")
        m.send("selftest")
        m.wait(r"SELFTEST: \d+ passed, 0 failed", 600)
        m.wait("openos> ")
        before = m.cpu_seconds()
        if before is None:
            lab.result.skipped = "the power is only measured on Linux"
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
USER_MODES = ("windows", "wild")                        # somebody is at the screen (kernel/lab_user.c)


def stress(lab: Lab, seed: int, steps: int = 200, mode: str = "stress", during=None, with_disk: bool | None = None) -> str:
    rng = random.Random(f"{mode} {seed}")
    windows = mode in USER_MODES
    has_disk = rng.random() < (0.9 if windows else 0.75) if with_disk is None else with_disk
    devices = DESKTOP if windows else ("screen",) if rng.random() < 0.3 else ()
    options = dict(ram=rng.choice((64, 96, 128, 256) if windows else (64, 64, 96, 128, 256)), cpus=rng.choice((1, 2, 4)), devices=devices,
                   exact=during is None and rng.random() < 0.15)
    base = lab.new_disk(rng.choice((1, 2, 4)), seed, 4)
    path = lab.scratch / "disk.img"
    if has_disk:
        base[0].save(path)
        options["disk"] = path
    lab.result.details = f"{steps} steps, {options['ram']} MB, {options['cpus']} CPU, {'with' if has_disk else 'without'} disk"
    text = lab.guest(f"test=lab-{mode}-{seed}-{steps}", 120 + steps * 6, during, **options)
    counts = re.search(r"LAB-COUNT: (.*)", text)
    need(text, "LAB-RESULT: PASS", "LAB-COUNT: started [1-9]", *(["user [1-9]", "windows [1-9]"] if windows else []))
    lab.result.details += "; " + re.sub(r", (from disk|user|windows) 0\b", "", counts[1])
    if steps >= 80 and re.search(r"clean 0,", counts[1]):
        lab.result.problems.append("no program finished its work, so this proves nothing")
    if has_disk:
        after_load(lab, path.read_bytes(), base[1], mode == "wild")
    return text


def after_load(lab: Lab, data: bytes, held: dict, touched: bool) -> None:
    """The disk after a run that has ended normally: whole, and what nobody was meant to change is unchanged."""
    problems, notes, now = lab.examine(data, touched)
    lab.result.problems += problems + notes + ([] if touched or now == held else ["files saved before the run changed"])
    if lab.result.problems:
        lab.keep(data, "disk")


def shortage(lab: Lab, seed: int, steps: int = 100) -> None:
    stress(lab, seed, steps, "shortage")


def rights(lab: Lab, seed: int, steps: int = 120) -> None:
    """Programs with random permissions try everything and compare the answers with their own idea of the rules.
    Afterwards the audit log must hold every refusal, or say how many it has left out."""
    text = stress(lab, seed, steps, "rights", with_disk=True)
    problems, records = content.audit(content.sefs.Image.load(lab.scratch / "disk.img"))
    lab.result.problems += problems
    here = records[max(i for i, r in enumerate(records) if r[1] == content.BOOT):] if any(r[1] == content.BOOT for r in records) else []
    if not here:                                        # so many events that the beginning of this start is gone
        lab.result.details += f"; {len(records)} audit records"
        return
    compared, lost = 0, sum(int(r[3].split()[0]) for r in here if r[1] == content.LEFT_OUT and "too slow" in r[3])      # nobody's in particular
    for pid, denied in ((int(p), int(n)) for p, n in re.findall(r"LAB-DENIED: (\d+) (\d+) 0\n", text)):
        written = sum(1 for r in here if r[1] == content.DENIED and r[2] == pid)
        left_out = sum(int(r[3].split()[0]) for r in here if r[1] == content.LEFT_OUT and r[2] == pid)
        compared += denied > 0
        if not written <= denied <= written + left_out + lost:
            lab.result.problems.append(f"program {pid} was refused {denied} times, but the audit log shows {written} and has left out {left_out}, and {lost} in all")
    lab.result.details += f"; {len(records)} audit records, {lost} lost, {compared} programs compared with them"


def windows(lab: Lab, seed: int, steps: int = 200) -> None:
    """A user inside the kernel opens, moves, resizes and closes windows as fast as it goes, while the disk works."""
    stress(lab, seed, steps, "windows")


def wild(lab: Lab, seed: int, steps: int = 200) -> None:
    """The same user, who may now also rename, delete and stop anything."""
    stress(lab, seed, steps, "wild")


def desktop(lab: Lab, seed: int, seconds: int = 15) -> None:
    """The same from outside: key presses and pointer moves go through QEMU's devices and the real drivers."""
    rng = random.Random(f"desktop {seed}")
    # Sometimes there are more programs than the launcher can list, some with names that need care.
    more = [(f"/apps/{rng.choice(('x', 'a b', ';c', 'z-'))}{i}", b"not a program\n") for i in range(rng.choice((0, 0, 5, 90)))]
    image, _ = lab.new_disk(4, seed, 3, more)
    path = lab.scratch / "disk.img"
    image.save(path)
    options = dict(ram=rng.choice((64, 96, 256)), cpus=rng.choice((1, 2)), devices=DESKTOP, disk=path)
    with lab.machine(f"test=lab-desk-{seed}-{seconds}", **options) as m:
        m.qmp.connect()
        m.wait("LAB-USER: go")
        user = User(m.qmp, seed)
        while m.process.poll() is None and not re.search(r"LAB-USER: stop|LAB-FAIL", m.text()):
            user.act()
            m.check_alive()
        need(m.text())
        user.let_go()
        # After all that the pointer still moves, and typing still reaches the console. The first Enter ends what was typed there before.
        m.follow([look.move(1100, 700), look.pointer_at(1100, 700), look.combo("alt", "1"), ("keys", "\ndone\n")])
        try:
            m.wait("LAB-USER: done", 30)
        except Trouble:
            if m.process.poll() is not None or re.search(machine.CRASH, m.text()):
                raise
            lab.result.problems.append("the keyboard no longer reaches the console")
            m.send("\rdone")
        text = m.finish(400)
    counts = re.search(r"LAB-COUNT: (.*)", text)
    need(text, "LAB-RESULT: PASS", "LAB-COUNT: started [1-9]")
    lab.result.details = f"{user.acts} acts in {seconds} s, {options['ram']} MB, {len(more)} more programs; " + re.sub(r", (shortages|user|windows) 0\b", "", counts[1])
    after_load(lab, path.read_bytes(), {}, True)


# ---- the network ----
def with_partner(lab: Lab, seed: int, steps: int, cable: net.Cable | None, seconds: float) -> str:
    """Programs in the guest talk to each other and to us, while others call them, and the disk works too."""
    rng = random.Random(f"net {seed}")
    path = lab.scratch / "disk.img"
    image, held = lab.new_disk(2, seed, 2)
    image.save(path)
    partner = net.Partner(seed)
    options, ports = (cable.options, cable.ports) if cable else net.straight()
    mode = "badnet" if cable else "net"
    crowd = []
    try:
        text = lab.guest(f"test=lab-{mode}-{seed}-{steps}-{partner.port}", seconds, lambda _m: crowd.append(net.Visitors(partner, ports, rng.choice((1, 3, 6, 12)))),
                         disk=path, ram=rng.choice((64, 128, 256)), cpus=rng.choice((1, 2)), net=options)
    finally:
        for c in crowd:
            c.running = False
        lab.result.problems += partner.close()
    counts = re.search(r"LAB-COUNT: (.*)", text)
    need(text, "LAB-RESULT: PASS", r"\[ok\] network", "LAB-COUNT: started [1-9]")
    lab.result.details = f"{partner.count['calls']} calls out, {crowd[0].served} of {crowd[0].tried} calls in, {partner.count['datagrams']} datagrams, " \
                         f"{partner.count['broken']} broken off; " + re.sub(r", (from disk|user|windows) 0\b", "", counts[1])
    if steps >= 80 and partner.count["whole"] < 3:
        lab.result.problems.append("hardly any connection came to its end, so this proves nothing")
    if not crowd[0].served:                             # depends on the moment: a program that answers must be there
        lab.result.skipped = "nobody who called from outside was served"
    after_load(lab, path.read_bytes(), held, False)
    return text


def network(lab: Lab, seed: int, steps: int = 160) -> None:
    """A good network. Every connection has to come to its proper end."""
    with_partner(lab, seed, steps, None, 200 + steps * 5)


def bad_link(lab: Lab, seed: int, steps: int = 120) -> None:
    """Packets get lost, repeated, overtaken and damaged, and now and then nothing passes at all. Connections may
    break, but nobody ever reads a byte that was not sent."""
    rng = random.Random(f"bad-link {seed}")
    rates = tuple(rng.choice((0, 0.02, most)) for most in (0.1, 0.1, 0.25, 0.05))
    dark, at = [], 0.0
    for _ in range(rng.randrange(4)):
        at += rng.uniform(3, 20)
        dark.append((at, at := at + rng.choice((1, 3, 8))))
    cable = net.Cable(seed, rates, dark)
    try:
        with_partner(lab, seed, steps, cable, 400 + steps * 8)
    finally:
        cable.close()
    lab.result.details = f"{', '.join(f'{n} {what}' for what, n in sorted(cable.count.items()))} packets, dark {len(dark)} times; {lab.result.details}"


def in_town(lab: Lab, seed: int, seconds: int, visit, lease: int = 3600) -> town.Town:
    """The guest lives in a network of our own (town.py) and works while visit(town, rng) happens to it."""
    rng = random.Random(f"town {seed}")
    path = lab.scratch / "disk.img"
    image, held = lab.new_disk(2, seed, 2)
    image.save(path)
    place = town.Town(seed, lease)
    options = dict(disk=path, ram=rng.choice((64, 128, 256)), cpus=rng.choice((1, 2)), net=place.options)
    try:
        with lab.machine(f"test=lab-serve-{seed}-{seconds}-{place.port}", **options) as m:
            m.wait("LAB-USER: go")
            crowd = town.Crowd(place, net.ANSWERS, 5)
            visit(place, rng)
            crowd.stop()
            place.strict = False
            m.interrupt()
            m.wait("LAB-USER: stop", 60)
            m.send("\rdone")
            text = m.finish(500)
    finally:
        lab.result.problems += place.close()
        lab.logs += ["\n##### conversations that ended oddly\n", *place.notes]
    need(text, "LAB-RESULT: PASS", r"\[ok\] network", "LAB-COUNT: started [1-9]")
    counts = re.search(r"LAB-COUNT: (.*)", text)
    lab.result.details = ", ".join(f"{n} {what}" for what, n in sorted(place.count.items())) + "; " + re.sub(r", (from disk|user|windows) 0\b", "", counts[1])
    after_load(lab, path.read_bytes(), held, False)
    return place


def wait_until(condition, seconds: float) -> bool:
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if condition():
            return True
        time.sleep(0.05)
    return False


def hostile(lab: Lab, seed: int, seconds: int = 12) -> None:
    """Strict neighbours with awkward but correct manners, and strangers who send noise and false calls."""
    def visit(place: town.Town, rng: random.Random) -> None:
        place.strict = True
        if noise := rng.choice((0, 50, 500, 3000)):
            threading.Thread(target=place.noise, args=(seconds, noise), daemon=True).start()
        wait_until(lambda: place.wrong, seconds)
    place = in_town(lab, seed, seconds + 60, visit)
    if place.count["whole"] < 5:
        lab.result.problems.append(f"only {place.count['whole']} conversations came to their end")


def silent(lab: Lab, seed: int) -> None:
    """Many neighbours are switched off in the middle of a conversation. Nobody says goodbye, and the guest must
    find out by itself, end its programs in time and take back all the memory."""
    def visit(place: town.Town, rng: random.Random) -> None:
        place.vanish = rng.choice((0.3, 0.6, 1.0))
        wait_until(lambda: place.count["vanished"] >= 12 or place.wrong, 6)
        place.vanish = 0.0                              # whoever is still talking may finish; the rest takes the guest a minute and a half
    place = in_town(lab, seed, 60, visit)
    if place.count["vanished"] < 3:
        lab.result.problems.append("hardly anybody vanished, so this proves nothing")


LEASES = ("refused", "ended", "other", "kept")


def lease(lab: Lab, seed: int) -> None:
    """The guest's address is taken away and given back, or another one: refused when it is renewed, or the router
    is silent until the time is over, or it answers with another one. In between nobody may use the old one."""
    what = LEASES[seed % len(LEASES)]
    problems = []

    def visit(place: town.Town, rng: random.Random) -> None:
        old, other = place.guest, town.NET + bytes([rng.randrange(20, 90)])
        time.sleep(rng.uniform(1, 6))
        if what == "refused":
            place.offer, place.manner = other, "no"
        elif what == "other":
            place.offer, place.manner = other, "other"
        elif what == "ended":
            place.manner = "silent"
            wait_until(lambda: place.wrong, place.given_at + place.lease + 1 - time.monotonic())        # one second for a timer that is late
            place.leave()
            time.sleep(rng.uniform(0, 6))
            place.offer, place.manner = rng.choice((old, other)), "good"
        found = (lambda: place.count["renew"]) if what == "kept" else (lambda: place.guest and place.given_at > place.left_at > 0)
        if not wait_until(lambda: found() or place.wrong, 45):
            problems.append(f"the guest never came back with an address ({what})")
            return
        before = place.count["whole"]
        if not wait_until(lambda: place.count["whole"] >= before + 5 or place.wrong, 25):
            problems.append(f"nobody can talk to the guest at its new address ({what})")
    in_town(lab, seed, 150, visit, 60)
    lab.result.problems += problems
    lab.result.details = f"address {what}; {lab.result.details}"


# ---- things on the disk that are not what they should be ----
def program(lab: Lab, seed: int, count: int = 24) -> None:
    """Damaged, cut short and forged program files are refused, or stopped, or do no harm to the system."""
    rng = random.Random(f"program {seed}")
    bad = [content.damaged_program(rng) for _ in range(count)]
    image, _ = lab.new_disk(4, seed, 1, [("/bad", None), *((f"/bad/{i:03d}-{kind}", data) for i, (kind, data) in enumerate(bad))])
    path = lab.scratch / "disk.img"
    image.save(path)
    text = lab.guest(f"test=lab-programs-{seed}-60", 120 + count * 5, disk=path, ram=rng.choice((64, 128)), devices=DESKTOP if rng.random() < 0.5 else ())
    need(text, "LAB-RESULT: PASS", r"LAB-PROGRAMS: signed \d+, refused [1-9]")
    lab.result.details = f"{count} files; " + re.search(r"LAB-PROGRAMS: (.*)", text)[1]
    after_load(lab, path.read_bytes(), {}, True)


def signed(lab: Lab, seed: int, count: int = 16) -> None:
    """Programs from outside with right and with wrong signatures. The right ones get exactly the permissions they were
    signed for; the others never start, except those without any signature, for somebody who insists."""
    keyed = lab.with_key()
    if not keyed:
        lab.result.skipped = "needs clang and make"
        return
    folder, key = keyed
    rng, stranger = random.Random(f"signed {seed}"), secrets.token_bytes(32)
    names, files, good = [], [], (folder / "user/lab_rights.elf").read_bytes()
    for i in range(count):
        a, b = (content.signed_program(rng, key, good) for _ in range(2))
        if rng.random() < 0.5:
            files.append((f"/bad/{a[0]}", a[1]))
            names.append(a[2])
        else:
            must, data = content.forged_program(rng, a[1], b[1], stranger)
            files.append((f"/bad/{must}-{i}", data))
    files = list(dict(files).items())
    image, held = content.new_disk(4, seed, 2, [("/bad", None), *files], folder)
    path = lab.scratch / "disk.img"
    image.save(path)
    elf, lab.elf, was, lab.source = lab.elf, folder / "kernel.elf", lab.source, folder
    try:
        text = lab.guest(f"test=lab-programs-{seed}-60", 120 + count * 10, disk=path, ram=rng.choice((64, 128)), cpus=rng.choice((1, 2)))
        need(text, "LAB-RESULT: PASS", "LAB-PROGRAMS: signed [1-9]")
        lab.result.details = f"{len(files)} files; " + re.search(r"LAB-PROGRAMS: (.*)", text)[1]
        after_load(lab, path.read_bytes(), held, False)
    finally:
        lab.elf, lab.source = elf, was
    records = content.audit(content.sefs.Image.load(path))[1]
    shown = " ".join(r[3] for r in records if r[1] == content.STARTED)
    if not any(r[1] == content.LEFT_OUT for r in records):
        lab.result.problems += [f"the audit log does not show the start of {name}" for name in set(names) if name not in shown]
    if left := [n for n, d in files if content.sefs.Image.load(path).read(n) != d]:
        lab.result.problems.append(f"{left[0]} has changed")


def audit(lab: Lab, seed: int, rounds: int = 4) -> None:
    """While the machine is off, somebody changes the files of the audit log. The next start must notice that whenever
    the host notices it, keep the evidence, and begin a new log that is whole again."""
    rng = random.Random(f"audit {seed}")
    image, held = lab.new_disk(2, seed, 2)
    path = lab.scratch / "disk.img"
    image.save(path)
    need(lab.guest(f"test=lab-rights-{seed}-{rng.choice((10, 40, 80))}", 400, disk=path, ram=128), "LAB-RESULT: PASS")
    done, older = [], {}
    for i in range(rounds):
        image = content.sefs.Image.load(path)
        for name in [name for name, _, _ in image.listing("/audit") if name.startswith("bad.")]:
            content.remove(image, f"/audit/{name}")
        before = content.audit(image)
        lab.result.problems += [f"before change {i + 1}: {p}" for p in before[0]]
        now = content.audit_files(image)
        done.append(content.tamper(image, older or now, rng))
        older = older or now
        left, expected, shown = content.audit_files(image), content.audit(image)[0], content.audit(image)[1]
        image.save(path)
        text = lab.guest(f"test=lab-save-{seed + i}-3", disk=path)
        need(text, "LAB-RESULT: PASS", audit=False)
        noticed = "[!!] audit log" in text
        if noticed != bool(expected):
            lab.result.problems.append(f"{done[-1]}: the kernel {'complains' if noticed else 'has noticed nothing'}, the host says: {'; '.join(expected) or 'nothing is wrong'}")
        image = content.sefs.Image.load(path)
        lab.result.images += 2                          # before and after the start
        after = [p for p in content.audit(image)[0] if "found its own log damaged" not in p]
        lab.result.problems += [f"after {done[-1]}: {p}" for p in [*after, *image.check()[0]]]
        if noticed:
            kept = {name[4:]: image.read(f"/audit/{name}") for name, _, _ in image.listing("/audit") if name.startswith("bad.")}
            if kept != left:
                lab.result.problems.append(f"after {done[-1]}: the evidence was not kept: {sorted(left)} became {sorted(kept)}")
        elif not after and content.audit(image)[1][:len(shown)] != shown:
            lab.result.problems.append(f"after {done[-1]}: the records from before have changed")
        if lab.result.problems:
            lab.keep(path.read_bytes(), f"round-{i + 1}")
            break
    lab.result.details = f"{len(before[1])} records; " + ", ".join(done)


ACCENTS = {"copper": 0xD4925C, "moss": 0x9DB07A, "steel": 0x7FA6C2, "heather": 0xB796B8, "straw": 0xC9B36E}       # app_note.c


def settings(lab: Lab, seed: int) -> None:
    """/etc/settings holds noise. The desktop must come up all the same, and the settings program must be able to
    replace the file, or say that it cannot."""
    kind, noise = content.noisy_settings(random.Random(f"settings {seed}"))
    image, _ = lab.new_disk(4, seed, 1, [("/etc", None), ("/etc/settings", noise)])
    path = lab.scratch / "disk.img"
    image.save(path)
    any_accent = ("see", lambda p, _v: None if p.at(24, 13) in ACCENTS.values() else f"the mark has the colour {p.at(24, 13):06x}")
    said = ("Applied, but not saved: no disk to write to.", "alert") if noise is None else ("Saved in /etc/settings.", "dim")
    with lab.machine("", ram=128, devices=DESKTOP, disk=path) as m:
        m.qmp.connect()
        m.wait("openos> ")
        m.follow([("see", screen_qemu.frame_problem), any_accent, *look.launch("settings"), look.tabs("1 console 2 settings"),
                  ("keys", ["right"]), ("keys", "\n"), look.text(look.at(1, 24, 320), *said), look.pixel(24, 13, ACCENTS["moss"]),
                  look.combo("alt", "w"), look.tabs("1 console")])
        m.send("off")
        m.finish(60)
    lab.result.details = f"{kind}: {'a folder has that name' if noise is None else f'{len(noise)} bytes'}"
    after_load(lab, path.read_bytes(), {}, True)
    if noise is None:
        return
    left = content.sefs.Image.load(path).read("/etc/settings")
    if not re.fullmatch(rb"accent=moss\nclock=(uptime|24|12)\npointer=[1-5]\n", left):
        lab.result.problems.append(f"/etc/settings was saved as {left[:60]!r}")
    with lab.machine("", ram=128, devices=DESKTOP, disk=path) as m:
        m.qmp.connect()
        m.wait("openos> ")
        m.follow([look.pixel(24, 13, ACCENTS["moss"])])
        m.send("off")
        m.finish(60)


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
    problems, _, found = lab.examine(data)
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
            again, notes, now = lab.examine(path.read_bytes())
            problems += again + notes + Saves(seed + 1, found).hear(text).problems(now)
    except Trouble as trouble:
        problems.append(str(trouble))
    if problems:
        lab.keep(data, keep)
        lab.result.problems += [f"next start: {p}" for p in problems]


def start_disk(lab: Lab, rng: random.Random, seed: int) -> tuple[bytes, dict]:
    """A disk with files. One in three was left by an earlier power cut, with a finished change still in its journal."""
    image, held = lab.new_disk(rng.choice((2, 2, 4)), seed, rng.randrange(1, 9))
    if rng.random() < 0.67:
        return bytes(image.data), held
    before = content.sefs.Image(bytearray(image.data))
    slot, version, size = content.put_save(image, seed, max(v for v, _ in held.values()) + 1)
    held[slot] = (version, size)
    return bytes(content.interrupted(before, image)), held


def with_faulty_disk(lab: Lab, seed: int, plan, count: int = 14, expect_all: bool = False) -> tuple[str, list]:
    """Work on a disk that misbehaves, then the next start. Most of the time the work is saving files, sometimes
    there is somebody at the screen. Returns what the guest printed and the faults that really happened."""
    rng = random.Random(f"disk {seed}")
    data, held = start_disk(lab, rng, seed)
    windows = not expect_all and rng.random() < 0.3
    with faulty.FaultDisk(data, plan) as disk:
        text = lab.guest(f"test=lab-windows-{seed}-80" if windows else f"test=lab-save-{seed}-{count}", 400,
                         disk=disk.address, ram=rng.choice((64, 128)), devices=DESKTOP if windows else ())
        need(text, "LAB-RESULT: PASS", audit=expect_all)
        saved = len(re.findall("LAB-SAVED", text))
        if expect_all and (saved != count or not disk.faults):
            raise Trouble(f"{saved} of {count} saves worked; faults: {disk.faults}")
        shown = ", ".join(disk.faults[:3]) + (f" and {len(disk.faults) - 3} more" if len(disk.faults) > 3 else "")
        lab.result.details = f"{shown or 'no fault'}; {'a user at the screen' if windows else f'{saved} saves worked'}"
        after, faults = bytes(disk.data), list(disk.faults)
    if not faults:
        lab.result.skipped = "the fault came too late"
    recover(lab, after, Saves(seed, held).hear(text), seed)
    return text, faults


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
    text, faults = with_faulty_disk(lab, seed, lambda k, n, *_: ("delay", 12.5) if k == kind and n == at else None)
    if faults and "no answer, disk turned off" not in text:
        lab.result.problems.append("the kernel did not notice that the disk had stopped answering")


def vanish(lab: Lab, seed: int) -> None:
    """The disk is unplugged while it is in use."""
    kind, at = pick(random.Random(f"vanish {seed}"))
    with_faulty_disk(lab, seed, lambda k, n, *_: ("vanish",) if k == kind and n == at else None)


def shrink(lab: Lab, seed: int) -> None:
    """The image is cut short. At the start: refused and not changed. Later: errors past the new end."""
    rng = random.Random(f"shrink {seed}")
    data, held = start_disk(lab, rng, seed)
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
    data, held = start_disk(lab, random.Random(f"missing {seed}"), seed)
    need(lab.guest(f"test=lab-save-{seed}-3"), "no disk; files are off", "LAB-SAVE: status 100", "LAB-RESULT: PASS")
    lab.result.details = "one start without the disk, one with it again"
    recover(lab, data, Saves(seed, held), seed)


def damage(lab: Lab, seed: int) -> None:
    """Noise in the metadata. Files may be lost, and new damage may follow from it, but the kernel must not crash
    or hang."""
    rng = random.Random(f"damage {seed}")
    image, held = lab.new_disk(1, seed, 6)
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
    lab.result.details = f"noise in the metadata; {re.search('LAB-SAVE: status .*', text)[0][10:]}, " \
                         f"{len(re.findall('LAB-SAVED', text))} saves worked"
    if path.stat().st_size != len(good):
        lab.result.problems.append("the image changed its size")
    recover(lab, good, Saves(seed, held), seed)


def cut_kill(lab: Lab, seed: int) -> None:
    """The machine is killed at a random moment. Everything it had written is on the disk."""
    rng = random.Random(f"cut-kill {seed}")
    data, held = start_disk(lab, rng, seed)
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
    data, held = start_disk(lab, rng, seed)
    load = rng.choice(("save", "save", "stress", "windows"))
    busy = load != "save"
    with faulty.FaultDisk(data) as disk:
        text = lab.guest(f"test=lab-{load}-{seed}-{40 if busy else 25}", 400, disk=disk.address, devices=DESKTOP if load == "windows" else ())
        need(text, "LAB-RESULT: PASS")
        log = list(disk.log)
    saves = Saves(seed, held).hear(text)
    lab.result.details = f"{images} power cuts in a log of {len(log)} writes and flushes, {'saves' if not busy else 'mixed load' if load == 'stress' else 'a user at the screen'}"
    started = set(rng.sample(range(images), min(2, images)))
    for i in range(images):
        torn, safe, full, at = content.lost_power(log, data, rng)
        problems, _, found = lab.examine(torn)
        problems_safe, _, least = lab.examine(safe)
        _, _, most = lab.examine(full)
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
    _, _, found = lab.examine(final)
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
    stress(lab, seed, 80, rng.choice(("stress", "stress", "windows")), during=during, with_disk=True)
    lab.result.details = f"{what} {len(done)} times, up to {max(done, default=0)} s; {lab.result.details}"
    if not done:
        lab.result.problems.append("the machine was never disturbed")


def pause(lab: Lab, seed: int) -> None:
    """Stopped and continued through QMP. The guest's clock stands still too, but the disk does not."""
    disturb(lab, seed, lambda m: m.qmp.run("stop"), lambda m: m.qmp.run("cont"), "paused")


def freeze(lab: Lab, seed: int) -> None:
    """The whole QEMU process is frozen. The guest's clock jumps ahead and its timer interrupts come late."""
    if not machine.CAN_FREEZE:
        lab.result.skipped = "Windows cannot freeze a process"
        return
    disturb(lab, seed, lambda m: m.process.send_signal(signal.SIGSTOP), lambda m: m.process.send_signal(signal.SIGCONT), "frozen")


KINDS = {                                               # a function with (lab, seed) and a line here is all it takes
    "measure": measure, "idle": idle, "shape": shape, "refuse": refuse,
    "stress": stress, "shortage": shortage, "rights": rights, "windows": windows, "wild": wild, "desktop": desktop, "net": network, "bad-link": bad_link, "hostile": hostile, "lease": lease, "silent": silent, "program": program, "signed": signed, "audit": audit, "settings": settings,
    "io-error": io_error, "short-io": short_io, "slow-io": slow_io, "stall": stall, "vanish": vanish, "shrink": shrink, "missing": missing,
    "damage": damage, "cut-kill": cut_kill, "cut-log": cut_log, "pause": pause, "freeze": freeze,
}
SLOW = ("bad-link", "signed", "lease", "silent")       # they wait for clocks inside the guest, or build a kernel
FAULTS = ("io-error", "short-io", "slow-io", "vanish", "shrink", "missing", "damage", "cut-kill", "cut-log", "pause", "freeze", "stall")
