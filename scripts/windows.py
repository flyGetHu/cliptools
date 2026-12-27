"""Test or compile the Windows runtime in a fresh, pinned Blood workspace."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts import dependencies, native_workspace


def run(work, output=None):
    native_workspace.prepare(work, "win")
    if output:
        subprocess.run(["blood", "build", "cliptools.main", "--symbols", "-o", output], cwd=work, check=True)
        return
    # A native linker refusal can be repeated for every test, even with --fail-fast.
    # Probe a single FFI case first. A passing probe never replaces the full suite.
    tests = ["blood", "test", "cliptools", "--fail-fast"]
    subprocess.run([*tests, "-k", "native platform helpers respond"], cwd=work, check=True)
    subprocess.run(tests, cwd=work, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["test", "build"])
    parser.add_argument("output", nargs="?", type=Path)
    args = parser.parse_args()
    if (args.command == "build") != bool(args.output):
        parser.error("Expected test or build OUTPUT")
    dependencies.fetch()
    with tempfile.TemporaryDirectory(prefix="ct-win-") as tmp:
        run(Path(tmp), args.output.absolute() if args.output else None)


if __name__ == "__main__":
    main()
