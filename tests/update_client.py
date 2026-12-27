"""Test the native manual release link offline, without invoking a real browser."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def exercise(tmp):
    binary = tmp / ("release-link.exe" if os.name == "nt" else "release-link")
    command = [os.environ.get("BLOOD_CC") or "clang", "-std=c23", "-Wall", "-Wextra", "-Werror"]
    if sys.platform == "darwin":
        command.extend(["-x", "objective-c", "-fobjc-arc", "-framework", "AppKit"])
    if os.name == "nt":
        command.extend(["-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX", "-DUNICODE", "-D_UNICODE",
                        "-D_WIN32_WINNT=0x0a00", "-D_CRT_SECURE_NO_WARNINGS"])
    subprocess.run([*command, ROOT / "tests/update_client.c", "-o", binary], cwd=tmp, check=True)
    subprocess.run([binary], cwd=tmp, check=True, timeout=10)
    print("OK: local version and fixed manual release URL", sys.platform)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cliptools-updates-") as directory:
        exercise(Path(directory))
