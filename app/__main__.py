"""Starts the app. With --check it only says, in a console, whether Python can run it."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
LINK = "https://www.python.org/downloads/windows/"


def problem():
    """Kept plain enough for an old Python to read, so that it can say it is too old."""
    if sys.version_info < (3, 10):
        return "This Python is too old: %d.%d. Install Python 3.10 or later from %s" % (sys.version_info[0], sys.version_info[1], LINK)
    try:
        import tkinter  # noqa: F401
    except ImportError:
        return "This Python has no window support (tkinter). Install Python from %s and keep 'tcl/tk' switched on." % LINK
    return None


def main():
    wrong = problem()
    if "--check" in sys.argv[1:]:
        if wrong:
            print(wrong)
        return 2 if wrong else 0
    if wrong:
        sys.exit(wrong)
    from app import host
    home = host.home()
    try:
        home.mkdir(parents=True, exist_ok=True)
        only = open(home / "app.lock", "a+b")
    except OSError:
        only = None                 # the app opens anyway and its check page explains the folder
    if only:
        try:
            host.lock(only)
        except OSError:
            host.tell("SE OpenOS is already open. Look for its window on the taskbar.")
            return 1
    try:
        from app import ui
        ui.run(home)
        return 0
    except Exception:
        import traceback
        text = traceback.format_exc()
        try:
            (home / "app-error.log").write_text(text, encoding="utf-8")
        except OSError:
            pass
        host.tell("SE OpenOS had a problem and closed.\n\n%s\nThe details are in %s" % (text.splitlines()[-1], home / "app-error.log"))
        return 1


if __name__ == "__main__":
    sys.exit(main())
