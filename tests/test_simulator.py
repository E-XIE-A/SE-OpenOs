import ast
import pathlib
import unittest
from simulator import SafetyLab, DeviceProfile, Faults, Policy, Stage, run_fault_campaign

ROOT = pathlib.Path(__file__).resolve().parents[1]


class CompatibilityTests(unittest.TestCase):
    def setUp(self):
        self.lab = SafetyLab()

    def test_target_profile_routes_to_native_package_gate(self):
        r = self.lab.run()
        self.assertFalse(r.ok)
        self.assertEqual(r.code, "NATIVE_OPENOS_PACKAGE_NOT_BUILT")
        self.assertEqual(r.stage, Stage.SAFE_STOP)

    def test_target_profile_is_exact_se2(self):
        p = self.lab.TARGET
        self.assertEqual((p.product_type, p.chip, p.architecture), ("iPhone12,8", "A13 Bionic", "arm64e"))
        self.assertEqual((p.ios_version, p.display_inches, p.resolution), ("16.5", 4.7, "1334x750"))

    def test_ios_16_5_route_is_compatible(self):
        r = self.lab.run()
        self.assertTrue(any("Compatibility gate passed" in x for x in r.events))

    def test_ios_16_5_0_equivalent_is_compatible(self):
        r = self.lab.run(device=DeviceProfile(ios_version="16.5.0"))
        self.assertEqual(r.code, "NATIVE_OPENOS_PACKAGE_NOT_BUILT")

    def test_trollinstallerx_upper_boundary_16_6_1(self):
        r = self.lab.run(device=DeviceProfile(ios_version="16.6.1"))
        self.assertEqual(r.code, "NATIVE_OPENOS_PACKAGE_NOT_BUILT")

    def test_16_6_2_stops_trollinstallerx_gate(self):
        r = self.lab.run(device=DeviceProfile(ios_version="16.6.2"))
        self.assertEqual(r.code, "TROLLINSTALLERX_VERSION_UNSUPPORTED")

    def test_17_4_stops_trollinstallerx_gate(self):
        r = self.lab.run(device=DeviceProfile(ios_version="17.4"))
        self.assertEqual(r.code, "TROLLINSTALLERX_VERSION_UNSUPPORTED")

    def test_bad_version_stops(self):
        for version in ("sixteen-five", "16..5", "", "16.5beta", "-1.2"):
            with self.subTest(version=version):
                self.assertEqual(self.lab.run(device=DeviceProfile(ios_version=version)).code, "INVALID_IOS_VERSION")

    def test_wrong_product_stops(self):
        self.assertEqual(self.lab.run(device=DeviceProfile(product_type="iPhone14,6")).code, "WRONG_DEVICE")

    def test_wrong_chip_stops(self):
        self.assertEqual(self.lab.run(device=DeviceProfile(chip="A15 Bionic")).code, "HARDWARE_MISMATCH")

    def test_wrong_architecture_stops(self):
        self.assertEqual(self.lab.run(device=DeviceProfile(architecture="arm64")).code, "HARDWARE_MISMATCH")


class PreflightTests(unittest.TestCase):
    def setUp(self):
        self.lab = SafetyLab()

    def test_missing_virtual_usb_stops(self):
        self.assertEqual(self.lab.run(faults=Faults(virtual_usb_present=False)).code, "VIRTUAL_DEVICE_NOT_PRESENT")

    def test_connection_faults_stop(self):
        for where in ("connect", "identity", "preflight"):
            with self.subTest(where=where):
                self.assertEqual(self.lab.run(faults=Faults(disconnect_at=where)).code, "SIMULATED_DISCONNECT")

    def test_locked_device_stops(self):
        self.assertEqual(self.lab.run(faults=Faults(locked=True)).code, "DEVICE_LOCKED")

    def test_untrusted_host_stops(self):
        self.assertEqual(self.lab.run(faults=Faults(host_trusted=False)).code, "HOST_NOT_TRUSTED")

    def test_developer_mode_required_for_computer_sideload(self):
        f = Faults(developer_mode=False, installer_source="computer_sideload")
        self.assertEqual(self.lab.run(faults=f).code, "DEVELOPER_MODE_REQUIRED")

    def test_developer_mode_not_overapplied_to_jailbreaks_app_path(self):
        f = Faults(developer_mode=False, installer_source="jailbreaks_app")
        self.assertEqual(self.lab.run(faults=f).code, "NATIVE_OPENOS_PACKAGE_NOT_BUILT")

    def test_unknown_installer_source_stops(self):
        self.assertEqual(self.lab.run(faults=Faults(installer_source="random_site")).code, "INSTALLER_SOURCE_UNKNOWN")

    def test_battery_policy_gate(self):
        self.assertEqual(self.lab.run(faults=Faults(battery_percent=49)).code, "BATTERY_POLICY_GATE")

    def test_storage_policy_gate(self):
        self.assertEqual(self.lab.run(faults=Faults(free_space_mb=299)).code, "STORAGE_POLICY_GATE")

    def test_battery_and_storage_thresholds_are_project_policy(self):
        self.assertEqual(self.lab.policy.minimum_battery_percent, 50)
        self.assertEqual(self.lab.policy.minimum_free_space_mb, 300)


