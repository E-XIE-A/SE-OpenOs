"""The package for the UTM app (tools/make_utm.py): are its settings complete, and does the machine UTM makes of them work?

UTM itself runs only on Apple devices. arguments() builds the QEMU command the way UTM 5.0.9 does it, see
https://github.com/utmapp/UTM/blob/main/Configuration/UTMQemuConfiguration%2BArguments.swift
"""
import plistlib
import sys
import zipfile
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import app_scenarios as app  # noqa: E402
import run_kernel_qemu as runner  # noqa: E402
import screen_qemu  # noqa: E402
import make_utm  # noqa: E402  (tools/, put on the path by app_scenarios)
import sefs  # noqa: E402

# What UTM refuses to open a machine without, from the "decode" calls in its source.
NEEDED = {
    "Information": {"Name", "IconCustom", "Icon", "UUID"},
    "System": {"Architecture", "Target", "CPU", "CPUFlagsAdd", "CPUFlagsRemove", "CPUCount", "ForceMulticore", "MemorySize", "JITCacheSize"},
    "QEMU": {"DebugLog", "UEFIBoot", "RNGDevice", "BalloonDevice", "TPMDevice", "Hypervisor", "RTCLocalTime", "PS2Controller", "AdditionalArguments"},
    "Input": {"UsbBusSupport", "UsbSharing", "MaximumUsbShare"},
    "Sharing": {"DirectoryShareMode", "DirectoryShareReadOnly", "ClipboardSharing"},
    "Display": {"Hardware", "DynamicResolution", "UpscalingFilter", "DownscalingFilter", "NativeResolution"},
    "Drive": {"ImageType", "Interface", "Identifier"},
}


@pytest.fixture
def folder(tmp_path):
    package = tmp_path / "made.zip"
    make_utm.write(package)
    with zipfile.ZipFile(package) as zf:
        assert zf.testzip() is None and zf.namelist()[0] == "SE-OpenOS.utm/"       # UTM looks for this entry
        assert all(name.startswith("SE-OpenOS.utm/") for name in zf.namelist())
        zf.extractall(tmp_path)
    return tmp_path / "SE-OpenOS.utm"


def arguments(folder):
    c = plistlib.loads((folder / "config.plist").read_bytes())
    system, qemu = c["System"], c["QEMU"]
    args = ["-nodefaults", "-vga", "none"]
    for display in c["Display"]:
        args += ["-device", display["Hardware"]]
    args += ["-cpu", system["CPU"], "-smp", "cpus={0},sockets=1,cores={0},threads=1".format(system["CPUCount"])]
    board = qemu.get("MachinePropertyOverride", "")
    for name, value in ("virtualization", "on"), ("gic-version", "3"):              # unless the settings say otherwise
        if name + "=" not in board:
            board += f",{name}={value}"
    args += ["-machine", f"{system['Target']},{board.strip(',')}", "-accel", f"tcg,tb-size={system['JITCacheSize'] or system['MemorySize'] // 4}",
             "-m", str(system["MemorySize"])]
    for drive in c["Drive"]:
        path = folder / "Data" / drive["ImageName"]
        if drive["ImageType"] == "LinuxKernel":
            args += ["-kernel", str(path)]
        else:
            assert drive["ImageType"] == "Disk" and drive["Interface"] == "None" and not drive["ReadOnly"]
            args += ["-drive", f"if=none,media=disk,id=drive{drive['Identifier']},file.filename={path},discard=unmap,detect-zeroes=unmap"]
    args += ["-device", "virtio-serial", "-device", "virtserialport,chardev=org.qemu.guest_agent,name=org.qemu.guest_agent.0",
             "-chardev", "null,id=org.qemu.guest_agent"]
    return args + ["-name", c["Information"]["Name"].replace(".", ""), "-uuid", c["Information"]["UUID"], *qemu["AdditionalArguments"]]


def test_settings_have_everything_utm_asks_for(folder):
    c = plistlib.loads((folder / "config.plist").read_bytes())
    assert c["Backend"] == "QEMU" and c["ConfigurationVersion"] == 4 and c["Network"] == c["Serial"] == c["Sound"] == []
    for part, keys in NEEDED.items():
        for entry in c[part] if isinstance(c[part], list) else [c[part]]:
            assert keys <= entry.keys(), part
    assert runner.VERSION in c["Information"]["Name"] and (folder / "Data" / c["Information"]["Icon"]).read_bytes().startswith(b"\x89PNG")
    for drive in c["Drive"]:
        assert (folder / "Data" / drive["ImageName"]).is_file()
    assert (folder / "Data" / "kernel.elf").read_bytes() == runner.ELF.read_bytes()


def test_same_files_give_the_same_package(tmp_path):
    for name in "ab":
        make_utm.write(tmp_path / name)
    assert (tmp_path / "a").read_bytes() == (tmp_path / "b").read_bytes()


def test_machine_starts_and_works_by_touch(folder):
    """No serial port, one processor, 256 MB and taps only, as on a phone."""
    qemu = runner.find_qemu()
    if not qemu:
        pytest.skip("QEMU is not installed")
    s = screen_qemu.screen("utm", devices=["-display", "none", "-monitor", "none", "-serial", "null", "-no-reboot"], steps=[
        ("see", screen_qemu.frame_problem), app.tabs("1 console"),
        *app.click(40, 20), ("see", app.launcher_open), ("keys", "files\n"), app.tabs("1 console 2 files"),
        *app.click(300, 20), ("keys", "write /home/phone made by touch\n"), ("pause", 1), ("keys", "off\n")])
    result, _ = screen_qemu.run_screen(qemu, s, None, [qemu, *arguments(folder)], runner.VERSION)
    assert result["passed"], result["problems"]
    disk = sefs.Image.load(folder / "Data" / "disk.img")
    assert disk.read("/home/phone").strip() == b"made by touch" and disk.read("/home/welcome")
