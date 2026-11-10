#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Переходы a → b → c: история, несколько определений и выделение ссылки."""
import json
import sys
import time

mode = sys.argv[1]


def send(request, result):
    data = json.dumps({'jsonrpc': '2.0', 'id': request['id'], 'result': result}).encode()
    sys.stdout.buffer.write(f'Content-Length: {len(data)}\r\n\r\n'.encode() + data)
    sys.stdout.buffer.flush()


def location(uri):
    return {'uri': uri, 'range': {'start': {'line': 0, 'character': 10},
                                 'end': {'line': 0, 'character': 11}}}


while True:
    header = sys.stdin.buffer.readline()
    if not header:
        break
    length = int(header.split(b':', 1)[1])
    while sys.stdin.buffer.readline().strip():
        pass
    request = json.loads(sys.stdin.buffer.read(length))
    method = request.get('method')
    params = request.get('params', {})
    if method == 'initialize':
        send(request, {'capabilities': {'positionEncoding': 'utf-16', 'textDocumentSync': 1,
              'definitionProvider': True, 'referencesProvider': True}})
    elif method in ('textDocument/definition', 'textDocument/references'):
        if mode == 'delay':
            time.sleep(0.8)
        uri = params['textDocument']['uri']
        name = uri.rsplit('/', 1)[-1]
        target = {'a.c': 'b.c', 'b.c': 'c.c', 'c.c': 'a.c'}[name]
        if mode == 'same':
            target = name
        if mode == 'missing':
            target = 'missing.c'
        root = uri.rsplit('/', 1)[0]
        result = location(root + '/' + target)
        if mode == 'multi' or method.endswith('references'):
            send(request, [result, location(root + '/c.c')])
        else:
            send(request, result)
    elif method == 'shutdown':
        send(request, None)
    elif method == 'exit':
        break
    elif 'id' in request:
        send(request, None)
