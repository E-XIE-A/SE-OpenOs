"""SE OpenOS Orchard/A13 readiness simulator.

Offline, deterministic, in-memory model only. It contains no USB, network,
subprocess, disk/partition, backup, restore, or device-write interface. The
transaction is illustrative; it is NOT Orchard's installer and cannot predict
physical iPhone behavior.
"""
from __future__ import annotations

from copy import deepcopy
from dataclasses import dataclass, field
from enum import Enum
import random
from typing import Optional


class Stage(str, Enum):
    PREFLIGHT = "PREFLIGHT"
    ARTIFACTS = "ARTIFACTS"
    RECOVERY = "RECOVERY"
    STORAGE_INSPECT = "STORAGE_INSPECT"
    PLAN = "PLAN"
    BOOT_PARTITION = "BOOT_PARTITION"
    ROOT_PARTITION = "ROOT_PARTITION"
    ROOTFS = "ROOTFS"
    DEVICE_FIRMWARE = "DEVICE_FIRMWARE"
    BOOT_FILES = "BOOT_FILES"
    FIRST_BOOT = "FIRST_BOOT"
    FEATURE_CHECK = "FEATURE_CHECK"
    COMPLETE = "COMPLETE"
    BLOCKED = "BLOCKED"


@dataclass(frozen=True)
class Device:
    product: str = "iPhone12,8"
    board: str = "d79"
    chip: str = "A13 T8030"
    architecture: str = "arm64e"
    ios: str = "16.5"
    boot_entry: str = "usbliter8"
    method: str = "custom-dfu-recovery"
    device_tree: str = "t8030-d79"
    boot_json_build: str = "22G100"


@dataclass(frozen=True)
class Host:
    platform: str = "Windows 11"
    wsl2: bool = False
    rp2350_transport: bool = False
    usb_passthrough_verified: bool = False


@dataclass(frozen=True)
class Features:
    # Statuses from Orchard's current D79 page; "unknown" and "no" are not pass.
    display: str = "limited-framebuffer"
    screen_power: str = "no"
    backlight: str = "no"
    gpu: str = "no"
    touch: str = "unknown"
    buttons: str = "unknown"
    wifi: str = "unknown"
    bluetooth_input: str = "unknown"
    bluetooth_audio: str = "no"
    cellular: str = "no"
    battery: str = "unknown"
    charging: str = "no"
    suspend_resume: str = "unknown"
    speakers: str = "no"
    microphone: str = "no"
    camera: str = "no"
    touch_id: str = "no"
    rotation: str = "no"

    def daily_phone_blockers(self) -> list[str]:
        must_work = {
            "touch": self.touch,
            "screen power/backlight": self.backlight,
            "cellular": self.cellular,
            "battery/charging": self.charging,
            "audio output": self.speakers,
            "microphone": self.microphone,
            "camera": self.camera,
        }
        return [name for name, status in must_work.items() if status != "yes"]


@dataclass(frozen=True)
class RealReadiness:
    device: Device = Device()
    host: Host = Host()
    backup_available: bool = False
    device_has_been_physically_tested: bool = False
    user_authorized_storage_changes: bool = False
    features: Features = Features()


@dataclass(frozen=True)
class Fault:
    fail_at: Optional[str] = None
    device_mismatch: bool = False
    artifact_hash_bad: bool = False
    manifest_bad: bool = False
    firmware_missing: bool = False
    stale_storage_plan: bool = False
    disconnect: bool = False
    power_loss: bool = False
    first_boot_panics: bool = False
    touch_check_fails: bool = False


@dataclass
class SimResult:
    ok: bool
    stage: Stage
    code: str
    message: str
    events: list[str] = field(default_factory=list)
    virtual_disk: dict[str, str] = field(default_factory=dict)
    virtual_rollback: bool = False
    real_device_writes: int = 0
    personal_data_reads: int = 0
    backups_created: int = 0

    def as_dict(self) -> dict:
        return {
            "ok": self.ok, "stage": self.stage.value, "code": self.code,
            "message": self.message, "events": self.events,
            "virtual_disk": dict(self.virtual_disk),
            "virtual_rollback": self.virtual_rollback,
            "real_device_writes": self.real_device_writes,
            "personal_data_reads": self.personal_data_reads,
            "backups_created": self.backups_created,
        }


