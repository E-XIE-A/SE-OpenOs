#!/usr/bin/env python3
"""Boot kernel/kernel.elf in QEMU and check what it prints. Works on Windows and Linux.

A scenario passes only if QEMU exits by itself, every expected line appears and no
forbidden line does. A hang, a crash or missing output is a failure.
"""
from __future__ import annotations
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

import screen_qemu

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import new_disk  # noqa: E402
import app_scenarios  # noqa: E402
import storage_scenarios  # noqa: E402
import tool_scenarios  # noqa: E402
import perm_scenarios  # noqa: E402
import net_scenarios  # noqa: E402
ELF = ROOT / "kernel" / "kernel.elf"
VERSION = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
PROMPT = b"openos> "
CTRL_C = "\x03"
SHELL_PROMPT = b"sh> "
FAULT = ["=== KERNEL FAULT ===", r"ELR 0x[0-9a-f]{16}", "Call trace:", "KERNEL PANIC: unrecoverable fault"]
# Each hostile program must be stopped for the right reason, not by a later accident.
K, D, N = "0xfffffff040", "permission denied", "address is not mapped"
ATTACKS = [rf"\[probe, pid {i}\] stopped: {why}" for i, why in enumerate([
    f"memory access fault, read at {K}200000: {D}", f"memory access fault, write at {K}240000: {D}",
    f"instruction fetch fault, execute at {K}200000: {D}", f"memory access fault, read at 0x0000000009000000: {N}",
    f"memory access fault, write at 0x0000000000400000: {D}", rf"memory access fault, write at 0x0000000000\w+: {D}",
    rf"instruction fetch fault, execute at 0x0000000000\w+: {D}", rf"instruction fetch fault, execute at 0x0000000[ef]\w{{8}}: {D}",
    f"memory access fault, write at 0x0000000000000008: {N}", rf"memory access fault, write at 0x0000000[ef]\w{{8}}: {N}",
    "(undefined|privileged) instruction", "privileged instruction", "(undefined|privileged) instruction", "undefined instruction",
    "undefined instruction", "breakpoint", "floating point use", "privileged instruction", "privileged instruction",
    "privileged instruction", f"memory access fault, write at {K}240000: {D}", "misaligned program counter",
    rf"memory access fault, read at 0x0000000[45]\w{{8}}: {N}", "privileged instruction"], 1)]
# The stack is at a random place: the overflow must hit the guard page that the program announced.
ATTACKS.append(rf"guard page at 0x(\w{{7}})0000\n\[probe, pid 10\] stopped: memory access fault, write at 0x00000\1\w{{4}}: {N}")
CLEAN = ["KERNEL PANIC", "KERNEL FAULT", "FAIL", "Unknown probe"]
SUITE = [f"Build: alpha-{VERSION}", "not iPhone firmware", r"SELFTEST: (\d{2,}) passed, 0 failed", "RESULT: PASS"] + ATTACKS


def scenario(name, args="", ram="512M", cpus=4, cpu="cortex-a76", machine="virt", extra=(), send=(), want=(), forbid=(),
             disk=None, read_only=False, legacy=False, errors=None, after=None, then=None, net=None, patience=20, limit=0):
    """disk(path) makes an image; after(path) returns problems found on it; then is a second start with the same disk;
    errors is a QEMU blkdebug configuration that makes chosen requests fail; net(qemu) makes a network from
    net_scenarios.py. A function in send runs on this computer, gets that network and returns problems.
    patience: seconds to wait for a prompt; limit: seconds for everything, if the usual limit is too short."""
    return dict(name=name, args=args, ram=ram, cpus=cpus, cpu=cpu, machine=machine, extra=extra, send=send, want=want, forbid=forbid,
                disk=disk, read_only=read_only, legacy=legacy, errors=errors, after=after, then=then,
                net=net, patience=patience, limit=limit)


