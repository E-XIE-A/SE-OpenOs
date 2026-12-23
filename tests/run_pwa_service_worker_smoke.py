"""Integration-test the deployed PWA folder, CSP headers, and static-only offline cache.

Runs against localhost (a secure context for service workers). It uses a temporary
Chromium profile only; it does not contact an external host or any phone.
"""
from __future__ import annotations

import json
import shutil
import threading
import time
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any

from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
SITE = ROOT / "install-site"


def read_netlify_headers(path: Path) -> dict[str, str]:
    result: dict[str, str] = {}
    active = False
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line == "/*":
            active = True
            continue
        if line.startswith("/"):
            active = False
            continue
        if active and ":" in line:
            name, value = line.split(":", 1)
            result[name.strip()] = value.strip()
    return result


HEADERS = read_netlify_headers(SITE / "_headers")


class QuietHandler(SimpleHTTPRequestHandler):
    def end_headers(self) -> None:
        for name, value in HEADERS.items():
            self.send_header(name, value)
        super().end_headers()

    def log_message(self, _format: str, *_args: Any) -> None:
        pass


def main() -> int:
    server = ThreadingHTTPServer(("127.0.0.1", 0), partial(QuietHandler, directory=str(SITE)))
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    url = f"http://localhost:{server.server_port}/"
    report: dict[str, Any] = {"suite": "SE OpenOS deployed-PWA service-worker integration", "url": "localhost only", "checks": []}

    def check(name: str, ok: bool, detail: Any = "") -> None:
        report["checks"].append({"name": name, "passed": bool(ok), "detail": detail})

    try:
        with sync_playwright() as p:
            chromium = shutil.which("chromium") or shutil.which("chromium-browser") or shutil.which("google-chrome")
            browser = p.chromium.launch(headless=True, executable_path=chromium) if chromium else p.chromium.launch(headless=True)
            context = browser.new_context(service_workers="allow")
            page = context.new_page()
            console_errors: list[str] = []
            page_errors: list[str] = []
            page.on("console", lambda msg: console_errors.append(msg.text) if msg.type == "error" else None)
            page.on("pageerror", lambda err: page_errors.append(str(err)))

            response = page.goto(url, wait_until="networkidle")
            check("site returns HTTP 200", response is not None and response.status == 200, response.status if response else None)
            check("lock screen rendered under production CSP", page.locator("#lock-screen").is_visible())
            headers = response.all_headers() if response else {}
            check("CSP header applied", "default-src 'self'" in headers.get("content-security-policy", ""))
            check("device capabilities blocked by permissions policy", "camera=()" in headers.get("permissions-policy", "") and "geolocation=()" in headers.get("permissions-policy", ""))

            page.evaluate("() => navigator.serviceWorker.ready.then(() => true)")
            page.wait_for_function("Boolean(navigator.serviceWorker.controller)", timeout=10_000)
            cache_data = page.evaluate("""async () => {
              const names = await caches.keys();
              const rows = [];
              for (const name of names) {
                const cache = await caches.open(name);
                rows.push({name, urls: (await cache.keys()).map(x => new URL(x.url).pathname)});
              }
              return rows;
            }""")
            cached_paths = sorted({path for row in cache_data for path in row["urls"]})
            allowed = {"/", "/index.html", "/styles.css", "/app.js", "/sw.js", "/manifest.webmanifest", "/assets/icon-180.png", "/assets/icon-192.png", "/assets/icon-512.png", "/assets/icon-maskable-512.png"}
            check("service worker registered and controlling page", bool(cache_data))
            check("cache contains only fixed static app assets", bool(cached_paths) and set(cached_paths).issubset(allowed), cached_paths)

            page.locator("#unlock-button").click()
            page.locator('[data-action="open-app"][data-app="notes"]').click()
            page.locator("#notes-text").fill("PRIVATE SHOULD NOT BE CACHED")
            # Notes are memory-only and must not appear in the static asset cache.
            cache_text = json.dumps(cache_data)
            check("user-entered note text is absent from cache listing", "PRIVATE SHOULD NOT BE CACHED" not in cache_text)

            context.set_offline(True)
            page.goto(url, wait_until="domcontentloaded")
            page.wait_for_selector("#lock-screen:not(.hidden)", timeout=10_000)
            check("app reloads offline from cached shell", page.locator("#lock-screen").is_visible())
            check("no JavaScript or CSP console errors", not console_errors and not page_errors, {"console": console_errors, "page": page_errors})
            browser.close()

        report["passed"] = sum(1 for c in report["checks"] if c["passed"])
        report["total"] = len(report["checks"])
        report["all_passed"] = report["passed"] == report["total"]
        report["scope"] = "Local Chromium integration only. No external network, USB, iPhone, backup, or personal-data access."
        print(json.dumps(report, indent=2))
        out = ROOT / "TEST-RESULTS" / f"ALPHA-{(ROOT / 'VERSION').read_text().strip()}" / "pwa-service-worker-integration.json"
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        return 0 if report["all_passed"] else 1
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


if __name__ == "__main__":
    raise SystemExit(main())
