"""Offline native update tests. No live release, install directory or app is used."""
from pathlib import Path
import platform
import subprocess
import sys
import tarfile
import tempfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.build import build_helper

with tempfile.TemporaryDirectory(prefix="cliptools update ") as tmp:
    root = Path(tmp).resolve()
    system = platform.system()
    helper = build_helper(system, root, test=True)
    if system == "Linux":
        (root / "fixture").write_bytes(b"new")
        with tarfile.open(root / "archive", "w:gz") as archive:
            for name in ("cliptools", "cliptools-grpc", "unwanted"):
                archive.add(root / "fixture", "cliptools/" + name)
    elif system == "Windows":
        with zipfile.ZipFile(root / "archive", "w", zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("cliptools.exe", b"new")
            archive.writestr("unwanted", b"bad")
    subprocess.run([helper], cwd=root, check=True, timeout=30)
    for ack in (b"", b"N", b"Y"):
        result = subprocess.run([helper, "handoff"], cwd=root, input=ack, capture_output=True, timeout=5)
        assert result.stdout == b"R" and result.returncode == int(ack != b"Y")
    print("OK: release selection, download integrity, handoff, update and rollback")