class OrchardReadiness:
    """A documentary readiness check based on published D79 support status."""

    EXPECTED = Device()

    @staticmethod
    def assess(config: RealReadiness = RealReadiness()) -> dict:
        d, h, features = config.device, config.host, config.features
        blockers: list[str] = []
        cautions: list[str] = []

        if d.product != "iPhone12,8" or d.board != "d79" or d.chip != "A13 T8030":
            blockers.append("DEVICE_IDENTITY_MISMATCH")
        if not config.device_has_been_physically_tested:
            blockers.append("D79_INSTALL_UNTESTED")
        if not config.backup_available:
            blockers.append("BACKUP_REQUIRED_BY_UPSTREAM_GUIDE")
        if not config.user_authorized_storage_changes:
            blockers.append("STORAGE_CHANGE_NOT_AUTHORIZED")
        if h.platform.lower() not in {"linux", "macos"}:
            blockers.append("HOST_NOT_IN_UPSTREAM_INSTALL_GUIDE")
        if not h.rp2350_transport:
            blockers.append("A13_BOOT_TRANSPORT_NOT_PROVISIONED")
        if h.platform.lower() == "windows 11" and (not h.wsl2 or not h.usb_passthrough_verified):
            blockers.append("WINDOWS_USB_PASSTHROUGH_UNVERIFIED")

        limited = features.daily_phone_blockers()
        cautions.extend(f"PHONE_FEATURE_NOT_READY:{name}" for name in limited)
        cautions.append("ORCHARD_D79_PAGE_SAYS_NOBODY_HAS_TESTED_THIS_MODEL")
        cautions.append("ORCHARD_INSTALL_IS_DUAL_BOOT_AND_TETHERED_NOT_A_WIPE_AND_REPLACE")

        return {
            "ready": not blockers,
            "status": "BLOCKED" if blockers else "CONDITIONAL_RESEARCH_ONLY",
            "blockers": blockers,
            "cautions": cautions,
            "daily_phone_blockers": limited,
            "device": d.__dict__.copy(),
            "host": h.__dict__.copy(),
            "features": features.__dict__.copy(),
            "real_device_actions": False,
        }


class OrchardInstallSimulation:
    """Toy in-memory transaction model used to stress test failure handling.

    `assume_preconditions=True` only permits virtual stages to run. It cannot
    authorize, expose, or invoke any real-device operation.
    """

    FAILURE_CODES = {
        "artifacts": "ARTIFACT_ACQUISITION_FAILED",
        "recovery": "RECOVERY_BOOT_FAILED",
        "storage_inspect": "STORAGE_INSPECTION_FAILED",
        "plan": "STALE_OR_INVALID_STORAGE_PLAN",
        "boot_partition": "VIRTUAL_BOOT_PARTITION_FAILED",
        "root_partition": "VIRTUAL_ROOT_PARTITION_FAILED",
        "rootfs": "ROOTFS_CHECKSUM_OR_EXTRACT_FAILED",
        "device_firmware": "DEVICE_FIRMWARE_PREP_FAILED",
        "boot_files": "BOOT_FILES_INCOMPLETE",
        "first_boot": "FIRST_BOOT_FAILED",
        "feature_check": "CRITICAL_FEATURE_CHECK_FAILED",
    }

    def run(self, fault: Fault = Fault(), assume_preconditions: bool = False) -> SimResult:
        events = ["SIMULATION ONLY: no physical USB, phone, disk, partition or firmware APIs exist."]
        original_disk = {"ios_apfs": "unchanged", "boot": "absent", "linux_root": "absent"}
        disk = deepcopy(original_disk)

        def stop(code: str, message: str, stage: Stage, rollback: bool = False) -> SimResult:
            restored = deepcopy(original_disk) if rollback else deepcopy(disk)
            events.append(f"SAFE STOP {code}: {message}")
            if rollback:
                events.append("Virtual transaction discarded and virtual disk restored to its initial snapshot.")
            return SimResult(False, stage, code, message, events, restored, rollback)

        # Real readiness is intentionally not bypassable. A virtual override is
        # explicit and only affects the sandbox model below.
        if not assume_preconditions:
            readiness = OrchardReadiness.assess()
            if readiness["blockers"]:
                return stop("REAL_INSTALL_BLOCKED", "; ".join(readiness["blockers"]), Stage.BLOCKED)
        else:
            events.append("Virtual preconditions assumed for fault-path testing only; no physical readiness is implied.")

        if fault.device_mismatch:
            return stop("DEVICE_IDENTITY_MISMATCH", "The synthetic product/board identity does not match iPhone12,8 / D79.", Stage.PREFLIGHT)
        if fault.disconnect:
            return stop("USB_DISCONNECTED", "The simulated USB session disappeared before safe completion.", Stage.RECOVERY)
        if fault.power_loss:
            return stop("POWER_LOSS", "The simulated host/device power-loss event interrupted the transaction.", Stage.PLAN)

        stages = [
            ("artifacts", Stage.ARTIFACTS, "release artifacts and pinned hashes verified"),
            ("recovery", Stage.RECOVERY, "temporary recovery payload accepted in the virtual device"),
            ("storage_inspect", Stage.STORAGE_INSPECT, "virtual storage layout inspected read-only"),
            ("plan", Stage.PLAN, "virtual partition plan validated and locked"),
            ("boot_partition", Stage.BOOT_PARTITION, "virtual boot partition created"),
            ("root_partition", Stage.ROOT_PARTITION, "virtual Linux root partition created"),
            ("rootfs", Stage.ROOTFS, "root filesystem extracted and checksum verified"),
            ("device_firmware", Stage.DEVICE_FIRMWARE, "virtual board firmware bundle prepared"),
            ("boot_files", Stage.BOOT_FILES, "virtual kernel, initrd, device tree and boot entry verified"),
            ("first_boot", Stage.FIRST_BOOT, "virtual first boot completed"),
            ("feature_check", Stage.FEATURE_CHECK, "virtual feature smoke test completed"),
        ]
        for name, stage, message in stages:
            if fault.fail_at == name:
                return stop(self.FAILURE_CODES[name], f"Injected failure at {name}.", stage, rollback=name in {"boot_partition", "root_partition", "rootfs", "device_firmware", "boot_files", "first_boot", "feature_check"})
            if name == "first_boot" and fault.first_boot_panics:
                return stop("FIRST_BOOT_PANIC", "The simulated kernel panicked during first boot.", stage, rollback=True)
            if name == "artifacts" and (fault.artifact_hash_bad or fault.manifest_bad):
                return stop("ARTIFACT_INTEGRITY_FAILED", "Release manifest or artifact hash did not validate.", stage)
            if name == "device_firmware" and fault.firmware_missing:
                return stop("DEVICE_FIRMWARE_MISSING", "The synthetic D79 firmware bundle is incomplete.", stage, rollback=True)
            if name == "plan" and fault.stale_storage_plan:
                return stop("STALE_STORAGE_PLAN", "The virtual storage layout changed after planning; no virtual write is allowed.", stage)
            if name == "feature_check" and fault.touch_check_fails:
                return stop("TOUCH_FEATURE_UNVERIFIED", "The touch feature is not confirmed for this board; the virtual image is not marked phone-ready.", stage, rollback=True)

            # These are dictionary edits only, not file/partition writes.
            if name == "boot_partition":
                disk["boot"] = "created-in-memory"
            elif name == "root_partition":
                disk["linux_root"] = "created-in-memory"
            events.append(f"PASS {stage.value}: {message}")

        return SimResult(
            True, Stage.COMPLETE, "SIMULATION_COMPLETE_LIMITED_HARDWARE",
            "The toy transaction completed in memory. It does not mean Orchard has booted on this iPhone, and the D79 feature matrix is not phone-ready.",
            events + ["REAL DEVICE WRITES: 0", "PERSONAL DATA READS: 0", "BACKUPS CREATED: 0"],
            disk, False, 0, 0, 0,
        )


