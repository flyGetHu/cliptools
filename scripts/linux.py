#!/usr/bin/env python3
"""Build the API desktop with the locked Blood Linux host.

Use a disposable local workspace for the native GTK editor, clipboard and font
integration. Blood dispatches secondary buttons on X11 and Wayland.
"""
import json
import os
import shlex
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


LOCKED = {"abi", "color", "gpu", "motion", "ui", "ui.app", "ui.authority",
          "ui.desktop", "ui.doc", "ui.handoff", "ui.render_plan", "ui.tokens"}
BATCHED = {"pkg/abi", "pkg/ui", "pkg/ui/desktop"}


def package_cache():
    info = json.loads(subprocess.check_output(["blood", "pkg", "info", "ui", "--json"], cwd=ROOT))
    if not info.get("cached") or not info.get("cache_path"):
        raise SystemExit("Run blood pkg fetch before preparing the Linux workspace")
    return Path(info["cache_path"]).parent


def replace(path, old, new, count=1):
    contents = path.read_text()
    if not old or contents.count(old) != count:
        raise SystemExit(f"Review the Linux host adapter for {path.name} before updating Blood")
    updated = contents.replace(old, new)
    if updated == contents or (new and updated.count(new) < count):
        raise SystemExit(f"Linux host adaptation failed for {path.name}")
    path.write_text(updated)


def locked_paths(text):
    blocks = re.findall(r"LockedDep\s*\{([^{}]*)\}", text)
    if len(blocks) != text.count("LockedDep"):
        raise SystemExit("Malformed dependency in package.lock")
    found = {}
    for block in blocks:
        def field(key):
            matches = re.findall(rf'^\s*{key}:\s*"([^"]+)"', block, re.M)
            if len(matches) != 1:
                raise SystemExit(f"Missing or duplicate {key} in package.lock")
            return matches[0]
        name, path, digest = field("name"), field("path"), field("hash")
        if name not in LOCKED or name in found or path != "pkg/" + name.replace(".", "/") or not re.fullmatch(
                "blake3:[0-9a-f]{64}", digest):
            raise SystemExit(f"Unexpected or duplicate Linux dependency: {name}")
        found[name] = (digest[7:], path)
    if found.keys() != LOCKED or len({sha for sha, _ in found.values()}) != len(LOCKED):
        raise SystemExit("Review the Linux dependency set in package.lock")
    return sorted(found.values(), key=lambda item: item[1])


def app_sources(root):
    from scripts import artifacts
    for path in artifacts.source_files(root):
        rel = path.relative_to(root)
        if path.suffix == ".blood" or (rel.parts[:2] == ("platform", "linux") and path.suffix in (".c", ".h")) or (
                rel.parent == Path("platform") and path.suffix == ".h"):
            yield rel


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
    manifest = ui / "package.blood"
    replace(manifest, '    test_deps: [Dep { name: "verify" }]', '')


def prepare(work):
    # Retain dependency paths but omit upstream test batches and test-only dependencies.
    paths = locked_paths((ROOT / "package.lock").read_text())
    cache = package_cache()
    members = ["cliptools"]
    for digest, path in paths:
        members.append(path)
        shutil.copytree(cache / digest, work / path, dirs_exist_ok=True, copy_function=shutil.copyfile,
                        ignore=shutil.ignore_patterns('*_tests.blood'))
        manifest = work / path / "package.blood"
        source = manifest.read_text()
        if path not in BATCHED:
            if "batches:" in source:
                raise SystemExit(f"Unexpected test batches in {path}/package.blood")
            continue
        if source.count("    batches:") != 1 or not re.search(r"\n    batches: \[.*\n    \]\s*\}\s*$", source, re.S):
            raise SystemExit(f"Review test batches in {path}/package.blood")
        manifest.write_text(source.split("    batches:", 1)[0] + "}\n")
    desktop(work / 'pkg/ui')
    app = work / 'cliptools'
    for rel in app_sources(ROOT):
        dest = app / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / rel, dest)
    package = app / 'package.blood'
    # The temporary workspace owns the pin. Member manifests must not repeat it.
    from scripts.dependencies import toolchain_pin
    pin = f'    toolchain: "{toolchain_pin(ROOT)}"'
    replace(package, pin + "\n", "")
    replace(package, ', source: .Blood', '', count=3)
    replace(package, ', allow_callbacks: ["blood_ui_live_relayout_cb"]', '')
    replace(package, 'c_flags: ["-std=c23", "-Wall", "-Wextra"]',
            'c_flags: ["-std=c23", "-Wall", "-Wextra", "-DCT_GTK"]')
    replace(package, 'libs: ["crypto", "curl", "pthread"]',
            'libs: ["crypto", "curl", "pthread", "gtksourceview-4", "gtk-3", "gdk-3", "gobject-2.0", "glib-2.0", "X11"]')
    (work / 'workspace.blood').write_text('Workspace {\n' + pin + '\n    members: [' + ', '.join(f'"{m}"' for m in members) + '] }')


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
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(ROOT))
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
