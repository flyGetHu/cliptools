"""Exercise the built Linux API binary in an isolated account and data directory."""
import fcntl
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tests"))
from api_workspace import exercise, tool


def check_protection(binary, env, data, other):
    config = Path(env["XDG_CONFIG_HOME"])
    key = config / "com.flygethu.cliptools" / "http-v1.key"
    assert stat.S_IMODE(key.stat().st_mode) == 0o600
    assert stat.S_IMODE(key.parent.stat().st_mode) == 0o700
    with (data / "http_library.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        tool(binary, env, "save_request", other, error=True)
    # Losing access to the key must never replace the existing library.
    tool(binary, {**env, "XDG_CONFIG_HOME": str(config.parent / "missing")}, "save_request", other, error=True)
    key.chmod(0o640)
    try:
        tool(binary, env, "save_request", other, error=True)
    finally:
        key.chmod(0o600)


def check_unsupported(root, env):
    binary = ROOT / "build/cliptools"
    helper = ROOT / "build/cliptools-grpc"
    for program in (binary, helper):
        for args in (["--vault"], ["--vault-host"], ["--vault-mcp"], ["env", "--output", ".env"],
                     ["run", "--", sys.executable, "-c", "open('child-started', 'w').close()"]):
            result = subprocess.run([program, *args], cwd=root, env=env, capture_output=True, timeout=8, input=b"")
            assert result.returncode == 1 and not result.stdout, (program.name, args[0])
    assert not (root / "child-started").exists() and not (root / ".env").exists()
    assert not (root / "data/vault-device").exists()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cliptools-linux-") as directory:
        root = Path(directory)
        env = dict(os.environ, CLIPTOOLS_DATA_DIR=str(root / "data"), XDG_CONFIG_HOME=str(root / "config"),
                   XDG_DATA_HOME=str(root / "local"))
        env.pop("CLIPTOOLS_VAULT_TOKEN", None)
        check_unsupported(root, env)
        exercise(ROOT / "build" / "cliptools", env, check_protection)
    print("OK: isolated API MCP, vault command refusal, permissions, locking and revisions")
