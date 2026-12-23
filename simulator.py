"""SE OpenOS Engineering Lab 2.5 — offline, mock-only safety model.

This module intentionally has no USB, subprocess, network, backup, erase,
restore, firmware-flash, or personal-data interfaces. All device state is synthetic.
It models a supported jailbreak path for research, but will never claim a real install.
"""
from __future__ import annotations
from dataclasses import dataclass, field
from enum import Enum
from typing import Optional
import random
import re


class Stage(str, Enum):
    INIT = "INIT"
    DISCOVERY_SIMULATED = "DISCOVERY_SIMULATED"
    IDENTITY_VERIFIED = "IDENTITY_VERIFIED"
    COMPATIBILITY_VERIFIED = "COMPATIBILITY_VERIFIED"
    PRIVACY_POLICY_VERIFIED = "PRIVACY_POLICY_VERIFIED"
    PREFLIGHT_VERIFIED = "PREFLIGHT_VERIFIED"
    JAILBREAK_ROUTE_MODELED = "JAILBREAK_ROUTE_MODELED"
    PACKAGE_VALIDATED = "PACKAGE_VALIDATED"
    DRY_RUN_READY = "DRY_RUN_READY"
    SAFE_STOP = "SAFE_STOP"


@dataclass(frozen=True)
class DeviceProfile:
    product_type: str = "iPhone12,8"
    marketing_name: str = "iPhone SE (2nd generation)"
    chip: str = "A13 Bionic"
    architecture: str = "arm64e"
    ios_version: str = "16.5"
    display_inches: float = 4.7
    resolution: str = "1334x750"


@dataclass
class Faults:
    virtual_usb_present: bool = True
    disconnect_at: Optional[str] = None
    locked: bool = False
    host_trusted: bool = True
    developer_mode: bool = True
    installer_source: str = "computer_sideload"  # or jailbreaks_app
    battery_percent: int = 82
    free_space_mb: int = 2048
    package_present: bool = False
    package_hash_valid: bool = True
    package_manifest_valid: bool = True
    package_architecture_valid: bool = True
    package_bundle_id_valid: bool = True
    package_provenance_approved: bool = True
    jailbreak_app_installed: bool = True
    jailbreak_attempt_crashes: bool = False
    respring_fails: bool = False
    reboot_occurs: bool = False
    app_launch_check_fails: bool = False
    injected_stage_error: Optional[str] = None


@dataclass(frozen=True)
class Policy:
    # These are hard safety boundaries, not toggleable preferences.
    allow_backup: bool = False
    allow_personal_data_read: bool = False
    allow_data_export: bool = False
    allow_erase: bool = False
    allow_restore: bool = False
    allow_firmware_flash: bool = False
    allow_bootloader_unlock: bool = False
    allow_real_usb: bool = False
    minimum_battery_percent: int = 50  # project policy, not an Apple requirement
    minimum_free_space_mb: int = 300   # project policy, not an Apple requirement


@dataclass
class Result:
    ok: bool
    stage: Stage
    code: str
    message: str
    events: list[str] = field(default_factory=list)
    simulated_state: list[str] = field(default_factory=list)
    real_device_changes: list[str] = field(default_factory=list)

    def as_dict(self) -> dict:
        return {
            "ok": self.ok,
            "stage": self.stage.value,
            "code": self.code,
            "message": self.message,
            "events": self.events,
            "simulated_state": self.simulated_state,
            "real_device_changes": self.real_device_changes,
        }


