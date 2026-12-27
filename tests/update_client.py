"""Exercise the native poll/cancel lifecycle without invoking gh or using an account."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def exercise(tmp):
    binary = tmp / ("mock cli.exe" if os.name == "nt" else "mock cli")
    compiler = os.environ.get("BLOOD_CC") or "clang"
    command = [compiler, "-std=c23", "-Wall", "-Wextra", "-Werror", ROOT / "tests/update_client.c"]
    if os.name == "nt":
        command.extend(["-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX", "-DCOBJMACROS", "-DUNICODE", "-D_UNICODE",
                        "-D_WIN32_WINNT=0x0a00", "-D_CRT_SECURE_NO_WARNINGS", "-lshell32"])
    subprocess.run([*command, "-o", binary], cwd=tmp, check=True)
    for case in ("success", "oversize", "failure", "cancel"):
        env = dict(os.environ, GH_CONFIG_DIR=case, GH_TOKEN="dummy", GITHUB_TOKEN="dummy",
                   CLIPTOOLS_VAULT_TOKEN="dummy", CLIPTOOLS_DATA_DIR="dummy")
        subprocess.run([binary], cwd=tmp, env=env, check=True, timeout=10)
    print("OK: fixed update arguments, private environment, poll, reject, cancel and retry")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cliptools-updates-") as directory:
        exercise(Path(directory))
