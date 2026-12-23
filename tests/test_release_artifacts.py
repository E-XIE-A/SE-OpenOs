from pathlib import Path
import struct

ROOT = Path(__file__).resolve().parents[1]


def _elf():
    path = ROOT / "kernel" / "kernel.elf"
    assert path.exists(), "Build kernel/kernel.elf before running release-artifact tests"
    return path.read_bytes()


def test_kernel_is_little_endian_elf64_aarch64_executable():
    blob = _elf()
    assert blob[:4] == b"\x7fELF"
    assert blob[4] == 2  # ELFCLASS64
    assert blob[5] == 1  # ELFDATA2LSB
    assert struct.unpack_from("<H", blob, 16)[0] == 2  # ET_EXEC
    assert struct.unpack_from("<H", blob, 18)[0] == 183  # EM_AARCH64
    assert struct.unpack_from("<Q", blob, 24)[0] == 0x40200000


def test_kernel_has_loadable_executable_entry_and_zero_fill_region():
    blob = _elf()
    phoff = struct.unpack_from("<Q", blob, 32)[0]
    phentsize = struct.unpack_from("<H", blob, 54)[0]
    phnum = struct.unpack_from("<H", blob, 56)[0]
    assert phentsize == 56
    loads = []
    for index in range(phnum):
        p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = struct.unpack_from(
            "<IIQQQQQQ", blob, phoff + index * phentsize
        )
        if p_type == 1:  # PT_LOAD
            assert p_memsz >= p_filesz
            loads.append((p_flags, p_paddr, p_filesz, p_memsz))
    entry = struct.unpack_from("<Q", blob, 24)[0]
    assert any((flags & 1) and start <= entry < start + filesz for flags, start, filesz, memsz in loads), "entry is physical"
    assert any(memsz > filesz for flags, start, filesz, memsz in loads), "Expected a BSS/zero-fill segment"


def test_kernel_banner_explicitly_disclaims_iphone_firmware():
    blob = _elf()
    assert b"SE OpenOS generic AArch64 kernel" in blob
    assert b"This is a generic QEMU kernel, not iPhone firmware." in blob


def test_ci_uses_current_macos_runner_and_never_claims_to_emulate_se2():
    workflow = (ROOT / ".github/workflows/build-ios-app.yml").read_text(encoding="utf-8")
    assert "macos-26" in workflow and "runs-on: ${{ matrix.os }}" in workflow
    assert "xcode-select -p" in workflow
    assert '"iPhone 16e"' in workflow
    assert "not an iPhone SE 2/A13/iOS 16.5 emulator" in workflow
    assert "iPhone SE (2nd generation)" not in workflow


def test_native_ui_tests_cover_core_pages_and_privacy_disclosure():
    tests = (ROOT / "native-ios/Tests/SEOpenOSUITests/SEOpenOSUITests.swift").read_text(encoding="utf-8")
    required = [
        "testLaunchAndUnlockToHome",
        "testSettingsShowsCorrectHardwareProfile",
        "testNotesEditorIsAvailableWithoutDataPermissions",
        "testCalculatorBasicAddition",
        "testAboutPageStatesThisIsNotFirmware",
    ]
    for name in required:
        assert name in tests
    assert "testCalculatorDivisionByZeroShowsError" in tests
    assert "testNotesAreVolatileAcrossAppRelaunch" in tests
    assert "testControlCenterTogglesAreDemoOnly" in tests


def test_native_ui_test_source_has_expected_accessibility_identifiers():
    source = (ROOT / "native-ios/Sources/SEOpenOS/SEOpenOSRootView.swift").read_text(encoding="utf-8")
    for identifier in ["unlock-button", 'accessibilityIdentifier("app-\\(app.id)")', "notes-editor", "calculator-display"]:
        assert identifier in source


