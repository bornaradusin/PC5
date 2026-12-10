#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A small HTTPS server for tests/test_net.c: plain and chunked answers, redirects, a short body, a 404.

    tests/https_server.py PORT CERT KEY READY_FILE

Writes READY_FILE once it listens; serves until killed.
"""
import http.server
import itertools
import ssl
import sys
import threading
from pathlib import Path

BIG = bytes((i * 7 + (i >> 9)) & 255 for i in range(1 << 20))
CONNECTIONS = itertools.count(1)


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def setup(self):
        super().setup()
        self.number = next(CONNECTIONS)   # which connection this is

    def log_message(self, *args):
        pass

    def keep(self) -> bool:
        """The routes that leave the connection open (no "Connection: close")."""
        number = str(self.number).encode()
        if self.path in ("/keep", "/keep-drop", "/keep-big"):
            body = BIG if self.path == "/keep-big" else number
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif self.path == "/keep-empty":
            self.send_response(200)
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif self.path == "/keep-chunked":
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            self.wfile.write(b"%x\r\n%s\r\n0\r\nX-Trailer: 1\r\nX-Other: 2\r\n\r\n" % (len(number), number))
        else:
            return False
        # dropped without having said so, as a server closes a connection left idle
        if self.path == "/keep-drop":
            self.close_connection = True
        return True

    def send_body(self, body: bytes, kind: str = "application/json"):
        self.send_response(200)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        agent = self.headers.get("User-Agent", "")
        if self.keep():
            return
        if self.path == "/small":
            self.send_body(b'{"hello":"world"}')
        elif self.path == "/eresult":
            self.send_response(200)
            self.send_header("X-EResult", "1")
            self.send_header("Content-Length", "2")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(b"ok")
        elif self.path == "/eresult-dup":
            self.send_response(200)
            self.send_header("X-EResult", "1")
            self.send_header("X-EResult", "2")
            self.send_header("Content-Length", "2")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(b"ok")
        elif self.path == "/close-id":
            self.send_body(str(self.number).encode())
        elif self.path == "/agent":
            self.send_body(agent.encode())
        elif self.path == "/authorization":
            self.send_body(("[" + self.headers.get("Authorization", "") + "]").encode())
        elif self.path == "/redirect-authorization":
            self.send_response(302)
            self.send_header("Location", "/authorization")
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
        elif self.path == "/big":
            self.send_body(BIG, "application/octet-stream")
        elif self.path == "/chunked":
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.send_header("Connection", "close")
            self.end_headers()
            for part in (b'{"parts":', b'[1,2,3]', b"}"):
                self.wfile.write(b"%x\r\n%s\r\n" % (len(part), part))
            self.wfile.write(b"0\r\n\r\n")
        elif self.path == "/bigchunked":
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.send_header("Connection", "close")
            self.end_headers()
            at, size = 0, 1
            while at < len(BIG):
                part = BIG[at:at + size]
                self.wfile.write(b"%X; x=y\r\n%s\r\n" % (len(part), part))
                at, size = at + len(part), size * 3 + 1
            self.wfile.write(b"0\r\nX-Trailer: 1\r\n\r\n")
        elif self.path == "/redirect-big":
            self.send_response(307)
            self.send_header("Location", "big")
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
        elif self.path == "/short":
            self.send_response(200)
            self.send_header("Content-Length", str(len(BIG)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(BIG[:1000])
        elif self.path.startswith("/dir/rq?"):
            self.send_response(302)
            self.send_header("Location", "file")
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
        elif self.path == "/dir/file":
            self.send_body(b'{"hello":"world"}')
        elif self.path == "/longredirect":
            self.send_response(302)
            self.send_header("Location", "/" + "a" * 5000)
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
        elif self.path == "/redirect":
            self.send_response(302)
            self.send_header("Location", "/small")
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
        elif self.path == "/loop":
            self.send_response(301)
            self.send_header("Location", "/loop")
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
        else:
            self.send_response(404)
            self.send_header("Content-Length", "9")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(b"not found")
        self.close_connection = True


def main() -> int:
    port, cert, key, ready = int(sys.argv[1]), sys.argv[2], sys.argv[3], Path(sys.argv[4])
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    ready.write_text("ready\n")
    threading.Thread(target=server.serve_forever, daemon=True).start()
    threading.Event().wait()
    return 0


if __name__ == "__main__":
    sys.exit(main())