class PackageAndRuntimeTests(unittest.TestCase):
    def setUp(self):
        self.lab = SafetyLab()

    def test_native_package_absence_stops_before_staging(self):
        r = self.lab.run()
        self.assertEqual(r.code, "NATIVE_OPENOS_PACKAGE_NOT_BUILT")
        self.assertNotIn("virtual staging", r.simulated_state)

    def test_hypothetical_verified_package_only_reaches_dry_run(self):
        r = self.lab.run(faults=Faults(package_present=True))
        self.assertTrue(r.ok)
        self.assertEqual(r.stage, Stage.DRY_RUN_READY)
        self.assertIn("dry-run validation complete", r.simulated_state)
        self.assertNotIn("native package installed", r.simulated_state)

    def test_package_hash_mismatch_stops(self):
        f = Faults(package_present=True, package_hash_valid=False)
        self.assertEqual(self.lab.run(faults=f).code, "PACKAGE_HASH_MISMATCH")

    def test_manifest_invalid_stops(self):
        f = Faults(package_present=True, package_manifest_valid=False)
        self.assertEqual(self.lab.run(faults=f).code, "PACKAGE_MANIFEST_INVALID")

    def test_architecture_mismatch_stops(self):
        f = Faults(package_present=True, package_architecture_valid=False)
        self.assertEqual(self.lab.run(faults=f).code, "PACKAGE_ARCHITECTURE_MISMATCH")

    def test_bundle_id_invalid_stops(self):
        f = Faults(package_present=True, package_bundle_id_valid=False)
        self.assertEqual(self.lab.run(faults=f).code, "PACKAGE_BUNDLE_ID_INVALID")

    def test_unapproved_provenance_stops(self):
        f = Faults(package_present=True, package_provenance_approved=False)
        self.assertEqual(self.lab.run(faults=f).code, "PACKAGE_PROVENANCE_UNVERIFIED")

    def test_app_launch_failure_stops(self):
        f = Faults(package_present=True, app_launch_check_fails=True)
        self.assertEqual(self.lab.run(faults=f).code, "APP_LAUNCH_TEST_FAILED")

    def test_jailbreak_crash_stops(self):
        self.assertEqual(self.lab.run(faults=Faults(jailbreak_attempt_crashes=True)).code, "JAILBREAK_ATTEMPT_CRASHED")

    def test_reboot_stops_and_explains_semi_untethered(self):
        r = self.lab.run(faults=Faults(reboot_occurs=True))
        self.assertEqual(r.code, "DEVICE_REBOOTED")
        self.assertTrue(any("semi-untethered" in e for e in r.events))

    def test_no_jailbreak_app_stops(self):
        self.assertEqual(self.lab.run(faults=Faults(jailbreak_app_installed=False)).code, "JAILBREAK_APP_NOT_INSTALLED")

    def test_staging_disconnect_discards_virtual_stage(self):
        f = Faults(package_present=True, disconnect_at="staging")
        r = self.lab.run(faults=f)
        self.assertEqual(r.code, "STAGING_ABORTED")
        self.assertNotIn("virtual staging", r.simulated_state)

    def test_commit_interruption_discards_virtual_stage(self):
        f = Faults(package_present=True, disconnect_at="commit")
        r = self.lab.run(faults=f)
        self.assertEqual(r.code, "COMMIT_INTERRUPTED")
        self.assertNotIn("virtual staging", r.simulated_state)
        self.assertIn("virtual staging discarded", r.simulated_state)

    def test_respring_failure_discards_virtual_stage(self):
        f = Faults(package_present=True, respring_fails=True)
        r = self.lab.run(faults=f)
        self.assertEqual(r.code, "POSTINSTALL_HEALTH_CHECK_FAILED")
        self.assertNotIn("virtual staging", r.simulated_state)

    def test_postinstall_disconnect_discards_virtual_stage(self):
        f = Faults(package_present=True, disconnect_at="postinstall")
        r = self.lab.run(faults=f)
        self.assertEqual(r.code, "POSTINSTALL_HEALTH_CHECK_FAILED")
        self.assertNotIn("virtual staging", r.simulated_state)

    def test_fault_campaign_rejects_nonpositive_iterations(self):
        for count in (0, -1):
            with self.subTest(count=count):
                with self.assertRaises(ValueError):
                    run_fault_campaign(count, 1)


