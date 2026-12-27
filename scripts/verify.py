#!/usr/bin/env python3
"""Run shared or native acceptance checks for this checkout on the current OS."""
import argparse
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PYTHON = sys.executable


def isolated_env(base, system):
    env = dict(os.environ, BLOOD_NO_VERDICT_CACHE="1", PYTHONDONTWRITEBYTECODE="1")
    env.pop("CLIPTOOLS_VAULT_TOKEN", None)
    env.pop("PYTHONOPTIMIZE", None)  # Native test drivers use assertions.
    directories = {"CLIPTOOLS_DATA_DIR": "data", "CODEX_HOME": "codex"}
    if system == "Linux":
        directories.update(XDG_CONFIG_HOME="config", XDG_DATA_HOME="local")
    for key, name in directories.items():
        path = base / name
        path.mkdir(mode=0o700)
        env[key] = str(path)
    return env


def commands(system, shared):
    yield [PYTHON, "scripts/dependencies.py"]
    yield [PYTHON, ".agents/skills/cliptools-cross-platform/scripts/check_ffi.py"]
    yield [PYTHON, "tests/skills/test_sync.py"]
    yield [PYTHON, "tests/test_verify.py"]
    yield [PYTHON, "tests/test_build.py"]
    yield [PYTHON, "tests/test_ci.py"]
    yield [PYTHON, "tests/test_native_workspace.py"]
    yield [PYTHON, "tests/grpc_frames.py"]
    yield [PYTHON, "tests/update_client.py"]
    yield [PYTHON, "tests/shot.py"]
    if system == "Linux":
        yield [PYTHON, "tests/linux/adapter.py"]
    if system == "Darwin":
        # The Keychain account and its cleanup must surround Blood tests too.
        yield ["bash", "tests/macos/run.sh"] + (["--shared"] if shared else [])
        return
    yield ["blood", "check"]
    yield ["blood", "lint"]
    if system == "Windows":
        yield [PYTHON, "scripts/windows.py", "test"]
    elif system == "Linux" and not shared:
        yield [PYTHON, "scripts/linux.py", "test", "cliptools", "--fail-fast"]
    else:
        yield ["blood", "test", "--fail-fast"]
    for args in (["mod", "verify"], ["vet", "./..."], ["test", "-count=1", "./..."]):
        yield ["go", "-C", "platform/grpc", *args]
    if shared:
        return
    if system == "Linux":
        yield [PYTHON, "scripts/linux.py"]
        yield [PYTHON, "scripts/build.py", "check"]
        yield ["blood", "check"]  # Generated paths must not break the next build.
        for test in ("build_failure", "workspace", "transport", "editor", "window"):
            yield [PYTHON, f"tests/linux/{test}.py"]
    elif system == "Windows":
        yield ["cmd.exe", "/d", "/c", "package.cmd", "-PortableOnly", "-NoBump"]
        yield [PYTHON, "scripts/build.py", "check"]
        yield [PYTHON, "tests/windows/portable.py"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--shared", action="store_true", help="skip desktop builds and native integration tests")
    parser.add_argument("--race", action="store_true", help="also run Go race detection (requires a supported host)")
    args = parser.parse_args()
    system = platform.system()
    if system not in ("Darwin", "Windows", "Linux"):
        parser.error(f"unsupported desktop target: {system}")
    scope = "shared" if args.shared else "desktop"
    print(f"Verifying {system} {platform.machine()} ({scope})", flush=True)
    with tempfile.TemporaryDirectory(prefix="cliptools-verify-") as tmp:
        env = isolated_env(Path(tmp).resolve(), system)
        steps = list(commands(system, args.shared))
        if args.race:
            steps.append(["go", "-C", "platform/grpc", "test", "-race", "-count=1", "./..."])
        for step in steps:
            print("+", *step, flush=True)
            try:
                subprocess.run(step, cwd=ROOT, env=env, check=True)
            except (OSError, subprocess.CalledProcessError) as error:
                print(f"FAILED: {error}", file=sys.stderr)
                return 1
    print(f"OK: {system} {scope} automated checks. Record manual window and installation checks separately.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
