"""SE OpenOS in the browser of an iPhone SE: serves the page on this computer, opens it in Safari on a
simulated iPhone and uses it with a finger.

    python3 tests/web_on_iphone.py --site install-site --out pictures                 on a Mac with Xcode
    python3 tests/web_on_iphone.py --site install-site --out pictures --browser chrome    a quick try on any computer

Safari is driven by Apple's safaridriver over plain HTTP (the W3C WebDriver protocol), the simulator by simctl.
Only the standard library is needed. A simulated iPhone runs Apple's real Safari, but with the processor and
the memory of the Mac: it shows whether the page works, not how fast a phone is.
"""
from __future__ import annotations

import argparse
import base64
import functools
import http.client
import http.server
import json
import os
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ELEMENT = "element-6066-11e4-a52e-4f735466cecf"
TYPES = {".wasm": "application/wasm", ".js": "text/javascript", ".mjs": "text/javascript", ".json": "application/json",
         ".webmanifest": "application/manifest+json", ".html": "text/html; charset=utf-8", ".css": "text/css", ".png": "image/png"}


def say(text: str) -> None:
    print(text, flush=True)


class Server:
    """A plain file server like any web host: no special headers. It can be switched off and on again."""

    def __init__(self, folder: Path, port: int):
        self.folder, self.port, self.asked, self.running = folder, port, [], None

    def start(self) -> None:
        asked = self.asked

        class Files(http.server.SimpleHTTPRequestHandler):
            extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, **TYPES}
            protocol_version = "HTTP/1.1"

            def log_message(self, *_):
                pass

            def log_request(self, code="-", size="-"):
                asked.append((self.path, int(code)))

        self.running = http.server.ThreadingHTTPServer(("127.0.0.1", self.port), functools.partial(Files, directory=str(self.folder)))
        self.running.daemon_threads = True
        threading.Thread(target=self.running.serve_forever, daemon=True).start()

    def stop(self) -> None:
        if self.running:
            self.running.shutdown()
            self.running.server_close()
            self.running = None

    @property
    def url(self) -> str:
        return f"http://localhost:{self.port}/"


class DriverError(Exception):
    pass


class WebDriver:
    """The W3C WebDriver protocol over plain HTTP, as far as this test needs it."""

    def __init__(self, port: int, capabilities: dict, patience: float = 240):
        self.port, self.session = port, None
        answer = self.call("POST", "/session", {"capabilities": {"alwaysMatch": capabilities}}, patience)
        self.session, self.capabilities = answer["sessionId"], answer["capabilities"]

    def call(self, method: str, path: str, body: dict | None = None, patience: float = 60):
        where = path if self.session is None else f"/session/{self.session}{path}"
        line = http.client.HTTPConnection("127.0.0.1", self.port, timeout=patience)
        try:
            data = json.dumps(body if body is not None else {}).encode() if method == "POST" else None
            line.request(method, where, data, {"Content-Type": "application/json; charset=utf-8"} if data else {})
            answer = line.getresponse()
            text = answer.read()
        except (OSError, http.client.HTTPException) as error:
            raise DriverError(f"{method} {path}: no answer ({type(error).__name__}: {error})") from error
        finally:
            line.close()
        try:
            value = json.loads(text)["value"]
        except (ValueError, KeyError, TypeError):
            raise DriverError(f"{method} {path}: {answer.status} {text[:200]!r}") from None
        if answer.status != 200:
            raise DriverError(f"{method} {path}: {value.get('error')}: {value.get('message', '')[:300]}")
        return value

    def open(self, url: str) -> None:
        self.call("POST", "/url", {"url": url}, 120)

    def run(self, script: str, *arguments):
        """Runs JavaScript in the page; the script says `return ...`."""
        return self.call("POST", "/execute/sync", {"script": script, "args": list(arguments)})

    def wait(self, script: str, seconds: float = 20, *arguments):
        """Waits until the script returns something true."""
        end = time.monotonic() + seconds
        while True:
            value = self.run(script, *arguments)
            if value or time.monotonic() > end:
                return value
            time.sleep(0.1)

    def picture(self) -> bytes:
        return base64.b64decode(self.call("GET", "/screenshot"))

    # A finger. Every place is in points of the page as it is seen, from the upper left corner.
    def finger(self, *steps: dict, patience: float = 60) -> None:
        self.call("POST", "/actions", {"actions": [{"type": "pointer", "id": "finger", "parameters": {"pointerType": "touch"},
                                                     "actions": list(steps)}]}, patience)

    def tap(self, x: float, y: float, held: int = 60) -> None:
        self.finger(*touch(x, y, held))

    def double_tap(self, x: float, y: float) -> None:
        self.finger(*touch(x, y, 40), {"type": "pause", "duration": 90}, *touch(x, y, 40))

    def drag(self, x: float, y: float, to_x: float, to_y: float, duration: int = 300, steps: int = 10) -> None:
        way = [{"type": "pointerMove", "duration": duration // steps, "origin": "viewport",
                "x": round(x + (to_x - x) * n / steps), "y": round(y + (to_y - y) * n / steps)} for n in range(1, steps + 1)]
        self.finger(*touch(x, y, 30)[:3], *way, {"type": "pointerUp", "button": 0})

    def quit(self) -> None:
        if self.session:
            try:
                self.call("DELETE", "", None, 30)
            except DriverError as error:
                say(f"      (closing the browser: {error})")
            self.session = None


