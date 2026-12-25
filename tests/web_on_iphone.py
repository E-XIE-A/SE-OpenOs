"""SE OpenOS in the browser of an iPhone SE: serves the page on this computer, opens it in Safari on a
simulated iPhone and uses it with a finger.

    python3 tests/web_on_iphone.py --site web/build/site --out pictures                    on a Mac with Xcode
    python3 tests/web_on_iphone.py --site web/build/site --out pictures --browser chrome   a quick try on any computer

There are two ways to reach Safari, because each hides something from the other:
  - safaridriver, Apple's own remote control (the W3C WebDriver protocol over plain HTTP). It starts with an empty
    browser every time, and iOS shows no keyboard, so it says nothing about files that stay or about that keyboard;
  - a hand (tests/iphone_hand, run by Xcode), which touches the screen from outside like a person: Safari as it is
    every day, the home screen, private browsing. JavaScript then goes through a small probe in the page.
The probe is put into index.html by the server below, never into the files of the project.

A simulated iPhone runs Apple's real Safari, but with the processor and the memory of the Mac: it shows whether
the page works, not how fast a phone is. Only the standard library is needed.
"""
from __future__ import annotations

import argparse
import base64
import calendar
import functools
import http.client
import http.server
import json
import os
import platform
import queue
import shutil
import signal
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TYPES = {".wasm": "application/wasm", ".js": "text/javascript", ".json": "application/json", ".webmanifest": "application/manifest+json",
         ".html": "text/html; charset=utf-8", ".css": "text/css", ".png": "image/png", ".bin": "application/octet-stream"}

# Written into the page before its own scripts: what happened to the page, and when it drew. It changes nothing.
PROBE = """<script>(() => {
  const probe = window.probe = { events: [], errors: [], delays: [], draws: 0, first: 0, born: Date.now(), touched: null };
  const note = (what) => { if (probe.events.length < 3000) probe.events.push([Math.round(performance.now()), what]); };
  for (const kind of ['touchstart', 'touchend', 'touchcancel', 'pointerdown', 'pointerup', 'pointercancel', 'gesturestart', 'dblclick', 'contextmenu',
                      'selectstart', 'scroll', 'resize', 'focusin', 'visibilitychange', 'pagehide', 'pageshow', 'orientationchange', 'online', 'offline'])
    window.addEventListener(kind, (e) => {
      const t = e.touches && e.touches[0], at = t ? ' ' + Math.round(t.clientX) + ',' + Math.round(t.clientY) : '';
      if (kind === 'pointerdown') { probe.touched = e.timeStamp; probe.kind = e.pointerType; probe.at = [e.clientX, e.clientY]; }
      note(kind + at + (kind === 'visibilitychange' ? ' ' + document.visibilityState : kind === 'focusin' ? ' ' + e.target.tagName + '#' + e.target.id : ''));
    }, { capture: true, passive: true });
  if (window.visualViewport) for (const kind of ['resize', 'scroll']) visualViewport.addEventListener(kind, () => note('visual ' + kind + ' ' + visualViewport.scale.toFixed(2)));
  window.addEventListener('error', (e) => probe.errors.push(String(e.message || (e.target && (e.target.src || e.target.href)))), true);
  window.addEventListener('unhandledrejection', (e) => probe.errors.push('promise: ' + (e.reason && e.reason.message || e.reason)));
  const say = console.error; console.error = (...a) => { probe.errors.push('console: ' + a.join(' ')); say.apply(console, a); };
  const put = CanvasRenderingContext2D.prototype.putImageData;
  CanvasRenderingContext2D.prototype.putImageData = function (...a) {
    put.apply(this, a);
    const now = performance.now();
    probe.draws++;
    if (!probe.first) probe.first = now;
    if (probe.touched !== null) { probe.delays.push(Math.round((now - probe.touched) * 10) / 10); probe.touched = null; }
  };
  const me = Math.random().toString(36).slice(2);
  probe.me = me;
  const ask = async () => {       /* without WebDriver: what to run comes from the server */
    for (;;) {
      try {
        if (document.hidden) throw 0;       /* another tab, or another program, is in front */
        const answer = await fetch('/probe/next', { method: 'POST', body: me });
        const order = await answer.json();
        if (!order.id) continue;
        let result;
        try { result = { value: await new Function(...order.script)(...order.arguments) }; } catch (e) { result = { error: String(e && e.stack || e) }; }
        await fetch('/probe/done', { method: 'POST', body: JSON.stringify({ id: order.id, me, ...result }) });
      } catch (e) { await new Promise((yes) => setTimeout(yes, 300)); }
    }
  };
  if (@ASK@) ask();
})()</script>"""
SLOW = 4 if sys.platform == "darwin" and platform.machine() == "x86_64" else 1      # GitHub's Intel Macs take their time
NO_DATABASE = "Object.defineProperty(self, 'indexedDB', { get() { throw new DOMException('The operation is insecure.', 'SecurityError'); } });\n"


def say(text: str) -> None:
    print(text, flush=True)


class Orders:
    """A line of orders to somebody who asks for them over HTTP, and the answers."""

    def __init__(self):
        self.waiting, self.answers, self.number, self.asked_at = queue.Queue(), {}, 0, 0.0
        self.news = threading.Condition()

    def next(self, seconds: float = 2) -> dict:
        self.asked_at = time.monotonic()
        try:
            return self.waiting.get(timeout=seconds)
        except queue.Empty:
            return {}

    def done(self, answer: dict) -> None:
        with self.news:
            self.answers[answer.get("id")] = answer
            self.news.notify_all()

    def give(self, order: dict, seconds: float) -> dict:
        self.number += 1
        order = {**order, "id": self.number}
        self.waiting.put(order)
        end = time.monotonic() + seconds
        with self.news:
            while order["id"] not in self.answers:
                if not self.news.wait(max(0.01, end - time.monotonic())) and time.monotonic() >= end:
                    raise DriverError(f"no answer in {seconds:.0f} s to {str(order)[:120]}")
            return self.answers.pop(order["id"])