def test_offline_ci_runs_repeated_regressions_campaigns_and_qemu_boot():
    workflow = (ROOT / ".github/workflows/offline-validation.yml").read_text(encoding="utf-8")
    assert "runs-on: ubuntu-latest" in workflow
    assert "for run in 1 2 3 4 5" in workflow
    assert "simulator.py campaign 100000" in workflow
    assert "orchard_simulator.py --campaign 10000" in workflow
    assert "bash kernel/run-qemu-test.sh" in workflow
    assert "node --test virtual-device-lab/core.test.js" in workflow


def test_install_site_is_netlify_ready_and_has_root_index():
    site = ROOT / "install-site"
    assert (site / "index.html").is_file()
    assert (site / "manifest.webmanifest").is_file()
    assert (site / "sw.js").is_file()
    assert (site / "app.js").is_file()
    assert (site / "styles.css").is_file()
    assert (site / "assets/icon-180.png").is_file()
    manifest = __import__("json").loads((site / "manifest.webmanifest").read_text(encoding="utf-8"))
    assert manifest["name"] == "SE OpenOS"
    assert manifest["display"] == "standalone"


def test_install_site_has_restrictive_host_headers():
    headers = (ROOT / "install-site/_headers").read_text(encoding="utf-8")
    assert "camera=()" in headers
    assert "microphone=()" in headers
    assert "geolocation=()" in headers
    assert "usb=()" in headers
    assert "connect-src 'self'" in headers
    assert "script-src 'self'" in headers
    assert "default-src 'self'" in headers
    assert "object-src 'none'" in headers
    assert "X-Content-Type-Options: nosniff" in headers
    assert "X-Robots-Tag: noindex, nofollow" in headers
    assert "/sw.js" in headers and "Cache-Control: no-cache" in headers


def test_kernel_runner_never_calls_phone_tools():
    script = (ROOT / "kernel/run-qemu-test.sh").read_text(encoding="utf-8") + (ROOT / "tests/run_kernel_qemu.py").read_text(encoding="utf-8")
    assert "This is not an iPhone SE 2/A13 hardware test." in script
    for forbidden in ("idevicerestore", "irecovery", "dfu-util", "usbmuxd", "Erase All Content"):
        assert forbidden not in script


def test_native_ui_tests_cover_safe_demo_apps_and_navigation():
    tests = (ROOT / "native-ios/Tests/SEOpenOSUITests/SEOpenOSUITests.swift").read_text(encoding="utf-8")
    for name in (
        "testPhoneAppClearlyStatesCallsAreNotPlaced",
        "testMessagesAppClearlyStatesMessagesStayLocal",
        "testFilesAppDoesNotScanPersonalDocuments",
        "testAppNavigationReturnsToHome",
    ):
        assert name in tests


def test_install_site_is_exactly_the_tested_pwa_source():
    for name in ("index.html", "app.js", "styles.css", "sw.js", "manifest.webmanifest"):
        assert (ROOT / "install-site" / name).read_bytes() == (ROOT / "ui-pwa" / name).read_bytes(), name


def test_install_instructions_use_drag_drop_and_disclose_public_hosting():
    guide = (ROOT / "install-site/INSTALL-ON-IPHONE.md").read_text(encoding="utf-8").lower()
    assert "app.netlify.com/drop" in guide
    assert "add to home screen" in guide
    assert "public by url" in guide
    assert "visitor's ip address" in guide
    assert "github pages" not in guide


def test_service_worker_integration_suite_is_wired_to_ci():
    runner = (ROOT / "tests/run_pwa_service_worker_smoke.py").read_text(encoding="utf-8")
    workflow = (ROOT / ".github/workflows/offline-validation.yml").read_text(encoding="utf-8")
    assert "ThreadingHTTPServer" in runner
    assert "navigator.serviceWorker.controller" in runner
    assert "context.set_offline(True)" in runner
    assert "_headers" in runner
    assert "tests/run_pwa_service_worker_smoke.py" in workflow
