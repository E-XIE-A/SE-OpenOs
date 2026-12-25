"""Comparison with an earlier run, and the report: one HTML file that needs nothing else."""
from __future__ import annotations
import re
from html import escape
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# prefix: (unit, note above, fail above, smallest difference that counts). None = never fails.
# Guest times come from exact timing, where they repeat to about 0.1 percent on any host, however busy.
# Some contain waiting for a clock tick or the disk, so they get more room. Host times prove little: they only give a note.
RULES = [
    ("time: boot", "µs", 1.5, 4.0, 20000),
    ("time: 20 pipes", "µs", 1.4, 2.0, 50000),
    ("time: selftest", "µs", 1.15, 1.5, 200000),
    ("time: ", "µs", 1.05, 1.25, 1000),
    ("desktop: ", "µs", 1.5, 3.0, 50000),               # with a real disk, whose answers come in host time
    ("size: pages_total", "pages", 1.0, None, 1),
    ("size: pages_used", "pages", 1.1, 2.0, 16),
    ("size: kernel_kib", "KiB", 1.1, 2.0, 64),
    ("size: ", "bytes", 1.1, 2.0, 65536),
    ("wall: ", "s", 3.0, None, 1.0),
]


def compare(old: dict, new: dict) -> list[dict]:
    """Verdict for each number: same, better, note, fail or new."""
    changes = []
    grown = new.get("count: self-tests", 0) != old.get("count: self-tests", 0)
    for name, value in new.items():
        before = old.get(name)
        if before is None or name.startswith("count: "):
            if before != value:
                changes.append(dict(name=name, old=before, new=value, verdict="new" if before is None else "note", text="" if before is None else "changed"))
            continue
        _, _, warn, fail, floor = next(rule for rule in RULES if name.startswith(rule[0]))
        ratio = value / before if before else (1.0 if value == before else float("inf"))
        if abs(value - before) < floor or 1 / warn <= ratio <= warn:
            verdict = "same"
        elif ratio < 1:
            verdict = "better"
        else:
            verdict = "fail" if fail and ratio > fail else "note"
        text = f"{ratio - 1:+.1%}" if before else "from nothing"
        if name == "time: selftest" and grown and verdict == "fail":
            verdict, text = "note", text + ", other self-tests"
        changes.append(dict(name=name, old=before, new=value, verdict=verdict, text=text))
    for name in old.keys() - new.keys():
        changes.append(dict(name=name, old=old[name], new=None, verdict="note", text="no longer measured"))
    return changes


def colours() -> dict:
    """The colours of the system's own desktop."""
    text = (ROOT / "kernel" / "theme.h").read_text(encoding="utf-8")
    return {name.lower(): f"#{value}" for name, value in re.findall(r"#define C_(\w+) +0x([0-9a-f]{6})u", text)}


STYLE = """
:root{color-scheme:dark}*{box-sizing:border-box}
body{margin:0;background:DESK;color:TEXT;font:14px/1.6 ui-monospace,"Cascadia Mono",Consolas,Menlo,monospace}
header{display:flex;flex-wrap:wrap;gap:4px 24px;align-items:center;padding:10px 24px;background:PANEL;border-bottom:1px solid EDGE}
header i{width:14px;height:14px;border:2px solid ACCENT;border-right-color:transparent}
header b{font-weight:400;color:BRIGHT}header span{color:DIM}header .state{margin-left:auto}
main{display:grid;gap:24px;padding:24px;max-width:1280px;margin:auto}
section{background:PANEL;border:1px solid EDGE;border-radius:4px;min-width:0}
h2{margin:0;padding:8px 16px;font-size:14px;font-weight:400;color:DIM;border-bottom:1px solid EDGE}
.wrap{overflow-x:auto;padding:8px 16px 14px}
dl{display:flex;flex-wrap:wrap;gap:16px 48px;margin:0;padding:14px 16px}dt{color:DIM}dd{margin:0;font-size:26px;line-height:1.3;color:BRIGHT}
table{border-collapse:collapse;width:100%}th{font-weight:400;color:DIM;text-align:left}
th,td{padding:3px 20px 3px 0;vertical-align:top}td.n,th.n{text-align:right;white-space:nowrap;font-variant-numeric:tabular-nums}
td:first-child{white-space:nowrap}tr+tr td{border-top:1px solid EDGE}
.bright{color:BRIGHT}.dim{color:DIM}.fail{color:ALERT}.note{color:ACCENT}p{margin:0;padding:12px 16px}
code{color:ACCENT}
"""


def number(value) -> str:
    return "–" if value is None else f"{value:,}".replace(",", " ")