def touch(x: float, y: float, held: int) -> list[dict]:
    return [{"type": "pointerMove", "duration": 0, "x": round(x), "y": round(y), "origin": "viewport"},
            {"type": "pointerDown", "button": 0}, {"type": "pause", "duration": held}, {"type": "pointerUp", "button": 0}]


class Chrome:
    """Chrome with the screen of an iPhone SE: only to try the test itself. It is not Safari."""

    name = "Chrome, phone size"

    def __init__(self, out: Path):
        self.port = 9517
        self.program = subprocess.Popen([shutil.which("chromedriver") or "chromedriver", f"--port={self.port}"],
                                        stdout=(out / "chromedriver.txt").open("w"), stderr=subprocess.STDOUT)
        wait_for_port(self.port, 20)

    def driver(self) -> WebDriver:
        options = {"args": ["--headless=new", "--no-sandbox", "--hide-scrollbars"],
                   "mobileEmulation": {"deviceMetrics": {"width": 375, "height": 667, "pixelRatio": 2, "touch": True, "mobile": True}}}
        if os.environ.get("CHROME"):
            options["binary"] = os.environ["CHROME"]
        return WebDriver(self.port, {"browserName": "chrome", "goog:chromeOptions": options})

    def screen(self, to: Path) -> bool:
        return False

    def close(self) -> None:
        self.program.terminate()


class Simulator:
    """Safari on a simulated iPhone SE."""

    MODELS = ("iPhone SE (2nd generation)", "iPhone SE (3rd generation)")   # both have a screen of 375x667 points

    def __init__(self, out: Path, version: str):
        self.out, self.port = out, 9518
        self.device, self.name = self.choose(version)
        say(f"Simulator: {self.name} ({self.device})")
        subprocess.run(["xcrun", "simctl", "boot", self.device], stderr=subprocess.DEVNULL)
        started = time.monotonic()
        subprocess.run(["xcrun", "simctl", "bootstatus", self.device, "-b"], stdout=subprocess.DEVNULL, timeout=900, check=True)
        say(f"Simulator started in {time.monotonic() - started:.0f} s")
        self.program = subprocess.Popen(["safaridriver", "-p", str(self.port), "--diagnose"],
                                        stdout=(out / "safaridriver.txt").open("w"), stderr=subprocess.STDOUT)
        wait_for_port(self.port, 20)

    def choose(self, version: str) -> tuple[str, str]:
        """An iPhone SE with that iOS (the newest one that begins with `version`); makes one if there is none."""
        about = json.loads(simctl("list", "--json"))
        systems = [r for r in about["runtimes"] if r.get("isAvailable") and r.get("platform", "iOS") == "iOS"
                   and r["identifier"].startswith("com.apple.CoreSimulator.SimRuntime.iOS-") and r["version"].startswith(version)]
        if not systems:
            raise SystemExit(f"No iOS {version or 'at all'} in this Xcode; there are: "
                             + ", ".join(r.get("name", "?") for r in about["runtimes"]))
        system = max(systems, key=lambda r: [int(n) for n in r["version"].split(".")])
        for model in self.MODELS:
            for device in about["devices"].get(system["identifier"], []):
                if device["name"] == model and device.get("isAvailable"):
                    return device["udid"], f"{model}, iOS {system['version']}"
        for model in self.MODELS:
            kind = next((t["identifier"] for t in about["devicetypes"] if t["name"] == model), None)
            if kind:
                made = subprocess.run(["xcrun", "simctl", "create", "SE OpenOS " + model, kind, system["identifier"]],
                                      capture_output=True, text=True)
                if made.returncode == 0:
                    return made.stdout.strip(), f"{model}, iOS {system['version']} (made now)"
                say(f"{model} with iOS {system['version']}: {made.stderr.strip()[:200]}")
        raise SystemExit("No iPhone SE can be made here")

    def driver(self) -> WebDriver:
        wanted = {"browserName": "Safari", "platformName": "iOS", "safari:useSimulator": True, "safari:deviceUDID": self.device}
        for attempt in range(3):
            try:
                return WebDriver(self.port, wanted)
            except DriverError as error:
                say(f"      Safari did not start (attempt {attempt + 1}): {error}")
                self.screen(self.out / f"no-session-{attempt + 1}.png")
                subprocess.run(["xcrun", "simctl", "terminate", self.device, "com.apple.mobilesafari"], stderr=subprocess.DEVNULL)
                time.sleep(3)
        raise DriverError("no session with Safari")

    def screen(self, to: Path) -> bool:
        """A picture of the whole screen, with the bars of Safari and everything that iOS shows."""
        return subprocess.run(["xcrun", "simctl", "io", self.device, "screenshot", str(to)], capture_output=True).returncode == 0

    def close(self) -> None:
        self.program.terminate()
        logs = Path.home() / "Library/Logs/com.apple.WebDriver"
        if logs.is_dir():
            shutil.copytree(logs, self.out / "safaridriver-logs", dirs_exist_ok=True)


