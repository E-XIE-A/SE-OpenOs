"""Real Chromium interaction smoke tests for the SE OpenOS mobile PWA.

Runs entirely in a fresh about:blank document: assets are read from this project
and inlined into the test page. No local server, external network, USB, or phone
is used. Requires the optional requirements-browser.txt dependency.
"""
from __future__ import annotations

import argparse
import json
import shutil
from pathlib import Path
from typing import Any

from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
PWA = ROOT / "ui-pwa"
HTML = (PWA / "index.html").read_text(encoding="utf-8")
CSS = (PWA / "styles.css").read_text(encoding="utf-8")
JS = (PWA / "app.js").read_text(encoding="utf-8")
HTML = HTML.replace('<link rel="stylesheet" href="styles.css">', "")
HTML = HTML.replace('<script src="app.js" defer></script>', "")


def build_page(browser: Any, width: int = 390, height: int = 844):
    page = browser.new_page(
        viewport={"width": width, "height": height},
        device_scale_factor=2,
        is_mobile=True,
        has_touch=True,
    )
    page.set_default_timeout(5_000)
    page.set_content(HTML, wait_until="load")
    page.add_style_tag(content=CSS)
    page.add_script_tag(content=JS)
    return page


def run_one(browser: Any, run_number: int) -> dict[str, Any]:
    checks: list[dict[str, Any]] = []
    errors: list[str] = []
    external_requests: list[str] = []

    def check(name: str, condition: bool, detail: str = "") -> None:
        passed = bool(condition)
        checks.append({"name": name, "passed": passed, "detail": detail})
        if not passed:
            errors.append(name)

    page = build_page(browser)
    page.on("pageerror", lambda error: errors.append(f"pageerror: {error}"))
    page.on(
        "console",
        lambda message: errors.append(f"console: {message.text}")
        if message.type == "error" else None,
    )
    page.on("request", lambda request: external_requests.append(request.url))

    check("document title", page.title() == "SE OpenOS", page.title())
    check("lock screen appears on launch", page.locator("#lock-screen").is_visible())
    check("installed layout fills viewport", abs(page.locator("#device").evaluate("el => el.getBoundingClientRect().width") - page.evaluate("window.innerWidth")) <= 1)
    check("no fake physical home button is drawn", page.locator("#physical-home").count() == 0)
    check("no fake home indicator is drawn", page.locator(".home-indicator").count() == 0)
    page.locator("#unlock-button").click()
    check("unlock opens home screen", page.locator("#home-screen").is_visible())

    app_ids = [
        "phone", "messages", "browser", "music", "photos", "camera", "settings",
        "files", "notes", "calendar", "clock", "store", "calculator", "weather",
        "contacts", "about",
    ]
    for app_id in app_ids:
        page.locator(f'[data-action="open-app"][data-app="{app_id}"]').first.click()
        visible = page.locator("#app-screen").is_visible()
        content = page.locator("#app-content").inner_text().strip()
        check(f"launch app {app_id}", visible and bool(content), content[:80])
        page.locator("#app-back").click()

    # Search now has a real entry point on the home widget.
    check("home search entry point exists", page.locator('[data-action="open-search"]').is_visible())
    page.locator('[data-action="open-search"]').click()
    check("search overlay opens", page.locator("#search-overlay").is_visible())
    page.locator("#app-search").fill("calculator")
    check(
        "search filters to calculator",
        "Calculator" in page.locator("#search-results").inner_text(),
    )
    page.locator('#search-results [data-app="calculator"]').click()
    check("search result launches app", page.locator("#app-title").inner_text() == "Calculator")
    page.locator("#app-back").click()

    # Notes: content must stay volatile and disappear in a fresh app instance.
    page.locator('#app-grid [data-app="notes"]').click()
    page.locator("#notes-text").fill("PRIVATE VOLATILE TEST")
    page.locator('[data-action="save-note"]').click()
    check("notes save reports success", "saved" in page.locator("#toast").inner_text().lower())
    fresh = build_page(browser)
    fresh.locator("#unlock-button").click()
    fresh.locator('#app-grid [data-app="notes"]').click()
    check(
        "notes do not persist after fresh load",
        "PRIVATE VOLATILE TEST" not in fresh.locator("#notes-text").input_value(),
    )

    # Calculator positive and divide-by-zero cases.
    fresh.locator("#app-back").click()
    fresh.locator('#app-grid [data-app="calculator"]').click()
    for key in ["2", "+", "3", "="]:
        fresh.locator(f'[data-action="calculator-key"][data-key="{key}"]').click()
    check("calculator 2 + 3", fresh.locator("#calc-display").inner_text() == "5")
    fresh.locator('[data-action="calculator-key"][data-key="C"]').click()
    for key in ["8", "÷", "0", "="]:
        fresh.locator(f'[data-action="calculator-key"][data-key="{key}"]').click()
    check("calculator handles divide by zero", fresh.locator("#calc-display").inner_text() == "Error")

    # Virtual file-system behavior.
    fresh.locator("#app-back").click()
    fresh.locator('#app-grid [data-app="files"]').click()
    fresh.locator('[data-action="new-file"]').click()
    check("create virtual file", "new-file" in fresh.locator("#file-list").inner_text())
    fresh.locator('[data-action="open-file"]').last.click()
    fresh.locator("#file-text").fill("VIRTUAL CONTENT ONLY")
    fresh.locator('[data-action="save-file"]').click()
    check("save virtual file", "saved" in fresh.locator("#toast").inner_text().lower())

    # Control center, notification center, and radio isolation.
    fresh.locator("#app-back").click()
    fresh.locator("#control-open").click()
    check("control center opens", fresh.locator("#control-center").is_visible())
    fresh.locator('#control-center [data-key="bluetooth"]').click()
    check("Bluetooth toggle is simulated", "Bluetooth · On" in fresh.locator("#control-grid").inner_text())
    fresh.locator('#control-center [data-action="close-overlays"]').click()
    fresh.locator("#notifications-open").click()
    check("notification center opens", fresh.locator("#notification-list").is_visible())
    fresh.locator("#clear-notifications").click()
    check("clear notifications", "Welcome" not in fresh.locator("#notification-list").inner_text())
    fresh.locator('#notification-center [data-action="close-overlays"]').click()

    # Phone/messages/browser/camera are demo-only, never real device operations.
    fresh.locator('#dock [data-app="phone"]').click()
    fresh.locator('[data-action="digit"][data-value="5"]').click()
    fresh.locator('[data-action="call"]').click()
    check("phone app does not place calls", "no call was placed" in fresh.locator("#toast").inner_text().lower())
    fresh.locator("#app-back").click()
    fresh.locator('#dock [data-app="browser"]').click()
    fresh.locator('#web-form input[name="query"]').fill("example.com")
    fresh.locator("#web-form button").click()
    check("browser demo does not send queries", "not sent anywhere" in fresh.locator("#web-result").inner_text().lower())
    fresh.locator("#app-back").click()
    fresh.locator('#app-grid [data-app="camera"]').click()
    fresh.locator('[data-action="capture-photo"]').click()
    check("camera creates demo-only photo", "Demo photo created" in fresh.locator("#toast").inner_text())
    fresh.locator("#app-back").click()

    # Settings privacy reset, wallpaper and volume/brightness are visual-only.
    fresh.locator('#app-grid [data-app="settings"]').click()
    fresh.on("dialog", lambda dialog: dialog.accept())
    fresh.locator('[data-action="wallpaper"][data-value="1"]').click()
    check("wallpaper switch", "wallpaper-violet" in fresh.locator("#screen").get_attribute("class"))
    fresh.locator('[data-action="clear-session-data"]').click()
    check("clear session content", "cleared" in fresh.locator("#toast").inner_text().lower())
    fresh.locator('[data-action="shutdown"]').click()
    check("power-off screen appears", fresh.locator("#power-screen").is_visible())
    fresh.locator("#power-on").click()
    check("power-on returns to lock screen", fresh.locator("#lock-screen").is_visible())

    # Check privacy/code properties and runtime behavior.
    check("no persistent localStorage API", "localStorage" not in JS)
    check("no persistent sessionStorage API", "sessionStorage" not in JS)
    check("no IndexedDB API", "indexedDB" not in JS)
    check(
        "no personal-data APIs",
        not any(token in JS for token in (
            "navigator.contacts", "navigator.geolocation", "getUserMedia",
            "navigator.clipboard", "showOpenFilePicker", "showDirectoryPicker",
        )),
    )
    check("no external network requests", not external_requests, json.dumps(external_requests))
    check("no browser runtime errors", not errors, json.dumps(errors))

    page.close()
    fresh.close()

    # Check the phone-shaped layout at common viewport widths.
    layout_results = []
    for width, height in [(320, 568), (375, 667), (390, 844), (430, 932)]:
        view = build_page(browser, width, height)
        metrics = view.evaluate("""() => ({
            bodyClient: document.documentElement.clientWidth,
            bodyScroll: document.documentElement.scrollWidth,
            screenClient: document.querySelector('#screen').clientWidth,
            screenScroll: document.querySelector('#screen').scrollWidth,
            deviceWidth: document.querySelector('#device').getBoundingClientRect().width
        })""")
        okay = metrics["bodyScroll"] <= metrics["bodyClient"] + 1 and metrics["screenScroll"] <= metrics["screenClient"] + 1
        layout_results.append({"width": width, "height": height, "passed": okay, "metrics": metrics})
        view.close()
    check("responsive layout has no horizontal overflow", all(x["passed"] for x in layout_results), json.dumps(layout_results))

    return {
        "run": run_number,
        "passed": sum(1 for item in checks if item["passed"]),
        "total": len(checks),
        "checks": checks,
        "errors": errors,
        "external_requests": external_requests,
        "layout": layout_results,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.repeat < 1 or args.repeat > 20:
        parser.error("--repeat must be between 1 and 20")

    runs = []
    with sync_playwright() as playwright:
        system_chromium = shutil.which("chromium") or shutil.which("chromium-browser") or shutil.which("google-chrome")
        launch_options = {"headless": True}
        if system_chromium:
            launch_options["executable_path"] = system_chromium
        browser = playwright.chromium.launch(**launch_options)
        for number in range(1, args.repeat + 1):
            runs.append(run_one(browser, number))
        browser.close()

    summary = {
        "suite": "SE OpenOS PWA Chromium interaction smoke suite",
        "repeat_count": args.repeat,
        "passed": sum(item["passed"] for item in runs),
        "total": sum(item["total"] for item in runs),
        "all_passed": all(not item["errors"] and item["passed"] == item["total"] for item in runs),
        "runs": runs,
        "scope": "Browser UI simulation only. No external network, USB, personal data, or physical phone access.",
    }
    rendered = json.dumps(summary, indent=2)
    print(rendered)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(rendered + "\n", encoding="utf-8")
    return 0 if summary["all_passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