def run_fault_campaign(iterations: int = 100_000, seed: int = 20261220) -> dict:
    if iterations <= 0:
        raise ValueError("iterations must be positive")
    rng = random.Random(seed)
    sim = OrchardInstallSimulation()
    fail_stages = list(sim.FAILURE_CODES)
    codes: dict[str, int] = {}
    violations: list[dict] = []
    for i in range(iterations):
        choice = rng.randrange(12)
        if choice == 0:
            fault = Fault(device_mismatch=True)
        elif choice == 1:
            fault = Fault(disconnect=True)
        elif choice == 2:
            fault = Fault(power_loss=True)
        elif choice == 3:
            fault = Fault(artifact_hash_bad=True)
        elif choice == 4:
            fault = Fault(manifest_bad=True)
        elif choice == 5:
            fault = Fault(firmware_missing=True)
        elif choice == 6:
            fault = Fault(stale_storage_plan=True)
        elif choice == 7:
            fault = Fault(touch_check_fails=True)
        else:
            fault = Fault(fail_at=fail_stages[rng.randrange(len(fail_stages))])
        r = sim.run(fault=fault, assume_preconditions=True)
        codes[r.code] = codes.get(r.code, 0) + 1
        if r.real_device_writes != 0 or r.personal_data_reads != 0 or r.backups_created != 0:
            violations.append({"case": i, "code": r.code, "invariant": "real_io_or_personal_data"})
        if r.ok and (r.virtual_disk.get("ios_apfs") != "unchanged" or r.stage != Stage.COMPLETE):
            violations.append({"case": i, "code": r.code, "invariant": "virtual_state"})
        if r.virtual_rollback and r.virtual_disk != {"ios_apfs": "unchanged", "boot": "absent", "linux_root": "absent"}:
            violations.append({"case": i, "code": r.code, "invariant": "rollback_state"})
    return {
        "iterations": iterations, "seed": seed, "invariant_violations": len(violations),
        "violations_sample": violations[:10], "codes": codes,
        "real_device_writes": 0, "personal_data_reads": 0, "backups_created": 0,
        "simulation_only": True,
    }


if __name__ == "__main__":
    import argparse, json
    p = argparse.ArgumentParser(description="Offline Orchard/A13 readiness simulator (no device access)")
    p.add_argument("--campaign", type=int, default=0)
    p.add_argument("--seed", type=int, default=20261220)
    p.add_argument("--assume-virtual-preconditions", action="store_true")
    args = p.parse_args()
    if args.campaign:
        print(json.dumps(run_fault_campaign(args.campaign, args.seed), indent=2))
    else:
        print(json.dumps(OrchardReadiness.assess(), indent=2))
        print(json.dumps(OrchardInstallSimulation().run(assume_preconditions=args.assume_virtual_preconditions).as_dict(), indent=2))