class Server:
    """A plain file server like any web host: no special headers. It can be switched off and on again.
    /nodb/ has the same page in a browser without a database."""

    def __init__(self, folder: Path, port: int):
        self.folder, self.port, self.asked, self.running = folder, port, [], None
        self.page, self.hand, self.ask = Orders(), Orders(), False

    def start(self) -> None:
        server = self

        class Files(http.server.SimpleHTTPRequestHandler):
            extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, **TYPES}
            protocol_version = "HTTP/1.1"

            def log_message(self, *_):
                pass

            def log_request(self, code="-", size="-"):
                server.asked.append((self.path, int(code)))

            def answer(self, data: bytes, kind: str) -> None:
                self.send_response(200)
                self.send_header("Content-Type", kind)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                orders = server.hand if self.path.startswith("/hand/") else server.page
                if self.path.endswith("/done"):
                    orders.done(json.loads(body))
                self.answer(b"{}" if self.path.endswith("/done") else json.dumps(orders.next()).encode(), "application/json")

            def do_GET(self):
                path = self.path.split("?")[0]
                plain = path.startswith("/nodb/")
                if plain:
                    path = self.path = path[5:]
                if path in ("/", "/index.html"):
                    text = (server.folder / "index.html").read_text(encoding="utf-8")
                    probe = PROBE.replace("@ASK@", "true" if server.ask else "false")
                    self.answer(text.replace("<head>", "<head>\n" + probe, 1).encode(), TYPES[".html"])
                elif plain and path == "/engine.js":
                    self.answer((NO_DATABASE + (server.folder / "engine.js").read_text(encoding="utf-8")).encode(), TYPES[".js"])
                elif plain and path == "/sw.js":
                    self.send_error(404)
                else:
                    super().do_GET()

        class Quiet(http.server.ThreadingHTTPServer):
            daemon_threads, allow_reuse_address = True, True

            def handle_error(self, *_):         # a browser that goes away in the middle
                pass

        self.running = Quiet(("127.0.0.1", self.port), functools.partial(Files, directory=str(self.folder)))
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


class Page:
    """What both ways to Safari have in common."""

    def run(self, script: str, *arguments):
        raise NotImplementedError

    def wait(self, script: str, seconds: float = 20, *arguments):
        """Waits until the script returns something true."""
        end = time.monotonic() + seconds * SLOW
        while True:
            value = self.run(script, *arguments)
            if value or time.monotonic() > end:
                return value
            time.sleep(0.1)


class WebDriver(Page):
    """The W3C WebDriver protocol over plain HTTP, as far as this test needs it."""

    name = "WebDriver"

    def __init__(self, port: int, capabilities: dict, patience: float = 240):
        self.port, self.session = port, None
        answer = self.call("POST", "/session", {"capabilities": {"alwaysMatch": capabilities}}, patience)
        self.session, self.capabilities = answer["sessionId"], answer["capabilities"]

    def call(self, method: str, path: str, body: dict | None = None, patience: float = 60):
        where = path if self.session is None else f"/session/{self.session}{path}"
        line = http.client.HTTPConnection("127.0.0.1", self.port, timeout=patience * SLOW)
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

    def reload(self) -> None:
        self.call("POST", "/refresh", {}, 60)

    def run(self, script: str, *arguments):
        """Runs JavaScript in the page; the script says `return ...`."""
        return self.call("POST", "/execute/sync", {"script": script, "args": list(arguments)})

    def picture(self) -> bytes:
        return base64.b64decode(self.call("GET", "/screenshot"))

    # A finger. Every place is in points of the page as it is seen, from the upper left corner.
    def finger(self, *steps: dict, patience: float = 60) -> None:
        self.call("POST", "/actions", {"actions": [{"type": "pointer", "id": "finger", "parameters": {"pointerType": "touch"},
                                                     "actions": list(steps)}]}, patience)

    def tap(self, x: float, y: float, seconds: float = 0.06) -> None:
        self.finger(*touch(x, y, seconds))

    def double_tap(self, x: float, y: float) -> None:
        self.finger(*touch(x, y, 0.04), {"type": "pause", "duration": 90}, *touch(x, y, 0.04))

    def drag(self, x: float, y: float, to_x: float, to_y: float, seconds: float = 0.3) -> None:
        way = [{"type": "pointerMove", "duration": round(seconds * 100), "origin": "viewport",
                "x": round(x + (to_x - x) * n / 10), "y": round(y + (to_y - y) * n / 10)} for n in range(1, 11)]
        self.finger(*touch(x, y, 0.03)[:3], *way, {"type": "pointerUp", "button": 0})

    def quit(self) -> None:
        if self.session:
            try:
                self.call("DELETE", "", None, 30)
            except DriverError as error:
                say(f"      (closing the browser: {error})")
            self.session = None


def touch(x: float, y: float, seconds: float) -> list[dict]:
    return [{"type": "pointerMove", "duration": 0, "x": round(x), "y": round(y), "origin": "viewport"}, {"type": "pointerDown", "button": 0},
            {"type": "pause", "duration": round(seconds * 1000)}, {"type": "pointerUp", "button": 0}]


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

    def pages(self) -> dict[int, tuple[float, float]]:
        return {}

    def close(self) -> None:
        self.program.terminate()


