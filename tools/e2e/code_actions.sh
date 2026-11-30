#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Code actions: настоящие клавиши, resolve, серверные команды и общий WorkspaceEdit.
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
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then kill -TERM "$LIVE_PID"; fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
mkdir -p "$XDG_CONFIG_HOME/b3ed"
cat > "$XDG_CONFIG_HOME/b3ed/keybindings.json" <<'JSON'
[{"keys":["f6"],"command":"lsp.code_actions"},
 {"keys":["f7"],"command":"lsp.organize_imports"},
 {"keys":["f8"],"command":"editor.insert","args":{"text":"!"},"context":[{"key":"overlay_name","operand":"lsp_code_actions"}]},
 {"keys":["f9"],"command":"lsp.restart"},
 {"keys":["f10"],"command":"app.save_all"}]
JSON
INITIAL=$'/* é😀 */ int x;\n'
OTHER=$'int x;\n'
FIXED=$'/* é😀 */ int fixed;\n'
FIXED_OTHER=$'int fixed;\n'
check() {
    local name=$1 mode=$2 expected_a=$3 expected_b=$4; shift 4
    if [[ "$name" != ${B3ED_E2E_FILTER:-*} ]]; then return 0; fi
    local dir="$WORK/$name" log="$WORK/$name.log" trace="$WORK/$name.jsonl"
    mkdir -p "$dir"
    printf '%s' "$INITIAL" > "$dir/a.c"
    printf '%s' "$OTHER" > "$dir/b.c"
    if [[ "$mode" == real ]]; then printf 'int x = 1\n' > "$dir/a.c"; fi
    python3 - "$HERE/code_actions_server.py" "$mode" "$XDG_CONFIG_HOME/b3ed/settings.json" "$trace" <<'PY'
import json, sys
with open(sys.argv[3], 'w') as f:
    json.dump({'hot_exit': False, 'auto_complete': False, 'lsp': True, 'lsp_servers': {
        'clangd': {'command': ['clangd'] if sys.argv[2] == 'real' else [sys.executable, sys.argv[1], sys.argv[2], sys.argv[4]]}}}, f)
PY
    "$B3ED" --no-session "$dir/a.c" > "$log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    python3 "$HERE/xkeys.py" ctrl+Home End Left Left "$@"
    python3 "$HERE/xkeys.py" Escape F10 sleep:0.3 ctrl+q
    for _ in {1..20}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then cat "$log"; echo "FAIL $name: did not quit"; return 1; fi
    if ! wait "$LIVE_PID"; then cat "$log"; return 1; fi
    LIVE_PID=''
    local a b
    a=$(cat "$dir/a.c"; printf x); a=${a%x}
    b=$(cat "$dir/b.c"; printf x); b=${b%x}
    if [[ "$a" != "$expected_a" || "$b" != "$expected_b" ]] || grep -Eq 'Sanitizer|runtime error:' "$log"; then
        printf 'FAIL %s\nwant a: %q\ngot a:  %q\nwant b: %q\ngot b:  %q\n' "$name" "$expected_a" "$a" "$expected_b" "$b"
        cat "$log"
        [[ ! -f "$trace" ]] || cat "$trace"
        return 1
    fi
    if [[ "$mode" == command* || "$mode" == edit_command* || "$mode" == legacy || "$mode" == app_command || "$mode" == unsolicited ]]; then
        python3 - "$trace" "$mode" <<'PY'
import json, sys
messages = [json.loads(line) for line in open(sys.argv[1])]
replies = [m['result'] for m in messages if m.get('id') in ('apply', 'unsolicited') and 'result' in m]
if sys.argv[2] in ('command_error', 'edit_command_error'):
    assert not replies, replies
    assert any(m.get('method') == 'workspace/executeCommand' for m in messages)
    sys.exit(0)
expected = sys.argv[2] not in ('command_bad', 'command_delay', 'unsolicited')
assert replies and replies[-1]['applied'] == expected, replies
if not expected:
    assert replies[-1].get('failureReason'), replies
PY
    fi
    echo "ok   $name"
}
check actions_multi normal "$FIXED" "$FIXED_OTHER" F6 sleep:0.4 Return sleep:1 F8
check actions_undo normal "$INITIAL" "$FIXED_OTHER" F6 sleep:0.4 Return sleep:1 ctrl+z
check actions_undo_other normal "$FIXED" "$OTHER" F6 sleep:0.4 Return sleep:1 ctrl+Tab ctrl+z
check actions_filter filter "$FIXED" "$FIXED_OTHER" F6 sleep:0.4 text:Fix Return sleep:1
check actions_preferred preferred "$FIXED" "$FIXED_OTHER" F6 sleep:0.4 Return sleep:1
check actions_diagnostics diagnostics "$FIXED" "$FIXED_OTHER" F6 sleep:0.4 Return sleep:1
check actions_selection selection "$FIXED" "$FIXED_OTHER" ctrl+Home End shift+Home F6 sleep:0.4 Return sleep:1
check actions_utf8 utf8 "$FIXED" "$FIXED_OTHER" ctrl+Home End shift+Home F6 sleep:0.4 Return sleep:1
check actions_resolve resolve "$FIXED" "$FIXED_OTHER" F6 sleep:0.4 Return sleep:1
check actions_resolve_cancel resolve_delay "$INITIAL" "$OTHER" F6 sleep:0.4 Return Escape sleep:1.2 F8
check actions_resolve_error resolve_error "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:1
check actions_cancel delay "$INITIAL" "$OTHER" F6 Escape sleep:1.2 F8
check actions_restart delay "$INITIAL" "$OTHER" F6 F9 sleep:1.5 F8
check actions_disabled disabled "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:0.5
check actions_unknown unknown "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:0.5
check actions_malformed malformed "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:0.5
check actions_error error "$INITIAL" "$OTHER" F6 sleep:0.5 Return
check actions_null null "$INITIAL" "$OTHER" F6 sleep:0.5 Return
check actions_unsupported unsupported "$INITIAL" "$OTHER" F6 F8
check actions_version version "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:1
check actions_bad_range bad_range "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:1
check actions_overlap overlap "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:1
check actions_missing missing "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:1
check actions_resource resource "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:1
check actions_sync sync $'// unsaved\n/* é😀 */ int fixed;\n' "$FIXED_OTHER" ctrl+Home 'text:// unsaved' Return F6 sleep:0.4 Return sleep:1
check actions_organize organize "$FIXED" "$FIXED_OTHER" F7 sleep:0.4 Return sleep:1
check actions_keyboard normal "$FIXED" "$FIXED_OTHER" ctrl+period sleep:0.4 Return sleep:1
check actions_organize_keyboard organize "$FIXED" "$FIXED_OTHER" shift+alt+o sleep:0.4 Return sleep:1
check actions_command command "$FIXED" "$FIXED_OTHER" F6 sleep:0.4 Return sleep:1 F8
check actions_command_error command_error "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:1
check actions_edit_command_error edit_command_error "$FIXED" "$FIXED_OTHER" F6 sleep:0.4 Return sleep:1
check actions_command_early command_early "$FIXED" "$FIXED_OTHER" F6 sleep:0.4 Return sleep:1 F8
check actions_command_cancel command_delay "$INITIAL" "$OTHER" F6 sleep:0.4 Return Escape sleep:1.2 F8
check actions_command_bad command_bad "$INITIAL" "$OTHER" F6 sleep:0.4 Return sleep:1
check actions_legacy legacy "$FIXED" "$FIXED_OTHER" F6 sleep:0.4 Return sleep:1
check actions_app_command app_command "$FIXED" "$FIXED_OTHER" F6 sleep:0.4 Return sleep:1
check actions_edit_command edit_command $'/* é😀 */ int done;\n' $'int done;\n' F6 sleep:0.4 Return sleep:1
check actions_unsolicited unsolicited "$INITIAL" "$OTHER" sleep:0.2
if command -v clangd >/dev/null; then
    check actions_clangd real $'int x = 1;\n' "$OTHER" ctrl+End F6 sleep:0.8 Return sleep:1.5
else
    echo 'skip actions_clangd: clangd is not installed'
fi
