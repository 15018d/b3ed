#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Форматирование: TextEdit[], параметры отступов, UTF-16/UTF-8 и поздние ответы."""
import json
import re
import sys
import time
from pathlib import Path
from urllib.parse import unquote, urlsplit

mode = sys.argv[1]
texts = {}
requests = 0
encoding = "utf-8" if mode == "selection_utf8" else "utf-16"


def send(request, result=None, error=None):
    message = {"jsonrpc": "2.0", "id": request["id"]}
    message.update({"error": {"code": -32603, "message": error}} if error else {"result": result})
    data = json.dumps(message).encode()
    sys.stdout.buffer.write(f"Content-Length: {len(data)}\r\n\r\n".encode() + data)
    sys.stdout.buffer.flush()


def position(text, offset):
    prefix = text[:offset]
    last = prefix.rsplit("\n", 1)[-1]
    column = len(last.encode()) if encoding == "utf-8" else len(last.encode("utf-16-le")) // 2
    return {"line": prefix.count("\n"), "character": column}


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
        advertised = params.get("capabilities", {}).get("textDocument", {})
        supported = mode != "unsupported" and "formatting" in advertised and "rangeFormatting" in advertised
        send(request, {"capabilities": {"positionEncoding": encoding, "textDocumentSync": 1,
             "documentFormattingProvider": {} if supported else False,
             "documentRangeFormattingProvider": supported}})
    elif method == "textDocument/didOpen":
        doc = params["textDocument"]
        texts[doc["uri"]] = doc["text"]
    elif method == "textDocument/didChange":
        texts[params["textDocument"]["uri"]] = params["contentChanges"][-1]["text"]
    elif method in ("textDocument/formatting", "textDocument/rangeFormatting"):
        requests += 1
        if mode == "metadata":
            path = Path(unquote(urlsplit(params['textDocument']['uri']).path))
            path.chmod(path.stat().st_mode ^ 0o100)
        if mode in ("delay", "supersede", "external"):
            time.sleep(0.8)
        if mode == "error":
            send(request, error="Test formatting error")
            continue
        if mode == "null":
            send(request, None)
            continue
        text = texts[params["textDocument"]["uri"]]
        if mode == "sync" and not text.endswith("int z=3;\n"):
            send(request, error="didChange was not sent before formatting")
            continue
        expected = {"tabSize": 4, "insertSpaces": mode != "detected"}
        if mode == "options":
            expected = {"tabSize": 2, "insertSpaces": False}
        if params.get("options") != expected:
            send(request, error=f"Wrong formatting options: {params.get('options')}")
            continue
        start, end = 0, len(text)
        if method.endswith("rangeFormatting"):
            end = text.index("\n")
            expected_range = {"start": position(text, 0), "end": position(text, end)}
            if params.get("range") != expected_range:
                send(request, error="Wrong selection range")
                continue
        span = {"start": position(text, start), "end": position(text, end)}
        replacement = re.sub(r"[ \t]*=[ \t]*", " = ", text[start:end])
        if mode == "noop":
            replacement = text[start:end]
        if mode == "crlf":
            replacement = replacement.replace("\n", "\r\n")
        if mode == "supersede" and requests == 1:
            replacement = "WRONG"
        edit = {"range": span, "newText": replacement}
        if mode == "bad_range":
            edit["range"]["end"]["line"] = 999
        if mode == "surrogate":
            edit["range"]["start"]["character"] = 5
        if mode == "malformed":
            del edit["newText"]
        if mode == "object":
            send(request, {"edits": [edit]})
        else:
            send(request, [edit, edit] if mode == "overlap" else [edit])
    elif method == "shutdown":
        send(request, None)
    elif method == "exit":
        break
    elif "id" in request:
        send(request, None)