class Simulator:
    """Safari on a simulated iPhone SE."""

    MODELS = ("iPhone SE (2nd generation)", "iPhone SE (3rd generation)")   # both have a screen of 375x667 points

    def __init__(self, out: Path, version: str):
        self.out, self.port, self.program = out, 9518, None
        self.device, self.name = self.choose(version)
        say(f"Simulator: {self.name} ({self.device})")
        subprocess.run(["xcrun", "simctl", "boot", self.device], stderr=subprocess.DEVNULL)
        started = time.monotonic()
        subprocess.run(["xcrun", "simctl", "bootstatus", self.device, "-b"], stdout=subprocess.DEVNULL, timeout=2400, check=True)
        say(f"Simulator started in {time.monotonic() - started:.0f} s")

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
        if not self.program:
            self.program = subprocess.Popen(["safaridriver", "-p", str(self.port), "--diagnose"],
                                            stdout=(self.out / "safaridriver.txt").open("w"), stderr=subprocess.STDOUT)
            wait_for_port(self.port, 60)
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

    def pages(self) -> dict[int, tuple[float, float]]:
        """The processes of Safari's pages in the simulator: seconds of processor time and MB of memory of each."""
        found = {}
        for line in subprocess.run(["ps", "-axo", "pid=,time=,rss=,command="], capture_output=True, text=True).stdout.splitlines():
            part = line.split(None, 3)
            if len(part) == 4 and "WebKit.WebContent" in part[3] and "CoreSimulator" in part[3]:
                minutes, seconds = part[1].split(":")[-2:]
                found[int(part[0])] = (int(minutes) * 60 + float(seconds), int(part[2]) / 1024)
        return found

    def end_storage(self) -> int:
        """Ends the process of WebKit that has the databases of all pages, as iOS does when memory is short."""
        found = [int(line.split(None, 1)[0]) for line in subprocess.run(["ps", "-axo", "pid=,command="], capture_output=True, text=True).stdout.splitlines()
                 if "WebKit.Networking" in line and "CoreSimulator" in line]
        for process in found:
            os.kill(process, signal.SIGKILL)
        return len(found)

    def footprint(self, process: int) -> str:
        """What macOS counts as the memory of a process, now and at most: iOS uses the same count for its limit."""
        text = subprocess.run(["footprint", str(process)], capture_output=True, text=True).stdout
        return ", ".join(line.strip() for line in text.splitlines() if "phys_footprint" in line) or "unknown"

    def close(self) -> None:
        if self.program:
            self.program.terminate()
        logs = Path.home() / "Library/Logs/com.apple.WebDriver"
        if logs.is_dir():
            shutil.copytree(logs, self.out / "safaridriver-logs", dirs_exist_ok=True)


class Hand:
    """Touches the simulated iPhone from outside, like a person: tests/iphone_hand, run by Xcode."""

    def __init__(self, out: Path, port: int):
        """Only builds it, which takes a while and needs no simulator."""
        self.out, self.port, self.work, self.program = out, port, out.resolve().parent / "hand-build", None
        self.server = Server(out, port)
        self.orders = self.server.hand
        self.work.mkdir(parents=True, exist_ok=True)
        subprocess.run(["xcodegen", "generate", "--quiet", "--spec", str(ROOT / "tests/iphone_hand/project.yml"), "--project", str(self.work)], check=True)
        self.about = ["-project", str(self.work / "Hand.xcodeproj"), "-scheme", "Hand", "-derivedDataPath", str(self.work / "build")]
        self.building = subprocess.Popen(["xcodebuild", "build-for-testing", *self.about, "-destination", "generic/platform=iOS Simulator"],
                                         stdout=(out / "hand-build.txt").open("w"), stderr=subprocess.STDOUT)

    def start(self, browser: Simulator) -> None:
        if self.building.wait():
            raise DriverError("the hand could not be built, see hand-build.txt")
        self.server.start()
        started = time.monotonic()
        self.program = subprocess.Popen(["xcodebuild", "test-without-building", *self.about, "-destination", f"platform=iOS Simulator,id={browser.device}",
                                         "-parallel-testing-enabled", "NO"], stdout=(self.out / "hand.txt").open("w"), stderr=subprocess.STDOUT,
                                        env={**os.environ, "TEST_RUNNER_HAND_SERVER": f"http://localhost:{self.port}/hand/"})
        self("count", patience=300 * SLOW)
        say(f"The hand is ready after {time.monotonic() - started:.0f} s")

    def __call__(self, what: str, patience: float = 90, **more) -> dict:
        answer = self.orders.give({"do": what, **more}, patience * SLOW)
        if "error" in answer:
            raise DriverError(f"{what}: {answer['error']}")
        return answer

    def push(self, *names: str, app: str = "com.apple.mobilesafari", seconds: float = 0, patience: float = 8) -> str:
        """Touches the first button with one of these names; returns what it was, or nothing."""
        return self("hold" if seconds else "push", names=list(names), app=app, seconds=seconds, patience=patience)["found"]

    def close(self) -> None:
        if self.program:
            try:
                self("end", patience=20)
                self.program.wait(60 * SLOW)
            except (DriverError, subprocess.TimeoutExpired):
                self.program.terminate()
        self.server.stop()


class Daily(Page):
    """Safari as it is every day, or the program on the home screen: JavaScript through the probe, the finger through the hand."""

    def __init__(self, browser: Simulator, hand: Hand, server: Server):
        self.browser, self.hand, self.orders, self.left, self.top = browser, hand, server.page, 0.0, 0.0

    def run(self, script: str, *arguments, seconds: float = 30):
        answer = self.orders.give({"script": [script], "arguments": list(arguments)}, seconds * SLOW)
        if "error" in answer:
            raise DriverError(f"in the page: {answer['error'][:300]}")
        return answer.get("value")

    def find(self) -> str:
        """Where the page begins on the screen: touches the time on SE OpenOS's home screen, where nothing happens."""
        self.run("probe.at = null; return true")
        self.hand("tap", x=187, y=170)
        at = self.wait("return probe.at", 5)
        if not at:
            raise DriverError("the page did not notice a finger")
        self.left, self.top = 187 - at[0], 170 - at[1]
        return f"{self.left:g},{self.top:g}"

    def tap(self, x: float, y: float, seconds: float = 0) -> None:
        self.hand("tap", x=x + self.left, y=y + self.top, seconds=seconds)

    def double_tap(self, x: float, y: float) -> None:
        self.hand("double", x=x + self.left, y=y + self.top)

    def drag(self, x: float, y: float, to_x: float, to_y: float, seconds: float = 0.3) -> None:
        self.hand("drag", x=x + self.left, y=y + self.top, to_x=to_x + self.left, to_y=to_y + self.top, seconds=seconds)

    def picture(self) -> bytes:
        raise DriverError("no picture")


def simctl(*arguments: str) -> str:
    return subprocess.check_output(["xcrun", "simctl", *arguments], text=True)


