"""Exercise the real desktop on private X11 and Wayland displays, without a user session."""
from contextlib import contextmanager
import ctypes
import os
from pathlib import Path
from socketserver import BaseRequestHandler
import subprocess
import sys
import tempfile
from threading import Event
import time

ROOT = Path(__file__).resolve().parents[2]
BINARY = ROOT / "build/cliptools"
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tests"))
from api_workspace import tool
from loopback import server


@contextmanager
def running(command, env):
    with subprocess.Popen(command, env=env, stdin=subprocess.DEVNULL) as proc:
        try:
            yield proc
        finally:
            # Simulate losing the desktop after save. Reopen from disk with a new process.
            proc.terminate()
            try:
                proc.wait(timeout=4)
            except subprocess.TimeoutExpired:
                proc.kill()


def wait_for(condition, proc, what):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(f"Process exited before {what} ({proc.returncode})")
        result = condition()
        if result:
            return result
        time.sleep(.15)
    raise TimeoutError(what)


def wait_for_tree(proc):
    # The outer Weston window exists even while the application has no surface.
    # Probe the three tree labels inside our private Xvfb. Keep no image files.
    x11 = ctypes.CDLL("libX11.so.6")
    x11.XOpenDisplay.restype = x11.XGetImage.restype = ctypes.c_void_p
    x11.XDefaultRootWindow.restype = x11.XGetPixel.restype = ctypes.c_ulong
    display = ctypes.c_void_p(x11.XOpenDisplay(None))
    if not display:
        raise RuntimeError("Private display unavailable")
    root = ctypes.c_ulong(x11.XDefaultRootWindow(display))

    def painted():
        image = ctypes.c_void_p(x11.XGetImage(display, root, 15, 163, 100, 88, ctypes.c_ulong(-1), 2))
        if not image:
            return False
        try:
            # Text antialiasing and the method badge distinguish the tree from a blank frame.
            return len({x11.XGetPixel(image, x, y) for y in range(0, 88, 3) for x in range(0, 100, 3)}) > 8
        finally:
            x11.XDestroyImage(image)

    try:
        wait_for(painted, proc, "first project tree frame")
    finally:
        x11.XCloseDisplay(display)


def input_event(*args):
    subprocess.run(["xdotool", *map(str, args)], check=True, timeout=5)
    time.sleep(.32)


def context_action(x, y, item):
    # The private display is unscaled. Menu rows start below the node name.
    input_event("mousemove", x, y, "sleep", ".15", "click", 3)
    input_event("mousemove", x + 52, y + 41 + 33 * item, "sleep", ".15", "click", 1)


def submit(name):
    input_event("type", "--delay", 30, name)
    input_event("key", "Return")


def release_recorder(env):
    # Register a temporary HTTPS handler only for this isolated desktop.
    root = Path(env["HOME"])
    recorder = root / "record-url"
    recorder.write_text('#!/bin/sh\nprintf "%s\\n" "$@" >> "$HOME/opened-urls"\n')
    recorder.chmod(0o700)
    apps = Path(env["XDG_DATA_HOME"]) / "applications"
    apps.mkdir(parents=True, exist_ok=True)
    handler = "cliptools-record-url.desktop"
    (apps / handler).write_text(
        "[Desktop Entry]\nType=Application\nName=Release recorder\n"
        f'Exec="{recorder}" %u\nMimeType=x-scheme-handler/https;\n'
    )
    config = Path(env["XDG_CONFIG_HOME"])
    config.mkdir(parents=True, exist_ok=True)
    (config / "mimeapps.list").write_text(f"[Default Applications]\nx-scheme-handler/https={handler}\n")
    # Do not click through to a real browser if the private handler was not selected.
    default = subprocess.check_output(["gio", "mime", "x-scheme-handler/https"],
                                      env=dict(env, LC_ALL="C"), text=True, timeout=5).splitlines()[0]
    if not default.endswith(": " + handler):
        raise RuntimeError("Private release recorder unavailable")
    return root / "opened-urls"


def round_trip(env, wayland):
    contacted = Event()

    class UnexpectedConnection(BaseRequestHandler):
        def handle(self):
            contacted.set()

    with server(UnexpectedConnection) as base:
        edit_tree(env, wayland, base)
    assert not contacted.is_set(), "preparing or reopening a request contacted the server"
    print("OK:", env["GDK_BACKEND"], "right-click, folder, request, save, restart, F1 manual release link, F2 rename, location search, inline folder, move and no send")