def html(r: dict) -> str:
    theme = colours()
    style = re.sub(r"\b(DESK|PANEL|EDGE|BRIGHT|TEXT|DIM|ACCENT|ALERT)\b", lambda m: theme[m[1].lower()], STYLE)
    worse = sum(c["verdict"] == "fail" for c in r["changes"])
    good = not r["failed"] and not worse and r["cases"]
    left = len(r["skipped"]) + len(r.get("unchecked", ()))
    state = f"{r['failed']} failed, {worse} got worse" if not good else f"{r['passed']} passed, {left} not checked" if left else "all passed"
    e = lambda v: escape(str(v))  # noqa: E731
    out = [f'<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width">'
           f'<title>Virtual lab: {e(state)}</title><style>{style}</style>'
           f'<header><i></i><b>SE OpenOS</b><span>virtual lab, alpha {e(r["version"])}</span><span>{e(r["date"])}</span>'
           f'<span class="state {"bright" if good else "fail"}">{e(state)}</span></header><main>']
    tiles = [("cases passed", f"{r['passed']} / {len(r['cases'])}"), ("machine starts", r["boots"]), ("disk images checked", r["images"]),
             ("minutes", r["minutes"]), ("not run", len(r["skipped"]))]
    out.append("<section><h2>run</h2><dl>" + "".join(f"<div><dt>{e(k)}</dt><dd>{e(v)}</dd></div>" for k, v in tiles) + "</dl></section>")

    failures = [c for c in r["cases"] if not c["passed"]]
    if failures:
        rows = "".join(f'<tr><td class="fail">{e(c["name"])}</td><td>{"<br>".join(e(p) for p in c["problems"][:8])}'
                       f'<br><code>python3 lab/run.py --case {e(c["name"])}</code></td></tr>' for c in failures)
        out.append(f'<section><h2>failures</h2><div class="wrap"><table>{rows}</table></div></section>')

    if r["metrics"]:
        old = r["compared_with"]
        by_name = {c["name"]: c for c in r["changes"]}
        rows = ""
        for name, value in r["metrics"].items():
            c = by_name.get(name, {})
            unit = next((rule[1] for rule in RULES if name.startswith(rule[0])), "")
            verdict = c.get("verdict", "")
            limit = next((f"{rule[3]:g}×" if rule[3] else "–" for rule in RULES if name.startswith(rule[0])), "–")
            label = {"fail": "worse", "note": "look", "better": "better", "same": "same", "new": "new"}.get(verdict, "")
            rows += f'<tr><td>{e(name.replace("_", " "))}</td><td class="n bright">{number(value)} <span class="dim">{e(unit)}</span></td>' \
                    f'<td class="n">{number(c.get("old"))}</td><td class="n">{e(c.get("text", ""))}</td>' \
                    f'<td class="{"fail" if verdict == "fail" else "note" if verdict == "note" else "dim"}">{label}</td><td class="n dim">{limit}</td></tr>'
        text = f"compared with alpha {e(old['version'])} of {e(old['date'])}" if old else "nothing to compare with yet"
        out.append(f'<section><h2>measurements, {text}</h2><div class="wrap"><table><tr><th>what<th class="n">now<th class="n">before'
                   f'<th class="n">change<th>verdict<th class="n">fails above</tr>{rows}</table></div>'
                   f'<p class="dim">Times are guest time counted in instructions, so a busy host does not change them. '
                   f'"wall" is host time and never fails a run.</p></section>')

    rows = "".join(f'<tr><td class="{"bright" if c["passed"] else "fail"}">{e(c["name"])}</td><td class="{"dim" if c["passed"] else "fail"}">'
                   f'{"fail" if not c["passed"] else "not checked" if c.get("skipped") else "pass"}</td><td class="n">{c["seconds"]:.1f} s</td>'
                   f'<td>{e("; ".join(filter(None, (c.get("skipped"), c["details"]))))}</td></tr>' for c in r["cases"])
    out.append(f'<section><h2>cases</h2><div class="wrap"><table><tr><th>case<th>result<th class="n">time<th>what happened</tr>{rows}</table></div></section>')
    if r["skipped"]:
        out.append(f'<section><h2>not run, out of time</h2><p>{e(", ".join(r["skipped"]))}</p></section>')
    out.append(f'<section><h2>machine</h2><p class="dim">{e(r["host"])}, load {e(r["load"])}. {e(r["qemu"])}. Kernel {e(r["kernel"])}. '
               f'Seed {e(r["seed"])}. This is a generic QEMU machine, not iPhone hardware.</p></section></main></html>\n')
    return "\n".join(out)