SCENARIOS = [
    scenario("selftest-512M", "test=all", want=SUITE + ["memory: 512 MiB"], forbid=CLEAN),
    scenario("selftest-128M-1cpu", "test=all", "128M", 1, want=SUITE + ["memory: 128 MiB", "SKIP: second CPU"], forbid=CLEAN),
    scenario("selftest-2G", "test=all", "2G", want=SUITE + ["memory: 2048 MiB"], forbid=CLEAN),
    # Time follows the instruction count, so timing bugs show up no matter how busy the host is.
    scenario("selftest-exact-timing", "test=all", cpus=1, extra=("-icount", "shift=1"), want=SUITE, forbid=CLEAN),
    scenario("fault-bad-write", "test=fault", want=FAULT + ["write at 0x00000000dead0000: address is not mapped"]),
    scenario("fault-undefined", "test=undefined", want=FAULT + ["undefined instruction"]),
    scenario("overflow-main", "test=overflow", want=FAULT + ["STACK OVERFLOW in thread 'main'"]),
    scenario("overflow-thread", "test=thread-overflow", want=FAULT + ["STACK OVERFLOW in thread 'deep'"]),
    scenario("panic", "test=panic", want=["KERNEL PANIC: requested by the test runner", "System halted"]),
    scenario("panic-broken", "test=panic-broken", want=["Removing the serial port"], forbid=["nobody"]),
    scenario("bad-boot-argument", "test=nonsense", want=["KERNEL PANIC: unknown boot argument"]),
    scenario("cpu-without-16K-pages", "test=all", cpu="cortex-a53", want=["KERNEL PANIC: CPU has no 16K page support"]),
    scenario("wrong-exception-level", "test=all", machine="virt,virtualization=on", want=["KERNEL PANIC: expected to start at EL1"]),
    # The programs of the virtual laboratory delete and litter files by design. A normal start does not know them.
    scenario("laboratory-is-closed", send=["programs", "run lab_work exit", "run lab_rights run 1 0 24 0 1 255 1 0 3", "run lab_net pair 1", "run sh", "lab_work sweep", "lab_net pair 1", "exit 0", "off"],
             want=["No program called 'lab_work", "No program called 'lab_rights", "No program called 'lab_net", "sh: lab_work: no such program", "sh: lab_net: no such program"], forbid=[r"(?m)^lab_", "KERNEL"]),
    scenario("console-programs", send=["programs", "run hello world", "run counter &", "run nothing", "run spin", CTRL_C, "run spin &", "selftest", "ps",
                                       "kill 4", "kill 99", "run probe read-kernel", "run probe escape", "kill 2", "ps", "version", "off"],
             want=["hello\ncounter\nspin\nprobe", "Hello from a protected program. pid 1, argument: world", r"Using \d+ KiB of 4096 KiB allowed",
                   "Started as pid 2", "No program called 'nothing'", "Killed", "Started as pid 4", "Stop the running programs first", r"\[counter\] 1", r" 2 +0 +counter +alive", r" 4 +0 +spin +alive",
                   r"\[pid 4\] Killed", "No such pid", r"pid 5\] stopped: memory access fault", "The kernel is still running", r"escape:\.\[31m\.\n", r"\[pid 2\] Killed", "SE OpenOS Alpha", "Shutting down"], forbid=CLEAN + ["\x1b", "\ufffd"]),
    scenario("console", send=["help", "version", "mem", "ticks", "threads", "bogus", "x" * 200, "tickz\bs", "off"],
             want=["selftest  run every kernel test", rf"SE OpenOS Alpha {re.escape(VERSION)}", r"total \d+ KiB, free \d+ KiB, page size 16 KiB",
                   r"(?s)\d+ ticks, .*\d+ ticks, ", r"0 +main +running", r"1 +idle +ready", "bogus: command not found",
                   "x{63}: command not found", "Shutting down"], forbid=CLEAN),
    scenario("shell", send=["run sh", "help", "echo one two | cat | upper | wc", "echo quiet  words | upper", "cat | upper", b"typxed\x08\x08\x08\x08ed line\r", b"\x04",
                            "spin", CTRL_C, "cat | spin", CTRL_C, "spin &", "sleep 0 &", "sleep 1", "ps", "kill 13", "kill 1", "nothing | wc", "probe null", "spin | nothing",
                            "echo a | | wc", "ps", b"half a li", CTRL_C, "echo still here", "log", "exit", "ps", "log", "off"],
             want=["SE OpenOS shell", "Built in: help", r"sh> echo one two .*\n1 2 8\n", r"\nQUIET  WORDS\n", r"\nTYED LINE\n", r"spin\n\^C\nsh: spin: killed\nsh> ",
                   r"cat \| spin\n\^C\nsh: cat: killed\nsh: spin: killed\nsh> ", r"\[pid 13\] started", r"\[pid 14\] started", r"\[pid 14\] ended", r" 1 +0 +1 +\d+ +\d+  sh\n", r" 13 +1 +13 +\d+ +\d+  spin\n",
                   r"16 +1 +16 +\d+ +\d+  ps \*", r"\[pid 13\] ended\nsh: background program: killed", "sh: kill: not a program started here", "sh: nothing: no such program",
                   r"pid \d+\] stopped: memory access fault.*\nsh: probe: stopped by a fault", "syntax: a program name is missing", r"half a li\^C\nsh> ", r"\nstill here\n",
                   r"(?s)sh> log\n.*\d+  boot: memory 512 MiB.*  kill: spin, pid \d+, by pid 0", "Finished with status 0", r"PID +PARENT.*\nopenos> ", r"\[ +\d+\.\d\d\] boot: SE OpenOS Alpha",
                   r"\] fault: probe, pid \d+, ESR 0x\w+, address 0x8, PC 0x4", "Shutting down"], forbid=CLEAN),
    scenario("shell-escape", send=["run sh", "spin &", "sh", "cat", b"\x1c", "ticks", "ps", "run cat", b"hello\r", b"\x04", "run cat &", "ps", "kill 6", "run init", CTRL_C, "ticks", "ps", "off"],
             want=[r"cat\n\^\\\nKilled", r"openos> ps\nPID.*\nopenos> ", r"\[init\] steady: running", r"\[init\] crash-test: will restart, starts 1", r"\^C\nKilled",
                   r"hello\nhello\nFinished with status 0", r"cat +alive", r"\[pid 6\] Killed", r"openos> ps\nPID.*\nopenos> off", "Shutting down"], forbid=CLEAN),
    # A program's line holds 255 characters. The rest is dropped and never written past the end of the buffer.
    # Text that nobody reads must not keep Ctrl+C away.
    scenario("long-line", send=["run cat", b"ready\r", ("wait", b"ready\nready\n"), b"y" * 300 + b"\r", b"\x04", "run cat", b"after\r", b"\x04",
                                "run spin", b"z" * 1500, CTRL_C, "off"],
             want=[r"[^y]y{255}\ny{255}\n(?!y)", r"\nafter\nafter\nFinished with status 0", r"run spin\n\^C\nKilled", "Shutting down"], forbid=CLEAN + ["y{256}"]),
    scenario("console-crash", send=["crash"], want=FAULT + ["write at 0x0000000000000008"]),
] + screen_qemu.scenarios(SUITE, CLEAN, FAULT)
SCENARIOS += storage_scenarios.scenarios(scenario, SUITE, CLEAN)
SCENARIOS += tool_scenarios.scenarios(scenario, CLEAN)
SCENARIOS += perm_scenarios.scenarios(scenario, SUITE, CLEAN)
SCENARIOS += net_scenarios.scenarios(scenario, SUITE, CLEAN, storage_scenarios.formatted)
# Everything at once: typed on the virtual keyboard, shown on the screen, kept on the disk.
WHOLE = screen_qemu.screen("whole-system", steps=[
    ("wait", "openos> "), ("keys", "mkdir /home\n"), ("wait", "openos> "), ("keys", "write /home/note it works\n"), ("wait", "openos> "),
    ("keys", "cat /home/note\n"), ("wait", "it works\nopenos> "), ("keys", "run spin &\n"), ("wait", "Started as pid 1"),
    ("keys", "run sh\n"), ("wait", "sh> "), ("keys", "echo screen, keyboard, disk | upper\n"), ("wait", "SCREEN, KEYBOARD, DISK\nsh> "),
    ("keys", "ps\n"), ("wait", r"spin[^#]*sh> "), screen_qemu.shows(r"(?m)^SCREEN, KEYBOARD, DISK$"), screen_qemu.shows(r"(?m)^  1  spin", "side"),
    ("see", screen_qemu.frame_problem), ("save", ROOT / "TEST-RESULTS" / f"ALPHA-{VERSION}" / "whole-system.png"),
    ("keys", "exit\n"), ("wait", "status 0"), ("keys", "kill 1\n"), ("wait", "Killed"), ("keys", "off\n")],
    want=[r"\[ok\] disk", r"\[ok\] keyboard", "Shutting down"], forbid=CLEAN)
