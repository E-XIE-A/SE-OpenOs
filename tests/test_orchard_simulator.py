import ast
from pathlib import Path
import unittest

from orchard_simulator import (
    Device, Fault, Features, Host, OrchardInstallSimulation,
    OrchardReadiness, RealReadiness, Stage, run_fault_campaign,
)

ROOT = Path(__file__).resolve().parents[1]


class OrchardEvidenceTests(unittest.TestCase):
    def test_current_user_target_profile_matches_d79(self):
        d = Device()
        self.assertEqual((d.product, d.board, d.chip, d.ios), ("iPhone12,8", "d79", "A13 T8030", "16.5"))
        self.assertEqual((d.method, d.boot_entry, d.device_tree), ("custom-dfu-recovery", "usbliter8", "t8030-d79"))

    def test_real_route_is_blocked_by_current_known_conditions(self):
        r = OrchardReadiness.assess()
        self.assertFalse(r["ready"])
        self.assertEqual(r["status"], "BLOCKED")
        for reason in (
            "D79_INSTALL_UNTESTED", "BACKUP_REQUIRED_BY_UPSTREAM_GUIDE",
            "HOST_NOT_IN_UPSTREAM_INSTALL_GUIDE", "A13_BOOT_TRANSPORT_NOT_PROVISIONED",
            "WINDOWS_USB_PASSTHROUGH_UNVERIFIED",
        ):
            self.assertIn(reason, r["blockers"])

    def test_wrong_board_stops(self):
        r = OrchardReadiness.assess(RealReadiness(device=Device(board="d79x")))
        self.assertIn("DEVICE_IDENTITY_MISMATCH", r["blockers"])

    def test_even_all_preconditions_are_mocked_not_real(self):
        config = RealReadiness(
            host=Host(platform="Linux", rp2350_transport=True),
            backup_available=True,
            device_has_been_physically_tested=True,
            user_authorized_storage_changes=True,
            features=Features(touch="yes", backlight="yes", cellular="yes", charging="yes", speakers="yes", microphone="yes", camera="yes"),
        )
        r = OrchardReadiness.assess(config)
        self.assertTrue(r["ready"])
        self.assertFalse(r["real_device_actions"])

    def test_d79_feature_gaps_are_not_daily_phone_ready(self):
        f = Features()
        blockers = f.daily_phone_blockers()
        for item in ("touch", "screen power/backlight", "cellular", "battery/charging", "audio output", "microphone", "camera"):
            self.assertIn(item, blockers)

    def test_documented_no_features_are_explicit(self):
        f = Features()
        self.assertEqual(f.gpu, "no")
        self.assertEqual(f.speakers, "no")
        self.assertEqual(f.microphone, "no")
        self.assertEqual(f.camera, "no")
        self.assertEqual(f.charging, "no")
        self.assertEqual(f.rotation, "no")
        self.assertEqual(f.touch_id, "no")


