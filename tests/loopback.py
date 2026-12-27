"""Private native transport fixtures shared by the three desktop test drivers."""
from contextlib import contextmanager
import base64
import gzip
import hashlib
import http.server
import os
import ssl
import subprocess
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
        self.frames()

    def frames(self):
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


@contextmanager
def health(tmp, module):
    binary = tmp / ("health.exe" if os.name == "nt" else "health")
    subprocess.run(["go", "build", "-buildvcs=false", "-mod=readonly", "-trimpath",
                    "-o", binary, "./testdata/health.go"], cwd=module, check=True)
    with subprocess.Popen([binary], stdout=subprocess.PIPE, text=True) as grpc:
        try:
            address = grpc.stdout.readline().strip()
            assert address.startswith("grpc://127.0.0.1:")
            yield address
        finally:
            grpc.terminate()


@contextmanager
def server(handler=Handler, tls=None):
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler) as httpd:
        if tls:
            httpd.socket = tls.wrap_socket(httpd.socket, server_side=True)
        thread = threading.Thread(target=httpd.serve_forever, daemon=True)
        thread.start()
        try:
            yield f"{'https' if tls else 'http'}://127.0.0.1:{httpd.server_port}"
        finally:
            httpd.shutdown()
            thread.join()


def exercise(tmp, module, binary, handler=Handler):
    """Exercise the same loopback services from either Unix desktop."""
    key, cert = tmp / "loopback.key", tmp / "loopback.crt"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=localhost", "-keyout", key, "-out", cert], check=True, stderr=subprocess.PIPE)
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.load_cert_chain(cert, key)
    with health(tmp, module) as grpc, server(handler) as api, server(handler, tls) as secure:
        subprocess.run([binary, api, grpc, module / "testdata/health.proto", tmp, secure],
                       check=True, timeout=35)