SCENARIOS.append(dict(WHOLE, disk=storage_scenarios.formatted(8)))
# While the kernel console shows a long file: Ctrl+C on either keyboard stops it, and other typing waits for the prompt.
LONG = b"".join(b"%07d\n" % i for i in range(200000)) + b"last line\n"
SCENARIOS.append(dict(screen_qemu.screen("whole-cat-keys", steps=[
    ("wait", "openos> "), ("keys", "cat /long\n"), ("wait", "0000100"), ("keys", "\x03"), ("wait", "openos> "),
    ("serial", "cat /long\r"), ("wait", "0000100"), ("serial", "\x03"), ("wait", "openos> "),
    ("serial", "cat /short\r"), ("wait", "0000100"), *[("serial", "version\r"), ("pause", 0.02)] * 25,
    ("wait", r"the end\n(openos> version\nSE OpenOS Alpha.*\n){25}openos> "),
    ("serial", "off\r")], want=["Shutting down"], forbid=CLEAN + ["last line"]),
    disk=storage_scenarios.formatted(8, [("/long", LONG), ("/short", LONG[:400000] + b"the end\n")])))
SCENARIOS.append(dict(screen_qemu.screen("whole-selftest", "test=all", want=SUITE + [r"\[ok\] disk", r"\[ok\] keyboard"], forbid=CLEAN),
                      disk=storage_scenarios.formatted(8)))