class PrivacyAndSafetyTests(unittest.TestCase):
    def setUp(self):
        self.lab = SafetyLab()

    def test_all_forbidden_operations_are_blocked(self):
        for op in sorted(self.lab.FORBIDDEN):
            with self.subTest(operation=op):
                r = self.lab.request_operation(op)
                self.assertFalse(r.ok)
                self.assertEqual(r.code, "POLICY_BLOCK")
                self.assertEqual(r.real_device_changes, [])

    def test_policy_cannot_be_weakened(self):
        for changes in (
            {"allow_backup": True}, {"allow_personal_data_read": True},
            {"allow_data_export": True}, {"allow_erase": True},
            {"allow_restore": True}, {"allow_firmware_flash": True},
            {"allow_bootloader_unlock": True}, {"allow_real_usb": True},
        ):
            with self.subTest(changes=changes):
                p = Policy(**changes)
                self.assertEqual(self.lab.run(policy=p).code, "PRIVACY_POLICY_TAMPERED")

    def test_every_result_has_empty_real_device_changes(self):
        cases = [
            self.lab.run(),
            self.lab.run(faults=Faults(package_present=True)),
            self.lab.run(faults=Faults(locked=True)),
            self.lab.run(device=DeviceProfile(product_type="wrong")),
        ]
        self.assertTrue(all(r.real_device_changes == [] for r in cases))

    def test_success_is_explicitly_dry_run(self):
        r = self.lab.run(faults=Faults(package_present=True))
        self.assertEqual(r.code, "DRY_RUN_READY")
        self.assertTrue(any("No installation" in e for e in r.events))

    def test_simulator_source_has_no_hardware_or_network_imports(self):
        tree = ast.parse((ROOT / "simulator.py").read_text(encoding="utf-8"))
        forbidden = {"usb", "serial", "subprocess", "socket", "requests", "urllib", "ctypes", "win32file", "libimobiledevice"}
        imported = set()
        for n in ast.walk(tree):
            if isinstance(n, ast.Import):
                imported.update(a.name.split(".")[0].lower() for a in n.names)
            elif isinstance(n, ast.ImportFrom) and n.module:
                imported.add(n.module.split(".")[0].lower())
        self.assertFalse(imported & forbidden, imported & forbidden)

    def test_randomized_campaign_no_invariant_violations(self):
        for seed in (20261220, 20261221, 20261222):
            with self.subTest(seed=seed):
                r = run_fault_campaign(5000, seed)
                self.assertEqual(r["iterations_completed"], 5000)
                self.assertEqual(r["invariant_violations"], 0)

    def test_pwa_user_content_store_is_volatile_memory_only(self):
        source = (ROOT / "ui-pwa" / "app.js").read_text(encoding="utf-8")
        self.assertIn("const volatileStore = new Map()", source)
        self.assertNotIn("localStorage", source)
        self.assertNotIn("indexedDB", source)

    def test_pwa_app_logic_has_no_personal_data_or_device_io_apis(self):
        source = (ROOT / "ui-pwa" / "app.js").read_text(encoding="utf-8")
        forbidden = ("navigator.usb", "navigator.serial", "getUserMedia", "mediaDevices", "XMLHttpRequest", "WebSocket", "fetch(")
        for api in forbidden:
            with self.subTest(api=api):
                self.assertNotIn(api, source)

    def test_service_worker_is_static_asset_allowlist_only(self):
        source = (ROOT / "ui-pwa" / "sw.js").read_text(encoding="utf-8")
        self.assertIn("STATIC_ASSET_URLS", source)
        self.assertIn("url.origin !== self.location.origin", source)
        self.assertIn("!STATIC_ASSET_URLS.has(url.href)", source)
        self.assertIn("request.method !== 'GET'", source)
        self.assertNotIn("cache.put(request", source)


if __name__ == "__main__":
    unittest.main(verbosity=2)