def edit_tree(env, wayland, base):
    def tree():
        requests = tool(BINARY, env, "list_requests", {})["requests"]
        return sorted((r["path"], r["method"]) for r in requests)

    def window():
        name = "^Weston Compositor" if wayland else "^cliptools .*API"
        return subprocess.run(["xdotool", "search", "--onlyvisible", "--class" if wayland else "--name", name],
                              capture_output=True, text=True, timeout=3).stdout.strip()

    original = "shop/orders/initial"
    tool(BINARY, env, "save_request", {"path": original, "request": {
        "method": "GET", "url": base + "/initial"}})
    updates = Path(env["CLIPTOOLS_DATA_DIR"]) / "updates.txt"
    opened = release_recorder(env)
    expected_url = "https://github.com/flyGetHu/cliptools/releases/latest\n"
    legacy = "1 daily 0 v65535.65535.65535\n"
    for restart in (False, True):
        if restart:
            # An overdue pre-release setting must not trigger a check or be rewritten.
            updates.write_text(legacy)
        with running([BINARY, "--http-window"], env) as app:
            target = wait_for(window, app, "visible desktop")
            input_event("windowfocus", target)
            wait_for_tree(app)
            if restart:
                input_event("key", "F1")
                assert not opened.exists() and updates.read_text() == legacy
                input_event("mousemove", 813, 273, "sleep", ".15", "click", 1)
                wait_for(lambda: opened.exists() and opened.read_text() == expected_url, app, "open the release page")
                input_event("key", "Escape")
            else:
                assert not updates.exists()
            input_event("mousemove", 490, 97, "sleep", ".15", "click", 1)
            if not restart:
                library = Path(env["CLIPTOOLS_DATA_DIR"]) / "http_library.json"
                before = library.read_bytes()
                context_action(74, 205, 1)  # New folder under orders
                submit("more")
                wait_for(lambda: library.read_bytes() != before, app, "new folder under orders")
                context_action(73, 269, 0)  # New request in that folder
                input_event("type", "--delay", 26, base + "/test")
                input_event("key", "ctrl+s")
                name = "saved"
            else:
                context_action(105, 301, 1)  # Rename the reloaded request
                input_event("key", "ctrl+a")
                name = "reopened"
            submit(name)
            expected = sorted([(original, "GET"), ("shop/orders/more/" + name, "GET")])
            wait_for(lambda: tree() == expected, app, "persisted tree after " + name)
            if restart:
                # F2 must edit only the selected search result, then Esc must
                # return to the same draft without submitting it.
                input_event("key", "ctrl+p")
                input_event("type", "--delay", 30, "reopened")
                input_event("key", "F2")
                input_event("key", "ctrl+a")
                submit("renamed")
                expected = sorted([(original, "GET"), ("shop/orders/more/renamed", "GET")])
                wait_for(lambda: tree() == expected, app, "F2 on a filtered request")
                input_event("key", "Escape")
                input_event("key", "ctrl+n")
                input_event("type", "--delay", 26, base + "/extra")
                input_event("key", "ctrl+s")
                input_event("key", "ctrl+p")
                input_event("type", "--delay", 30, "orders")
                input_event("key", "Return")  # Select shop/orders without saving.
                input_event("mousemove", 815, 393, "sleep", ".15", "click", 1)
                submit("claims")
                assert tree() == expected
                submit("lookup")
                expected = sorted(expected + [("shop/orders/claims/lookup", "GET")])
                wait_for(lambda: tree() == expected, app, "inline folder on save")
                input_event("key", "ctrl+p")
                input_event("type", "--delay", 30, "lookup")
                context_action(78, 178, 2)  # Move the only search hit.
                input_event("type", "--delay", 30, "more")
                input_event("key", "ctrl+Return")
                input_event("key", "Escape")  # Clear search and reselect the current parent.
                input_event("key", "Return")
                assert tree() == expected
                submit("more")
                expected = sorted([(original, "GET"), ("shop/orders/more/renamed", "GET"),
                                   ("shop/orders/more/lookup", "GET")])
                wait_for(lambda: tree() == expected, app, "move a filtered request without sending")
        assert tree() == expected
        if restart:
            assert updates.read_text() == legacy and opened.read_text() == expected_url
        else:
            assert not updates.exists() and not opened.exists()


def exercise():
    for backend in ("x11", "wayland"):
        with tempfile.TemporaryDirectory(prefix="ct-window-") as directory:
            root = Path(directory)
            env = dict(os.environ, HOME=directory, XDG_CONFIG_HOME=str(root / "config"),
                       XDG_DATA_HOME=str(root / "local"), XDG_CACHE_HOME=str(root / "cache"),
                       XDG_RUNTIME_DIR=directory, CLIPTOOLS_DATA_DIR=str(root / "app"), GH_CONFIG_DIR=str(root / "gh"),
                       GDK_BACKEND=backend, GDK_SCALE="1", GSETTINGS_BACKEND="memory", NO_AT_BRIDGE="1")
            for key in ("WAYLAND_DISPLAY", "WAYLAND_SOCKET", "DBUS_SESSION_BUS_ADDRESS", "CLIPTOOLS_VAULT_TOKEN"):
                env.pop(key, None)
            if backend == "x11":
                round_trip(env, False)
                continue
            command = ["weston", "--no-config", "--backend=x11", "--renderer=pixman",
                       "--shell=kiosk-shell.so", "-S", "ct-test", "--idle-time=0",
                       "--width=1220", "--height=820", "--log=" + str(root / "weston.log")]
            with running(command, env) as weston:
                wait_for((root / "ct-test").is_socket, weston, "Wayland socket")
                env.pop("DISPLAY")  # Only Weston and xdotool can see X11.
                env["WAYLAND_DISPLAY"] = "ct-test"
                round_trip(env, True)


if __name__ == "__main__":
    # The command-line entry point never drives an existing DISPLAY.
    subprocess.run(["xvfb-run", "-a", "-s", "-screen 0 1320x900x24",
                    sys.executable, "-B", "-c", "from window import exercise; exercise()"],
                   cwd=Path(__file__).parent, check=True, timeout=100)