SCENARIOS += app_scenarios.scenarios(CLEAN, FAULT)


def find_qemu() -> str | None:
    for folder in os.get_exec_path():               # shutil.which would also take one from the current folder
        path = os.path.join(folder, "qemu-system-aarch64" + (".exe" if sys.platform == "win32" else ""))
        if os.path.isabs(path) and os.path.isfile(path) and os.access(path, os.X_OK):
            return path
    for base in filter(None, (os.environ.get("ProgramFiles"), os.environ.get("ProgramW6432"))):
        path = Path(base) / "qemu" / "qemu-system-aarch64.exe"
        if path.is_file():
            return str(path)
    return None


def command(qemu, cpu="cortex-a76", ram="512M", cpus=4, args="", elf=ELF, machine="virt", extra=(), disk=None, read_only=False, legacy=False, net=()):
    cmd = [qemu, "-M", machine, "-cpu", cpu, "-smp", str(cpus), "-m", ram, "-display", "none",
           "-monitor", "none", "-serial", "stdio", "-nic", "none", "-no-reboot", "-kernel", str(elf), *extra]
    if disk:
        cmd += ["-global", f"virtio-mmio.force-legacy={'true' if legacy else 'false'}", "-drive",
                f"if=none,id=disk,format=raw,file={str(disk).replace(',', ',,')}" + (",readonly=on" if read_only else ""),
                "-device", "virtio-blk-device,drive=disk"]
    return cmd + list(net) + (["-append", args] if args else [])


def run(qemu, s, elf=ELF, timeout=90):
    if s.get("kernel"):                             # a kernel built for this scenario, with a throwaway key
        elf = s["kernel"]()
    if "steps" in s:
        with tempfile.TemporaryDirectory() as folder:
            disk = Path(folder) / "test.img" if s.get("disk") else None
            if disk:
                s["disk"](disk)
            base = command(qemu, s["cpu"], s["ram"], s["cpus"], s["args"], elf, s["machine"], s.get("extra", ()), disk)
            result, text = screen_qemu.run_screen(qemu, s, elf, base, VERSION, timeout)
            if s.get("after"):                      # look at the disk it leaves behind
                result["problems"] += s["after"](disk)
                result["passed"] = not result["problems"]
            return result, text
    if not s["disk"]:
        return boot(qemu, s, elf, timeout)
    with tempfile.TemporaryDirectory() as folder:
        disk = Path(folder) / "test.img"
        s["disk"](disk)
        if s["errors"]:
            (Path(folder) / "errors").write_text(s["errors"], encoding="ascii")
        result, text = boot(qemu, s, elf, timeout, disk)
        if s["then"]:
            second, more = boot(qemu, s["then"], elf, timeout, disk)
            result["passed"] &= second["passed"]
            result["problems"] += [f"{second['name']}: {p}" for p in second["problems"]]
            result["seconds"] = round(result["seconds"] + second["seconds"], 1)
            text += more
        return result, text


