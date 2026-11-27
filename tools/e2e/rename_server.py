#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Переименование с prepareRename, версиями, UTF-16 и ошибками WorkspaceEdit."""
import json
from pathlib import Path
import sys
import time
from urllib.parse import unquote, urlsplit

mode = sys.argv[1]
documents = {}


def send(request, result=None, error=None):
    message = {"jsonrpc": "2.0", "id": request["id"]}
    message.update({"error": {"code": -32603, "message": error}} if error else {"result": result})
    data = json.dumps(message).encode()
    sys.stdout.buffer.write(f"Content-Length: {len(data)}\r\n\r\n".encode() + data)
    sys.stdout.buffer.flush()


def position(text, offset):
    prefix = text[:offset]
    return {"line": prefix.count("\n"), "character": len(prefix.rsplit("\n", 1)[-1].encode("utf-16-le")) // 2}


def span(text, offset):
    return {"start": position(text, offset), "end": position(text, offset + 4)}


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
                "renameProvider": True if mode == "direct" else {"prepareProvider": True}}
        if mode == "unsupported":
            caps["renameProvider"] = False
        send(request, {"capabilities": caps})
    elif method == "textDocument/didOpen":
        doc = params["textDocument"]
        documents[doc["uri"]] = (doc["text"], doc["version"])
    elif method == "textDocument/didChange":
        doc = params["textDocument"]
        documents[doc["uri"]] = (params["contentChanges"][-1]["text"], doc["version"])
    elif method == "textDocument/prepareRename":
        if mode == "prepare_delay":
            time.sleep(0.8)
        text = documents[params["textDocument"]["uri"]][0]
        if mode == "prepare_null":
            send(request, None)
        elif mode == "prepare_default":
            send(request, {"defaultBehavior": True})
        else:
            send(request, {"range": span(text, text.index("café")), "placeholder": "café"})
    elif method == "textDocument/rename":
        if mode in ("delay", "changed", "name_changed"):
            time.sleep(0.8)
        if mode == "error":
            send(request, error="Invalid symbol name")
            continue
        if mode == "null":
            send(request, None)
            continue
        uri = params["textDocument"]["uri"]
        source = documents[uri][0]
        if mode == "metadata":
            path = Path(unquote(urlsplit(uri).path))
            path.chmod(path.stat().st_mode ^ 0o100)
        if mode == "sync" and not source.startswith("// unsaved\n"):
            send(request, None)
            continue
        other = uri.rsplit("/", 1)[0] + ("/sub/b.c" if mode == "foreign" else "/b.c")
        edits = []
        for current_uri in (uri, other):
            if current_uri in documents:
                text, version = documents[current_uri]
            else:
                text = Path(unquote(urlsplit(current_uri).path)).read_text(encoding="utf-8")
                version = None
            replacements = []
            offset = 0
            while (offset := text.find("café", offset)) >= 0:
                replacements.append({"range": span(text, offset), "newText": params["newName"]})
                offset += 4
            if current_uri == uri and mode == "overlap":
                replacements.append(replacements[0])
            if current_uri == uri and mode == "version":
                version += 10
            if current_uri == other and mode == "bad_range":
                replacements[0]["range"]["end"]["character"] = 999
            if current_uri == other and mode == "surrogate":
                replacements[0]["range"]["start"]["character"] = 5
            if current_uri == other and mode == "missing":
                current_uri = current_uri.replace("b.c", "missing.c")
            edits.append({"textDocument": {"uri": current_uri, "version": version}, "edits": replacements})
        if mode == "resource":
            edits.append({"kind": "create", "uri": other + ".new"})
        if mode == "plain":
            send(request, {"changes": {item["textDocument"]["uri"]: item["edits"] for item in edits}})
        else:
            send(request, {"documentChanges": edits})
    elif method == "shutdown":
        send(request, None)
    elif method == "exit":
        break
    elif "id" in request:
        send(request, None)