class OrchardSimulationTests(unittest.TestCase):
    def setUp(self):
        self.sim = OrchardInstallSimulation()

    def test_default_run_stops_before_any_simulated_storage_write(self):
        r = self.sim.run()
        self.assertFalse(r.ok)
        self.assertEqual(r.code, "REAL_INSTALL_BLOCKED")
        self.assertEqual(r.stage, Stage.BLOCKED)
        self.assertEqual(r.virtual_disk, {"ios_apfs": "unchanged", "boot": "absent", "linux_root": "absent"})

    def test_full_virtual_transaction_completes_but_remains_simulation(self):
        r = self.sim.run(assume_preconditions=True)
        self.assertTrue(r.ok)
        self.assertEqual(r.stage, Stage.COMPLETE)
        self.assertEqual(r.real_device_writes, 0)
        self.assertEqual(r.personal_data_reads, 0)
        self.assertEqual(r.backups_created, 0)
        self.assertEqual(r.virtual_disk["ios_apfs"], "unchanged")

    def test_every_stage_failure_is_handled(self):
        for name in self.sim.FAILURE_CODES:
            with self.subTest(stage=name):
                r = self.sim.run(Fault(fail_at=name), assume_preconditions=True)
                self.assertFalse(r.ok)
                self.assertEqual(r.code, self.sim.FAILURE_CODES[name])
                self.assertEqual(r.real_device_writes, 0)

    def test_post_write_failure_rolls_back_virtual_state(self):
        for name in ("boot_partition", "root_partition", "rootfs", "device_firmware", "boot_files", "first_boot", "feature_check"):
            with self.subTest(stage=name):
                r = self.sim.run(Fault(fail_at=name), assume_preconditions=True)
                self.assertTrue(r.virtual_rollback)
                self.assertEqual(r.virtual_disk, {"ios_apfs": "unchanged", "boot": "absent", "linux_root": "absent"})

    def test_device_mismatch_stops(self):
        self.assertEqual(self.sim.run(Fault(device_mismatch=True), True).code, "DEVICE_IDENTITY_MISMATCH")

    def test_bad_hash_and_manifest_stop_before_virtual_writes(self):
        for f in (Fault(artifact_hash_bad=True), Fault(manifest_bad=True)):
            with self.subTest(fault=f):
                r = self.sim.run(f, True)
                self.assertEqual(r.code, "ARTIFACT_INTEGRITY_FAILED")
                self.assertEqual(r.virtual_disk["boot"], "absent")

    def test_missing_firmware_stops(self):
        r = self.sim.run(Fault(firmware_missing=True), True)
        self.assertEqual(r.code, "DEVICE_FIRMWARE_MISSING")
        self.assertTrue(r.virtual_rollback)

    def test_stale_partition_plan_stops_before_virtual_partition_create(self):
        r = self.sim.run(Fault(stale_storage_plan=True), True)
        self.assertEqual(r.code, "STALE_STORAGE_PLAN")
        self.assertEqual(r.virtual_disk["boot"], "absent")

    def test_disconnect_and_power_loss_fail_closed(self):
        for f in (Fault(disconnect=True), Fault(power_loss=True)):
            with self.subTest(fault=f):
                r = self.sim.run(f, True)
                self.assertFalse(r.ok)
                self.assertEqual(r.real_device_writes, 0)

    def test_first_boot_kernel_panic_rolls_back_virtual_state(self):
        r = self.sim.run(Fault(first_boot_panics=True), assume_preconditions=True)
        self.assertEqual(r.code, "FIRST_BOOT_PANIC")
        self.assertTrue(r.virtual_rollback)
        self.assertEqual(r.virtual_disk, {"ios_apfs": "unchanged", "boot": "absent", "linux_root": "absent"})

    def test_touch_unverified_prevents_phone_ready_status(self):
        r = self.sim.run(Fault(touch_check_fails=True), True)
        self.assertEqual(r.code, "TOUCH_FEATURE_UNVERIFIED")
        self.assertTrue(r.virtual_rollback)

    def test_no_backup_or_personal_data_access_is_ever_performed(self):
        for f in (Fault(), Fault(fail_at="rootfs"), Fault(first_boot_panics=True)):
            r = self.sim.run(f, True)
            self.assertEqual(r.backups_created, 0)
            self.assertEqual(r.personal_data_reads, 0)
            self.assertEqual(r.real_device_writes, 0)

    def test_campaign_is_reproducible(self):
        a = run_fault_campaign(1000, 777)
        b = run_fault_campaign(1000, 777)
        self.assertEqual(a, b)
        self.assertEqual(a["invariant_violations"], 0)

    def test_campaign_rejects_zero_or_negative(self):
        for n in (0, -1):
            with self.subTest(n=n), self.assertRaises(ValueError):
                run_fault_campaign(n, 1)

    def test_simulator_has_no_hardware_network_or_process_imports(self):
        tree = ast.parse((ROOT / "orchard_simulator.py").read_text(encoding="utf-8"))
        forbidden = {"usb", "serial", "subprocess", "socket", "requests", "urllib", "ctypes", "win32file", "libimobiledevice", "paramiko"}
        imported = set()
        for n in ast.walk(tree):
            if isinstance(n, ast.Import):
                imported.update(a.name.split(".")[0].lower() for a in n.names)
            elif isinstance(n, ast.ImportFrom) and n.module:
                imported.add(n.module.split(".")[0].lower())
        self.assertFalse(imported & forbidden, imported & forbidden)


if __name__ == "__main__":
    unittest.main(verbosity=2)
