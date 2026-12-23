"""Plant one bug at a time in a temporary copy of the programs, the library or the developer kit; the tests must catch each one.

Needs what the tests need: gcc, clang, lld, make and QEMU. Run: python3 tests/tool_planted_bugs.py [WORDS OF A NAME OR FILE ...]
PART=1/2 runs every second bug.
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LIB, BIN, SH = "kernel/user/lib/tool_", "kernel/user/bin/", "kernel/user/sh.c"
# Name, file, text, replacement, and who must notice: words for "pytest -k" in tests/test_tools.py and test_sdk.py,
# or "qemu:SCENARIO" after building the kernel. With " | " between them, the second is asked if the first sees nothing.
BUGS = [
    ("allocation too small for the marker", LIB + "heap.h", "want + TOOL_MARK_MIN + 15", "want + 15", "damage"),
    ("double free accepted", LIB + "heap.h", 'if (b->want == TOOL_IS_FREE) tool_heap_stop("freed twice");', "", "damage"),
    ("header not checked", LIB + "heap.h", "if (b->check != tool_block_sum(b))", "if (0 && b)", "damage"),
    ("write past the end not noticed", LIB + "heap.h", "if (body[i] != TOOL_MARK)", "if (0 && body)", "damage"),
    ("write after free not noticed", LIB + "heap.h", "if (body[i] != TOOL_FREED)", "if (0 && body)", "damage"),
    ("wild pointer accepted", LIB + "heap.h", 'if (!a || at % 16) tool_heap_stop("not a pointer from tool_alloc");', "", "damage"),
    ("free areas never returned", LIB + "heap.h", "if (a->next || a->last || a->pages > TOOL_AREA_PAGES) {", "if (0) {", "library or damage"),
    ("neighbour not told about a new size", LIB + "heap.h", "        tool_resize_before(rest);\n", "", "library or damage"),
    ("size calculation overflows", LIB + "heap.h", "if (want > SIZE_MAX / 2) return NULL;", "", "damage"),
    ("resize copies too much", LIB + "heap.h", "old < want ? old : want", "old", "library"),
    ("resize loses the old block on failure", LIB + "heap.h", "    if (!q) return NULL;\n    tool_move", "    if (!q) { tool_free(p); return NULL; }\n    tool_move", "memory_runs_out or library"),
    ("smallest number printed wrong", LIB + "fmt.h", "precision < 0 ? 1 :", "precision < 0 ? 0 :", "c_library"),
    ("formatting writes one too many", LIB + "fmt.h", "b->used + 1 < b->size", "b->used < b->size", "c_library"),
    ("zeros before the sign", LIB + "fmt.h", "size_t used = sign == 'x' ? 2 : sign ? 1 : 0;", "size_t used = 0;", "c_library"),
    ("number overflow accepted", LIB + "str.h", "__builtin_mul_overflow(v, 10, &v)", "((v *= 10), 0)", "c_library"),
    ("overlapping move", LIB + "str.h", "if ((uintptr_t)d <= (uintptr_t)s)", "if (1)", "test_edit"),
    ("backslash in quotes lost", LIB + "args.h", "*word == '\"' || *word == '\\\\' ? part", "*word == '\"' ? part", "c_library"),
    ("two dots go below the top", LIB + "path.h", "while (n && out[--n] != '/')", "while (out[--n] != '/')", "c_library or python"),
    ("path one too long", LIB + "path.h", "len + 1 >= PATH_MAX - n", "len + 1 > PATH_MAX - n + 1", "c_library"),
    ("repeat needs at least one", LIB + "match.h", "if (now[k] && p->part[k].repeat) now[k + 1] = true;", "(void)0;", "c_library"),
    ("set of characters not inverted", LIB + "match.h", "not && i < 4", "0 && not", "c_library"),
    ("sorting mixes equal items", LIB + "sort.h", "context) <= 0)", "context) < 0)", "c_library"),
    ("read error taken for the end", LIB + "io.h", "r->end = true; r->error = n;", "r->end = true;", "failures and (cat or wc or cp)"),
    ("write error ignored", LIB + "io.h", "if (n > 0) done += (size_t)n; else w->error = n ? n : E_IO;", "if (n > 0) done += (size_t)n; else break;", "failures and (cat or wc or cp)"),
    ("line longer than the buffer cut", LIB + "line.h", "while (!t->ended && tool_fill_reader(r)) {", "if (tool_fill_reader(r)) {", "test_sort or test_head_and_tail or test_edit"),
    ("walking skips an entry after a deletion", LIB + "walk.h", "if (next == TOOL_WALK_GONE) i--;", "", "test_rm"),
    ("ls: reading after a failure", BIN + "ls.c", "    tool_free(all);\n", "", "test_ls"),
    ("cp: temporary file stays", BIN + "copy.h", "    if (rc) sys_remove(temp);\n", "", "test_cp_to_a_full_disk"),
    ("cp: writes straight into the target", BIN + "copy.h", "if (!tool_path_temp(temp, to)) return E_LIMIT;", "tool_copy(temp, sizeof temp, to);", "test_cp or (failures and cp)"),
    ("cp: file onto itself", BIN + "copy.h", "x.id == y.id", "0", "test_cp"),
    ("cp: directory into itself", BIN + "copy.h", "    return tool_starts(path, dir) &&", "    return 0 && tool_starts(path, dir) &&", "test_cp"),
    ("cp: handle left open", BIN + "copy.h", "if (out < 0) { sys_close(in); return out; }", "if (out < 0) return out;", "test_cp or (failures and cp)"),
    ("cp: failed write not noticed", BIN + "copy.h", "{ rc = n ? n : E_IO; break; }", "break;", "test_cp_to_a_full_disk or (failures and cp)"),
    ("rm: the whole disk", BIN + "rm.c", 'if (same(path, "/")) {', "if (0) {", "test_rm"),
    ("mkdir: parents not made", BIN + "mkdir.c", "if (c && c != '/') continue;", "if (c) continue;", "test_rm_and_mkdir"),
    ("head: one line too many", BIN + "head.c", "while (left && r->at < r->have)", "while (r->at < r->have)", "test_head"),
    ("tail: last line without an end", BIN + "tail.c", "ends + (t->at[t->n - 1] != '\\n') > lines", "ends > lines", "test_head_and_tail"),
    ("grep: found is always reported", BIN + "grep.c", "found ? 0 : 1", "0", "test_grep"),
    ("sort: numbers by their text", BIN + "sort.c", "x[0].n != x[1].n ?", "0 ?", "test_sort"),
    ("sort: part of the input is enough", BIN + "sort.c", "if (status) { }", "if (0) { }", "test_sort"),
    ("uniq: last group missing", BIN + "uniq.c", "    show(&t[!now], times);\n    return rc;", "    return rc;", "test_sort_and_uniq"),
    ("hexdump: limit ignored", BIN + "hexdump.c", "at + (uint64_t)n < limit && ", "", "test_hexdump"),
    ("calc: sum too large", BIN + "calc.c", "over = __builtin_add_overflow(a, b, &v)", "v = (int64_t)((uint64_t)a + (uint64_t)b)", "test_calc"),
    ("calc: smallest number by minus one", BIN + "calc.c", "if (a == INT64_MIN && b == -1) { over = op == '/'; break; }", "", "test_calc"),
    ("calc: powers from the left", BIN + "calc.c", "v = power(v, signs());", "v = power(v, number());", "test_calc"),
    ("calc: no depth limit", BIN + "calc.c", "if (++depth > DEEPEST)", "if (++depth > 1000)", "test_calc"),
    ("calc: shift loses bits", BIN + "calc.c", "over = v >> b != a;", "", "test_calc"),
    ("edit: ends without a warning", BIN + "edit.c", "if (!changed || more) return false;", "return false;", "test_edit"),
    ("edit: saves after a failed write", BIN + "edit.c", "rc = w.error ? w.error : sys_rename(temp, file);", "rc = sys_rename(temp, file);", "failures and edit"),
    ("edit: line leaked", BIN + "edit.c", "for (size_t i = from; i < to; i++) tool_free(rows[i].at);", "", "test_edit"),
    ("edit: line number unchecked", BIN + "edit.c", "if (!a || b > count || b < a) goto range;", "if (!a || b < a) goto range;", "test_edit"),
    ("addons: off switches on", BIN + "addons.c", 'if (on) tool_fprintf(&w, "%s\\n", name);', 'if (on || !on) tool_fprintf(&w, "%s\\n", name);', "addons"),
    ("addons: a longer name counts too", "kernel/user/lib/tool_addon.h", "n == tool_len(name) && !tool_compare_bytes(one, name, n)", "n >= tool_len(name) && !tool_compare_bytes(one, name, tool_len(name))", "addons"),
    ("addons: list lost on a full disk", BIN + "addons.c", "if (!tool_flush(&w)) rc = w.error;", "tool_flush(&w);", "addons"),
    ("lantern: too little oil", BIN + "lantern.c", "oil = best + best / 2 + 15;", "oil = best / 2;", "test_every_game"),
    ("lamps: a room without a solution", BIN + "lamps.c", "lit = press_all(1 + game_random((1u << LAMPS) - 1));", "lit = 1 + game_random((1u << LAMPS) - 1);", "test_every_game"),
    ("shell: && ignores the status", SH, "(op == 'a' && last_status)", "(op == 'a' && 0)", "test_shell"),
    ("shell: value of $1 not quoted", SH, "else if (*word && !tool_quote(out, size, word)) return false;", "else if (*word && !tool_append(out, size, word)) return false;", "test_shell"),
    ("shell: >> empties the file", SH, "(t->append ? OPEN_APPEND : OPEN_TRUNCATE)", "OPEN_TRUNCATE", "test_shell"),
    ("shell: file handle left open", SH, "        if (file_out >= 0) sys_close(file_out);\n", "", "test_shell"),
    ("shell: input file is emptied", SH, 'return syntax(": > would empty the file before < reads it");', "(void)0;", "test_shell"),
    ("shell: options taken for paths", SH, "else if (r && options && word[0] == '-' && word[1]) {", "else if (r && options && word[0] == '-' && !word[1]) {", "test_shell"),
    ("shell: cd to a file", SH, 'if (!tool_is_directory(path) && !same(path, "/"))', "if (0)", "test_shell"),
    ("shell: cut line is run", SH, "if (n == size) { out[0] = '\\0'; return -1; }", "if (n == size) n--;", "test_shell"),
    ("shell: script goes on after a kill", SH, "if (ended == STATUS_KILLED && rc >= 0) stopped = true;", "", "test_shell"),
    ("shell: directory not passed on", SH, '(tool_append(text, sizeof text, "-C ")', '1 || (tool_append(text, sizeof text, "-C ")', "test_shell"),
    ("shell: a file that runs itself", SH, "depth < MAX_DEPTH ?", "1 ?", "test_shell"),
    ("shell: script leaked", SH, "    params = before;\n    tool_text_free(&all);", "    params = before;", "test_shell"),
    ("shell: Ctrl+C does not stop a script", SH, 'if (tool_compare_bytes(head, "\\177ELF", 4)) return run_file', 'sys_foreground(0);\n        if (tool_compare_bytes(head, "\\177ELF", 4)) return run_file', "qemu:tools-shell"),
    ("shell: pipe end kept with a file", SH, "        if (ends[1] >= 0) sys_close(ends[1]);\n", "        if (ends[1] >= 0 && !t->in[0]) sys_close(ends[1]);\n", "test_shell | qemu:tools-"),
    ("heap returns nothing to the kernel", LIB + "heap.h", "if (sys_unmap((int64_t)(uintptr_t)a, a->pages))", "if (0)", "qemu:tools-memory"),
    ("date: 2100 is taken for a leap year", BIN + "date.c", "(year % 4 == 0 && year % 100 != 0) || year % 400 == 0", "year % 4 == 0", "date"),
    ("date: the week starts on the wrong day", BIN + "date.c", "day % 7 * 3", "(day + 1) % 7 * 3", "date"),
    ("sdk: a call without a description", "sdk/make_syscalls.py", "    if missing:\n", "    if False:\n", "out_of_date"),
    ("sdk: numbers from one", "sdk/make_syscalls.py", "in enumerate(calls(text)):", "in enumerate(calls(text), 1):", "up_to_date"),
    ("sdk: a new call in syscall.h", "kernel/syscall.h", "    SYS_COUNT\n", "    SYS_NEW,        /* new() */\n    SYS_COUNT\n", "up_to_date"),
    ("sefs: putdir over a file", "tools/sefs.py", "    elif image.inode(old)[0] != DIRECTORY:\n", "    elif False:\n", "new_disks"),
]


def notices(tree, who):
    """None, or what failed."""
    if who.startswith("qemu:"):
        made = subprocess.run(["make", "-C", str(tree / "kernel"), "all"], capture_output=True, text=True)
        if made.returncode:
            return "BUILD " + made.stderr[-300:]
        r = subprocess.run([sys.executable, str(tree / "tests" / "run_kernel_qemu.py"), "--only", who[5:]], capture_output=True, text=True)
        assert "SKIP" not in r.stdout, r.stdout
        return next((line.strip() for line in r.stdout.splitlines() if line.startswith("FAIL")), "?") if r.returncode else None
    r = subprocess.run([sys.executable, "-m", "pytest", "-xq", "-p", "no:cacheprovider", "tests/test_tools.py", "tests/test_sdk.py", "-k", f"({who}) and not qemu"],
                       capture_output=True, text=True, cwd=tree)
    assert r.returncode in (0, 1), r.stdout + r.stderr       # nothing chosen or a broken test is not "caught"
    if "DOES NOT COMPILE" in r.stdout:
        return "BUILD " + next((line for line in r.stdout.splitlines() if "error:" in line), "")
    return next((line[4:160] for line in r.stdout.splitlines() if line.startswith("E  ")), "?").strip() if r.returncode else None


def main():
    words = sys.argv[1:]
    part, parts = map(int, os.environ.get("PART", "1/1").split("/"))
    chosen = [b for b in BUGS if not words or any(w in f"{b[0]} {b[1]}" for w in words)][part - 1::parts]
    work = Path(tempfile.mkdtemp())
    missed = 0

    def copy():
        shutil.rmtree(work / "tree", ignore_errors=True)
        shutil.copytree(ROOT, work / "tree", ignore=shutil.ignore_patterns("TEST-RESULTS", "native-ios", ".git"))
        return work / "tree"
    # The unchanged programs must pass, or every bug would look caught.
    tree = copy()
    for who in sorted({each for b in chosen for each in b[4].split(" | ")}):
        if problem := notices(tree, who):
            raise SystemExit(f"the unchanged programs fail '{who}', so nothing below would mean anything: {problem}")
    for name, file, old, new, who in chosen:
        tree = copy()
        text = (tree / file).read_text()
        assert text.count(old) >= 1, (name, "the text is no longer there")
        (tree / file).write_text(text.replace(old, new, 1))
        problem = None
        for each in who.split(" | "):
            problem = problem or notices(tree, each)
        bad = not problem or problem.startswith("BUILD")
        missed += bad
        print(f"{'MISSED' if not problem else 'BUILD?' if bad else 'CAUGHT'} {name}" + (f" -> {problem}" if problem else ""), flush=True)
    shutil.rmtree(work, ignore_errors=True)
    print(f"missed {missed} of {len(chosen)}")
    return bool(missed)


if __name__ == "__main__":
    raise SystemExit(main())
