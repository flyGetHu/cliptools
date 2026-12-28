"""Run the native selection and annotation tests without a user session."""
import os
from pathlib import Path
import subprocess
import tempfile

with tempfile.TemporaryDirectory(prefix="cliptools-shot-") as work:
    root = Path(__file__).resolve().parents[1]
    cc = os.environ.get("BLOOD_CC") or "clang"
    binary = Path(work) / ("shot.exe" if os.name == "nt" else "shot")
    args = ["-D_CRT_SECURE_NO_WARNINGS"] if os.name == "nt" else ["-lm"]
    subprocess.run([cc, "-std=c23", "-Wall", "-Wextra", "-Werror", root / "tests/shot.c",
                    *args, "-o", binary], cwd=work, check=True)
    subprocess.run([binary], cwd=work, check=True, timeout=10)
    print("OK: monitor crop, window selection, ink, Unicode text, mosaic, undo, HiDPI and cancellation")