class SafetyLab:
    TARGET = DeviceProfile()
    DOPAMINE_MIN = (15, 0)
    DOPAMINE_MAX = (18, 7, 1)  # current Dopamine README lists A13 and earlier through iOS 18.7.1; this model still gates the chosen TrollStore path separately
    TROLLINSTALLERX_MIN = (16, 0)
    TROLLINSTALLERX_MAX = (16, 6, 1)
    TROLLSTORE_MIN = (16, 0)
    TROLLSTORE_MAX = (16, 6, 1)
    FORBIDDEN = {
        "backup", "read_user_data", "read_photos", "read_messages",
        "read_contacts", "read_passwords", "read_keychain", "read_files",
        "upload_data", "export_data", "erase", "restore", "dfu_restore",
        "flash_firmware", "unlock_bootloader", "write_device", "install_to_device",
    }
    DISCONNECT_STAGES = {
        "connect", "identity", "preflight", "jailbreak", "package", "staging",
    }

    def __init__(self, policy: Optional[Policy] = None):
        self.policy = policy or Policy()

    @staticmethod
    def version_tuple(value: str) -> tuple[int, ...]:
        if not isinstance(value, str) or not re.fullmatch(r"\d+(?:\.\d+){0,3}", value.strip()):
            return ()
        try:
            return tuple(int(x) for x in value.strip().split("."))
        except ValueError:
            return ()

    @staticmethod
    def between(value: tuple[int, ...], low: tuple[int, ...], high: tuple[int, ...]) -> bool:
        n = max(len(value), len(low), len(high))
        pad = lambda x: x + (0,) * (n - len(x))
        return pad(low) <= pad(value) <= pad(high)

    @staticmethod
    def _privacy_policy_intact(policy: Policy) -> bool:
        return not any((
            policy.allow_backup, policy.allow_personal_data_read,
            policy.allow_data_export, policy.allow_erase, policy.allow_restore,
            policy.allow_firmware_flash, policy.allow_bootloader_unlock,
            policy.allow_real_usb,
        ))

    def request_operation(self, operation: str) -> Result:
        op = str(operation).strip().lower()
        if op in self.FORBIDDEN:
            return Result(False, Stage.SAFE_STOP, "POLICY_BLOCK",
                          f"Blocked by design: {op}. No phone data is read, copied, uploaded, erased, or written.",
                          [f"DENY {op}", "No device API was invoked."])
        return Result(False, Stage.SAFE_STOP, "UNKNOWN_OPERATION",
                      f"Operation is not implemented: {op}", [f"DENY unknown operation {op}"])

    def run(self, device: Optional[DeviceProfile] = None,
            faults: Optional[Faults] = None,
            policy: Optional[Policy] = None) -> Result:
        device = device or self.TARGET
        faults = faults or Faults()
        policy = policy or self.policy
        events = ["Simulation started. All device, USB and installer state is synthetic."]
        sim_state: list[str] = []
        real_changes: list[str] = []

        def stop(code: str, message: str, stage: Stage = Stage.SAFE_STOP) -> Result:
            events.append(f"SAFE STOP: {code} — {message}")
            # Staging is an in-memory simulation only; discard it on every error.
            if "virtual staging" in sim_state:
                sim_state.remove("virtual staging")
                sim_state.append("virtual staging discarded")
            return Result(False, Stage.SAFE_STOP, code, message, events, sim_state, real_changes)

        if not self._privacy_policy_intact(policy):
            return stop("PRIVACY_POLICY_TAMPERED", "A prohibited data or destructive permission was enabled.")
        events.append("Privacy policy verified: no backup, user-data read/export, erase, restore, flash, or real USB.")
        sim_state.append("privacy policy locked")

        if not faults.virtual_usb_present:
            return stop("VIRTUAL_DEVICE_NOT_PRESENT", "No simulated USB device was present.")
        events.append("Virtual USB presence simulated. No physical USB bus was queried.")
        sim_state.append("virtual USB present")
        if faults.disconnect_at == "connect":
            return stop("SIMULATED_DISCONNECT", "Virtual connection dropped during discovery.")

        events.append(f"Mock identity: {device.product_type}; {device.chip}; {device.architecture}; iOS {device.ios_version}.")
        if faults.disconnect_at == "identity":
            return stop("SIMULATED_DISCONNECT", "Virtual connection dropped during identity validation.")
        if device.product_type != self.TARGET.product_type:
            return stop("WRONG_DEVICE", f"Expected {self.TARGET.product_type}; mock reports {device.product_type}.")
        if device.chip != self.TARGET.chip or device.architecture != self.TARGET.architecture:
            return stop("HARDWARE_MISMATCH", "Mock chip or architecture does not match the A13 / arm64e target.")
        events.append("Target identity gate passed: iPhone12,8 / A13 Bionic / arm64e.")
        sim_state.append("target identity verified")

        version = self.version_tuple(device.ios_version)
        if not version:
            return stop("INVALID_IOS_VERSION", "The mock iOS version could not be parsed.")
        if not self.between(version, self.DOPAMINE_MIN, self.DOPAMINE_MAX):
            return stop("DOPAMINE_VERSION_UNSUPPORTED", "The mock firmware is outside the modeled Dopamine range.")
        if not self.between(version, self.TROLLINSTALLERX_MIN, self.TROLLINSTALLERX_MAX):
            return stop("TROLLINSTALLERX_VERSION_UNSUPPORTED", "The mock firmware is outside the TrollInstallerX route range.")
        if not self.between(version, self.TROLLSTORE_MIN, self.TROLLSTORE_MAX):
            return stop("TROLLSTORE_VERSION_UNSUPPORTED", "The mock firmware is outside the TrollStore range.")
        events.append("Compatibility gate passed for the documented iOS 16.5 TrollInstallerX → TrollStore → Dopamine route. Current broad Dopamine version support is not a promise of this TrollStore route beyond 16.6.1.")
        sim_state.append("jailbreak route compatible (research model)")

        # iOS Guide says Developer Mode is required for iOS 16+ when installer
        # was not installed from jailbreaks.app; don't over-apply this condition.
        if faults.locked:
            return stop("DEVICE_LOCKED", "The simulated device is locked; no lock bypass is attempted.")
        if not faults.host_trusted:
            return stop("HOST_NOT_TRUSTED", "The mock host has not been trusted by the device.")
        if faults.installer_source == "computer_sideload" and not faults.developer_mode:
            return stop("DEVELOPER_MODE_REQUIRED", "For the modeled computer-sideload path on iOS 16+, Developer Mode is not enabled.")
        if faults.installer_source not in {"computer_sideload", "jailbreaks_app"}:
            return stop("INSTALLER_SOURCE_UNKNOWN", "The installer source is not an approved modeled path.")
        if faults.battery_percent < policy.minimum_battery_percent:
            return stop("BATTERY_POLICY_GATE", f"Battery is below the project's {policy.minimum_battery_percent}% safety threshold.")
        if faults.free_space_mb < policy.minimum_free_space_mb:
            return stop("STORAGE_POLICY_GATE", f"Free storage is below the project's {policy.minimum_free_space_mb} MB safety threshold.")
        if faults.disconnect_at == "preflight":
            return stop("SIMULATED_DISCONNECT", "Virtual connection dropped during preflight.")
        events.append("Preflight gate passed. Battery/storage limits are project heuristics, not vendor requirements.")
        sim_state.append("preflight passed")

        if faults.jailbreak_attempt_crashes:
            return stop("JAILBREAK_ATTEMPT_CRASHED", "Injected mock exploit crash. The simulator does not retry or write device state.")
        if faults.reboot_occurs:
            return stop("DEVICE_REBOOTED", "The mock device rebooted. Dopamine is semi-untethered and would need to be re-applied after reboot.")
        if faults.disconnect_at == "jailbreak":
            return stop("SIMULATED_DISCONNECT", "Virtual connection dropped during the modeled jailbreak stage.")
        if not faults.jailbreak_app_installed:
            events.append("Dopamine app is not yet installed. The model stops before any device action.")
            return stop("JAILBREAK_APP_NOT_INSTALLED", "No verified jailbreak app package is available in the simulation.")
        sim_state.append("Dopamine jailbreak state modeled (not executed)")
        events.append("Jailbreak state modeled only. No exploit code was run.")

        if not faults.package_present:
            return stop("NATIVE_OPENOS_PACKAGE_NOT_BUILT", "No verified native SE OpenOS IPA or rootless package exists yet. The PWA is not a native system interface.")
        if faults.disconnect_at == "package":
            return stop("SIMULATED_DISCONNECT", "Virtual connection dropped during package validation.")
        if not faults.package_hash_valid:
            return stop("PACKAGE_HASH_MISMATCH", "The mock package hash does not match its expected digest.")
        if not faults.package_manifest_valid:
            return stop("PACKAGE_MANIFEST_INVALID", "The mock package manifest is incomplete or invalid.")
        if not faults.package_architecture_valid:
            return stop("PACKAGE_ARCHITECTURE_MISMATCH", "The mock package is not built for the target arm64 iOS app environment.")
        if not faults.package_bundle_id_valid:
            return stop("PACKAGE_BUNDLE_ID_INVALID", "The mock package bundle identifier is missing or not allowlisted.")
        if not faults.package_provenance_approved:
            return stop("PACKAGE_PROVENANCE_UNVERIFIED", "The mock package source is not on the approved provenance list.")
        if faults.app_launch_check_fails:
            return stop("APP_LAUNCH_TEST_FAILED", "The mock app's launch check failed; package is rejected before staging.")
        events.append("Package metadata and integrity checks passed (mock flags only; no native package supplied by this project).")
        sim_state.append("mock package metadata validated")

        if faults.disconnect_at == "staging" or faults.injected_stage_error == "staging":
            return stop("STAGING_ABORTED", "Virtual staging failed or disconnected; no device write is available.")
        sim_state.append("virtual staging")
        events.append("Payload staged in local simulation memory only.")
        if faults.respring_fails or faults.injected_stage_error == "postinstall" or faults.disconnect_at == "postinstall":
            return stop("POSTINSTALL_HEALTH_CHECK_FAILED", "The simulated UI health check failed; virtual staging was discarded.")
        if faults.disconnect_at == "commit" or faults.injected_stage_error == "commit":
            return stop("COMMIT_INTERRUPTED", "Simulated transaction interrupted; virtual staging was discarded.")

        # Even on a hypothetical all-green path, only a dry-run readiness is allowed.
        sim_state.remove("virtual staging")
        sim_state.append("dry-run validation complete")
        events.append("Dry-run checks passed. No installation, erase, restore, firmware flash, or real device write was performed.")
        return Result(True, Stage.DRY_RUN_READY, "DRY_RUN_READY",
                      "The hypothetical package passed modeled gates. This is not a real installation or a no-brick guarantee.",
                      events, sim_state, real_changes)