def wait_for_port(port: int, seconds: float) -> None:
    end = time.monotonic() + seconds * SLOW
    while True:
        line = http.client.HTTPConnection("127.0.0.1", port, timeout=10 * SLOW)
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
        self.out, self.checks, self.numbers, self.pictures, self.part = out, [], {}, 0, ""

    def check(self, name: str, good: bool, detail: object = "") -> bool:
        self.checks.append({"part": self.part, "name": name, "good": bool(good), "detail": str(detail)})
        say(f"{'good' if good else 'BAD '}  {name}" + (f"   [{detail}]" if detail != "" else ""))
        return bool(good)

    def number(self, name: str, value: object) -> None:
        self.numbers[f"{self.part}: {name}"] = value
        say(f"      {name}: {value}")

    def picture(self, browser, page, name: str) -> None:
        self.pictures += 1
        to = self.out / f"{self.pictures:02d}-{name}.png"
        if not browser.screen(to):
            to.write_bytes(page.picture())

    def write(self, browser) -> int:
        bad = [c for c in self.checks if not c["good"]]
        (self.out / "result.json").write_text(json.dumps({"browser": browser.name, "checks": self.checks, "numbers": self.numbers}, indent=1) + "\n")
        say(f"\n{browser.name}: {len(self.checks) - len(bad)} of {len(self.checks)} checks good")
        for c in bad:
            say(f"  BAD  {c['part']}: {c['name']}   [{c['detail']}]")
        return 1 if bad or not self.checks else 0


VIEW = """const v = visualViewport, e = document.scrollingElement, r = (n) => Math.round(n * 100) / 100;
  return {width: innerWidth, height: innerHeight, seen: r(v.width) + 'x' + r(v.height), screen: screen.width + 'x' + screen.height, ratio: devicePixelRatio,
    scale: r(v.scale), moved: [r(v.pageLeft), r(v.pageTop), r(v.offsetLeft), r(v.offsetTop)], long: e.scrollHeight - innerHeight, wide: e.scrollWidth - innerWidth,
    selected: String(getSelection()), typing: /^(INPUT|TEXTAREA|SELECT)$/.test(document.activeElement.tagName) || document.activeElement.isContentEditable,
    app: navigator.standalone === true}"""


def still(view: dict) -> bool:
    """The page has not been moved, enlarged or marked by iOS."""
    return abs(view["scale"] - 1) < 0.01 and not any(abs(n) >= 1 for n in view["moved"]) and view["selected"] == "" and not view["typing"]