def simctl(*arguments: str) -> str:
    return subprocess.check_output(["xcrun", "simctl", *arguments], text=True)


def wait_for_port(port: int, seconds: float) -> None:
    end = time.monotonic() + seconds
    while True:
        line = http.client.HTTPConnection("127.0.0.1", port, timeout=2)
        try:
            line.request("GET", "/status")
            line.getresponse().read()
            return
        except (OSError, http.client.HTTPException):
            if time.monotonic() > end:
                raise SystemExit(f"nothing answers on port {port}") from None
            time.sleep(0.2)
        finally:
            line.close()


class Report:
    def __init__(self, out: Path):
        self.out, self.checks, self.numbers, self.pictures = out, [], {}, 0

    def check(self, name: str, good: bool, detail: object = "") -> bool:
        self.checks.append({"name": name, "good": bool(good), "detail": str(detail)})
        say(f"{'good' if good else 'BAD '}  {name}" + (f"   [{detail}]" if detail != "" else ""))
        return bool(good)

    def number(self, name: str, value: object) -> None:
        self.numbers[name] = value
        say(f"      {name}: {value}")

    def picture(self, browser, driver: WebDriver, name: str) -> None:
        self.pictures += 1
        to = self.out / f"{self.pictures:02d}-{name}.png"
        if not browser.screen(to):
            to.write_bytes(driver.picture())

    def write(self, browser) -> int:
        bad = [c for c in self.checks if not c["good"]]
        (self.out / "result.json").write_text(json.dumps({"browser": browser.name, "checks": self.checks, "numbers": self.numbers}, indent=1) + "\n")
        say(f"\n{browser.name}: {len(self.checks) - len(bad)} of {len(self.checks)} checks good")
        for c in bad:
            say(f"  BAD  {c['name']}   [{c['detail']}]")
        return 1 if bad else 0


VIEW = """return {width: innerWidth, height: innerHeight, screen: screen.width + 'x' + screen.height, ratio: devicePixelRatio,
  scale: visualViewport.scale, left: Math.round(visualViewport.pageLeft), top: Math.round(visualViewport.pageTop),
  seen: Math.round(visualViewport.height), selected: String(getSelection()), agent: navigator.userAgent}"""
MIDDLE = """const r = document.querySelector(arguments[0]).getBoundingClientRect(); return [r.x + r.width / 2, r.y + r.height / 2]"""
SEEN = """const e = document.querySelector(arguments[0]); return !!e && e.getClientRects().length > 0 && getComputedStyle(e).visibility !== 'hidden'"""


def still(view: dict) -> bool:
    """The page has not been moved, enlarged or marked by iOS."""
    return abs(view["scale"] - 1) < 0.01 and view["left"] == 0 and view["top"] == 0 and view["selected"] == ""


