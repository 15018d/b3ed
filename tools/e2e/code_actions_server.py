#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Управляемый LSP: диагностики, resolve, executeCommand и отложенный applyEdit."""
import json
import pathlib
import sys
import time
from urllib.parse import unquote, urlparse

mode = sys.argv[1]
trace = pathlib.Path(sys.argv[2])
texts = {}
versions = {}
source = None
execution = None
original = None
encoding = 'utf-8' if mode == 'utf8' else 'utf-16'


def packet(message):
    data = json.dumps({'jsonrpc': '2.0', **message}).encode()
    return f'Content-Length: {len(data)}\r\n\r\n'.encode() + data


def emit(message):
    sys.stdout.buffer.write(packet(message))
    sys.stdout.buffer.flush()


def reply(request, result=None, error=None):
    emit({'id': request['id'], **({'error': {'code': -32603, 'message': error}} if error else {'result': result})})


def position(text, offset):
    prefix = text[:offset]
    last = prefix.rsplit('\n', 1)[-1]
    column = len(last.encode()) if encoding == 'utf-8' else len(last.encode('utf-16-le')) // 2
    return {'line': prefix.count('\n'), 'character': column}


def edit_for(uri, replacement):
    text = texts.get(uri)
    if text is None:
        text = pathlib.Path(unquote(urlparse(uri).path)).read_text()
    old = 'fixed' if 'fixed' in text else 'x'
    start = text.index(old)
    return {'range': {'start': position(text, start), 'end': position(text, start + len(old))}, 'newText': replacement}


def workspace_edit(replacement='fixed', multi=True):
    changes = {source: [edit_for(source, replacement)]}
    if multi:
        other = source.rsplit('/', 1)[0] + '/b.c'
        changes[other] = [edit_for(other, replacement)]
    if mode == 'version':
        return {'documentChanges': [{'textDocument': {'uri': source, 'version': versions[source] + 10}, 'edits': changes[source]}]}
    if mode == 'bad_range':
        changes[other][0]['range']['end']['line'] = 999
    if mode == 'overlap':
        changes[other].append(changes[other][0])
    if mode == 'missing':
        changes[source.rsplit('/', 1)[0] + '/missing.c'] = changes.pop(other)
    if mode == 'resource':
        return {'documentChanges': [{'kind': 'create', 'uri': source + '.new'}]}
    return {'changes': changes}


def diagnostic(uri, offset):
    text = texts[uri]
    return {'range': {'start': position(text, offset), 'end': position(text, offset + 1)},
            'message': 'Test diagnostic', 'severity': 1, 'source': 'test',
            'code': 'fix-x', 'data': {'token': ['é😀', 42]}, 'tags': [1]}


