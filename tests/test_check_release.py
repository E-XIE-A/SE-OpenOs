"""tools/check_release.py: a good release passes, and every kind of bad one is noticed."""
import hashlib
import json
from pathlib import Path
import re
import stat
import sys
from zipfile import ZipFile, ZipInfo

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import check_release  # noqa: E402
import manifest  # noqa: E402
import sign  # noqa: E402
import version  # noqa: E402

TOP = "SE-OpenOS-Engineering-Lab-9.9/"
KERNEL = b"\x7fELF trusted key: [] kernel\nBuild: alpha-9.9\n"
LABELS = {name: re.sub(pattern, r"\g<1>9.9", (ROOT / name).read_text(encoding="utf-8")).encode() for name, pattern, _ in version.LABELS}


def files():
    lab = {name: b"text\n" for name in check_release.papers("9.9")}
    lab.update(LABELS)
    lab.update({"VERSION": b"9.9\n", "kernel/kernel.elf": KERNEL,
                "TEST-RESULTS/ALPHA-9.9/pytest.txt": b"....\n12 passed, 1 skipped in 3s\n",
                "TEST-RESULTS/ALPHA-9.9/kernel/summary.json": json.dumps({"version": "9.9", "results": [{"name": "a", "passed": True}]}).encode()})
    return lab


def release(folder, lab=None, page=None, phone=None, extra=lambda zf: None, listed=None):
    """Three ZIPs like the ones from release-build.py. Whatever is given differs from a good release."""
    lab = files() if lab is None else lab
    listed = {n: hashlib.sha256(lab[n]).hexdigest() for n in ("VERSION", "kernel/kernel.elf") if n in lab} if listed is None else listed
    folder.mkdir(exist_ok=True)
    whole = {TOP + n: d for n, d in lab.items()} | {TOP + manifest.NAME: json.dumps({"format": 1, "version": "9.9", "files": listed}).encode()}
    for name, content in ((f"{TOP[:-1]}.zip", whole), ("SE-OpenOS-Mobile-Install-Ready-9.9.zip", page or {n.removeprefix("install-site/"): d for n, d in LABELS.items() if n.startswith("install-site/")}),
                          ("SE-OpenOS-9.9.utm.zip", phone or {"SE-OpenOS.utm/Data/kernel.elf": KERNEL, "SE-OpenOS.utm/Data/disk.img": b""})):
        with ZipFile(folder / name, "w") as zf:
            for entry, data in content.items():
                zf.writestr(entry, data)
            if name.startswith("SE-OpenOS-Engineering"):
                extra(zf)
        (folder / (name + ".sha256")).write_text(f"{hashlib.sha256((folder / name).read_bytes()).hexdigest()}  {name}\n")
    return folder


def problems(folder):
    return [p for _, found in check_release.check(folder) for p in found]


def test_a_good_release_passes(tmp_path):
    assert problems(release(tmp_path / "r")) == []


@pytest.mark.parametrize("change,expected", [
    ({"RELEASE-NOTES-ALPHA-9.9.md": None}, "missing: RELEASE-NOTES"),
    ({"SECURITY-REVIEW-ALPHA-9.9.md": None}, "missing: SECURITY-REVIEW"),
    ({"LICENSE": None}, "missing: LICENSE"),
    ({"RELEASE-NOTES-ALPHA-9.9.md": b"## Tests\n@@RESULTS@@\n"}, "not finished"),
    ({"VERSION": b"9.8\n"}, "VERSION: not the version"),
    ({"kernel/kernel.elf": b"\x7fELF trusted key: [ab] kernel"}, "trusts no signing key"),
    ({"simulator.py": LABELS["simulator.py"].replace(b"9.9", b"9.8")}, "labels do not agree"), ({"kernel/kernel.elf": KERNEL.replace(b"9.9", b"9.8")}, "labels do not agree"),
    ({"safety-lab.html": None}, "labels do not agree"),
    ({"TEST-RESULTS/ALPHA-9.9/kernel/summary.json": b"{}"}, "cannot be read"), ({"TEST-RESULTS/ALPHA-9.9/kernel/summary.json": b"[" * 100_000}, "cannot be read"),
    ({"TEST-RESULTS/ALPHA-9.9/pytest.txt": b"1 failed, 11 passed in 3s\n"}, "Python tests are not a pass"),
    ({"TEST-RESULTS/ALPHA-9.9/kernel/summary.json": b'{"version": "9.9", "results": [{"name": "boom", "passed": false}]}'}, "boom"),
    ({"TEST-RESULTS/ALPHA-9.9/kernel/summary.json": b'{"version": "9.8", "results": [{"name": "a", "passed": true}]}'}, "not a pass of this version"),
    ({"TEST-RESULTS/ALPHA-9.9/kernel/summary.json": b'{"version": "9.9", "results": []}'}, "not a pass of this version"),
    ({"notes.txt": f"{sign.KEY_HEADER}\n{'ab' * 32}\n".encode()}, "holds a private key"),
    ({"keys/mine": b"x"}, "does not belong"), ({"my.key": b"x"}, "does not belong"), ({"kernel/main.o": b"x"}, "does not belong"), ({"disk.img": b"x"}, "does not belong"),
    ({".git/config": b"x"}, "does not belong"), ({"install-site/app.js": b"2"}, "its files differ"),
])
def test_a_wrong_project_folder_is_noticed(tmp_path, change, expected):
    lab = {n: d for n, d in (files() | change).items() if d is not None}
    assert any(expected in p for p in problems(release(tmp_path / "r", lab)))


