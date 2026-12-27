"""Test the unmodified portable EXE and its actual embedded helper in a new directory."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path[:0] = [str(ROOT), str(ROOT / "tests")]
from scripts import artifacts
from loopback import health, server


def exercise(tmp):
    build = ROOT / "build"
    package = build / f"cliptools-{artifacts.version(ROOT)}-windows-x64.zip"
    artifacts.check_package(package, artifacts.source_id(ROOT))
    app = tmp / "cliptools.exe"
    with zipfile.ZipFile(package) as archive:
        app.write_bytes(archive.read(app.name))
    assert artifacts.digest(app) == artifacts.digest(build / app.name)
    cc = os.environ.get("BLOOD_CC") or "clang"
    native = ROOT / "platform/win"
    shot = tmp / "shot.exe"
    subprocess.run([cc, "-std=c23", "-Wall", "-Wextra", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX",
                    "-DCOBJMACROS", "-DUNICODE", "-D_UNICODE", "-D_WIN32_WINNT=0x0a00",
                    "-D_CRT_SECURE_NO_WARNINGS", ROOT / "tests/windows/shot.c", native / "win_clipboard.c",
                    "-luser32", "-lgdi32", "-lgdiplus", "-ldwmapi", "-lshell32", "-lcomdlg32",
                    "-lole32", "-luuid", "-lwindowscodecs", "-ladvapi32", "-o", shot], cwd=tmp, check=True)
    # The hosted test desktop can show the actual overlay. Keep ordinary local
    # verification hidden unless the operator explicitly opts in.
    overlay = (os.environ.get("GITHUB_ACTIONS") == "true" and
               os.environ.get("RUNNER_ENVIRONMENT") != "self-hosted") or os.environ.get("CLIPTOOLS_TEST_SHOT_WINDOW") == "1"
    if overlay:
        result = subprocess.check_output([shot, "--overlay"], cwd=tmp, timeout=45)
        if b"OK: 20 Windows overlay sessions" not in result:
            raise RuntimeError("Missing native screenshot window test result")
        print(result.decode("ascii").strip(), flush=True)
    else:
        subprocess.run([shot], cwd=tmp, check=True, timeout=20)
    fixture = tmp / "fixture.exe"
    subprocess.run([cc, "-std=c23", "-Wall", "-Wextra", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX",
                    "-DCOBJMACROS", "-DUNICODE", "-D_UNICODE", "-D_WIN32_WINNT=0x0a00",
                    ROOT / "tests/windows/transport.c", native / "win_http.c", native / "win_grpc.c",
                    native / "win_ws.c", "-lwinhttp", "-lole32", "-lshell32", "-o", fixture], cwd=tmp, check=True)
    subprocess.run([fixture], cwd=tmp, check=True, timeout=30)
    helper = tmp / "helper.exe"
    assert artifacts.digest(helper) == artifacts.digest(build / "cliptools-grpc.exe")
    scratch = tmp / "scratch"
    scratch.mkdir()
    env = dict(os.environ, TMP=str(scratch), TEMP=str(scratch))
    with health(tmp, ROOT / "platform/grpc") as grpc, server() as api:
        subprocess.run([tmp / "transport.exe", api, grpc], cwd=tmp, env=env, check=True, timeout=50)
    assert not list(scratch.glob("cliptools-*")), "gRPC worker left temporary files"
    subprocess.run([sys.executable, ROOT / "tests/api_workspace.py", app], env=env, check=True, timeout=90)
    subprocess.run([sys.executable, ROOT / "tests/vault/e2e.py", helper, app], env=env, check=True, timeout=180)
    assert not list(scratch.glob("cliptools-*")), "CLI left temporary files"


if __name__ == "__main__":
    if sys.platform != "win32":
        raise SystemExit("Run on Windows after building the portable ZIP")
    with tempfile.TemporaryDirectory(prefix="ct-portable-") as tmp:
        exercise(Path(tmp).resolve())
