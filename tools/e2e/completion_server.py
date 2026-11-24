#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Управляемый LSP-сервер: задержка ответа, неполные списки и дополнительные правки."""
import json
import sys
import time

mode = sys.argv[1]
text = ""
requests = 0


def send(request, result):
    data = json.dumps({"jsonrpc": "2.0", "id": request["id"], "result": result}).encode()
    sys.stdout.buffer.write(f"Content-Length: {len(data)}\r\n\r\n".encode() + data)
    sys.stdout.buffer.flush()


def position(offset):
    prefix = text[:offset]
    return {"line": prefix.count("\n"), "character": len(prefix.rsplit("\n", 1)[-1].encode("utf-16-le")) // 2 if mode == "snippet_utf16" else len(prefix.rsplit("\n", 1)[-1].encode())}


def edit(start, end, value):
    return {"range": {"start": position(start), "end": position(end)}, "newText": value}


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
        send(request, {"capabilities": {
            "positionEncoding": "utf-16" if mode == "snippet_utf16" else "utf-8", "textDocumentSync": 1,
            "completionProvider": {"triggerCharacters": ["."]},
            "signatureHelpProvider": {"triggerCharacters": ["(", ","]}}})
    elif method == "textDocument/didOpen":
        text = params["textDocument"]["text"]
    elif method == "textDocument/didChange":
        text = params["contentChanges"][-1]["text"]
    elif method == "textDocument/completion":
        requests += 1
        pos = params["position"]
        lines = text.split("\n")
        column = pos["character"]
        if mode == "snippet_utf16":
            column = len(lines[pos["line"]].encode("utf-16-le")[:column * 2].decode("utf-16-le"))
        offset = sum(len(line) + 1 for line in lines[:pos["line"]]) + column
        start = offset
        while start and (text[start - 1].isalnum() or text[start - 1] == "_"):
            start -= 1
        end = offset
        while end < len(text) and text[end].isalnum():
            end += 1
        if mode in ("delay", "incomplete_delay"):
            time.sleep(0.8)
        item = {"label": "square", "filterText": "square", "kind": 3,
                "insertTextFormat": 2, "textEdit": edit(start, end, "square(${1:int x})")}
        if mode.startswith("snippet"):
            item["textEdit"] = edit(start, end, "square(${1:name}, $1, ${2|one,two|})${1/(.*)/${1:/upcase}/}$0")
        if mode in ("edits", "snippet_edits", "snippet_utf16"):
            item["additionalTextEdits"] = [edit(0, 0, "// include\n"), edit(len(text), len(text), "\n// imported")]
        if mode == "include_header":
            begin = text.rfind("<", 0, offset) + 1
            item = {"label": "stdio.h", "filterText": "stdio.h", "kind": 17,
                    "textEdit": edit(begin, offset, "stdio.h")}
        elif mode == "include_symbol":
            item = {"label": "printf", "filterText": "printf", "kind": 3,
                    "textEdit": edit(start, end, 'printf("value")'),
                    "additionalTextEdits": [edit(0, 0, "#include <stdio.h>\n")]}
        incomplete = mode in ("incomplete", "incomplete_delay") and requests == 1
        # Повтор неполного списка обязан иметь причину TriggerForIncompleteCompletions.
        valid = mode not in ("incomplete", "incomplete_delay") or requests == 1 or params.get("context", {}).get("triggerKind") == 3
        items = [item] if valid else []
        if mode == "incomplete_delay" and requests == 1:
            items = []
        if mode == "choices":
            items.append({"label": "squash", "textEdit": edit(start, end, "squash")})
        send(request, {"isIncomplete": incomplete, "items": items})
    elif method == "textDocument/signatureHelp":
        pos = params["position"]
        prefix = "\n".join(text.split("\n")[:pos["line"] + 1])
        line = prefix.rsplit("\n", 1)[-1][:pos["character"]]
        signatures = [{"label": "square(int x)", "parameters": [{"label": [7, 12]}]}] if "(" in line and ")" not in line else []
        send(request, {"signatures": signatures})
    elif method == "shutdown":
        send(request, None)
    elif method == "exit":
        break
    elif "id" in request:
        send(request, None)