def check_prototype(browser, server: Server, report: Report) -> None:
    """The imitation of the interface in install-site: proves that this way of testing works."""
    driver = browser.driver()
    try:
        report.number("session", {k: v for k, v in driver.capabilities.items() if isinstance(v, (str, bool, int)) and "goog" not in k})
        driver.open(server.url)
        report.check("the page opens", driver.run("return document.title") == "SE OpenOS")
        view = driver.run(VIEW)
        report.number("view", view)
        report.check("the screen of an iPhone SE", view["screen"] == "375x667" and view["ratio"] == 2, view["screen"])
        report.picture(browser, driver, "lock-screen")
        driver.tap(*driver.run(MIDDLE, "#unlock-button"))
        report.check("a tap unlocks", driver.wait(SEEN, 5, "#home-screen"))
        report.picture(browser, driver, "home")
        driver.tap(*driver.run(MIDDLE, '#app-grid [data-app="notes"]'))
        report.check("a tap opens a program", driver.wait(SEEN, 5, "#app-screen"), driver.run("return document.querySelector('#app-title').textContent"))
        report.picture(browser, driver, "notes")
        driver.tap(*driver.run(MIDDLE, "#app-back"))
        driver.wait(SEEN, 5, "#home-screen")
        kinds = driver.run("""window.seen = []; for (const kind of ['touchstart', 'touchmove', 'touchend', 'pointerdown', 'pointerup', 'mousedown', 'click'])
            addEventListener(kind, e => seen.push(kind + (e.pointerType ? ':' + e.pointerType : '')), true); return true""")
        x, y = driver.run(MIDDLE, ".widget-caption")
        driver.double_tap(x, y)
        time.sleep(1)
        report.check("a finger is a finger for the page", kinds and "touchstart" in driver.run("return seen"), driver.run("return seen.join(' ')"))
        report.number("after a double tap on text", driver.run(VIEW))
        driver.drag(187, 500, 187, 200)
        time.sleep(1)
        report.number("after dragging", driver.run(VIEW))
        report.picture(browser, driver, "after-dragging")
        driver.tap(x, y, 1200)
        time.sleep(0.5)
        report.number("after a long press on text", driver.run(VIEW))
        report.picture(browser, driver, "long-press")
        # What the page has saved is still there after it is loaded again.
        saved = driver.call("POST", "/execute/async", {"args": [], "script": """const done = arguments[0], ask = indexedDB.open('try', 1);
            ask.onupgradeneeded = () => ask.result.createObjectStore('s'); ask.onerror = () => done('no: ' + ask.error);
            ask.onsuccess = () => { const t = ask.result.transaction('s', 'readwrite'); t.objectStore('s').put('kept', 'k'); t.oncomplete = () => done('yes'); t.onerror = () => done('no: ' + t.error); }"""})
        driver.call("POST", "/refresh")
        kept = driver.call("POST", "/execute/async", {"args": [], "script": """const done = arguments[0], ask = indexedDB.open('try', 1);
            ask.onerror = () => done('no: ' + ask.error); ask.onsuccess = () => { const g = ask.result.transaction('s').objectStore('s').get('k'); g.onsuccess = () => done(g.result); }"""})
        report.check("IndexedDB keeps data over a reload", saved == "yes" and kept == "kept", f"{saved}, {kept}")
        # Offline: the service worker answers when the server is gone.
        ready = driver.call("POST", "/execute/async", {"args": [], "script": """const done = arguments[0]; if (!navigator.serviceWorker) done('none');
            else { setTimeout(() => done('not ready'), 15000); navigator.serviceWorker.ready.then(r => done(r.active ? 'ready' : 'waiting')); }"""})
        server.stop()
        try:
            driver.call("POST", "/refresh")
            title = driver.run("return document.title + (document.querySelector('#unlock-button') ? ', whole' : ', broken')")
        except DriverError as error:
            title = str(error)
        report.check("opens again with the server switched off", title == "SE OpenOS, whole", f"service worker {ready}; {title}")
        report.picture(browser, driver, "offline")
    finally:
        if not server.running:
            server.start()
        driver.quit()


def main() -> int:
    ask = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ask.add_argument("--site", type=Path, required=True, help="the folder with the page")
    ask.add_argument("--out", type=Path, required=True, help="where the pictures and the results go")
    ask.add_argument("--browser", choices=("safari", "chrome"), default="safari")
    ask.add_argument("--ios", default="", help="the iOS of the simulator, like 18.5 (default: the newest there is)")
    ask.add_argument("--port", type=int, default=8317)
    options = ask.parse_args()
    options.out.mkdir(parents=True, exist_ok=True)
    server, report = Server(options.site.resolve(), options.port), Report(options.out)
    server.start()
    browser = Chrome(options.out) if options.browser == "chrome" else Simulator(options.out, options.ios)
    try:
        check_prototype(browser, server, report)
    except DriverError as error:
        report.check("the test ran to its end", False, error)
    finally:
        browser.close()
        server.stop()
    return report.write(browser)


if __name__ == "__main__":
    sys.exit(main())
