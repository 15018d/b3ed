#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Локальный HTTP/TLS fixture: синхронизация через файлы вместо внешней сети."""
import http.server
import json
from pathlib import Path
import select
import socket
import socketserver
import ssl
import subprocess
import sys
import threading
import time

root = Path(sys.argv[1])
root.mkdir(parents=True, exist_ok=True)


def mark(name):
    (root / name).touch()


def waiting(connection, name, duration=30):
    mark(name + ".started")
    deadline = time.monotonic() + duration
    while time.monotonic() < deadline and not (root / (name + ".release")).exists():
        if select.select([connection], [], [], 0.02)[0]:
            if not connection.recv(1):
                mark(name + ".closed")
                return False
    return True


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def do_HEAD(self):
        self.respond()

    def do_GET(self):
        self.respond()

    def do_POST(self):
        self.respond()

    do_PUT = do_POST
    do_PATCH = do_POST
    do_DELETE = do_POST
    do_OPTIONS = do_POST

    def respond(self):
        data = self.rfile.read(int(self.headers.get("Content-Length", "0")))
        with (root / "requests.jsonl").open("a") as log:
            log.write(json.dumps({"method": self.command, "path": self.path,
                                  "body": data.decode("utf-8"), "headers": list(self.headers.items())}) + "\n")
        body = "Привет é🙂\n".encode()
        status = 200
        if self.path.startswith("/hold/"):
            if not waiting(self.connection, self.path.removeprefix("/hold/")):
                return
        if self.path == "/slow":
            time.sleep(1.3)
        if self.path == "/echo":
            body = data
        if self.path == "/bad":
            body = b"\xff"
        if self.path == "/big":
            body = b"x" * 600000
        if self.path == "/escaped":
            body = b"\0" * 500000
        if self.path == "/drop":
            self.connection.shutdown(socket.SHUT_RDWR)
            self.connection.close()
            return
        if self.path == "/redirect":
            status = 302
        if self.path == "/error":
            status = 503
        if self.path == "/empty":
            status, body = 204, b""
        self.send_response(status)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("X-Duplicate", "first")
        self.send_header("X-Duplicate", "second")
        self.send_header("Connection", "close")
        if status == 302:
            self.send_header("Location", "/echo")
        if self.path == "/headerbig":
            self.send_header("X-Large", "x" * 66000)
        if self.path == "/headerhuge":
            self.send_header("X-Large", "x" * 120000)
        if self.path == "/manyheaders":
            for i in range(130):
                self.send_header("X-Test", str(i))
        self.end_headers()
        if self.path == "/slowbody":
            time.sleep(1.3)
        if self.command != "HEAD":
            try:
                self.wfile.write(body)
            except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
                pass


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, *_):
        pass


class Stall(socketserver.BaseRequestHandler):
    def handle(self):
        # ClientHello подтверждает, что клиент вошёл в TLS handshake.
        if self.request.recv(4096):
            waiting(self.request, "tls")


class StallServer(socketserver.ThreadingTCPServer):
    daemon_threads = True
    allow_reuse_address = True


certificate = root / "certificate.pem"
key = root / "key.pem"
subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost",
                "-keyout", str(key), "-out", str(certificate)], check=True,
               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
http = Server(("127.0.0.1", 0), Handler)
https = Server(("127.0.0.1", 0), Handler)
context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain(certificate, key)
https.socket = context.wrap_socket(https.socket, server_side=True)
stall = StallServer(("127.0.0.1", 0), Stall)
refused = socket.socket()
refused.bind(("127.0.0.1", 0))  # Адрес зарезервирован без listen: гарантированный отказ connect.
for server in (http, https, stall):
    threading.Thread(target=server.serve_forever, daemon=True).start()
print(json.dumps({"http": "http://127.0.0.1:" + str(http.server_port),
                  "https": "https://localhost:" + str(https.server_port),
                  "refused": "http://127.0.0.1:" + str(refused.getsockname()[1]),
                  "tls_stall": "https://127.0.0.1:" + str(stall.server_address[1])}), flush=True)
threading.Event().wait()
