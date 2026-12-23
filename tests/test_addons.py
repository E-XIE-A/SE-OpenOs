"""Add-ons on the PC side: tools/addon.py, and what new and older disks get."""
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "tools")]
import addon  # noqa: E402
import new_disk  # noqa: E402
import sefs  # noqa: E402
import sign  # noqa: E402

OWN = ("lamps", "lantern")
PROGRAM = b"\x7fELF" + bytes(200)


@pytest.fixture
def image(tmp_path):
    path = tmp_path / "disk.img"
    new_disk.image(4).save(path)
    return path


def test_new_disk_has_the_two_games_switched_on():
    disk = new_disk.image(4)
    assert tuple(addon.installed(disk)) == OWN and tuple(addon.switched_on(disk)) == OWN and all(addon.installed(disk).values())
    assert new_disk.refresh(disk) == []


def test_refresh_respects_what_the_owner_did():
    disk = sefs.Image.create(4 << 20)
    disk.mkdir("/addons")
    disk.mkdir("/addons/lamps")
    disk.write("/addons/lamps/lamps", b"from an older build")
    disk.mkdir("/addons/mine")
    disk.write("/addons/mine/mine", PROGRAM)
    changed = new_disk.refresh(disk)
    assert "/addons/lamps/lamps" in changed and "/addons/lamps/about" in changed and not any("lantern" in path for path in changed)     # removed, so it stays away
    assert disk.read("/addons/mine/mine") == PROGRAM and not disk.lookup("/addons/on")[3] and disk.check()[0] == []


def test_games_in_bin_of_an_older_disk_still_start():
    disk = new_disk.image(4)
    disk.write("/bin/lamps", b"from an older build")
    assert new_disk.refresh(disk) == ["/bin/lamps"] and disk.read("/bin/lamps") == disk.read("/addons/lamps/lamps")
    assert not disk.lookup("/bin/lantern")[3]


def test_adding_one(image, tmp_path, capsys):
    program = tmp_path / "timer"
    program.write_bytes(PROGRAM)
    assert addon.main(["add", str(image), str(program), "--about", " counts down ", "--window"]) == 0
    assert "not signed" in capsys.readouterr().out
    disk = sefs.Image.load(image)
    assert disk.read("/addons/timer/timer") == PROGRAM and disk.read("/addons/timer/about") == b"counts down\nwindow\n"
    assert addon.switched_on(disk) == [*OWN, "timer"] and disk.check()[0] == []
    program.write_bytes(sign.sign(PROGRAM, bytes(32), "other", 8))                      # the same name again: replaced, not doubled
    assert addon.main(["add", str(image), str(program), "--name", "timer", "--about", "x"]) == 0
    assert "not signed" not in capsys.readouterr().out
    assert addon.switched_on(sefs.Image.load(image)) == [*OWN, "timer"]
    assert addon.main(["list", str(image)]) == 0
    assert capsys.readouterr().out.splitlines()[-1].split() == ["on", "timer", "x"]


@pytest.mark.parametrize("name, about, program", [
    ("on", "x", PROGRAM), ("Timer", "x", PROGRAM), ("../x", "x", PROGRAM), ("a" * 28, "x", PROGRAM), ("", "x", PROGRAM),
    ("ok", "", PROGRAM), ("ok", " ", PROGRAM), ("ok", "x" * 48, PROGRAM), ("ok", "two\nlines", PROGRAM), ("ok", "\u00fc", PROGRAM), ("ok", "x", b"#!/bin/sh")])
def test_bad_ones_are_refused_and_change_nothing(image, tmp_path, name, about, program, capsys):
    file = tmp_path / "program"
    file.write_bytes(program)
    before = image.read_bytes()
    assert addon.main(["add", str(image), str(file), f"--name={name}" if name else "--name=-", f"--about={about}"]) == 1
    assert capsys.readouterr().err.startswith("addon: ") and image.read_bytes() == before


def test_damaged_or_full_disk_is_left_alone(image, tmp_path, capsys):
    file = tmp_path / "big"
    file.write_bytes(PROGRAM + bytes(3_900_000))
    before = image.read_bytes()
    assert addon.main(["add", str(image), str(file), "--about", "x"]) == 1 and image.read_bytes() == before
    data = bytearray(before)
    data[0] ^= 1
    image.write_bytes(data)
    file.write_bytes(PROGRAM)
    assert addon.main(["add", str(image), str(file), "--about", "x"]) == 1 and image.read_bytes() == bytes(data)