while True:
    header = sys.stdin.buffer.readline()
    if not header:
        break
    length = int(header.split(b':', 1)[1])
    while sys.stdin.buffer.readline().strip():
        pass
    request = json.loads(sys.stdin.buffer.read(length))
    with trace.open('a') as output:
        output.write(json.dumps(request) + '\n')
    method = request.get('method')
    params = request.get('params', {})
    if method == 'initialize':
        caps = params['capabilities']
        action = caps['textDocument'].get('codeAction', {})
        valid = (action.get('dataSupport') and action.get('disabledSupport') and
                 action.get('resolveSupport', {}).get('properties') == ['edit'] and
                 caps['workspace'].get('applyEdit'))
        reply(request, {'capabilities': {'positionEncoding': encoding, 'textDocumentSync': 1,
              'codeActionProvider': {'resolveProvider': True} if valid and mode != 'unsupported' else False,
              'executeCommandProvider': {'commands': ['test.apply', 'app.quit']}}})
    elif method in ('textDocument/didOpen', 'textDocument/didChange'):
        doc = params['textDocument']
        uri = doc['uri']
        texts[uri] = doc['text'] if method.endswith('didOpen') else params['contentChanges'][-1]['text']
        versions[uri] = doc['version']
        if uri.endswith('/a.c'):
            source = uri
            if mode == 'unsolicited':
                emit({'id': 'unsolicited', 'method': 'workspace/applyEdit', 'params': {'edit': workspace_edit()}})
            if mode == 'diagnostics' and method.endswith('didOpen'):
                emit({'method': 'textDocument/publishDiagnostics', 'params': {'uri': uri, 'version': versions[uri],
                     'diagnostics': [diagnostic(uri, texts[uri].index('x')), diagnostic(uri, 0)]}})
    elif method == 'textDocument/codeAction':
        if mode == 'delay':
            time.sleep(0.8)
        if mode == 'error':
            reply(request, error='Test code actions error')
            continue
        if mode == 'null':
            reply(request)
            continue
        context = params['context']
        valid = context.get('triggerKind') == 1
        if mode in ('selection', 'utf8'):
            valid = valid and params['range'] == {'start': position(texts[source], 0), 'end': position(texts[source], texts[source].index('\n'))}
        if mode == 'diagnostics':
            valid = valid and context['diagnostics'] == [diagnostic(source, texts[source].index('x'))]
        if mode == 'sync':
            valid = valid and texts[source].startswith('// unsaved\n')
        if mode == 'organize':
            valid = valid and context.get('only') == ['source.organizeImports']
        if not valid:
            reply(request, error='Invalid action context or unsynchronized document')
            continue
        action = {'title': 'Fix x', 'kind': 'quickfix', 'isPreferred': True, 'edit': workspace_edit()}
        if mode in ('resolve', 'resolve_delay', 'resolve_error'):
            action.pop('edit')
            action['data'] = {'opaque': [7, 'é😀', {'nested': True}]}
            original = action
        if mode in ('command', 'command_early', 'command_error', 'command_delay', 'command_bad', 'edit_command', 'edit_command_error', 'legacy', 'app_command'):
            action['command'] = {'title': 'Apply', 'command': 'app.quit' if mode == 'app_command' else 'test.apply', 'arguments': [{'token': 'é😀'}, 42]}
            if mode not in ('edit_command', 'edit_command_error'):
                action.pop('edit')
            if mode == 'legacy':
                action = {'title': 'Fix x', **action['command']}
        if mode == 'unknown':
            action['command'] = {'title': 'Unknown', 'command': 'not.advertised'}
        if mode == 'disabled':
            action['disabled'] = {'reason': 'Test unavailable'}
        if mode == 'malformed':
            action['command'] = {'command': 'test.apply', 'arguments': {}}
        if mode == 'organize':
            action['kind'] = 'source.organizeImports.test'
            reply(request, [{'title': 'Wrong kind', 'kind': 'quickfix', 'edit': workspace_edit('WRONG')}, action])
        elif mode in ('filter', 'preferred'):
            reply(request, [{'title': 'Another action', 'kind': 'refactor', 'edit': workspace_edit('WRONG')}, action])
        else:
            reply(request, [action])
    elif method == 'codeAction/resolve':
        if mode == 'resolve_delay':
            time.sleep(0.8)
        if params != original or mode == 'resolve_error':
            reply(request, error='Test resolve error')
        else:
            reply(request, {**params, 'edit': workspace_edit()})
    elif method == 'workspace/executeCommand':
        execution = request
        if params['arguments'] != [{'token': 'é😀'}, 42] or (mode.startswith('edit_command') and 'fixed' not in texts[source]):
            reply(request, error='Invalid command arguments or edit/command order')
            continue
        if mode in ('command_error', 'edit_command_error'):
            reply(request, error='Test command error')
            continue
        if mode == 'command_delay':
            time.sleep(0.8)
        edit = workspace_edit('done' if mode == 'edit_command' else 'fixed')
        if mode == 'command_bad':
            edit['changes'][source][0]['range']['end']['line'] = 999
        apply = {'id': 'apply', 'method': 'workspace/applyEdit', 'params': {'edit': edit}}
        if mode == 'command_early':
            # Оба сообщения — в одной записи: ответ приходит до завершения загрузки файлов.
            sys.stdout.buffer.write(packet({'id': request['id'], 'result': None}) + packet(apply))
            sys.stdout.buffer.flush()
        else:
            emit(apply)
    elif request.get('id') == 'apply' and method is None:
        if mode != 'command_early':
            reply(execution)
    elif method == 'shutdown':
        reply(request)
    elif method == 'exit':
        break
    elif method is not None and 'id' in request:
        reply(request)
