"""Compare the native gRPC encoder with the exact bytes read by Go's frame_test.go."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "platform/grpc/testdata/request_frames.txt"


def exercise(tmp):
    binary = tmp / ("frames.exe" if os.name == "nt" else "frames")
    compiler = os.environ.get("BLOOD_CC") or "clang"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", ROOT / "tests/grpc_frame.c",
                    "-o", binary], cwd=tmp, check=True)
    subprocess.run([binary], check=True, timeout=10)
    cases = json.loads(FIXTURES.read_text(encoding="utf-8"))
    assert len(cases) >= 4
    for case in cases:
        fields = [case[key].encode("utf-8") for key in ("url", "headers", "body")]
        args = [case["ms"], case["skip"], *map(len, fields)]
        frame = subprocess.check_output([binary, *map(str, args)], input=b"".join(fields), timeout=10)
        assert frame.hex() == case["hex"], case["name"]
    print(f"OK: native gRPC encoder, {len(cases)} byte fixtures, exact limits and overflow rejection")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cliptools-frames-") as directory:
        exercise(Path(directory))
