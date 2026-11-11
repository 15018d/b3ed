#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Управляемый LSP: журнал языков документов и одно дополнение для TS/TSX."""
import json
import sys


def reply(request, result):
    data = json.dumps({"jsonrpc": "2.0", "id": request["id"], "result": result}).encode()
    sys.stdout.buffer.write(f"Content-Length: {len(data)}\r\n\r\n".encode() + data)
    sys.stdout.buffer.flush()


with open(sys.argv[1], "a", buffering=1) as log:
    while True:
        header = sys.stdin.buffer.readline()
        if not header:
            break
        length = int(header.split(b":", 1)[1])
        while sys.stdin.buffer.readline().strip():
            pass
        request = json.loads(sys.stdin.buffer.read(length))
        log.write(json.dumps(request) + "\n")
        method = request.get("method")
        if method == "initialize":
            reply(request, {"capabilities": {"textDocumentSync": 1, "completionProvider": {}}})
        elif method == "textDocument/completion":
            reply(request, [{"label": "ready", "insertText": "ready"}])
        elif method == "exit":
            break
        elif "id" in request:
            reply(request, None)