def test_wrong_files_next_to_it_are_noticed(tmp_path):
    good = release(tmp_path / "good")
    assert "its kernel differs" in problems(release(tmp_path / "a", phone={"SE-OpenOS.utm/Data/kernel.elf": b"other"}))
    assert "its files differ" in problems(release(tmp_path / "b", page={"index.html": b"<p>"}))
    assert any("not as the checksum list says" in p for p in problems(release(tmp_path / "c", listed={"VERSION": "0" * 64, "kernel/kernel.elf": "0" * 64})))
    lab = good / f"{TOP[:-1]}.zip"
    note = Path(str(lab) + ".sha256")
    right = note.read_text()
    note.write_text("0" * 64 + f"  {lab.name}\n")
    assert problems(good) == [f"{lab.name}: the checksum is wrong"]
    note.write_text(right.replace(lab.name, "other.zip"))
    assert problems(good) == [f"{note.name}: does not name {lab.name}"]
    note.unlink()
    assert problems(good) == [f"{lab.name}: its .sha256 file is missing"]
    (good / "SE-OpenOS-9.9.utm.zip").unlink()
    assert problems(good) == ["SE-OpenOS-9.9.utm.zip: missing"]
    assert "expected one" in problems(tmp_path)[0]


@pytest.mark.parametrize("name", ["../outside", "/etc/x", TOP + "../../x", "C:/x", "elsewhere/x",
    pytest.param(TOP + "a\\b", marks=pytest.mark.skipif(sys.platform == "win32", reason="Python for Windows reads and writes this as a folder"))])
def test_nothing_is_unpacked_from_a_zip_that_leaves_its_folder(tmp_path, monkeypatch, name):
    folder = release(tmp_path / "r", extra=lambda zf: zf.writestr(name, b"x"))
    monkeypatch.setattr(ZipFile, "extractall", lambda *a, **k: pytest.fail("it was unpacked"))
    assert any("outside its folder" in p for p in problems(folder))


def test_no_program_from_the_zip_is_started(tmp_path):
    """Whoever checks a download does not trust it yet."""
    mark = tmp_path / "it-ran"
    evil = f"open({str(mark)!r}, 'w').close()\n".encode()
    lab = files() | {name: evil for name in ("tools/version.py", "tools/manifest.py", "tools/sign.py", "tests/run_kernel_qemu.py", "release-build.py", "sitecustomize.py", "conftest.py")}
    lab["kernel/Makefile"] = f"all clean:\n\ttouch {mark}\n".encode()
    assert problems(release(tmp_path / "r", lab)) == [] and not mark.exists()


@pytest.mark.parametrize("name", ["kernel/KERNEL.elf", "kernel/kernel.elf.", "kernel/kernel.elf ", "Kernel./kernel.elf"])
def test_names_that_are_the_same_on_windows_are_noticed(tmp_path, name):
    assert any("twice" in p for p in problems(release(tmp_path / "r", extra=lambda zf: zf.writestr(TOP + name, b"x"))))


def test_too_much_is_refused_before_it_is_read(tmp_path, monkeypatch):
    folder = release(tmp_path / "r")
    monkeypatch.setattr(check_release, "ENTRIES", 5)
    assert any("too many files" in p for p in problems(folder))
    with open(folder / "SE-OpenOS-9.9.utm.zip", "r+b") as f:
        f.truncate(check_release.MOST + 1)                  # takes no room on the drive
    monkeypatch.setattr(Path, "read_bytes", lambda path: pytest.fail("it was read"))
    assert problems(folder) == ["SE-OpenOS-9.9.utm.zip: far too large"]


def test_the_last_line_says_what_was_left_out(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(sys, "argv", ["check_release.py", str(release(tmp_path / "r"))])
    assert check_release.main() == 0
    assert capsys.readouterr().out.splitlines()[-1] == "RELEASE: PASS (not built again, not started)"


def test_links_twins_and_damage_are_noticed(tmp_path):
    link = ZipInfo(TOP + "link")
    link.external_attr = (stat.S_IFLNK | 0o777) << 16
    assert any("is a link" in p for p in problems(release(tmp_path / "a", extra=lambda zf: zf.writestr(link, "/etc/passwd"))))
    with pytest.warns(UserWarning):
        assert any("twice" in p for p in problems(release(tmp_path / "b", extra=lambda zf: zf.writestr(TOP + "VERSION", b"9.9\n"))))
    folder = release(tmp_path / "c")
    lab = folder / f"{TOP[:-1]}.zip"
    data = bytearray(lab.read_bytes())
    data[data.index(KERNEL)] ^= 1
    lab.write_bytes(data)
    Path(str(lab) + ".sha256").write_text(f"{hashlib.sha256(data).hexdigest()}  {lab.name}\n")
    assert any("damaged" in p for p in problems(folder))
    lab.write_bytes(b"not a zip")
    Path(str(lab) + ".sha256").write_text(f"{hashlib.sha256(b'not a zip').hexdigest()}  {lab.name}\n")
    assert len(problems(folder)) == 1
