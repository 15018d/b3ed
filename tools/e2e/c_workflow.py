#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Opt-in C project workflow with real clangd, Clang and GCC; no downloads."""
import argparse
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

here = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", nargs="?", default="build/debug/src/app/b3ed")
    parser.add_argument("--clangd", default=shutil.which("clangd"))
    parser.add_argument("--output", default="build/c-audit/workflow")
    args = parser.parse_args()
    assert args.clangd, "Install clangd or pass --clangd"
    compilers = [shutil.which(name) for name in ("clang", "gcc")]
    assert all(compilers), "This workflow requires Clang and GCC"
    if not os.environ.get("B3ED_E2E_IN_XVFB"):
        os.execvp(sys.executable, [sys.executable, str(here.parent / "checks/xvfb.py"),
                                 sys.executable, __file__, *sys.argv[1:]])
    binary = Path(args.binary).resolve()
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    traffic = output / "clangd.jsonl"
    traffic.write_text("")
    checks = []

    def passed(name):
        checks.append(name)
        (output / "checks.json").write_text(json.dumps(checks, indent=2))
        print("ok  ", name, flush=True)

    def keys(*steps):
        subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)

    def until(predicate, description, timeout=30):
        deadline = time.monotonic() + timeout
        while not predicate():
            assert time.monotonic() < deadline, description
            time.sleep(.05)

    def messages():
        return [json.loads(line) for line in traffic.read_text().splitlines() if line.endswith("}")]

    def response(method, start=0, nonempty=True):
        entries = messages()[start:]
        ids = {e["message"]["id"] for e in entries if e["direction"] == "client"
               and e["message"].get("method") == method and "id" in e["message"]}
        return next((e["message"] for e in reversed(entries) if e["direction"] == "server"
                     and e["message"].get("id") in ids and "result" in e["message"]
                     and (not nonempty or e["message"]["result"])), None)

    def diagnostic(path, error):
        entries = messages()
        version = None
        for entry in entries:
            message = entry['message']
            if entry['direction'] != 'client':
                continue
            if message.get('method') in ('textDocument/didOpen', 'textDocument/didChange'):
                document = message['params']['textDocument']
                if document['uri'] == path.as_uri():
                    version = document['version']
        params = next((e["message"].get("params", {}) for e in reversed(entries)
                       if e["direction"] == "server"
                       and e["message"].get("method") == "textDocument/publishDiagnostics"
                       and e["message"].get("params", {}).get("uri") == path.as_uri()), None)
        return (params is not None and params.get('version') == version
                and any(d.get("severity") == 1 for d in params["diagnostics"]) == error)

    def open_file(path):
        keys("ctrl+p", "text:" + path.name, "sleep:0.2", "Return", "sleep:0.2")

    def at(path, text, needle, offset=0):
        open_file(path)
        index = text.index(needle) + offset
        line = text[:index].count("\n")
        column = len(text[:index].rsplit("\n", 1)[-1])
        keys("ctrl+Home", *(["Down"] * line), *(["Right"] * column))

    def locations(result):
        items = result if isinstance(result, list) else [result]
        return {item.get("uri", item.get("targetUri")) for item in items}

    with tempfile.TemporaryDirectory(prefix="b3ed-c-project-") as temporary:
        work = Path(temporary)
        project = work / "project with spaces" / "пример"
        include, source, build = (project / name for name in ("include", "src", "build"))
        generated = build / "generated"
        for directory in (include, source, generated):
            directory.mkdir(parents=True, exist_ok=True)
        header, implementation, document = include / "calc.h", source / "calc.c", source / "main.c"
        header_text = ('#ifndef CALC_H\n#define CALC_H\n#include "config.h"\n'
                       '#ifndef FEATURE_SCALE\n#error "compile_commands flags missing"\n#endif\n'
                       '#define APPLY_SCALE(x) ((x) * FEATURE_SCALE)\n'
                       'typedef struct { int value; } Counter;\n'
                       'typedef int (*counter_callback)(Counter *, int);\n'
                       'int counter_add(Counter *counter, int increment);\n#endif\n')
        implementation_text = ('#include "calc.h"\n'
                               '_Static_assert(FEATURE_SCALE == 3, "wrong compiler flags");\n'
                               'int counter_add(Counter *counter, int increment) {\n'
                               '    counter->value += increment;\n'
                               '    return APPLY_SCALE(counter->value);\n}\n')
        document_text = ('#include "calc.h"\nint main(void) {\n'
                         '    Counter counter = {.value = START_VALUE};\n'
                         '    /* é🙂 */ return counter_add(&counter, 2);\n}\n')
        member_text = document_text.replace('counter_add(&counter, 2)', 'counter.val')
        expected_member = member_text.replace('counter.val;', 'counter.value;')
        header.write_text(header_text)
        implementation.write_text(implementation_text)
        document.write_text(document_text)
        (generated / "config.h").write_text('#define START_VALUE 4\n')
        style = source / "style.c"
        style_original = b'#include "calc.h"\r\nint format_me(void){Counter counter={.value=1};return counter.value;}\r\n'
        style.write_bytes(style_original)
        broken = source / "broken.c"
        broken_text = '#include "calc.h"\nint broken(void) { return START_VALUE }\n'
        broken.write_text(broken_text)
        (project / ".clang-format").write_text('BasedOnStyle: LLVM\nIndentWidth: 2\n'
                                               'AllowShortFunctionsOnASingleLine: None\n')
        flags = ['-Iinclude', '-Ibuild/generated', '-DFEATURE_SCALE=3', '-Wall', '-Wextra', '-Werror']
        commands = [{"directory": str(project), "file": str(path),
                     "arguments": [compilers[0], '-std=c17', *flags, '-fsyntax-only', str(path)]}
                    for path in (document, implementation, style, broken)]
        (build / "compile_commands.json").write_text(json.dumps(commands))
        config = work / "config/b3ed"
        config.mkdir(parents=True)
        (config / "settings.json").write_text(json.dumps({
            'lsp': True, 'hot_exit': False, 'git': False, 'plugins': False, 'caret_blink': False,
            'auto_complete': False, 'file_dialogs': 'builtin', 'tab_size': 8, 'detect_indentation': False,
            '[c]': {'tab_size': 2, 'translate_tabs_to_spaces': True}}))
        unsaved = '// unsaved local change\n'
        (config / "keybindings.json").write_text(json.dumps([
            {'keys': ['f6'], 'command': 'app.save_all'},
            {'keys': ['f7'], 'command': 'editor.insert', 'args': {'text': member_text}},
            {'keys': ['f9'], 'command': 'editor.insert', 'args': {'text': unsaved}}]))
        shim = work / "bin"
        shim.mkdir()
        launcher = shim / "clangd"
        proxy_command = [sys.executable, str(here / 'real_lsp.py'), '--proxy', str(traffic),
                         str(Path(args.clangd).resolve()), '--background-index']
        launcher.write_text('#!/bin/sh\nexec ' + shlex.join(proxy_command) + ' "$@"\n')
        launcher.chmod(0o755)
        env = dict(os.environ, PATH=str(shim) + os.pathsep + os.environ['PATH'],
                   XDG_CONFIG_HOME=str(work / 'config'), XDG_STATE_HOME=str(work / 'state'),
                   XDG_DATA_HOME=str(work / 'data'), SDL_VIDEO_DRIVER='x11')
        env.pop('WAYLAND_DISPLAY', None)
        log_path = output / 'editor.log'
        with log_path.open('w') as log:
            editor = subprocess.Popen([str(binary), '--no-session', str(project), str(document)],
                                      env=env, stdout=log, stderr=subprocess.STDOUT)
            try:
                until(lambda: response('initialize'), 'clangd failed to initialize')
                until(lambda: diagnostic(document, False), 'build/compile_commands.json was not honored')
                initialize = next(e['message']['params'] for e in messages()
                                  if e['direction'] == 'client' and e['message'].get('method') == 'initialize')
                assert initialize['rootUri'] == project.as_uri(), initialize
                passed('c_build_database_include_paths_defines_and_unicode_project_root')

                start = len(messages())
                at(document, document_text, 'calc.h', 2)
                keys('F12')
                until(lambda: response('textDocument/definition', start), 'include definition failed')
                assert header.as_uri() in locations(response('textDocument/definition', start)['result'])
                keys('sleep:0.3', 'text:/*header*/', 'ctrl+s')
                until(lambda: '/*header*/' in header.read_text(), 'include navigation did not activate header')
                keys('ctrl+z', 'ctrl+s')
                until(lambda: header.read_text() == header_text, 'header navigation edit did not undo')
                assert any(e['message'].get('method') == 'textDocument/didOpen'
                           and e['message']['params']['textDocument']['uri'] == header.as_uri()
                           and e['message']['params']['textDocument']['languageId'] == 'c' for e in messages())
                passed('c_include_navigation_and_header_language')

                open_file(document)
                keys('ctrl+a', 'F7')
                assert document.read_text() == document_text
                until(lambda: diagnostic(document, True), 'unsaved invalid member was not diagnosed')
                start = len(messages())
                at(document, member_text, 'counter.val', len('counter.val'))
                keys('ctrl+space')
                until(lambda: response('textDocument/completion', start), 'struct member completion failed')
                keys('sleep:0.2', 'Tab', 'ctrl+s')
                until(lambda: document.read_text() == expected_member, 'member completion changed the wrong range')
                until(lambda: diagnostic(document, False), 'fixed member still has diagnostics')
                keys('ctrl+z', 'ctrl+s')
                until(lambda: document.read_text() == member_text, 'completion did not undo in one step')
                keys('ctrl+z', 'ctrl+s')
                until(lambda: document.read_text() == document_text, 'bulk replacement did not undo')
                passed('c_struct_member_completion_unsaved_diagnostics_unicode_offsets_and_undo')

                start = len(messages())
                at(document, document_text, '&counter, 2', len('&counter, '))
                keys('ctrl+shift+space')
                until(lambda: response('textDocument/signatureHelp', start), 'pointer parameter hints failed')
                signature = response('textDocument/signatureHelp', start)['result']
                assert 'Counter' in str(signature) and 'increment' in str(signature), signature
                keys('Escape')
                passed('c_pointer_parameter_signature_help')

                open_file(implementation)
                start = len(messages())
                at(document, document_text, 'counter_add', 2)
                keys('F12')
                until(lambda: response('textDocument/definition', start), 'cross-file definition failed')
                assert implementation.as_uri() in locations(response('textDocument/definition', start)['result'])
                keys('sleep:0.3', 'text:/*definition*/', 'ctrl+s')
                until(lambda: '/*definition*/' in implementation.read_text(), 'definition did not activate implementation')
                keys('ctrl+z', 'ctrl+s')
                until(lambda: implementation.read_text() == implementation_text, 'definition edit did not undo')
                passed('c_cross_translation_unit_definition')

                start = len(messages())
                at(document, document_text, 'counter_add', 2)
                keys('shift+F12')
                until(lambda: response('textDocument/references', start), 'cross-file references failed')
                assert {header.as_uri(), implementation.as_uri(), document.as_uri()} <= locations(
                    response('textDocument/references', start)['result'])
                keys('Escape')
                passed('c_references_include_declaration_definition_and_call')

                start = len(messages())
                at(document, document_text, 'START_VALUE', 2)
                keys('F12')
                until(lambda: response('textDocument/definition', start), 'generated macro definition failed')
                generated_header = generated / 'config.h'
                assert generated_header.as_uri() in locations(response('textDocument/definition', start)['result'])
                keys('sleep:0.3', 'text:/*macro*/', 'ctrl+s')
                until(lambda: '/*macro*/' in generated_header.read_text(), 'macro navigation did not activate generated header')
                keys('ctrl+z', 'ctrl+s')
                until(lambda: generated_header.read_text() == '#define START_VALUE 4\n', 'generated header edit did not undo')
                passed('c_macro_navigation_opens_generated_header_outside_file_index')

                open_file(implementation)
                keys('ctrl+Home', 'F9')
                assert implementation.read_text() == implementation_text
                start = len(messages())
                at(document, document_text, 'counter_add', 2)
                keys('F2', 'sleep:0.3', 'text:counter_accumulate', 'Return')
                until(lambda: response('textDocument/rename', start), 'project rename failed')
                keys('sleep:0.3')
                assert header.read_text() == header_text
                assert implementation.read_text() == implementation_text
                assert document.read_text() == document_text
                keys('F6')
                expected = {header: header_text.replace('counter_add', 'counter_accumulate'),
                            implementation: unsaved + implementation_text.replace('counter_add', 'counter_accumulate'),
                            document: document_text.replace('counter_add', 'counter_accumulate')}
                until(lambda: all(path.read_text() == text for path, text in expected.items()),
                      'rename did not preserve all files and unsaved edits')
                passed('c_project_rename_preserves_unsaved_edits_and_waits_for_save')

                for compiler in compilers:
                    for standard in ('c11', 'c17', 'c23'):
                        program = build / (Path(compiler).name + '-' + standard)
                        subprocess.run([compiler, '-std=' + standard, *flags, str(document), str(implementation),
                                        '-o', str(program)], cwd=project, check=True, stdout=log, stderr=log)
                        assert subprocess.run([str(program)]).returncode == 18
                passed('c_renamed_project_builds_and_runs_with_clang_and_gcc_c11_c17_c23')
                for path, text in ((document, document_text), (implementation, unsaved + implementation_text),
                                   (header, header_text)):
                    open_file(path)
                    keys('ctrl+z', 'ctrl+s')
                    until(lambda p=path, expected=text: p.read_text() == expected,
                          'rename undo consumed a previous local edit')
                passed('c_project_rename_undo_is_independent_per_file')

                for selection in (False, True):
                    open_file(style)
                    start = len(messages())
                    if selection:
                        keys('ctrl+Home', 'Down', 'End', 'shift+Home', 'ctrl+k', 'ctrl+f')
                    else:
                        keys('shift+alt+f')
                    method = 'textDocument/rangeFormatting' if selection else 'textDocument/formatting'
                    until(lambda: response(method, start), 'C formatting failed')
                    keys('ctrl+s')
                    until(lambda: b'  Counter counter = ' in style.read_bytes(), 'C indentation was not formatted')
                    formatted = style.read_bytes()
                    assert b'\n' not in formatted.replace(b'\r\n', b''), formatted
                    keys('ctrl+z', 'ctrl+s')
                    until(lambda: style.read_bytes() == style_original, 'C formatting undo changed CRLF or contents')
                passed('c_document_and_selection_formatting_preserve_crlf_and_undo')

                open_file(broken)
                until(lambda: diagnostic(broken, True), 'missing semicolon has no diagnostic')
                start = len(messages())
                keys('ctrl+Home', 'F8', 'ctrl+period')
                until(lambda: response('textDocument/codeAction', start), 'semicolon code action missing')
                actions = response('textDocument/codeAction', start)['result']
                assert any(';' in action.get('title', '') for action in actions), actions
                keys('Return', 'sleep:0.2', 'ctrl+s')
                until(lambda: 'return START_VALUE;' in broken.read_text(), 'semicolon quick fix was not applied')
                until(lambda: diagnostic(broken, False), 'quick fix did not clear diagnostics')
                keys('ctrl+z', 'ctrl+s')
                until(lambda: broken.read_text() == broken_text, 'quick fix did not undo in one step')
                keys('ctrl+shift+z', 'ctrl+s')
                until(lambda: 'return START_VALUE;' in broken.read_text(), 'quick fix redo failed')
                passed('c_diagnostic_navigation_semicolon_quick_fix_undo_and_redo')
                for compiler in compilers:
                    subprocess.run([compiler, '-std=c17', *flags, '-fsyntax-only', str(broken), str(style)],
                                   cwd=project, check=True, stdout=log, stderr=log)
                keys('ctrl+q')
                assert editor.wait(timeout=10) == 0
                diagnostics = log_path.read_text()
                assert 'Sanitizer' not in diagnostics and 'runtime error:' not in diagnostics, diagnostics
                for path in (header, implementation, document, style, broken):
                    (output / path.name).write_bytes(path.read_bytes())
                passed('c_all_resulting_translation_units_pass_both_compilers')
            except BaseException:
                print(log_path.read_text(), file=sys.stderr)
                for path in (header, implementation, document, style, broken):
                    (output / path.name).write_bytes(path.read_bytes())
                raise
            finally:
                if editor.poll() is None:
                    editor.terminate()
                    editor.wait(timeout=10)


if __name__ == '__main__':
    main()
