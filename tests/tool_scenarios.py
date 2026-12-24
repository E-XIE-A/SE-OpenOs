"""The programs in /bin and the shell, for run_kernel_qemu.py. The programs come from kernel/bin and are on the disk."""
from __future__ import annotations

import re
from pathlib import Path

import storage_scenarios
from storage_scenarios import sefs
import new_disk

CTRL_C = "\x03"
SCRIPT = b"#!\necho a script ran\necho gone > /home/note\n"
GUIDE = re.findall(r"^sh> (.+)$", (Path(__file__).resolve().parents[1] / "documentation" / "USER-GUIDE.md").read_text(encoding="utf-8"), re.M)


def with_programs(size_mb, files=()):
    """A new image with /bin and /apps filled. files: (path, contents), or (path, None) for a directory."""
    return lambda path: new_disk.image(size_mb, files, starter=False).save(path)


def tree(path):
    image = sefs.Image.load(path)
    found, todo = {}, [""]
    while todo:
        folder = todo.pop()
        for name, kind, _ in image.listing(folder or "/"):
            full = f"{folder}/{name}"
            if full in ("/addons", "/apps", "/bin"):
                continue
            found[full] = None if kind == sefs.DIRECTORY else image.read(full)
            if kind == sefs.DIRECTORY:
                todo.append(full)
    return found


def leaves(want):
    """Everything that must be on the disk apart from /bin, /apps and /addons: path -> contents, None for a directory."""
    def after(path):
        problems = storage_scenarios.clean(path)
        found = {} if problems else tree(path)
        return problems or [f"the disk holds {name}: {found.get(name, 'nothing')!r:.60}, not {want.get(name, 'nothing')!r:.60}"
                            for name in sorted({*found, *want}) if found.get(name, 0) != want.get(name, 0)]
    return after


