#!/usr/bin/env python3
"""Packs SE OpenOS as a machine for UTM, a free emulator app for iPhone, iPad and Mac.

  python3 tools/make_utm.py [OUT.zip]

It runs inside that app like any other emulated computer. It replaces nothing on the phone, and this
tool never talks to a phone. documentation/ON-YOUR-IPHONE.md explains how to open the file.
"""
from __future__ import annotations
import plistlib
import sys
import uuid
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

sys.path.insert(0, str(Path(__file__).resolve().parent))
import new_disk  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
NAME = "SE-OpenOS.utm"
DISK_MB = 16
# The same for every release, so UTM recognises the machine and the file can be built again byte for byte.
MACHINE, KERNEL, DISK = (str(uuid.uuid5(uuid.NAMESPACE_URL, f"https://github.com/E-XIE-A/SE-OpenOs/utm/{part}")).upper()
                         for part in ("machine", "kernel", "disk"))
# The screen of an iPhone SE in points. UTM shows one point of ours as one point of the phone, so it fills the screen exactly.
SCREEN = (375, 667)
# UTM would attach these to PCI, which this kernel does not read. The mouse is for UTM's own default, in which the finger
# moves a pointer as on a laptop; the tablet is for its "Touch mode". The one named last is in use at the start.
DEVICES = ["-append", f"screen={SCREEN[0]}x{SCREEN[1]}", "-global", "virtio-mmio.force-legacy=false", "-device", f"virtio-blk-device,drive=drive{DISK}",
           "-device", "virtio-keyboard-device", "-device", "virtio-mouse-device", "-device", "virtio-tablet-device", "-device", "virtio-rng-device"]


def config(version: str) -> dict:
    """The settings file, in the format of UTM 4 and 5 (configuration version 4)."""
    return {
        "Backend": "QEMU",
        "ConfigurationVersion": 4,
        "Information": {"Name": f"SE OpenOS {version}", "UUID": MACHINE, "IconCustom": True, "Icon": "icon.png",
                        "Notes": f"SE OpenOS Alpha {version}, a hobby system in an emulator. It does not change this device."},
        "System": {"Architecture": "aarch64", "Target": "virt", "CPU": "cortex-a76", "CPUFlagsAdd": [], "CPUFlagsRemove": [],
                   "CPUCount": 1, "ForceMulticore": False, "MemorySize": 256, "JITCacheSize": 0},
        # UTM's own choices for this board, a version 3 interrupt controller and a start at EL2, do not fit this kernel.
        "QEMU": {"DebugLog": False, "UEFIBoot": False, "RNGDevice": False, "BalloonDevice": False, "TPMDevice": False,
                 "Hypervisor": False, "TSO": False, "RTCLocalTime": False, "PS2Controller": False,
                 "MachinePropertyOverride": "virtualization=off,gic-version=2", "AdditionalArguments": DEVICES},
        "Input": {"UsbBusSupport": "Disabled", "UsbSharing": False, "MaximumUsbShare": 3},
        "Sharing": {"DirectoryShareMode": "None", "DirectoryShareReadOnly": False, "ClipboardSharing": False},
        "Display": [{"Hardware": "ramfb", "DynamicResolution": False, "NativeResolution": False,
                     "UpscalingFilter": "Nearest", "DownscalingFilter": "Linear"}],       # sharp letters
        "Drive": [{"Identifier": KERNEL, "ImageName": "kernel.elf", "ImageType": "LinuxKernel", "Interface": "None",
                   "InterfaceVersion": 1, "ReadOnly": True},
                  {"Identifier": DISK, "ImageName": "disk.img", "ImageType": "Disk", "Interface": "None",
                   "InterfaceVersion": 1, "ReadOnly": False}],
        "Network": [], "Serial": [], "Sound": [],
    }


def write(path: Path) -> None:
    version = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
    files = {"config.plist": plistlib.dumps(config(version)),
             "Data/kernel.elf": (ROOT / "kernel" / "kernel.elf").read_bytes(),
             "Data/disk.img": bytes(new_disk.image(DISK_MB).data),
             "Data/icon.png": (ROOT / "install-site" / "assets" / "icon-192.png").read_bytes()}
    with ZipFile(path, "w", compression=ZIP_DEFLATED, compresslevel=9) as zf:
        for folder in (f"{NAME}/", f"{NAME}/Data/"):        # UTM looks for the folder itself, so it must be in the list
            entry = ZipInfo(folder)
            entry.external_attr = 0o40755 << 16 | 0x10
            zf.writestr(entry, b"")
        for name, content in files.items():
            entry = ZipInfo(f"{NAME}/{name}")
            entry.external_attr, entry.compress_type = 0o100644 << 16, ZIP_DEFLATED
            zf.writestr(entry, content)


def main(args: list[str]) -> int:
    if len(args) > 1 or args[:1] in (["-h"], ["--help"]):
        print(__doc__)
        return 2
    path = Path(args[0]) if args else ROOT / f"{NAME}.zip"
    try:
        write(path)
    except (OSError, new_disk.NotBuilt) as error:
        print(f"Not made: {error}")
        return 1
    print(f"Made {path} ({path.stat().st_size:,} bytes). documentation/ON-YOUR-IPHONE.md explains how to open it.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
