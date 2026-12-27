"""Isolated host + real MCP stdio and project subprocesses, no live keys.
Run python tests/vault/e2e.py HELPER [PACKAGED_APP_EXECUTABLE] [--interop] [--npm].
The optional independent reader is pykeepass. All inputs are synthetic.
"""

import argparse
import hashlib
import json
import os
import secrets
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def test(helper, cli, interop, npm, temp):
    root = Path(temp).resolve()
    directory = root / "local"
    project = root / "demo with spaces"
    project.mkdir()
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("GIT_")}
    env["CLIPTOOLS_DATA_DIR"] = str(directory)
    env.pop("CLIPTOOLS_VAULT_TOKEN", None)
    key, value = secrets.token_urlsafe(25), secrets.token_urlsafe(22)
    procs = []

    def start(args, **extra):
        p = subprocess.Popen(
            args,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            env={**env, **extra},
            cwd=project,
            stderr=subprocess.PIPE,
        )
        procs.append(p)
        return p

    def write(p, obj):
        p.stdin.write(json.dumps(obj).encode() + b"\n")
        p.stdin.flush()

    def owner(op, **kwargs):
        write(host, dict(op=op, **kwargs))
        (n,) = struct.unpack("<I", host.stdout.read(4))
        return json.loads(host.stdout.read(n))

    def mcp(token):
        proc = start([cli, "--vault-mcp"], CLIPTOOLS_VAULT_TOKEN=token)

        def rpc(method, **params):
            write(proc, {"jsonrpc": "2.0", "id": 1, "method": method, "params": params})
            return json.loads(proc.stdout.readline())["result"]

        rpc("initialize", protocolVersion="2025-11-25")
        write(proc, {"jsonrpc": "2.0", "method": "notifications/initialized"})
        names = {t["name"] for t in rpc("tools/list")["tools"]}
        assert len(names) == 9 and "secret_get" in names
        assert names.isdisjoint({"list_requests", "save_request", "authorize", "project_environment"})

        def call(tool, fail=False, **arguments):
            reply = rpc("tools/call", name=tool, arguments=arguments)
            assert reply["isError"] == fail, tool
            text = reply["content"][0]["text"]
            if fail:
                assert key not in text and value not in text
                return
            return json.loads(text)

        return call

    try:
        host = start([helper, "--vault-host"])
        result = owner("create", value=key)
        assert result.get("unlocked"), result.get("error")
        path = Path(result["path"])
        assert path.exists()
        assert "error" in owner("create", value=key)
        bad = mcp(secrets.token_urlsafe())
        before = path.read_bytes()
        bad("secret_list", fail=True)
        bad("secret_set", fail=True, name="denied", revision=result["revision"], value=value)
        assert path.read_bytes() == before
        token = owner("authorize")["value"]
        call = mcp(token)
        rev = call("secret_list")["revision"]
        saved = call(
            "secret_set", name="测试账户", kind="数据库", value=value, revision=rev
        )
        uid = saved["id"]
        first = call("secret_list")
        assert value not in str(first)
        for _ in range(3):
            assert call("secret_get", id=uid)["value"] == value
        before = path.read_bytes()
        call("save_request", fail=True)
        call("secret_set", id=uid, value="test", revision=rev, fail=True)
        call("secret_set", id=uid, revision=saved["revision"], fail=True)
        call("secret_set", id=uid, value="", revision=saved["revision"], fail=True)
        call("secret_get", id=uid, op="authorize", fail=True)
        call("secret_get", id=uid, personal=True, fail=True)
        assert path.read_bytes() == before and not (directory / "http_library.json").exists()
        b = {
            "id": uid,
            "project": "demo",
            "environment": "dev",
            "variable": "SAMPLE_PASSWORD",
        }
        bound = call("secret_bind", revision=saved["revision"], **b)
        assert call("project_secrets", project="demo")["items"][0]["id"] == uid
        assert (
            call("secret_usage", id=uid)["items"][0]["bindings"][0]["variable"]
            == b["variable"]
        )
        call("secret_archive", id=uid, revision=bound["revision"], fail=True)
        print(
            "PASS grant once, repeated MCP reads, write, stale edit, binding, private operations rejected"
        )

        def cli_run(*args):
            return subprocess.run(
                [cli, *args],
                cwd=project,
                env=env,
                capture_output=True,
                timeout=20,
                check=False,
            )

        assert cli_run("run", "--", sys.executable, "-c", "pass").returncode
        assert "error" not in owner(
            "map", project="demo", environment="dev", path=str(project)
        )
        (project / ".env").write_text("APP_PORT=9021\n")
        check = cli_run(
            "run",
            "--",
            sys.executable,
            "-c",
            "import os,sys;sys.stdout.write(os.environ['SAMPLE_PASSWORD'])",
        )
        assert check.returncode == 0 and check.stdout.decode() == value
        assert value not in check.stderr.decode()
        assert (project / ".env").read_text() == "APP_PORT=9021\n"
        assert (
            cli_run(
                "run", "--", sys.executable, "-c", "raise SystemExit(17)"
            ).returncode
            == 17
        )
        # Preserve ordinary dotenv settings and report the duplicate key, never its value.
        (project / ".env").write_text("APP_PORT=9021\nSAMPLE_PASSWORD=placeholder\n")
        env["CLIPTOOLS_VAULT_TOKEN"] = token
        env["SAMPLE_PASSWORD"] = "parent-only-marker"
        check = cli_run(
            "run",
            "--",
            sys.executable,
            "-c",
            "import os,sys;assert 'CLIPTOOLS_VAULT_TOKEN' not in os.environ;sys.stdout.write(os.environ['SAMPLE_PASSWORD'])",
        )
        assert check.returncode == 0 and check.stdout.decode() == value
        assert b"SAMPLE_PASSWORD" in check.stderr and value.encode() not in check.stderr
        assert env.pop("SAMPLE_PASSWORD") == "parent-only-marker"
        env.pop("CLIPTOOLS_VAULT_TOKEN")
        assert "placeholder" in (project / ".env").read_text()
        if npm:
            # A real startup script, using only Node built-ins and a local .env.
            package = {
                "name": "vault-check",
                "private": True,
                "scripts": {"dev": "node --env-file=.env dev.js"},
            }
            (project / "package.json").write_text(json.dumps(package))
            (project / "dev.js").write_text(
                "const {createHash}=require('node:crypto');\n"
                "if (process.env.APP_PORT!=='9021') process.exit(2);\n"
                "process.stdout.write(createHash('sha256').update(process.env.SAMPLE_PASSWORD).digest('hex'));\n"
            )
            clean = {
                "PATH": os.environ["PATH"],
                "HOME": str(root),
                "CLIPTOOLS_DATA_DIR": str(directory),
                "NPM_CONFIG_OFFLINE": "true",
                "NPM_CONFIG_UPDATE_NOTIFIER": "false",
            }
            command = ["npm", "run", "dev"]
            if os.name == "nt":
                clean["SystemRoot"] = os.environ["SystemRoot"]
                command = ["cmd.exe", "/d", "/c", *command]
            dev = subprocess.run(
                [cli, "run", "--", *command],
                check=False,
                cwd=project,
                env=clean,
                capture_output=True,
                timeout=20,
            )
            assert dev.returncode == 0 and dev.stdout.endswith(
                hashlib.sha256(value.encode()).hexdigest().encode()
            )
            assert value.encode() not in dev.stderr + dev.stdout
            print(
                "PASS npm run dev reads ordinary .env settings and the injected secret with no plaintext output"
            )
        subprocess.run(["git", "init", "-q"], cwd=project, env=env, check=True)
        (project / ".gitignore").write_text("!.env.local\n")
        assert cli_run("env", "--output", ".env.local").returncode
        (project / ".gitignore").write_text(".env.local\n.env\n")
        assert cli_run("env", "--output", ".env").returncode
        assert cli_run("env", "--output", ".env.local").returncode == 0
        assert value in (project / ".env.local").read_text()
        assert cli_run("env", "--output", ".env.local").returncode
        print(
            "PASS project root pairing, process environment, exit status, Git ignore, existing .env preserved"
        )
        assert owner("preview", path=str(project / ".env.local"))["items"][0]["places"]
        original = path.read_bytes()
        assert value.encode() not in original
        if interop:
            import pykeepass

            k = pykeepass.PyKeePass(path, password=key)
            assert k.entries[0].password == value
            assert (
                "SAMPLE_PASSWORD"
                in k.entries[0].custom_properties["Cliptools.Bindings"]
            )
            print(
                "PASS independent PyKeePass reads standard password and project binding",
                k.version,
            )
        copy = root / "second.kdbx"
        shutil.copyfile(path, copy)
        owner("lock")
        call("secret_get", id=uid, fail=True)
        assert "error" in owner("unlock", value=secrets.token_urlsafe())
        assert owner("unlock", value=key).get("unlocked")
        assert call("secret_get", id=uid)["value"] == value
        host.stdin.close()
        assert host.wait(timeout=5) == 0
        call("secret_get", id=uid, fail=True)
        host = start([helper, "--vault-host"])
        assert owner("status").get("authorized")
        call("secret_get", id=uid, fail=True)
        assert owner("unlock", value=key).get("unlocked")
        assert call("secret_get", id=uid)["value"] == value
        assert cli_run("run", "--", sys.executable, "-c", "pass").returncode == 0
        print(
            "PASS same grant survives host restart, locked until unlock, project mapping persists"
        )
        owner("revoke")
        call("secret_get", id=uid, fail=True)
        assert "error" not in owner(
            "secret_set", id=uid, revision=bound["revision"], personal=True
        )
        call = mcp(owner("authorize")["value"])
        assert call("secret_list")["total"] == 0
        call("secret_get", id=uid, fail=True)
        assert cli_run("run", "--", sys.executable, "-c", "pass").returncode
        path.write_bytes(original)
        call("secret_list", fail=True)
        assert not owner("status").get("unlocked")
        print(
            "PASS lock, revoke on live connection, personal-only and external replacement"
        )
        env["CLIPTOOLS_DATA_DIR"] = str(root / "other")
        host = start([helper, "--vault-host"])
        opened = owner("unlock", path=str(copy), value=key)
        assert opened.get("unlocked") and not opened.get("authorized")
        assert owner("secret_get", id=uid)["value"] == value
        assert not opened.get("mappings")
        assert cli_run("run", "--", sys.executable, "-c", "pass").returncode
        print(
            "PASS portable vault opens on fresh profile, grants and paths not transferred"
        )
    finally:
        for proc in reversed(procs):
            if not proc.stdin.closed:
                proc.stdin.close()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
            assert value.encode() not in proc.stderr.read()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("helper", type=Path)
    parser.add_argument("client", nargs="?", type=Path)
    parser.add_argument("--interop", action="store_true")
    parser.add_argument(
        "--npm", action="store_true", help="exercise npm and Node with --env-file"
    )
    opts = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="cliptools-vault-test-") as temp:
        test(
            opts.helper.resolve(),
            (opts.client or opts.helper).resolve(),
            opts.interop,
            opts.npm,
            temp,
        )