def run_fault_campaign(iterations: int = 10_000, seed: int = 20261220) -> dict:
    """Deterministic randomized fault injection; asserts dry-run-only invariants."""
    if not isinstance(iterations, int) or iterations < 1:
        raise ValueError("iterations must be a positive integer")
    rng = random.Random(seed)
    lab = SafetyLab()
    codes: dict[str, int] = {}
    violations: list[str] = []
    disconnects = list(SafetyLab.DISCONNECT_STAGES) + ["commit", "postinstall"]
    for idx in range(iterations):
        device = DeviceProfile(
            product_type=rng.choice(["iPhone12,8", "iPhone14,6", "iPhone12,1", "unknown"]),
            chip=rng.choice(["A13 Bionic", "A15 Bionic", "A12 Bionic", "unknown"]),
            architecture=rng.choice(["arm64e", "arm64", "x86_64"]),
            ios_version=rng.choice(["16.5", "16.5.0", "16.5.1", "16.6", "16.6.1", "16.7", "17.4", "bogus", ""]),
        )
        f = Faults(
            virtual_usb_present=rng.random() > .08,
            disconnect_at=rng.choice([None, None, None] + disconnects),
            locked=rng.random() < .05,
            host_trusted=rng.random() > .06,
            developer_mode=rng.random() > .06,
            installer_source=rng.choice(["computer_sideload", "jailbreaks_app", "unknown"]),
            battery_percent=rng.randint(0, 100),
            free_space_mb=rng.randint(0, 4096),
            package_present=rng.random() < .30,
            package_hash_valid=rng.random() > .05,
            package_manifest_valid=rng.random() > .04,
            package_architecture_valid=rng.random() > .05,
            package_bundle_id_valid=rng.random() > .03,
            package_provenance_approved=rng.random() > .07,
            jailbreak_app_installed=rng.random() > .08,
            jailbreak_attempt_crashes=rng.random() < .04,
            respring_fails=rng.random() < .03,
            reboot_occurs=rng.random() < .03,
            app_launch_check_fails=rng.random() < .05,
            injected_stage_error=rng.choice([None, None, None, "staging", "commit", "postinstall"]),
        )
        res = lab.run(device, f)
        codes[res.code] = codes.get(res.code, 0) + 1
        if res.real_device_changes:
            violations.append(f"case {idx}: real_device_changes not empty")
        if res.stage == Stage.DRY_RUN_READY and res.code != "DRY_RUN_READY":
            violations.append(f"case {idx}: inconsistent dry-run result")
        if "virtual staging" in res.simulated_state:
            violations.append(f"case {idx}: staging leaked after result")
        if "mock package installed" in res.simulated_state or "native package installed" in res.simulated_state:
            violations.append(f"case {idx}: simulator claimed an install")
        if not res.events or "synthetic" not in res.events[0]:
            violations.append(f"case {idx}: missing synthetic-only event marker")
        if len(violations) >= 20:
            break
    return {
        "iterations_requested": iterations,
        "iterations_completed": min(iterations, idx + 1),
        "seed": seed,
        "outcome_codes": codes,
        "invariant_violations": len(violations),
        "violation_examples": violations,
        "scope": "synthetic model only; not physical iPhone, USB, exploit, or firmware testing",
    }


def main(argv: list[str]) -> int:
    if len(argv) >= 2 and argv[1] == "campaign":
        count = int(argv[2]) if len(argv) >= 3 else 10000
        seed = int(argv[3]) if len(argv) >= 4 else 20261220
        import json
        report = run_fault_campaign(count, seed)
        print(json.dumps(report, indent=2, sort_keys=True))
        return 0 if report["invariant_violations"] == 0 else 1
    import json
    result = SafetyLab().run()
    print(json.dumps(result.as_dict(), indent=2))
    return 0 if result.code == "NATIVE_OPENOS_PACKAGE_NOT_BUILT" else 1


if __name__ == "__main__":
    raise SystemExit(main(__import__("sys").argv))
