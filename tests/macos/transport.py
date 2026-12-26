"""Run the native transport ABI against ephemeral loopback fixtures on macOS."""
import base64
import gzip
import hashlib
import http.server
import pathlib
import ssl
import subprocess
import tempfile
import threading
import time


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        # The fixtures only handle synthetic messages.
        pass

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        self.send_response(201)
        self.send_header("Content-Type", "application/octet-stream")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/slow":
            time.sleep(1)
            return
        if self.path in ("/", "/ws-huge"):
            self.websocket()
            return
        if self.path == "/ws-redirect":
            self.send_response(302)
            self.send_header("Location", "/")
            self.end_headers()
            return
        if self.path in ("/redirect", "/loop"):
            self.send_response(302)
            self.send_header("Location", "/gzip" if self.path == "/redirect" else "/loop")
            self.end_headers()
            return
        self.send_response(200)
        if self.path == "/gzip":
            self.send_header("Content-Encoding", "gzip")
            self.send_header("X-Test", "first")
            self.send_header("X-Test", "second")
            body = gzip.compress("中文响应".encode())
        elif self.path == "/charset":
            self.send_header("Content-Type", "text/plain; charset=gb18030")
            body = "中文响应".encode("gb18030")
        else:
            body = b"x" * (4 * 1024 * 1024 + 1)
        self.end_headers()
        self.wfile.write(body)

    def websocket(self):
        if self.path == "/":
            assert self.headers["X-Test"] == "loopback"
        key = self.headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
        accept = base64.b64encode(hashlib.sha1(key.encode()).digest()).decode()
        self.protocol_version = "HTTP/1.1"
        self.send_response(101)
        self.send_header("Connection", "Upgrade")
        self.send_header("Upgrade", "websocket")
        self.send_header("Sec-WebSocket-Accept", accept)
        self.end_headers()
        self.connection.settimeout(5)
        if self.path == "/ws-huge":
            size = 4 * 1024 * 1024 + 1
            try:
                self.wfile.write(b"\x81\x7f" + size.to_bytes(8, "big") + b"x" * size)
            except (BrokenPipeError, ConnectionResetError):
                # A client can reject the oversized frame at its header.
                self.close_connection = True
            return
        while header := self.rfile.read(2):
            opcode, length = header
            assert length & 128 and (length & 127) < 126
            mask = self.rfile.read(4)
            data = self.rfile.read(length & 127)
            data = bytes(value ^ mask[i % 4] for i, value in enumerate(data))
            self.wfile.write(bytes([opcode, len(data)]) + data)
            if opcode == 0x88:
                break
            self.wfile.write(b"\x82\x03abc")
        self.close_connection = True


def run(tmp):
    root = pathlib.Path(__file__).resolve().parents[2]
    module = root / "platform/grpc"
    contents = tmp / "Fixtures.app/Contents"
    binary = contents / "MacOS/transport"
    helper = contents / "Helpers/cliptools-grpc"
    binary.parent.mkdir(parents=True)
    helper.parent.mkdir()
    subprocess.run(["clang", "-std=c23", "-Wall", "-Wextra", "-Werror", "-fobjc-arc",
                    "-mmacosx-version-min=15.0", "-framework", "AppKit", "-framework", "Foundation",
                    "-lcurl", root / "tests/macos/transport.m", "-o", binary], check=True)
    for target, source in ((helper, "."), (tmp / "health", "./testdata/health.go")):
        subprocess.run(["go", "build", "-buildvcs=false", "-mod=readonly", "-trimpath",
                        "-o", target, source], cwd=module, check=True)
    key, cert = tmp / "loopback.key", tmp / "loopback.crt"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=localhost", "-keyout", key, "-out", cert], check=True, stderr=subprocess.PIPE)
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.load_cert_chain(cert, key)
    address = ("127.0.0.1", 0)
    with http.server.ThreadingHTTPServer(address, Handler) as httpd, \
            http.server.ThreadingHTTPServer(address, Handler) as httpsd:
        httpsd.socket = tls.wrap_socket(httpsd.socket, server_side=True)
        for server in (httpd, httpsd):
            threading.Thread(target=server.serve_forever, daemon=True).start()
        api = f"http://127.0.0.1:{httpd.server_port}"
        secure = f"https://127.0.0.1:{httpsd.server_port}"
        with subprocess.Popen([tmp / "health"], stdout=subprocess.PIPE, text=True) as grpc:
            try:
                address = grpc.stdout.readline().strip()
                assert address.startswith("grpc://127.0.0.1:")
                subprocess.run([binary, api, address, module / "testdata/health.proto", tmp, secure],
                               check=True, timeout=35)
            finally:
                grpc.terminate()
                httpd.shutdown()
                httpsd.shutdown()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cliptools-loopback-") as directory:
        run(pathlib.Path(directory))