def scenarios(scenario, forbid):
    # "mem" before and after: every page a program or the shell used has come back.
    same_memory = r"(?s)free (\d+) KiB, page.*free \1 KiB, page.*Shutting down"

    def tools(name, lines, want, disk=with_programs(4), after=storage_scenarios.clean, never=("heap: ", r"\nnot here\n"), **more):
        s = scenario(f"tools-{name}", send=["mem", "run sh", *lines, "exit 0", "ps", "mem", "off"], disk=disk, after=after, forbid=forbid + list(never),
                     want=[*want, r"openos> ps\nPID.*\nopenos> ", same_memory], **more)
        return s
    both = b"hello\nagain\n"
    full = with_programs(1, [("/fill", bytes(280_000)), ("/old", b"keep me\n")])
    script = b"#!sh\necho script $1 of $#\ncd /home\ncalc 6*7 > answer\ncat answer\nhello > hi || echo none\nprobe exit-7\nexit $?\n"
    return [
        scenario("tools-from-disk", disk=with_programs(1), forbid=forbid, after=storage_scenarios.clean,
                 send=["run sh", "/bin/calc 6*7", "calc 6*7", "/bin/none", "/bin", "off", "exit 0", "off"],
                 want=[r"\n42\n(?s:.*)\n42\n", "/bin/none: no such program", "/bin: no such program", "off: no such program", "Shutting down"]),
        tools("files", ["mkdir -p /home/a/b", "cd home", "pwd", "echo hello > note", "echo again >> note", "cp note a", "cp note a/b/two", "cat a/note", "mv note 'a/b/my note'", "ls -l a/b", "cp -r a c",
                        "find . my*", "wc a/b/two 'c/b/my note'", "rm c", "rm -r a", "cp /none x", "rm -r /", "cat a/note", "ls /bin/calc /home"],
              [r"\n/home\n", r"cat a/note\nhello\nagain\n", r"      12  my note\n      12  two\n", r"\n/home/a/b/my note\n/home/c/b/my note\n", r"\n2 2 12 /home/a/b/two\n2 2 12 /home/c/b/my note\n4 4 24 total\n",
               "rm: /home/c: already exists, or the directory is not empty", "cp: /none: not found", "the whole disk cannot be deleted", "cat: /home/a/note: not found", r"/bin/calc\n/home:\nc/\n"],
              after=leaves({"/home": None, "/home/c": None, "/home/c/note": both, "/home/c/b": None, "/home/c/b/two": both, "/home/c/b/my note": both})),
        tools("text", ["sort -n < /list | uniq -c", "grep -n '^1' /list | head -2 | wc", "tail -2 /list", "cat /list /list | sort -rnu | head -1", "hexdump -n 5 /list", "find / | grep -c bin/", "cat /list | head -1",
                       "calc '7 * (2 - 5) % 4 + (1 << 62)'", "calc 9223372036854775807+1", "calc", b"2**10\r", b"1/0\r", b"\x04", "date", "uptime", "grep x /list; echo status $?"],
              [r"\n      2 1\n      1 2\n      2 10\n", r"\n2 2 9\n", r"tail -2 /list\n10\n1\n", r"head -1\n10\n", r"00000000  31 30 0a 32 0a {38}|10\.2\.\|", r"grep -c bin/\n\d\d\n", r"cat /list \| head -1\n10\n",
               r"\n4611686018427387903\n", r"calc: the result is too large, at character 22", r"\n1024\n", r"calc: division by zero", r"\nThu 29 Feb 2024 23:59:\d\d UTC\n|\nFri 1 Mar 2024 00:0\d:\d\d UTC\n", r"up 0 days 00:0\d:\d\d\.\d\d", r"\nstatus 1\n"],
              disk=with_programs(1, [("/list", b"10\n2\n1\n10\n1\n")]), extra=("-rtc", "base=2024-02-29T23:59:00")),
        # Every command that the guide for beginners shows, in its order, on a disk as the app makes it.
        scenario("tools-guide", send=["run sh", *GUIDE, "exit $?", "off"], disk=lambda path: new_disk.image(16).save(path), after=storage_scenarios.clean,
                 forbid=forbid + ["not found", "no such", "not allowed", "usage:", r": status \d", r"sh: "], patience=40,
                 want=[r"cat notes/list\nbuy milk\nbuy bread\n", r"head -1\nbuy bread\n", r"\n/home/notes/copy\n", r"grep milk notes/list\nbuy milk\n", r"\n360\n", "Built in: help", r"addons off lamps\n", "Finished with status 0"]),
        # Only that every part works and tidies up. tests/performance.py looks at the numbers.
        tools("bench", ["bench 2", "bench 0", "bench 2 3", "ls -l /home"], [r"calculate \d+ .*(\n(copy|system-call|memory|pipe|talk|start|write|read|files) \d+ \S+/s){9}\nsh> bench 0\n", r"(?s)(usage: bench \[TICKS\].*){2}"], never=[r"\.bench", r"\nbench: "],
              disk=with_programs(4, [("/home", None)])),
        # A disk from somebody else, who switched on whatever they like. The kernel cannot check a script, so neither
        # a name nor the launcher starts one. A strange description hides no other add-on.
        tools("addons-hostile", ["addons", "dir", "/addons/dir/dir", "mytool", "cd /addons/dir", "./dir", "cat /home/note"],
              [r"sh> addons\n(o.*\n)*on   dir              lists a folder\non   odd +\non   long             a{160}\noff  last             still shown\nsh> ", r"sh> dir\nsh: dir: not from this build", r"dir/dir\nsh: /addons/dir/dir: not from this build",
               r"sh> mytool\nsh: mytool: not from this build", r"sh> \./dir\nsh: \./dir: not from this build", r"cat /home/note\nprecious\n"], never=["a script ran", r"\naddons: "],
              disk=with_programs(8, [("/home", None), ("/home/note", b"precious\n"), ("/bin/mytool", SCRIPT), ("/addons/dir", None), ("/addons/dir/dir", SCRIPT), ("/addons/dir/about", b"lists a folder\n"),
                                     ("/addons/odd", None), ("/addons/odd/odd", b"x"), ("/addons/odd/about", None), ("/addons/long", None), ("/addons/long/long", b"x"), ("/addons/long/about", b"a" * 2500000),
                                     ("/addons/last", None), ("/addons/last/last", b"x"), ("/addons/last/about", b"still shown\n"), ("/addons/on", b"dir\nodd\nlong\n;rm -r home\n../home\n\0\xff\n")])),
        # Switched off, it is not found by its name; its path still works. Removed, it is gone.
        tools("addons", ["addons", "lamps 5", b"q\r", "addons off lamps", "lamps 5", "/addons/lamps/lamps 5", b"q\r", "addons", "addons on lamps", "lamps 5", b"q\r", "addons remove lantern", "lantern",
                         "cp /bin/calc /addons/lamps/lamps", "lamps", "cp /bin/calc /addons/on", "lamps 5"],
              [r"sh> addons\non   lamps            nine lamps.*\non   lantern          find", r"(?s)sh> lamps 5\nLAMPS.*sh> addons off lamps\nsh> lamps 5\nsh: lamps: no such program\n.*/lamps 5\nLAMPS",
               r"addons\noff  lamps ", r"addons on lamps\nsh> lamps 5\nLAMPS", r"addons remove lantern\nsh> lantern\nsh: lantern: no such program", r"sh> lamps\nsh: lamps: not from this build", r"calc /addons/on\nsh> lamps 5\nsh: lamps: no such program"]),
        tools("shell", ["/home/s.sh 'one two' x", "echo $?", "source /home/s2.sh", "pwd", "cat < /home/s2.sh > /copy", "/home/wait.sh", CTRL_C, "echo 'a | b' \"> c\" \\; d", "spin; echo not here", CTRL_C,
                        "sleep 0 &", "sleep 1", "sh 'ls /home; pwd'", "!7", "history", "echo 'open", "cat < /copy < /copy", "sh /home/self.sh", "ls | cat | cat | cat | cat | wc", "/limit.sh", "/home/wait.sh | cat", CTRL_C],
              [r"\nscript one two of 2\n42\n", r"\nsh: /home/s.sh: status 7|\nsh: probe: status 7\n(?s:.*)echo \$\?\n7\n", r"sh> pwd\n/home\n", r"sh> /home/wait\.sh\n\^C\nsh: /home/wait\.sh: killed\nsh> ", r"\na \| b > c ; d\n", r"spin; echo not here\n\^C\nsh: spin: killed\nsh> ",
               r"\[pid \d+\] started(?s:.*)\[pid \d+\] ended", r"answer\nhi\ns.sh\ns2.sh\nself.sh\nwait.sh\n/home\n", r"!7\necho 'a \| b' .*\na \| b > c ; d\n", r"  12  echo 'a", "a quote is not closed", "two files for the same purpose", "too many programs running", r"limit\.sh\n1 1 256\nsh: echo: name or argument too long\n",
               r"wc\n1?\d \d+ \d+\n"],
              disk=with_programs(1, [("/home", None), ("/home/s.sh", script), ("/home/s2.sh", b"cd /home\n"), ("/home/wait.sh", b"spin\necho not here\n"), ("/home/self.sh", b"sh /home/self.sh\n"),
                                       ("/limit.sh", b"echo %s | wc\necho %s\n" % (b"y" * 255, b"y" * 256))]),
              after=storage_scenarios.holds("/copy", b"cd /home\n")),
        tools("edit-and-games", ["edit /bin", "edit /text", b"a\r", b"first line\r", b"second\r", b".\r", b"s 1 first 'the 1st'\r", b"q\r", b"w\r", b"q\r", "cat /text", "edit /text", b"d 1\r", CTRL_C, "wc /text",
                                 "lantern 5", b"eess l\r", b"q\r", "lamps 5", b"1 2 n\r", b"\x04"],
              ["wrong kind of file", r"cat /text\nthe 1st line\nsecond\n", "changes that are not saved", r"Saved 2 lines, 20 bytes", "sh: edit: killed", r"\n2 4 20 /text\n", "A crystal hums 22 steps away", "You climb out with 0 of 3",
               "1 changes 1 6\n2 changes 2 8"], after=storage_scenarios.holds("/text", b"the 1st line\nsecond\n")),
        tools("memory", never=(), lines=["tooltest", "tooltest all-memory"] + [f"tooltest {how}" for how in ("over", "twice", "after")] + ["cat /big | sort", "cat /big | tail -1", "sort /half | tail -1"],
              want=["library passed", "memory passed", "past the end of a block; stopping\nsh: tooltest: status 90", "freed twice; stopping", "freed memory was changed; stopping",
               "sort: input: not enough memory", r"tail -1\n0999999\n(?s:.*)tail -1\n0099999\n"],
              disk=with_programs(8, [("/big", b"".join(b"%07d\n" % (i % 1000000) for i in range(600_000, 1_000_000))), ("/half", b"".join(b"%07d\n" % (i * 7919 % 100_000) for i in range(100_000)))])),
        tools("full-disk", ["cp /fill /old", "cp /fill /new", "cat /fill > /out", "cat /old", "rm /out", "ls /", "edit /old", b"r 1 changed\r", b"w\r", b"q\r", "cat /old"],
              ["cp: /old: the disk is full", "cp: /new: the disk is full", r"> /out\nsh: cat: status 1", r"cat /old\nkeep me\n", r"ls /\naddons/\napps/\nbin/\nfill\nold\n", r"cat /old\nchanged\n"],
              disk=full, after=leaves({"/fill": bytes(280_000), "/old": b"changed\n"})),
        tools("read-only", ["mkdir /x", "echo a > /x", "cp /note /x", "rm /note", "mv /note /x", "cat /note", "edit /note", b"d 1\r", b"w\r", b"q!\r"],
              ["mkdir: /x: damaged or read-only", "sh: /x: damaged or read-only", "cp: /note: damaged or read-only", "rm: /note: damaged", "mv: /note: damaged", r"cat /note\ntext\n", "NOT saved"],
              disk=with_programs(1, [("/note", b"text\n")]), read_only=True, after=storage_scenarios.holds("/note", b"text\n")),
        tools("killed", ["cat /big > /copy", CTRL_C, "cp -r /bin /bin2", CTRL_C, "rm -r /bin2", "sort < /big", CTRL_C, "find /; find /", CTRL_C, "ls /bin/calc"],
              [r"ls /bin/calc\n/bin/calc\n"], disk=with_programs(8, [("/big", b"0123456789abcdef\n" * 60_000)])),
    ]

