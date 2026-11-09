#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""LSP для проверки ссылок/определений: UTF-16, несколько файлов и поздние ответы."""
import json
import sys
import time

mode = sys.argv[1]
texts = {}


def send(request, result):
    data = json.dumps({"jsonrpc": "2.0", "id": request["id"], "result": result}).encode()
    sys.stdout.buffer.write(f"Content-Length: {len(data)}\r\n\r\n".encode() + data)
    sys.stdout.buffer.flush()


def location(uri, text, offset):
    prefix = text[:offset]
    line = prefix.count("\n")
    column = len(prefix.rsplit("\n", 1)[-1].encode("utf-16-le")) // 2
    return {"uri": uri, "range": {"start": {"line": line, "character": column},
                                    "end": {"line": line, "character": column + 4}}}


while True:
    header = sys.stdin.buffer.readline()
    if not header:
        break
    length = int(header.split(b":", 1)[1])
    while sys.stdin.buffer.readline().strip():
        pass
    request = json.loads(sys.stdin.buffer.read(length))
    method = request.get("method")
    params = request.get("params", {})
    if method == "initialize":
        caps = {"positionEncoding": "utf-16", "textDocumentSync": 1,
                "definitionProvider": True, "referencesProvider": mode != "unsupported"}
        send(request, {"capabilities": caps})
    elif method == "textDocument/didOpen":
        doc = params["textDocument"]
        texts[doc["uri"]] = doc["text"]
    elif method == "textDocument/didChange":
        texts[params["textDocument"]["uri"]] = params["contentChanges"][-1]["text"]
    elif method in ("textDocument/references", "textDocument/definition"):
        if mode in ("delay", "changed_pending"):
            time.sleep(0.8)
        if mode == "error":
            data = json.dumps({"jsonrpc": "2.0", "id": request["id"],
                               "error": {"code": -32603, "message": "test error"}}).encode()
            sys.stdout.buffer.write(f"Content-Length: {len(data)}\r\n\r\n".encode() + data)
            sys.stdout.buffer.flush()
            continue
        uri = params["textDocument"]["uri"]
        text = texts[uri]
        # Несохранённые правки должны попасть в didChange до references.
        if mode == "sync" and not text.startswith("// unsaved\n"):
            send(request, None)
            continue
        if mode == "none" or (method.endswith("references") and not params.get("context", {}).get("includeDeclaration")):
            send(request, None)
            continue
        locations = [location(uri, text, text.index("café")), location(uri, text, text.rindex("café"))]
        # URI второго файла заведомо содержит пробел; не зависит от уже открытых вкладок.
        other = uri.rsplit("/", 1)[0] + ("/sub/b%20other.c" if mode == "cross_root" else "/b%20other.c")
        locations.append(location(other, '/* é😀 */ café', len('/* é😀 */ ')))
        if method.endswith("definition"):
            links = [{"targetUri": item["uri"], "targetSelectionRange": item["range"],
                      "targetRange": {"start": {"line": 0, "character": 0}, "end": {"line": 99, "character": 0}}}
                     for item in locations]
            if mode == "cross_root":
                send(request, links[-1])
            else:
                send(request, links[0] if mode == "single" else links)
        else:
            send(request, locations + [locations[0], {"uri": "https://example.com/ignored"}])
    elif method == "shutdown":
        send(request, None)
    elif method == "exit":
        break
    elif "id" in request:
        send(request, None)
