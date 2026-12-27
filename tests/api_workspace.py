"""Real stdio contract shared by all three desktop targets. Synthetic data only."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def session(binary, env, messages):
    payload = "".join(json.dumps({"jsonrpc": "2.0", **m}) + "\n" for m in messages)
    proc = subprocess.run([binary, "--mcp"], env=env, input=payload, capture_output=True,
                          check=True, encoding="utf-8", timeout=10)
    return [json.loads(line) for line in proc.stdout.splitlines()]


HELLO = {"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18"}}
READY = {"method": "notifications/initialized"}


def check_boundary(binary, env):
    # A token in the parent environment must never turn the API service into the vault service.
    isolated = dict(env, CLIPTOOLS_VAULT_TOKEN="fixture-only")
    denied = {"method": "tools/call", "params": {"name": "secret_get", "arguments": {"id": "fixture"}}}
    replies = session(binary, isolated, [
        {**denied, "id": 0}, HELLO, {"id": 2, "method": "tools/list"}, READY,
        {"id": 3, "method": "tools/list"}, {**denied, "id": 4},
        # Valid write arguments, but a JSON-RPC notification must have no effect.
        {"method": "tools/call", "params": {"name": "save_request", "arguments": {
            "path": "fixture/denied", "request": {"method": "GET", "url": "https://example.invalid/denied"}}}},
    ])
    assert [r["id"] for r in replies] == list(range(5))
    assert replies[0]["error"]["code"] == replies[2]["error"]["code"] == -32600
    assert replies[4]["error"]["code"] == -32602
    assert {it["name"] for it in replies[3]["result"]["tools"]} == {"list_requests", "save_request"}
    assert "fixture-only" not in json.dumps(replies)
    # The main executable must not open the management channel even without a display.
    proc = subprocess.run([binary, "--vault-host"], env=isolated, input=b"", capture_output=True, timeout=10)
    assert proc.returncode == 1 and not proc.stdout
    assert not (Path(env["CLIPTOOLS_DATA_DIR"]) / "vault-device").exists()


def tool(binary, env, name, args, *, error=False):
    _, reply = session(binary, env, [
        HELLO, READY, {"id": 2, "method": "tools/call", "params": {"name": name, "arguments": args}},
    ])
    assert reply["id"] == 2 and "result" in reply
    result = reply["result"]
    assert result.get("isError", False) == error, result
    if not error:
        return json.loads(result["content"][0]["text"])


def exercise(binary, env, check_platform=None):
    data = Path(env["CLIPTOOLS_DATA_DIR"])
    if (data / "http_library.json").exists():
        raise RuntimeError("Expected a new isolated project library")
    check_boundary(binary, env)
    assert not (data / "http_library.json").exists()
    saved = {"path": "商城/订单/查询", "request": {"method": "GET", "url": "{{baseUrl}}/test-orders"}}
    assert not tool(binary, env, "save_request", saved)["sent"]
    first = tool(binary, env, "list_requests", {})
    assert first["requests"] == [{"method": "GET", "path": saved["path"]}]
    library = data / "http_library.json"
    original = library.read_bytes()
    assert b"/test-orders" not in original and "订单".encode() not in original
    assert json.loads(original)["protected"]
    other = {**saved, "path": "商城/用户/查询"}
    if check_platform:
        check_platform(binary, env, data, other)
    assert library.read_bytes() == original
    assert not tool(binary, env, "save_request", other)["sent"]
    current = tool(binary, env, "list_requests", {})
    assert len(current["requests"]) == 2
    tool(binary, env, "save_request", {**saved, "revision": first["revision"]}, error=True)
    assert tool(binary, env, "list_requests", {}) == current
    stable = library.read_bytes()
    check_boundary(binary, env)
    assert library.read_bytes() == stable


if __name__ == "__main__":
    binary = Path(sys.argv[1]).resolve()
    if sys.platform == "darwin":
        # Only the Mac harness provisions and cleans this Keychain account.
        data = Path(os.environ["CLIPTOOLS_DATA_DIR"]).resolve()
        expected = data.parent / "cliptools.app/Contents/MacOS/cliptools"
        if (data.name != "data" or not data.parent.name.startswith("cliptools-tests.")
                or binary != expected or not data.is_dir()):
            raise SystemExit("Run tests/macos/run.sh to isolate Keychain access")
        exercise(binary, os.environ.copy())
    else:
        with tempfile.TemporaryDirectory(prefix="cliptools-mcp-") as temp:
            exercise(binary, dict(os.environ, CLIPTOOLS_DATA_DIR=temp, XDG_CONFIG_HOME=str(Path(temp) / "config"),
                                  XDG_DATA_HOME=str(Path(temp) / "local")))
    print("OK: API storage, no automatic send and revision conflicts")