class Guest:
    """SE OpenOS in the page: where things are on its screen, and what its kernel says on the serial line.
    The places are those of kernel/theme.h, kernel/phone_keys.c and kernel/user/app_home.h."""

    STATUS, BAR, ROW = 32, 52, 46
    PROGRAMS = ("files", "editor", "terminal", "settings", "monitor", "notices")      # the first six on the home screen
    EXTRA = (("\x01", "\x02", "\x03", "/", "left", "down", "up", "right"), "55555555")
    LETTERS = (EXTRA, ("qwertyuiop", "4444444444"), ("asdfghjkl", "444444444"), (("shift", *"zxcvbnm", "back"), "644444446"), (("123", ",", " ", ".", "\n"), "64A49"))
    DIGITS = (EXTRA, ("1234567890", "4444444444"), ("-/:;()_&@\"", "4444444444"), (("#+=", *"|><*?!'", "back"), "644444446"), (("abc", ",", " ", ".", "\n"), "64A49"))

    def __init__(self, page: Page):
        self.page = page

    def started(self, seconds: float = 90) -> bool:
        """The home screen is shown and the kernel waits for orders."""
        ready = "return !!window.seOpenos && seOpenos.state() === 'running' && seOpenos.text.includes('openos> ')"
        return bool(self.page.wait(ready, seconds))

    def quiet(self, ms: int = 500, seconds: float = 15) -> None:
        """Until the picture has not changed for a while."""
        self.page.wait("return performance.now() - seOpenos.shown > arguments[0]", seconds, ms)

    def shell(self, line: str, seconds: float = 15) -> str:
        """One order to the kernel's console, over the serial line; returns what it prints."""
        start = self.page.run("const n = seOpenos.text.length; seOpenos.post({type: 'type', text: arguments[0] + '\\n'}); return n", line)
        text = self.page.wait("const t = seOpenos.text.slice(arguments[0]); return t.trimEnd().endsWith('openos>') ? t : ''", seconds, start)
        return (text or "").replace("\r", "").removeprefix(line).removesuffix("openos> ").strip()

    def programs(self) -> list[str]:
        """The programs that run now."""
        return [line.split()[2] for line in self.shell("ps").splitlines()[1:] if len(line.split()) > 3]

    def size(self) -> list[int]:
        return self.page.run("return seOpenos.size()")

    def point(self, x: float, y: float) -> list[float]:
        """A place on the guest's screen as a place on the page."""
        return self.page.run("""const b = document.getElementById('screen').getBoundingClientRect(), [w, h] = seOpenos.size();
            return [b.x + (arguments[0] + 0.5) * b.width / w, b.y + (arguments[1] + 0.5) * b.height / h]""", x, y)

    def tap(self, x: float, y: float, seconds: float = 0.06) -> None:
        self.page.tap(*self.point(x, y), seconds)

    def drag(self, x: float, y: float, to_x: float, to_y: float, seconds: float = 0.3) -> None:
        self.page.drag(*self.point(x, y), *self.point(to_x, to_y), seconds)

    def icon(self, name: str) -> tuple[int, int]:
        width, n = self.size()[0], self.PROGRAMS.index(name)
        columns = max(1, (width - 16) // 85)
        return (width - columns * 85) // 2 + n % columns * 85 + 42, self.STATUS + 142 + n // columns * 104 + 34

    def button(self, name: str) -> None:
        width, height = self.size()
        self.tap(("close", "home", "list", "keyboard").index(name) * width // 4 + width // 8, height - self.BAR // 2)

    def key(self, keys: tuple, name: str) -> tuple[float, float]:
        """The middle of a key: a row has 40 units, and it stands in the middle."""
        width, height = self.size()
        for row, (names, units) in enumerate(keys):
            if name in names:
                wide = [17 if u == "A" else int(u) for u in units]
                before = (40 - sum(wide)) / 2 + sum(wide[:list(names).index(name)])
                return 1 + (before + wide[list(names).index(name)] / 2) * (width - 2) / 40, height - self.BAR - 5 * self.ROW + (row + 0.5) * self.ROW
        raise KeyError(name)

    def type(self, text: str) -> None:
        """With SE OpenOS's own keyboard on the screen, key by key."""
        now = self.LETTERS
        for c in text:
            other = self.DIGITS if now is self.LETTERS else self.LETTERS
            if not any(c in names for names, _ in now):
                self.tap(*self.key(now, "123" if now is self.LETTERS else "abc"))
                now = other
            self.tap(*self.key(now, c))
        if now is self.DIGITS:
            self.tap(*self.key(now, "abc"))

    def sum(self, top: int = 0, bottom: int = 0) -> int:
        """A number for a part of the picture: another one when it looks different."""
        return self.page.run("""const c = document.getElementById('screen'), d = c.getContext('2d').getImageData(0, arguments[0], c.width, c.height - arguments[0] - arguments[1]).data;
            let s = 0; for (let i = 0; i < d.length; i++) s = (s * 31 + d[i]) | 0; return s""", top, bottom)

    def colours(self) -> int:
        return self.page.run("""const c = document.getElementById('screen'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data, s = new Set();
            for (let i = 0; i < d.length; i += 4) s.add(d[i] << 16 | d[i + 1] << 8 | d[i + 2]); return s.size""")

    def terminal(self) -> None:
        """The terminal in front, with the keyboard, whatever was there before."""
        self.button("home")
        self.quiet()
        self.tap(*self.icon("terminal"))
        wait_until(lambda: "sh" in self.programs(), 8)
        self.quiet()


def check_real(browser, server: Server, report: Report) -> None:
    """SE OpenOS itself, with WebDriver."""
    report.part = "WebDriver"
    page = browser.driver()
    try:
        report.number("session", {k: v for k, v in page.capabilities.items() if k in ("browserName", "browserVersion", "platformName", "safari:platformVersion", "safari:deviceName")})
        page.open(server.url)
        guest = Guest(page)
        if not report.check("the kernel starts and shows its home screen", guest.started(), page.run("return window.seOpenos ? seOpenos.state() + ', ' + document.getElementById('cover-text').textContent : 'no script'")):
            report.picture(browser, page, "not-started")
            report.number("errors", page.run("return probe.errors"))
            report.number("serial line", page.run("return window.seOpenos ? seOpenos.text.slice(-1500) : ''"))
            return
        guest.quiet()
        report.picture(browser, page, "home")
        report.check("the picture of the home screen has its icons", guest.colours() > 20, f"{guest.colours()} colours")
        report.number("ms from opening the page to the home screen", page.run("return Math.round(seOpenos.started)"))
        view, size = page.run(VIEW), guest.size()
        report.number("view", {**view, "guest": size})
        report.check("the screen of an iPhone SE", view["screen"] == "375x667" and view["ratio"] == 2, view["screen"])
        fills(report, page)
        report.check("the kernel found the screen, the finger and the disk", all(w in page.run("return seOpenos.text") for w in ("[ok] screen: ", "[ok] pointer", "[ok] disk")), size)

        # A program, the keyboard on the screen, a file.
        guest.tap(*guest.icon("terminal"))
        opened = page.wait("return probe.delays.length > 0", 5) and wait_until(lambda: "terminal" in guest.programs(), 8)
        report.check("a tap opens a program", opened, guest.programs())
        report.check("the page sees a finger, not a mouse", page.run("return probe.kind") == "touch", page.run("return probe.kind"))
        guest.quiet()
        report.picture(browser, page, "terminal")
        guest.type("echo typed on glass > /home/kept\n")
        guest.quiet()
        report.picture(browser, page, "typed")
        report.check("SE OpenOS's own keyboard types", guest.shell("cat /home/kept") == "typed on glass", guest.shell("cat /home/kept"))
        report.check("no keyboard of iOS, nothing moved", still(page.run(VIEW)), page.run(VIEW))
        guest.type("help\n")
        guest.quiet()
        before = guest.sum(80, 340)
        guest.drag(180, 110, 180, 250)
        guest.quiet()
        report.check("dragging scrolls the text in the window", guest.sum(80, 340) != before)
        report.check("dragging does not move the page", still(page.run(VIEW)), page.run(VIEW))
        report.picture(browser, page, "scrolled")
        delays = page.run("return probe.delays")
        report.number("ms from the finger to the first change", {"middle": statistics.median(delays), "most": max(delays), "taps": len(delays)})

        # What Safari does with fingers on other pages.
        guest.button("home")
        guest.quiet()
        for name, (x, y) in {"the picture": guest.point(180, 520), "the strip": (120, 9)}.items():
            page.double_tap(x, y)
            time.sleep(0.8)
            report.check(f"a double tap on {name} does not enlarge the page", still(page.run(VIEW)), page.run(VIEW))
        page.tap(120, 9, 0.05) if page.run("return !document.getElementById('menu').hidden") else None
        close_menu(page)
        for name, (x, y) in {"the picture": guest.point(180, 520), "the strip": (40, 9)}.items():
            page.tap(x, y, 1.3)
            report.picture(browser, page, "long-press-" + name.split()[-1])
            report.check(f"a long press on {name} marks nothing", still(page.run(VIEW)), page.run(VIEW))
            close_menu(page)
        page.drag(187, 640, 187, 60, 0.15)
        page.drag(187, 60, 187, 640, 0.15)
        time.sleep(1)
        report.check("quick swipes up and down do not move the page", still(page.run(VIEW)), page.run(VIEW))
        report.number("events", page.run("const n = {}; for (const [, e] of probe.events) { const k = e.replace(/ [-\\d,]+$/, ''); n[k] = (n[k] || 0) + 1; } return n"))

        # The clock of the phone.
        clock_right(report, page, guest)

        # Files stay when the page is loaded again.
        page.reload()
        report.check("starts again after a reload", guest.started())
        report.check("a reload keeps the file", guest.shell("cat /home/kept") == "typed on glass", guest.shell("cat /home/kept"))

        # Another program in front, and back.
        if isinstance(browser, Simulator):
            background(browser, report, page, guest)
        measure(browser, report, page, guest)

        # Without a network, after the first visit.
        ready = page.wait("return navigator.serviceWorker && navigator.serviceWorker.controller ? 'in charge' : ''", 15) or "not in charge"
        server.stop()
        try:
            page.reload()
            report.check("starts with the server switched off", guest.started(40), f"service worker {ready}")
            report.check("the file is there with the server switched off", guest.shell("cat /home/kept") == "typed on glass")
        except DriverError as error:
            report.check("starts with the server switched off", False, f"service worker {ready}; {error}")
        report.picture(browser, page, "offline")
        server.start()

        # A browser that keeps nothing.
        page.open(server.url + "nodb/")
        report.check("starts without a database", guest.started(40), page.run("return document.getElementById('strip-note').textContent"))
        guest.quiet()
        report.picture(browser, page, "no-database")
        report.number("errors", page.run("return probe.errors"))
    finally:
        if not server.running:
            server.start()
        page.quit()


def wait_until(question, seconds: float) -> bool:
    end = time.monotonic() + seconds * SLOW
    while not question():
        if time.monotonic() > end:
            return False
        time.sleep(0.2)
    return True


def close_menu(page: Page) -> None:
    """The menu of the page, if a touch has opened it."""
    page.run("if (!document.getElementById('menu').hidden) document.querySelector('#menu-items button').click()")


def fills(report: Report, page: Page) -> None:
    """The strip and the picture together fill what the browser gives the page; nothing is cut off."""
    box = page.run("""const s = document.getElementById('strip').getBoundingClientRect(), c = document.getElementById('screen').getBoundingClientRect(), g = getComputedStyle(document.documentElement);
        return {strip: [s.x, s.y, s.width, s.height], picture: [c.x, c.y, c.width, c.height], page: [innerWidth, innerHeight], guest: seOpenos.size()}""")
    x, y, w, h = box["picture"]
    report.check("the picture fills the page, sharp and not cut off",
                 x >= 0 and y >= 0 and x + w <= box["page"][0] + 0.5 and y + h <= box["page"][1] + 0.5 and w >= box["page"][0] - 4
                 and y + h >= box["page"][1] - 4 and abs(w - box["guest"][0]) < 0.5, box)


def clock_right(report: Report, page: Page, guest: Guest) -> None:
    guest.terminal()
    guest.type("date > /home/now\n")
    wait_until(lambda: ":" in guest.shell("cat /home/now")[-6:], 5)
    shown = guest.shell("cat /home/now")
    here, zone = page.run("const d = new Date(); return [Math.round(d.getTime() / 1000) - d.getTimezoneOffset() * 60, Intl.DateTimeFormat().resolvedOptions().timeZone]")
    try:
        behind = here - calendar.timegm(time.strptime(shown, "%a %d %b %Y %H:%M:%S"))
    except ValueError:
        behind = None
    report.check("the clock is that of the phone", behind is not None and 0 <= behind < 60, f"{shown!r}; {behind} s behind {time.strftime('%Y-%m-%d %H:%M:%S', time.gmtime(here))} in {zone}")


def background(browser: Simulator, report: Report, page: Page, guest: Guest) -> None:
    report.picture(browser, page, "before-background")
    subprocess.run(["xcrun", "simctl", "launch", browser.device, "com.apple.Preferences"], capture_output=True)
    time.sleep(8)
    report.picture(browser, page, "in-the-background")
    subprocess.run(["xcrun", "simctl", "launch", browser.device, "com.apple.mobilesafari"], capture_output=True)
    time.sleep(3)
    try:
        report.number("hidden and shown", page.run("return probe.events.filter(([, e]) => /visibility|page/.test(e))"))
        report.check("goes on after another program was in front", page.run("return seOpenos.state()") == "running" and "launcher" in guest.programs(), guest.programs())
    except DriverError as error:
        report.check("goes on after another program was in front", False, error)
    report.picture(browser, page, "back")


def measure(browser, report: Report, page: Page, guest: Guest) -> None:
    """How much the page works when nobody touches it, how fast it is when it has to work, and its memory."""
    counted = "seOpenos.measured = null; seOpenos.post({type: 'measure'}); return true"
    read = "return seOpenos.measured && [seOpenos.measured.instructions, seOpenos.measured.now, probe.draws]"

    def rate(seconds: float) -> tuple[float, float]:
        page.run(counted)
        first = page.wait(read, 5)
        time.sleep(seconds)
        page.run(counted)
        last = page.wait(read, 5)
        return (last[0] - first[0]) / (last[1] - first[1]) / 1000, (last[2] - first[2]) / (last[1] - first[1]) * 1000

    guest.button("home")
    time.sleep(3)
    before = browser.pages()
    work, pictures = rate(10)
    after = browser.pages()
    report.number("idle", f"{work:.2f} million instructions and {pictures:.1f} pictures a second")
    for process, (seconds, memory) in after.items():
        if process in before:
            report.number(f"idle, page process {process}", f"{(seconds - before[process][0]) * 10:.1f} % of a processor, {memory:.0f} MB resident; {browser.footprint(process)}")
    guest.terminal()
    guest.type("spin\n")
    time.sleep(1)
    report.number("busy", f"{rate(3)[0]:.0f} million instructions a second")
    guest.tap(55, guest.size()[1] - guest.BAR - 5 * guest.ROW - 34)         # the button "Stop" above the keyboard
    report.check("a program that never ends can be stopped with a finger", wait_until(lambda: "spin" not in guest.programs(), 5), guest.programs())


def check_daily(browser: Simulator, server: Server, report: Report, hand: Hand) -> None:
    """SE OpenOS in Safari as a person uses it: files over days, private browsing, the home screen of the iPhone."""
    report.part = "Hand"
    server.ask = True
    try:
        hand.start(browser)
        page = Daily(browser, hand, server)
        guest = Guest(page)
        simctl("openurl", browser.device, server.url)
        if not report.check("starts in Safari as it is every day", guest.started(120)):
            report.picture(browser, page, "not-started")
            return
        for part in (in_safari, lost_database, on_the_home_screen, private_browsing):
            try:
                part(browser, hand, page, guest, server, report)
            except DriverError as error:
                report.check(f"{part.__name__.replace('_', ' ')}: ran to its end", False, error)
                report.picture(browser, page, "stuck")
                (report.out / f"tree-{part.__name__}.txt").write_text(hand("tree")["tree"] + "\n\n" + hand("tree", app="com.apple.springboard")["tree"])
    finally:
        hand.close()


def glass(hand: Hand, page: Page) -> tuple[bool, str]:
    """Nothing of iOS lies over the page: no keyboard, no menu with Copy and Look Up; and the page has not moved."""
    count, view = hand("count")["count"], page.run(VIEW)
    return not any(count.values()) and still(view), f"{count} {view}"


def in_safari(browser: Simulator, hand: Hand, page: Daily, guest: Guest, server: Server, report: Report) -> None:
    guest.quiet()
    report.number("the page begins at", page.find())
    report.number("view", {**page.run(VIEW), "guest": guest.size()})
    report.number("ms from opening the page to the home screen", page.run("return Math.round(seOpenos.started)"))
    fills(report, page)
    report.picture(browser, page, "safari-home")
    guest.tap(*guest.icon("terminal"))
    report.check("a tap opens a program", wait_until(lambda: "terminal" in guest.programs(), 8), guest.programs())
    guest.quiet()
    report.check("no keyboard of iOS when SE OpenOS shows its own", *glass(hand, page))
    report.picture(browser, page, "safari-terminal")
    guest.type("echo b >/home/b\n")
    report.check("SE OpenOS's own keyboard types", wait_until(lambda: guest.shell("cat /home/b") == "b", 5), guest.shell("cat /home/b"))
    report.picture(browser, page, "safari-typed")
    report.number("ms from the finger to the first change", page.run("return probe.delays"))
    for name, (x, y) in {"the text": guest.point(100, 60), "a key": guest.point(*guest.key(guest.LETTERS, "g")), "the strip": (60, 9)}.items():
        shot = threading.Timer(1.6, report.picture, (browser, page, f"safari-long-press-{name.split()[-1]}"))
        shot.start()
        page.tap(x, y, 2.5)
        shot.join()
        report.check(f"a long press on {name} shows nothing of iOS", *glass(hand, page))
        close_menu(page)
    page.double_tap(*guest.point(100, 60))
    time.sleep(1)
    report.check("a double tap does not enlarge the page", *glass(hand, page))
    page.drag(*guest.point(180, 300), *guest.point(180, 60), 0.15)
    page.drag(*guest.point(180, 60), *guest.point(180, 300), 0.15)
    time.sleep(1)
    report.check("quick swipes do not move the page", *glass(hand, page))
    hand("home")
    time.sleep(8)
    hand("front")
    report.check("goes on after the home button", "terminal" in guest.programs(), guest.programs())
    report.number("hidden and shown", page.run("return probe.events.filter(([, e]) => /visibility|page/.test(e))"))
    hand("end app")
    time.sleep(2)
    hand("front")
    if not guest.started(25):
        simctl("openurl", browser.device, server.url)
    report.check("starts after Safari was closed and opened", guest.started(60))
    report.check("the file is there after Safari was closed and opened", guest.shell("cat /home/b") == "b", guest.shell("cat /home/b"))
    report.picture(browser, page, "safari-opened-again")


STORAGE = """return (async () => { const r = {app: navigator.standalone === true, note: document.getElementById('strip-note').textContent};
    try { r.persisted = await navigator.storage.persisted(); r.quota = Math.round((await navigator.storage.estimate()).quota / 1e6) + ' MB'; } catch (e) { r.storage = String(e); }
    try { r.databases = (await indexedDB.databases()).map((d) => d.name); } catch (e) { r.databases = String(e); }
    r.worker = !!(navigator.serviceWorker && navigator.serviceWorker.controller); return r; })()"""
HOME = "com.apple.springboard"
WEB_APP = "com.apple.webapp"                        # the program of iOS that shows web apps from the home screen


def on_the_home_screen(browser: Simulator, hand: Hand, page: Daily, guest: Guest, server: Server, report: Report) -> None:
    """Share, Add to Home Screen, Add; then SE OpenOS from its own icon, also without a network."""
    way = [hand.push("ShareButton", "Share", patience=4) or hand.push("MoreMenuButton", "More", "PageMenuButton", "Page Menu", patience=4) + " > " + hand.push("ShareButton", "Share", patience=4)]
    time.sleep(2)
    report.picture(browser, page, "share")
    for _ in range(4):
        way.append(hand.push("Add to Home Screen", patience=2))
        if way[-1]:
            break
        hand("swipe up")
        time.sleep(1)
    time.sleep(2)
    report.picture(browser, page, "add-to-home-screen")
    way.append(hand.push("Add"))
    time.sleep(3)
    if not report.check("can be added to the home screen", way[-1] and way[-2], way):
        raise DriverError("not added to the home screen")
    hand("home")
    time.sleep(1)
    report.picture(browser, page, "home-screen-of-ios")
    opened = hand.push("SE OpenOS", app=HOME)
    if not opened:                                  # the first page of icons was full
        hand("drag", x=330, y=300, to_x=40, to_y=300, seconds=0.2)
        time.sleep(1)
        opened = hand.push("SE OpenOS", app=HOME)
    report.check("opens from its icon", opened and guest.started(60), opened)
    guest.quiet()
    view = page.run(VIEW)
    report.number("view as an app", {**view, "guest": guest.size(), "begins at": page.find()})
    report.check("is an app without the bars of Safari", view["app"])
    fills(report, page)
    report.picture(browser, page, "app")
    report.number("the app's storage", page.run(STORAGE))
    kept = guest.shell("cat /home/b")
    report.number("the file that was made in Safari, seen from the app", kept)
    guest.terminal()
    guest.type("echo a >/home/a\n")
    report.check("typing works in the app", wait_until(lambda: guest.shell("cat /home/a") == "a", 5), guest.shell("cat /home/a"))
    report.check("nothing of iOS lies over the app", *glass(hand, page))
    page.drag(*guest.point(180, 300), *guest.point(180, 60), 0.15)
    page.drag(*guest.point(180, 60), *guest.point(180, 300), 0.15)
    time.sleep(1)
    report.check("quick swipes do not move the app", *glass(hand, page))
    report.picture(browser, page, "app-typed")
    hand("home")
    time.sleep(8)
    hand.push("SE OpenOS", app=HOME)
    report.check("the app goes on after the home button", guest.started(20) and "terminal" in guest.programs(), guest.programs())
    hand("home")
    time.sleep(1)
    hand("end app", app=WEB_APP)
    server.stop()
    hand.push("SE OpenOS", app=HOME)
    time.sleep(15)
    report.picture(browser, page, "app-offline")
    server.start()
    online = page.run("return Date.now()", seconds=60)
    born, started, state = page.run("return [probe.born, seOpenos.started, seOpenos.state()]")
    report.check("the app starts without a network", state == "running" and born + started < online - 1000, f"{state}, {started:.0f} ms after opening")
    report.check("the app's file is there after it was closed and opened", guest.shell("cat /home/a") == "a", guest.shell("cat /home/a"))
    for process, (_, memory) in browser.pages().items():
        report.number(f"page process {process}", f"{memory:.0f} MB resident; {browser.footprint(process)}")
    hand("home")


def lost_database(browser: Simulator, hand: Hand, page: Daily, guest: Guest, server: Server, report: Report) -> None:
    """iOS may end the process that has the databases, mostly while another program is in front. WebKit's bugs 277615 and 309386."""
    hand("front")
    if not guest.started(10):
        simctl("openurl", browser.device, server.url)
        guest.started(60)
    page.find()
    guest.shell("write /home/early one")
    time.sleep(2)
    report.number("ended storage processes", browser.end_storage())
    time.sleep(1)
    guest.shell("write /home/late two")
    time.sleep(4)
    note = page.run("return document.getElementById('strip-note').textContent")
    again = page.run("""return new Promise((yes) => { try { const r = indexedDB.open('se-openos', 1); r.onsuccess = () => { r.result.close(); yes('opens again'); };
        r.onerror = () => yes('does not open: ' + r.error); setTimeout(() => yes('no answer'), 5000); } catch (e) { yes('throws ' + e); } })""")
    report.number("after the storage process was ended", f"the page says {note!r}; a new connection to the database {again}")
    page.run("setTimeout(() => location.reload(), 100); return true")
    time.sleep(2)
    report.check("starts after the storage process was ended", guest.started(60))
    kept = [guest.shell("cat /home/early"), guest.shell("cat /home/late")]
    report.check("a file is stored although the storage process was ended", kept == ["one", "two"], f"{kept}; the page said {note!r}")


def private_browsing(browser: Simulator, hand: Hand, page: Daily, guest: Guest, server: Server, report: Report) -> None:
    hand("home")
    hand("home")                                    # the first page of the home screen
    time.sleep(1)
    held = hand.push("Safari", app=HOME, seconds=1.5)
    asked = hand.push("New Private Tab", app=HOME)
    report.picture(browser, page, "private-asked")
    if not report.check("a private tab was opened", asked, held):
        raise DriverError("no private tab")
    time.sleep(3)
    simctl("openurl", browser.device, server.url)
    report.check("starts in a private tab", guest.started(60), page.run("return document.getElementById('cover-text').textContent"))
    guest.quiet()
    report.number("private: storage", page.run(STORAGE))
    page.find()
    report.number("private: the file of the other tab", guest.shell("cat /home/b"))
    report.picture(browser, page, "private")
    page.run("setTimeout(() => location.reload(), 100); return true")
    time.sleep(2)
    report.check("a private tab starts again after a reload", guest.started(60))


SEEN = """const e = document.querySelector(arguments[0]); return !!e && e.getClientRects().length > 0 && getComputedStyle(e).visibility !== 'hidden'"""
MIDDLE = """const r = document.querySelector(arguments[0]).getBoundingClientRect(); return [r.x + r.width / 2, r.y + r.height / 2]"""


def check_prototype(browser, server: Server, report: Report) -> None:
    """The imitation of the interface in install-site: proves that this way of testing works."""
    report.part = "WebDriver"
    page = browser.driver()
    try:
        page.open(server.url)
        report.check("the page opens", page.run("return document.title") == "SE OpenOS")
        view = page.run(VIEW)
        report.number("view", view)
        report.check("the screen of an iPhone SE", view["screen"] == "375x667" and view["ratio"] == 2, view["screen"])
        page.tap(*page.run(MIDDLE, "#unlock-button"))
        report.check("a tap unlocks", page.wait(SEEN, 5, "#home-screen"))
        report.picture(browser, page, "home")
        page.tap(*page.run(MIDDLE, '#app-grid [data-app="notes"]'))
        report.check("a tap opens a program", page.wait(SEEN, 5, "#app-screen"), page.run("return document.querySelector('#app-title').textContent"))
        report.picture(browser, page, "notes")
        page.tap(*page.run(MIDDLE, "#app-back"))
        page.wait(SEEN, 5, "#home-screen")
        page.double_tap(*page.run(MIDDLE, ".widget-caption"))
        page.drag(187, 500, 187, 200)
        time.sleep(1)
        report.check("the page sees a finger", page.run("return probe.kind") == "touch")
        report.number("after a double tap and dragging", page.run(VIEW))
        ready = page.wait("return navigator.serviceWorker && navigator.serviceWorker.controller ? 'in charge' : ''", 15) or "not in charge"
        server.stop()
        try:
            page.reload()
            title = page.run("return document.title + (document.querySelector('#unlock-button') ? ', whole' : ', broken')")
        except DriverError as error:
            title = str(error)
        report.check("opens again with the server switched off", title == "SE OpenOS, whole", f"service worker {ready}; {title}")
        report.picture(browser, page, "offline")
    finally:
        if not server.running:
            server.start()
        page.quit()


def main() -> int:
    ask = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ask.add_argument("--site", type=Path, required=True, help="the folder with the page: web/build/site, or install-site for the imitation")
    ask.add_argument("--out", type=Path, required=True, help="where the pictures and the results go")
    ask.add_argument("--browser", choices=("safari", "chrome"), default="safari")
    ask.add_argument("--ios", default="", help="the iOS of the simulator, like 18.5 (default: the newest there is)")
    ask.add_argument("--part", choices=("driver", "hand", "both"), default="both", help="only safaridriver, only the hand, or first one and then the other")
    ask.add_argument("--port", type=int, default=8317)
    options = ask.parse_args()
    options.out.mkdir(parents=True, exist_ok=True)
    server, report = Server(options.site.resolve(), options.port), Report(options.out)
    server.start()
    real = (options.site / "emu.wasm").is_file()
    parts = [check_real if real else check_prototype] if options.part != "hand" else []
    if options.part != "driver" and real and options.browser == "safari":
        parts.append(functools.partial(check_daily, hand=Hand(options.out, options.port + 1)))
    browser = Chrome(options.out) if options.browser == "chrome" else Simulator(options.out, options.ios)
    for part in parts:
        try:
            part(browser, server, report)
        except DriverError as error:
            report.check("the test ran to its end", False, error)
            browser.screen(options.out / f"at-the-end-{report.part}.png")
    browser.close()
    server.stop()
    return report.write(browser)


if __name__ == "__main__":
    sys.exit(main())
