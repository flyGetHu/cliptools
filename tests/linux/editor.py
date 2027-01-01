"""Run the native editor and chooser harness on a private virtual display."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def run(tmp):
    editor = tmp / "editor"
    flags = subprocess.check_output(["pkg-config", "--cflags", "gtksourceview-4", "gdk-x11-3.0"], text=True)
    subprocess.run([os.environ.get("BLOOD_CC", "clang"), "-std=c23", "-Wall", "-Wextra", "-Werror",
                    ROOT / "tests/linux/editor.c", *shlex.split(flags), "-lgtksourceview-4", "-lgtk-3",
                    "-lgdk-3", "-lgobject-2.0", "-lglib-2.0", "-lX11", "-o", editor], check=True)
    env = dict(os.environ, HOME=str(tmp), TMPDIR=str(tmp), XDG_CONFIG_HOME=str(tmp / "config"), XDG_DATA_HOME=str(tmp / "data"),
               CLIPTOOLS_DATA_DIR=str(tmp / "app"), GDK_BACKEND="x11", GDK_SCALE="1", GSETTINGS_BACKEND="memory",
               G_DEBUG="fatal-warnings", NO_AT_BRIDGE="1")
    subprocess.run(["xvfb-run", "-a", editor], env=env, check=True, timeout=20)
    assert not list(tmp.glob("cliptools-colors-*")), "Temporary editor palettes were left behind"


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cliptools-editor-") as directory:
        run(Path(directory))
