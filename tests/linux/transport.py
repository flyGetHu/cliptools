"""Native HTTP, WebSocket and gRPC tests against disposable loopback services."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tests"))
from loopback import Handler, exercise


class LinuxHandler(Handler):
    def do_GET(self):
        if self.path in ("/fragment", "/large"):
            return self.websocket()
        return super().do_GET()

    def frames(self):
        if self.path == "/large":
            header = self.rfile.read(2)
            assert header == b"\x81\xff"
            size = int.from_bytes(self.rfile.read(8), "big")
            assert size == 4 << 20
            mask = self.rfile.read(4)
            expected = bytes(c ^ ord("x") for c in mask) * (size // 4)
            assert self.rfile.read(size) == expected
            self.wfile.write(b"\x81\x02ok\x88\x02\x03\xe8")
            self.close_connection = True
            return
        if self.path != "/fragment":
            return super().frames()
        text = "分片".encode()
        # Split a UTF-8 character across frames, with a ping in between.
        self.wfile.write(b"\x01\x02" + text[:2] + b"\x89\x01p\x80\x04" + text[2:])
        self.wfile.write(b"\x88\x02\x03\xe8")
        self.close_connection = True


def run(tmp):
    module = ROOT / "platform/grpc"
    binary = tmp / "transport"
    native = ROOT / "platform/linux"
    subprocess.run([os.environ.get("BLOOD_CC", "clang"), "-std=c23", "-Wall", "-Wextra", "-Werror",
                    ROOT / "tests/linux/transport.c", native / "linux_http.c", native / "linux_grpc.c",
                    native / "linux_ws.c", "-lcurl", "-o", binary], check=True)
    shutil.copy(ROOT / "build/cliptools-grpc", tmp / "cliptools-grpc")
    exercise(tmp, module, binary, LinuxHandler)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cliptools-linux-transport-") as directory:
        run(Path(directory))
