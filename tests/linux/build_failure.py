"""A failed Blood target must not replace the previous executable or its Go helper."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def snapshot(directory):
    return {path.name: hashlib.sha256(path.read_bytes()).digest()
            for path in directory.iterdir() if path.is_file() and path.name != ".cliptools.lock"}


def exercise(out):
    main = out / "cliptools"
    helper = out / "cliptools-grpc"
    shutil.copy2(ROOT / "build/cliptools", main)
    # An unstripped older helper distinguishes accidental replacement even with identical Go sources.
    subprocess.run(["go", "-C", ROOT / "platform/grpc", "build", "-buildvcs=false", "-mod=readonly",
                    "-trimpath", "-o", helper, "."], env=dict(os.environ, CGO_ENABLED="0", GOWORK="off"), check=True)
    initial = snapshot(out)
    assert initial["cliptools-grpc"] != hashlib.sha256((ROOT / "build/cliptools-grpc").read_bytes()).digest()
    version = (ROOT / "package.blood").read_bytes()
    target = "cliptools.missing_build_regression_target"
    proc = subprocess.run([sys.executable, ROOT / "scripts/linux.py", "build", target, "-o", main],
                          capture_output=True, text=True, timeout=180)
    detail = proc.stdout + proc.stderr
    assert proc.returncode and f"expected exactly one build entry: {target}" in detail, detail[-500:]
    assert snapshot(out) == initial and (ROOT / "package.blood").read_bytes() == version
    assert not any(out.glob(".stage-*"))
    print("OK: failed Blood target preserved previous main, helper and version")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cliptools build failure ") as work:
        exercise(Path(work))
