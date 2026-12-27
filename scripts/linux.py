#!/usr/bin/env python3
"""Build the API desktop with the locked Blood Linux host.

Use a disposable local workspace for the native GTK editor, clipboard and font
integration. Blood dispatches secondary buttons on X11 and Wayland.
"""
import os
import shlex
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT))
from scripts import native_workspace
from scripts.native_workspace import replace


def desktop(ui):
    x11 = ui / "linux/x11_linux.c"
    shell = ui / "linux/shell_linux.c"
    # GTK and Blood have separate connections. Use an X11 child when possible
    # (including XWayland), and separate native windows on pure Wayland.
    replace(shell, "ok = (wl && wl[0] && open_wayland(s)) || (x && x[0] && open_x11(s));",
            """const char *backend = getenv("GDK_BACKEND");
        ok = ((!backend || strcmp(backend, "wayland")) && x && x[0] && open_x11(s)) ||
             (wl && wl[0] && open_wayland(s));""")
    poll = """uint64_t blood_linux_poll(uint64_t host, uint64_t wait_ms, HostEvent *ev_buf, uint64_t ev_cap) {
    BORROW_SHELL(s, host);"""
    replace(shell, poll, """uint64_t cliptools_xid(uint64_t host) {
    BORROW_SHELL(s, host);
    return s && s->kind == UI_SURFACE_XCB ? s->xwin : 0;
}

float cliptools_scale(uint64_t host) {
    BORROW_SHELL(s, host);
    return s ? effective_scale(s) : 1.f;
}

""" + poll)
    # Return keyboard focus from the GTK child before the shell handles a click.
    replace(x11, "if (x11_button_code(bp->detail, &btn)) {", """if (x11_button_code(bp->detail, &btn)) {
                    if (type == XCB_BUTTON_PRESS) {
                        xcb_set_input_focus(s->xcb, XCB_INPUT_FOCUS_PARENT, s->xwin, bp->time);
                        xcb_flush(s->xcb);
                    }""")
    # While waiting for CLIPBOARD, XCB and a GTK editor can be opposite
    # sides of the same selection transfer on this one UI thread.
    replace(x11, "int pr = poll(&pfd, 1, rem);", """extern int linux_editor_fd(void);
            extern void ct_editor_pump(void);
            struct pollfd both[] = { pfd, { .fd = linux_editor_fd(), .events = POLLIN } };
            int pr = poll(both, 2, rem);
            pfd.revents = both[0].revents;
            if (pr > 0 && (both[1].revents & POLLIN)) ct_editor_pump();""")
    # GtkTextView may synchronously fetch TARGETS during a paste. Make
    # GTK own X11 copies so it never waits on this thread's XCB loop.
    copy = "if (s->kind == UI_SURFACE_XCB) return x11_clipboard_write(s, text, (size_t)len);"
    replace(shell, copy, """if (s->kind == UI_SURFACE_XCB) {
        extern int linux_editor_copy(const uint8_t *, size_t);
        if (linux_editor_copy(text, (size_t)len)) return 1;
        return x11_clipboard_write(s, text, (size_t)len);
    }""")
    # Use the same CJK fallback for glyph advances and rasterization.
    for source, lookup, face in (("text", "fc_find", "t->fallback"),
                                 ("wgpu", "ui_measure_fc_find", "g_measure.fallback")):
        def fallback(family):
            return f'!{lookup}(FC_FAMILY, "{family}", FC_WEIGHT_REGULAR, true, &{face})'
        replace(ui / f"linux/{source}_linux.c", fallback("DejaVu Sans"),
                fallback("Noto Sans CJK SC") + " &&\n        " + fallback("DejaVu Sans"))


def prepare(work):
    native_workspace.prepare(work, "linux")
    desktop(work / "pkg/ui")
    package = work / "cliptools/package.blood"
    replace(package, 'c_flags: ["-std=c23", "-Wall", "-Wextra"]',
            'c_flags: ["-std=c23", "-Wall", "-Wextra", "-DCT_GTK"]')
    replace(package, 'libs: ["crypto", "curl", "pthread"]',
            'libs: ["crypto", "curl", "pthread", "gtksourceview-4", "gtk-3", "gdk-3", "gobject-2.0", "glib-2.0", "X11"]')


def run_desktop(command):
    with tempfile.TemporaryDirectory(prefix='cliptools-linux-') as tmp:
        work = Path(tmp)
        prepare(work)
        env = os.environ.copy()
        # Blood sanitizes C_INCLUDE_PATH and disallows absolute project
        # include paths in package.blood. Keep system GTK headers in the
        # compiler invocation, scoped to the desktop translation units.
        flags = subprocess.check_output(["pkg-config", "--cflags-only-I", "gtksourceview-4", "gdk-x11-3.0"], text=True)
        compiler = env.get("BLOOD_CC") or shutil.which("clang")
        if not compiler:
            raise SystemExit("Install clang or set BLOOD_CC")
        cc = work / "desktop-cc"
        cc.write_text('#!/bin/sh\ncase " $* " in\n'
                      '  *" -DCT_GTK "*) exec ' + shlex.join([compiler, *shlex.split(flags)]) + ' "$@" ;;\n'
                      '  *) exec ' + shlex.quote(compiler) + ' "$@" ;;\nesac\n')
        cc.chmod(0o700)
        env["BLOOD_CC"] = str(cc)
        if command[0] == "test":
            # Native storage tests must not create a key in the developer's account.
            env.update(XDG_CONFIG_HOME=str(work / "config"), CLIPTOOLS_DATA_DIR=str(work / "data"))
            env["XDG_DATA_HOME"] = str(work / "local")
        subprocess.run(['blood', *command], cwd=work, env=env, check=True)


def main():
    from scripts import artifacts, build

    command = sys.argv[1:]
    if not command or command[0] in ("--archive", "--skip-build"):
        return build.main(command)
    if command[0] != "build":
        from scripts.dependencies import fetch
        fetch()
        return run_desktop(command)
    args = command[1:]
    binary = ROOT / "build/cliptools"
    indexes = [i for i, arg in enumerate(args) if arg == "-o" or arg.startswith("-o=")]
    if indexes:
        i = indexes[0]
        if len(indexes) != 1 or (args[i] == "-o" and i + 1 >= len(args)):
            raise ValueError("Expected one -o OUTPUT")
        output = args.pop(i)
        output = args.pop(i) if output == "-o" else output[3:]
        if not output:
            raise ValueError("Empty output name")
        # Leave a legacy link at its published path until the replacement is ready.
        binary = Path(output).absolute()
    if binary.name in ("cliptools-grpc", "grpc-notices.txt", "sets", artifacts.MANIFEST, ".cliptools.lock") or \
            binary.name in ("", ".", "..") or any(a.startswith(("--emit", "--target", "--pgo")) for a in args):
        raise ValueError("Expected a native desktop executable and a distinct output name")
    host = artifacts.target("Linux", binary.name, args or ["cliptools.main"])
    build.assemble(binary.parent, host)


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, RuntimeError, subprocess.CalledProcessError, KeyError) as exc:
        sys.exit(f"Linux desktop command failed: {exc}")
