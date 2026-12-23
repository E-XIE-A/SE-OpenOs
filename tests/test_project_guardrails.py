from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def test_pwa_has_no_persistent_browser_storage_apis():
    source = read("ui-pwa/app.js")
    for forbidden in ("localStorage", "sessionStorage", "indexedDB", "caches.open", "document.cookie"):
        assert forbidden not in source


def test_pwa_does_not_request_personal_or_device_data_apis():
    source = read("ui-pwa/app.js")
    for forbidden in (
        "navigator.usb", "navigator.serial", "getUserMedia", "navigator.geolocation",
        "navigator.contacts", "FileSystemHandle", "showOpenFilePicker", "showDirectoryPicker",
    ):
        assert forbidden not in source


def test_service_worker_caches_only_fixed_same_origin_get_assets():
    source = read("ui-pwa/sw.js")
    assert "const STATIC_ASSET_URLS = new Set" in source
    assert "request.method !== 'GET'" in source
    assert "url.origin !== self.location.origin" in source
    assert "STATIC_ASSET_URLS.has(url.href)" in source
    assert "caches.open(CACHE_NAME)" in source


def test_pwa_manifest_is_valid_and_targets_phone_installation():
    import json
    manifest = json.loads(read("ui-pwa/manifest.webmanifest"))
    assert manifest["name"] == "SE OpenOS"
    assert manifest["display"] in {"standalone", "fullscreen"}
    assert manifest["start_url"]
    assert any(icon.get("sizes") == "192x192" for icon in manifest["icons"])
    assert any(icon.get("sizes") == "512x512" for icon in manifest["icons"])


def test_native_app_does_not_link_personal_data_frameworks_or_persist_state():
    source = read("native-ios/Sources/SEOpenOS/SEOpenOSRootView.swift")
    app = read("native-ios/Sources/SEOpenOS/SEOpenOSApp.swift")
    combined = source + "\n" + app
    import re
    for forbidden_framework in ("PhotosUI", "AVFoundation", "Contacts", "CoreLocation", "EventKit"):
        assert not re.search(rf"(?m)^\s*import\s+{forbidden_framework}\b", combined)
    for forbidden_api in ("UserDefaults", "@AppStorage", "@SceneStorage", "NSPersistentContainer", "PHPhotoLibrary", "CNContactStore"):
        assert forbidden_api not in combined
    assert "@State private var notes" in source
    assert "does not replace iOS" in source


def test_native_ci_uses_generic_ios_simulator_without_claiming_se2_emulation():
    workflow = read(".github/workflows/build-ios-app.yml")
    readme = read("README.md")
    assert "macos-26" in workflow and "runs-on: ${{ matrix.os }}" in workflow
    assert "iPhone 16e" in workflow
    assert "not an iPhone SE 2/A13/iOS 16.5 emulator" in workflow
    assert "iPhone SE 2/A13/iOS 16.5 hardware emulator" in readme


def test_generic_kernel_is_explicitly_not_iphone_firmware():
    kernel = read("kernel/kernel.h") + read("kernel/main.c")
    startup = read("kernel/entry.S")
    docs = read("kernel/README.md")
    assert "QEMU" in kernel and "NOT an iPhone" in kernel and "NOT iPhone firmware" in kernel
    assert "not an Apple A13 boot entry" in startup
    assert "not an iphone" in docs.lower()


def test_orchard_real_readiness_blocks_users_no_backup_profile():
    from orchard_simulator import OrchardReadiness, RealReadiness
    result = OrchardReadiness.assess(RealReadiness())
    assert result["ready"] is False
    assert result["status"] == "BLOCKED"
    assert "BACKUP_REQUIRED_BY_UPSTREAM_GUIDE" in result["blockers"]
    assert "D79_INSTALL_UNTESTED" in result["blockers"]
    assert "STORAGE_CHANGE_NOT_AUTHORIZED" in result["blockers"]
    assert result["real_device_actions"] is False


def test_windows_usb_diagnostic_is_read_only_and_avoids_serial_identifiers():
    source = read("windows/ReadOnly-AppleUsbCheck.ps1")
    assert "Get-PnpDevice -PresentOnly" in source
    assert "Select-Object -Property FriendlyName, Status, Class" in source
    for forbidden in (
        "Set-PnpDevice", "Remove-PnpDevice", "Format-Volume", "Clear-Disk",
        "Initialize-Disk", "Invoke-WebRequest", "Start-Process",
    ):
        assert forbidden not in source
    assert "Select-Object -Property FriendlyName, Status, Class" in source
    assert "Select-Object -Property FriendlyName, Status, Class, InstanceId" not in source


def test_project_readme_declares_no_backup_and_no_device_write_policy():
    readme = read("README.md")
    for statement in ("no phone-backup feature", "no personal-data export", "no erase", "firmware flash"): 
        assert statement.lower() in readme.lower()


def test_pwa_search_overlay_has_an_visible_entry_point():
    html = read("ui-pwa/index.html")
    js = read("ui-pwa/app.js")
    assert 'data-action="open-search"' in html
    assert "showOverlay('search-overlay')" in js
    assert 'id="app-search"' in html


def test_native_search_panel_has_an_entry_point_and_filter_field():
    source = read("native-ios/Sources/SEOpenOS/SEOpenOSRootView.swift")
    assert 'accessibilityIdentifier("search-open-button")' in source
    assert 'accessibilityIdentifier("search-field")' in source
    assert 'localizedCaseInsensitiveContains(searchQuery)' in source


def test_pwa_uses_ios_status_bar_instead_of_faking_device_chrome():
    html = read("ui-pwa/index.html")
    assert 'id="notifications-open"' in html
    assert 'id="control-open"' in html
    assert 'class="statusbar"' not in html
    assert 'id="physical-home"' not in html
    assert 'class="home-indicator"' not in html


def test_every_version_label_matches_the_version_file():
    import sys
    sys.path.insert(0, str(ROOT / "tools"))
    import version
    assert version.problems() == []


def test_deployment_assets_are_session_only_and_scoped():
    html = read("ui-pwa/index.html")
    js = read("ui-pwa/app.js")
    sw = read("ui-pwa/sw.js")
    assert "held in memory for this session" in js
    assert '<script src="app.js" defer></script>' in html
    for forbidden in ("localStorage", "sessionStorage", "indexedDB", "document.cookie", "navigator.usb", "getUserMedia"):
        assert forbidden not in js
    assert "STATIC_ASSET_URLS.has(url.href)" in sw
    assert "url.origin !== self.location.origin" in sw
