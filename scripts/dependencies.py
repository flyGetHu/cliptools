"""Hydrate a fresh Blood cache from the checked-in lock, then verify it offline."""
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def toolchain_pin(root=ROOT):
    pins = re.findall(r'^\s*toolchain:\s*"(\d+\.\d+\.\d+)"\s*$', (root / "package.blood").read_text(), re.M)
    if len(pins) != 1:
        raise ValueError("Expected a single Blood toolchain pin in package.blood")
    return pins[0]


def fetch(root=ROOT):
    pin = toolchain_pin(root)
    version = subprocess.check_output(["blood", "--version"], cwd=root, text=True)
    if version.split()[:2] != ["blood", pin]:
        raise ValueError(f"Expected Blood {pin}, found {version.strip()}")
    lock = root / "package.lock"
    before = lock.read_bytes()
    # Since 0.0.24 --frozen also forbids downloads. fetch never requests a dependency update.
    subprocess.run(["blood", "pkg", "fetch"], cwd=root, check=True)
    if lock.read_bytes() != before:
        raise ValueError("Blood fetch changed package.lock. Review the lock before building.")
    subprocess.run(["blood", "pkg", "fetch", "--frozen"], cwd=root, check=True)


if __name__ == "__main__":
    fetch()
