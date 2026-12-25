"""Drives the web page in Chromium, as a phone with a touch screen. Used by tests/test_web_emulator.py and by hand:

  python3 web/tests/browser.py [site|one-file] [--shot FILE]      start it, take a picture, say how long it took
"""
from __future__ import annotations
import re
import sys
import threading
import time
from contextlib import contextmanager
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from playwright.sync_api import sync_playwright

BUILD = Path(__file__).resolve().parents[1] / "build"
PHONE = {"viewport": {"width": 375, "height": 667}, "device_scale_factor": 2, "is_mobile": True, "has_touch": True}


class Handler(SimpleHTTPRequestHandler):
    extensions_map = {**SimpleHTTPRequestHandler.extensions_map, ".wasm": "application/wasm", ".webmanifest": "application/manifest+json"}

    def log_message(self, *_):
        pass


@contextmanager
def server(folder: Path = BUILD / "site"):
    """A web server for this computer only. Yields its address; .shutdown() of the object makes the page's server vanish."""
    it = ThreadingHTTPServer(("127.0.0.1", 0), partial(Handler, directory=str(folder)))
    threading.Thread(target=it.serve_forever, daemon=True).start()
    it.url = f"http://localhost:{it.server_port}/"
    try:
        yield it
    finally:
        it.shutdown()
        it.server_close()


class Phone:
    """One page that shows SE OpenOS. frame: where it runs, the page itself or a frame in it."""

    def __init__(self, page, frame=None):
        self.page, self.frame = page, frame or page
        self.errors: list[str] = []
        page.on("pageerror", lambda e: self.errors.append(str(e)))
        page.on("console", lambda m: self.errors.append(m.text) if m.type == "error" else None)

    def js(self, code, arg=None):
        return self.frame.evaluate(code, arg)

    def text(self) -> str:
        return self.js("seOpenos.text").replace("\r", "")

    def wait(self, pattern: str, seconds: float = 60, after: int = 0) -> int:
        """Until the guest has printed this; returns where the match ends, for the next wait."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if hit := re.compile(pattern).search(self.text(), after):
                return hit.end()
            time.sleep(0.05)
        raise AssertionError(f"never printed {pattern!r}. The end is {self.text()[-400:]!r}. State: {self.js('seOpenos.state()')}, "
                             f"cover: {self.frame.locator('#cover-text').inner_text()!r}, errors: {self.errors}")

    def running(self, seconds: float = 60) -> None:
        self.frame.wait_for_function("window.seOpenos && seOpenos.state() === 'running'", timeout=seconds * 1000)

    def quiet(self, ms: int = 400, seconds: float = 20) -> None:
        """Until the picture has not changed for a while."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if self.js("performance.now() - seOpenos.shown") > ms:
                return
            time.sleep(0.05)

    def place(self, x, y):
        """A point of the guest's screen, in coordinates of the page."""
        box, (w, h) = self.frame.locator("#screen").bounding_box(), self.js("seOpenos.size()")
        return box["x"] + (x + 0.5) * box["width"] / w, box["y"] + (y + 0.5) * box["height"] / h

    def tap(self, x, y):
        self.page.touchscreen.tap(*self.place(x, y))

    def pixels(self):
        """The picture as the guest drew it: (width, height, RGBA bytes)."""
        import base64
        w, h, data = self.js("""() => { const c = document.getElementById('screen'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
            let s = ''; for (let i = 0; i < d.length; i += 30000) s += String.fromCharCode(...d.subarray(i, i + 30000)); return [c.width, c.height, btoa(s)]; }""")
        return w, h, base64.b64decode(data)


@contextmanager
def chromium():
    with sync_playwright() as p:
        browser = p.chromium.launch()
        try:
            yield browser
        finally:
            browser.close()


FRAME = "<!DOCTYPE html><meta name=viewport content='width=device-width'><style>body{margin:0;background:#333}iframe{border:0;width:100%;height:100vh;display:block}</style>"


def in_sandbox(context) -> Phone:
    """The one-file version in a closed-off frame, as a site that shows other people's pages does it."""
    page = context.new_page()
    page.set_content(FRAME + '<iframe sandbox="allow-scripts" id="f"></iframe>')
    page.evaluate("html => { document.getElementById('f').srcdoc = html; }", (BUILD / "se-openos.html").read_text(encoding="utf-8"))
    frame = page.locator("#f").element_handle().content_frame()
    return Phone(page, frame)


def main() -> int:
    what = next((a for a in sys.argv[1:] if not a.startswith("--")), "site")
    shot = sys.argv[sys.argv.index("--shot") + 1] if "--shot" in sys.argv else None
    with chromium() as browser, server() as web:
        context = browser.new_context(**PHONE)
        start = time.monotonic()
        if what == "one-file":
            phone = in_sandbox(context)
        else:
            phone = Phone(context.new_page())
            phone.page.goto(web.url)
        phone.running()
        print(f"running after {time.monotonic() - start:.2f} s, size {phone.js('seOpenos.size()')}, in a worker: {phone.js('!!window.Worker')}, note: {phone.frame.locator('#strip-note').inner_text()!r}")
        phone.wait("openos> ")
        phone.quiet()
        phone.tap(60, 210)
        time.sleep(1)
        phone.quiet()
        if shot:
            phone.page.screenshot(path=shot)
        print("the end of its text:", phone.text()[-60:].encode(), "errors:", phone.errors, "pictures:", phone.js("seOpenos.pictures"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