def boot(qemu, s, elf, timeout, disk=None):
    if not s.get("net"):
        return boot_with(qemu, s, elf, timeout, disk, None)
    net = s["net"](qemu)
    try:
        result, text = boot_with(qemu, s, elf, timeout, disk, net)
    finally:
        more = net.close()
    result["problems"] += [f"network: {p}" for p in more]
    result["passed"] = not result["problems"]
    return result, text


def boot_with(qemu, s, elf, timeout, disk, net):
    start = time.monotonic()
    timeout = s.get("limit") or timeout
    drive = f"blkdebug:{disk.parent / 'errors'}:{disk}" if s["errors"] else disk
    proc = subprocess.Popen(command(qemu, s["cpu"], s["ram"], s["cpus"], s["args"], elf, s["machine"], s["extra"],
                                    drive, s["read_only"], s["legacy"], net.args if net else ()),
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = bytearray()
    ready = threading.Condition()

    # The self-tests run a shell too, so its prompts count only when the scenario itself starts one.
    shell = "run sh" in s["send"]

    def prompts():
        return out.count(PROMPT) + (out.count(SHELL_PROMPT) if shell else 0)

    def reader():
        while chunk := proc.stdout.read1(4096):
            with ready:
                out.extend(chunk)
                ready.notify_all()
        with ready:
            ready.notify_all()

    thread = threading.Thread(target=reader, daemon=True)
    thread.start()
    problems = []
    index = 0
    for line in s["send"]:                          # type only when a prompt is waiting
        if isinstance(line, tuple):                 # ("wait", words): the program has printed them, so it is reading
            with ready:
                if not ready.wait_for(lambda: line[1] in out.replace(b"\r", b"") or proc.poll() is not None, timeout=20):
                    problems.append(f"never printed {line[1]!r}")
                    break
            continue
        if line == CTRL_C or isinstance(line, bytes):   # except Ctrl+C and bytes, which go to a running program
            time.sleep(0.5)
            screen_qemu.type_into(proc.stdin, b"\x03" if line == CTRL_C else line)
            proc.stdin.flush()
            continue
        if callable(line):                          # once the last command has finished
            with ready:
                ready.wait_for(lambda: prompts() > index or proc.poll() is not None, timeout=s["patience"])
            problems += line(net)
            continue
        if net:
            for name, value in net.values.items():
                line = line.replace("{" + name + "}", str(value))
        index += 1
        with ready:
            if not ready.wait_for(lambda: prompts() >= index or proc.poll() is not None, timeout=s["patience"]) \
                    or prompts() < index:
                problems.append(f"no prompt before sending {line[:20]!r}")
                break
        screen_qemu.type_into(proc.stdin, line.encode() + b"\r")
        proc.stdin.flush()
    try:
        code = proc.wait(timeout=5 if problems else timeout)
        if code:
            problems.append(f"QEMU exited with status {code}")
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        problems.append(f"still running after {timeout}s (hang)")
    thread.join(5)
    text = out.decode("utf-8", "replace").replace("\r", "")
    problems += [f"missing: {p}" for p in s["want"] if not re.search(p, text)]
    problems += [f"should not appear: {p}" for p in s["forbid"] if re.search(p, text)]
    if s["after"]:
        problems += s["after"](disk)
    return dict(name=s["name"], passed=not problems, problems=problems, seconds=round(time.monotonic() - start, 1)), text


def every_cut(qemu, elf, step) -> int:
    whole = scenario("cut-all", "test=cut-100000000", "128M", 1, disk=storage_scenarios.formatted(1), after=storage_scenarios.clean,
                     want=[r"CUT-WORK: status 0, \d+ sectors"])
    result, text = run(qemu, whole, elf)
    if not result["passed"]:
        print("FAIL: the workload does not finish:", result["problems"])
        return 1
    total, bad = int(re.search(r"CUT-WORK: status 0, (\d+)", text)[1]), 0
    points = range(0, total, step)
    for n in points:
        result, _ = run(qemu, storage_scenarios.cut(scenario, n), elf)
        if not result["passed"]:
            bad += 1
            print(f"FAIL: cut after sector {n}: {result['problems']}", flush=True)
    print(f"POWER CUTS: {len(points) - bad}/{len(points)} passed ({total} sectors in the workload)")
    return 1 if bad else 0


def prepare(disk: Path) -> None:
    """Make the disk, or give an older one the programs of this version: the kernel starts no others."""
    if not disk.exists():
        new_disk.image(16).save(disk)
        print(f"Made a new 16 MB disk: {disk}")
        return
    from app import disks
    try:
        if changed := disks.refresh(disk):
            print(f"Replaced {len(changed)} programs on {disk.name}: they came from another version. Nothing else on it was changed.")
    except disks.DiskError as error:
        print(error)                                # start anyway: the kernel knows what to do with a damaged disk


def keep(disk: Path):
    """QEMU locks its disk itself, but not on Windows. There this program keeps the lock until it ends."""
    from app import host
    if not host.WINDOWS:
        return None
    file = open(disk, "rb")
    try:
        host.lock(file)
    except OSError:
        raise SystemExit(f"{disk.name} is in use. Shut down the other SE OpenOS first.") from None
    return file


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--interactive", action="store_true", help="open the kernel console")
    parser.add_argument("--screen", action="store_true", help="open the kernel in a window, with its keyboard")
    parser.add_argument("--elf", type=Path, default=ELF)
    parser.add_argument("--disk", type=Path, help="disk image for --interactive and --screen (default: disk.img, made if missing)")
    parser.add_argument("--no-disk", action="store_true", help="start without a disk")
    parser.add_argument("--no-net", action="store_true", help="start without a network device")
    parser.add_argument("--cuts", type=int, metavar="STEP", help="only cut the power after every STEP-th sector of the workload")
    parser.add_argument("--only", help="run scenarios whose name contains this")
    parser.add_argument("--output", type=Path, default=ROOT / "TEST-RESULTS" / f"ALPHA-{VERSION}" / "kernel")
    opts = parser.parse_args()
    qemu = find_qemu()
    if not qemu:
        print("QEMU was not found. Install it from https://www.qemu.org/download/ and try again.")
        return 2
    if opts.screen or opts.interactive:
        disk = None if opts.no_disk else (opts.disk or ROOT / "disk.img").resolve()
        sys.path.insert(0, str(ROOT))               # for app/
        if disk:
            prepare(disk)
            held = keep(disk)                       # noqa: F841  closing it would give up the lock
        print("The network is off." if opts.no_net else
              "The network is on: programs in SE OpenOS can reach the internet, this computer and your home network. --no-net leaves it out.")
        sys.stdout.flush()                          # before QEMU writes to the same place
    # Programs in the guest can reach what this computer can reach, its own services (as 10.0.2.2)
    # included. Nothing can reach the guest: no port is forwarded.
    net = () if opts.no_net else net_scenarios.USER_NETWORK
    if opts.screen:
        cmd = command(qemu, elf=opts.elf, disk=disk, extra=perm_scenarios.RNG, net=net) + app_scenarios.DEVICES + ["-name", "SE OpenOS"]
        at = cmd.index("-display")                  # leave it out: QEMU then opens its usual window
        return subprocess.call(cmd[:at] + cmd[at + 2:])
    if opts.interactive:
        return subprocess.call(command(qemu, elf=opts.elf, disk=disk, extra=perm_scenarios.RNG, net=net))
    if opts.cuts:
        return every_cut(qemu, opts.elf, opts.cuts)
    chosen = [s for s in SCENARIOS if not opts.only or opts.only in s["name"]]
    if not chosen:
        print("No matching scenario.")
        return 2
    opts.output.mkdir(parents=True, exist_ok=True)
    results = []
    for s in chosen:
        result, text = run(qemu, s, opts.elf)
        (opts.output / f"{s['name']}.log").write_text(text, encoding="utf-8")
        results.append(result)
        print(f"{'PASS' if result['passed'] else 'FAIL'}: {s['name']} ({result['seconds']}s)", flush=True)
        for problem in result["problems"]:
            print(f"      {problem}")
        if not result["passed"]:                    # GitHub shows only this output
            print("      the last lines of its console:", *(line[:140] for line in text.splitlines()[-12:]), sep="\n      | ")
    good = sum(r["passed"] for r in results)
    qemu_version = subprocess.run([qemu, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    (opts.output / "summary.json").write_text(json.dumps(
        dict(version=VERSION, qemu=qemu_version, passed=good, total=len(results), results=results), indent=2) + "\n", encoding="utf-8")
    print(f"KERNEL QEMU: {good}/{len(results)} scenarios passed")
    return 0 if good == len(results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
