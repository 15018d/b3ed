#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# TypeScript/TSX: пиксели подсветки, языковые настройки, Set Syntax и протокол LSP.
set -euo pipefail
if [[ -z "${B3ED_E2E_IN_XVFB:-}" ]]; then
    export B3ED_E2E_IN_XVFB=1
    exec xvfb-run -a -s "-screen 0 1600x1000x24" bash "$0" "$@"
fi
unset WAYLAND_DISPLAY
export SDL_VIDEO_DRIVER=x11
B3ED=${1:-build/debug/src/app/b3ed}
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
LIVE_PID=''
cleanup() {
    local code=$?
    if [[ $code -ne 0 && -f "$WORK/editor.log" ]]; then cat "$WORK/editor.log"; fi
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then kill -TERM "$LIVE_PID"; fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
CFG="$XDG_CONFIG_HOME/b3ed"
mkdir -p "$CFG" "$WORK/project"
python3 - "$CFG" "$WORK" "$HERE/typescript_server.py" <<'PY'
import json, pathlib, sys
cfg, work, server = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]), sys.argv[3]
settings = {'hot_exit': False, 'caret_blink': False, 'git': False, 'auto_complete': False, 'detect_indentation': False,
            'file_dialogs': 'builtin', 'color_theme': 'dark', 'translate_tabs_to_spaces': True,
            '[typescript]': {'tab_size': 2}, '[tsx]': {'tab_size': 3},
            'lsp_servers': {'typescript-language-server': {'command': [sys.executable, server, str(work / 'lsp.jsonl')]}}}
(cfg / 'settings.json').write_text(json.dumps(settings))
project = work / 'project'
(project / 'package.json').write_text('{}\n')
(project / 'a.ts').write_text('interface Person { name: string; }\nconst value: number = 41;\n')
(project / 'b.tsx').write_text('interface Props { label: string; }\nconst View = (props: Props) => <button title="ok">{props.label}</button>;\n')
for name in ('c.mts', 'd.cts', 'e.d.ts'):
    (project / name).write_text('export const value: number = 1;\n')
(project / 'notes.txt').write_text('<input title="custom" />;\n')
PY
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"app.set_syntax"},
 {"keys":["f7"],"command":"editor.insert","args":{"text":"//ts\n"},"context":[{"key":"selector","operand":"source.ts"}]},
 {"keys":["f8"],"command":"editor.insert","args":{"text":"//tsx\n"},"context":[{"key":"selector","operand":"source.tsx"}]}]
JSON
"$B3ED" --no-session "$WORK/project" "$WORK/project/a.ts" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys() { python3 "$HERE/xkeys.py" "$@"; }
open_file() { keys ctrl+p sleep:0.3 "text:$1" sleep:0.2 Return sleep:0.8; }
color() { python3 "$HERE/xpixels.py" count 270 70 900 600 "$1" 10; }
check_file() {
    python3 - "$WORK/project/$1" "$2" <<'PY'
import pathlib, sys
actual = pathlib.Path(sys.argv[1]).read_text()
assert actual == sys.argv[2], f'{sys.argv[1]}: expected {sys.argv[2]!r}, got {actual!r}'
PY
}
TS=$'interface Person { name: string; }\nconst value: number = 41;\n'
TSX=$'interface Props { label: string; }\nconst View = (props: Props) => <button title="ok">{props.label}</button>;\n'
MODULE=$'export const value: number = 1;\n'
NOTE=$'<input title="custom" />;\n'

color CF8E6D
keys ctrl+Home F8 F7 ctrl+End Tab 'text:// typed' ctrl+s sleep:0.3
check_file a.ts "//ts"$'\n'"$TS  // typed"
echo 'ok   typescript_detect_settings'

open_file b.tsx
color D5B778
color B3AE60
keys ctrl+Home F7 F8 ctrl+End Tab text:rea ctrl+space sleep:1 Tab ctrl+s sleep:0.3
check_file b.tsx "//tsx"$'\n'"$TSX   ready"
echo 'ok   typescript_tsx_highlights_completion'

for name in c.mts d.cts e.d.ts; do
    open_file "$name"
    keys ctrl+Home F7 ctrl+s sleep:0.3
    check_file "$name" "//ts"$'\n'"$MODULE"
done
echo 'ok   typescript_module_extensions'

open_file notes.txt
keys F8 F6 sleep:0.3 'text:TypeScript (TSX)' Return sleep:0.8
color D5B778
keys ctrl+Home F8 ctrl+End Tab 'text:// chosen' ctrl+s sleep:0.3
check_file notes.txt "//tsx"$'\n'"$NOTE   // chosen"
echo 'ok   typescript_set_syntax'

open_file b.tsx
keys F6 sleep:0.3 text:TypeScript Return sleep:0.8 ctrl+Home F8 F7 ctrl+Home Tab ctrl+s sleep:0.3
check_file b.tsx "  //ts"$'\n'"//tsx"$'\n'"$TSX   ready"
echo 'ok   typescript_switch_grammar'

open_file d.cts
keys ctrl+shift+s sleep:0.5 ctrl+a text:renamed.tsx Return sleep:0.8 ctrl+Home F8 ctrl+s sleep:0.3
check_file renamed.tsx "//tsx"$'\n'"//ts"$'\n'"$MODULE"
check_file d.cts "//ts"$'\n'"$MODULE"
echo 'ok   typescript_save_as'

for language in typescript tsx; do
    python3 - "$CFG/settings.json" "$language" <<'PY'
import json, sys
with open(sys.argv[1]) as f: settings = json.load(f)
settings['file_associations'] = {'*.tsx': sys.argv[2]}
with open(sys.argv[1], 'w') as f: json.dump(settings, f)
PY
    keys F5 sleep:0.8 ctrl+Home
    if [[ "$language" == typescript ]]; then keys F7; else keys F8; fi
    keys ctrl+s sleep:0.3
done
check_file renamed.tsx "//tsx"$'\n'"//ts"$'\n'"//tsx"$'\n'"//ts"$'\n'"$MODULE"
echo 'ok   typescript_association_reload'

keys ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
if kill -0 "$LIVE_PID" 2>/dev/null; then cat "$WORK/editor.log"; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
python3 - "$WORK/lsp.jsonl" <<'PY'
import json, pathlib, sys, urllib.parse
events = [json.loads(line) for line in pathlib.Path(sys.argv[1]).read_text().splitlines()]
opened = {}
for event in events:
    if event.get('method') == 'textDocument/didOpen':
        doc = event['params']['textDocument']
        name = pathlib.PurePosixPath(urllib.parse.unquote(doc['uri'])).name
        opened.setdefault(name, []).append(doc['languageId'])
expected = {'a.ts': ['typescript'], 'b.tsx': ['typescriptreact', 'typescript'],
            'c.mts': ['typescript'], 'd.cts': ['typescript'], 'e.d.ts': ['typescript'],
            'notes.txt': ['typescriptreact'],
            'renamed.tsx': ['typescriptreact', 'typescript', 'typescriptreact']}
assert opened == expected, (opened, expected)
assert sum(e.get('method') == 'initialize' for e in events) == 1, 'TS and TSX must reuse one project server'
assert any(e.get('method') == 'textDocument/completion' for e in events)
PY
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
echo 'ok   typescript_lsp_language_ids'
