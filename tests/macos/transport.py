"""Run the native transport ABI against ephemeral loopback fixtures on macOS."""
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tests"))
from loopback import exercise


def run(tmp):
    module = ROOT / "platform/grpc"
    contents = tmp / "Fixtures.app/Contents"
    binary = contents / "MacOS/transport"
    helper = contents / "Helpers/cliptools-grpc"
    binary.parent.mkdir(parents=True)
    helper.parent.mkdir()
    subprocess.run(["clang", "-std=c23", "-Wall", "-Wextra", "-Werror", "-fobjc-arc",
                    "-mmacosx-version-min=15.0", "-framework", "AppKit", "-framework", "Foundation",
                    "-lcurl", ROOT / "tests/macos/transport.m", "-o", binary], check=True)
    subprocess.run(["go", "build", "-buildvcs=false", "-mod=readonly", "-trimpath",
                    "-o", helper, "."], cwd=module, check=True)
    exercise(tmp, module, binary)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cliptools-loopback-") as directory:
        run(pathlib.Path(directory))
