#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Реальный bash через PTY: ввод, clipboard, job control, resize, скрытие и закрытие.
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
[{"keys":["f3"],"command":"app.open_menu","args":{"id":"file"}},
 {"keys":["f4"],"command":"editor.insert","args":{"text":"<closed>"},
  "context":[{"key":"terminal_visible","operand":false}]},
 {"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"terminal.toggle"},
 {"keys":["f7"],"command":"terminal.close"},
 {"keys":["f8"],"command":"terminal.restart"},
 {"keys":["f9"],"command":"terminal.focus_editor"},
 {"keys":["f10"],"command":"app.save_all"},
 {"keys":["f11"],"command":"terminal.focus"},
 {"keys":["f12"],"command":"terminal.select_all"}]
JSON
check() {
    local name=$1 mode=$2 expected=$3; shift 3
    if [[ "$name" != ${B3ED_E2E_FILTER:-*} ]]; then return 0; fi
    local dir="$WORK/$name" log="$WORK/$name.log"
    mkdir -p "$dir/sub"
    local initial=$'EDITOR\n'
    if [[ "$mode" == paste ]]; then initial='printf pasted > result'; fi
    if [[ "$mode" == unicode ]]; then initial="printf 'é界😀' > result"; fi
    printf '%s' "$initial" > "$dir/sub/a.txt"
    printf "unset PROMPT_COMMAND\nPS1=''\nstty -echo\nbind 'set enable-bracketed-paste on'\n" > "$dir/bashrc"
    python3 - "$dir" "$XDG_CONFIG_HOME/b3ed/settings.json" "$mode" <<'PY'
import json, pathlib, sys
root = pathlib.Path(sys.argv[1])
shell = ['/bin/bash', '--noprofile', '--rcfile', str(root / 'bashrc'), '-i']
if sys.argv[3] == 'missing':
    shell = ['b3ed-no-such-terminal-shell']
settings = {'hot_exit': False, 'auto_complete': False, 'caret_blink': False, 'terminal_shell': shell}
with open(sys.argv[2], 'w') as f:
    json.dump(settings, f)
PY
    local files=("$dir/sub/a.txt") target="$dir/sub"
    if [[ "$mode" == project ]]; then files=("$dir" "$dir/sub/a.txt"); target="$dir"; fi
    "$B3ED" --no-session "${files[@]}" > "$log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    python3 "$HERE/xkeys.py" "$@"
    if [[ "$mode" == resize ]]; then
        python3 - "$XDG_CONFIG_HOME/b3ed/settings.json" <<'PY_RESIZE'
import json, sys
path = sys.argv[1]
with open(path) as f: settings = json.load(f)
settings['terminal_height'] = 500
with open(path, 'w') as f: json.dump(settings, f)
PY_RESIZE
        python3 "$HERE/xkeys.py" F5 sleep:0.5 'text:stty size > result' Return sleep:0.5
    fi
    if [[ "$mode" == idle ]]; then
        python3 - "$LIVE_PID" <<'PY'
import pathlib, sys, time
path = pathlib.Path('/proc') / sys.argv[1] / 'stat'
def ticks():
    fields = path.read_text().rsplit(')', 1)[1].split()
    return int(fields[11]) + int(fields[12])
a = ticks(); time.sleep(2); b = ticks()
assert b - a <= 2, f'Idle CPU increased by {b-a} ticks'
PY
    fi
    python3 "$HERE/xkeys.py" F9 F10 sleep:0.4 ctrl+q
    for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then cat "$log"; echo "FAIL $name: did not quit"; return 1; fi
    if ! wait "$LIVE_PID"; then cat "$log"; return 1; fi
    LIVE_PID=''
    python3 - "$target/result" "$expected" "$target" "$dir/sub/a.txt" "$initial" "$mode" <<'PY'
import pathlib, sys
result = pathlib.Path(sys.argv[1])
actual = result.read_text() if result.exists() else '-'
expected = sys.argv[2]
if expected == 'cwd':
    assert actual.strip() == sys.argv[3], actual
elif expected == 'size':
    rows, cols = map(int, actual.split()); assert rows >= 12 and cols >= 60, actual
elif expected == 'pid':
    assert actual.strip().isdigit(), actual
    proc = pathlib.Path('/proc') / actual.strip() / 'stat'
    if proc.exists():
        assert proc.read_text().rsplit(')', 1)[1].split()[0] == 'Z', 'Terminal left a running job'
else:
    assert actual == expected, f'Expected result {expected!r}, got {actual!r}'
editor = pathlib.Path(sys.argv[4]).read_text()
if sys.argv[6] == 'exit':
    assert editor == '<closed>' + sys.argv[5], f'Exit did not close the panel and restore editor focus: {editor!r}'
elif sys.argv[6] == 'copy':
    assert 'VISIBLE_MARKER' in editor and '\x1b' not in editor, editor
else:
    assert editor == sys.argv[5], f'Terminal changed editor buffer: {editor!r}'
PY
    if grep -Eq 'Sanitizer|runtime error:' "$log"; then cat "$log"; return 1; fi
    echo "ok   $name"
}
check terminal_execute basic ok F6 sleep:1 'text:printf ok > result' Return sleep:0.5
check terminal_cwd_file basic cwd F6 sleep:1 'text:pwd > result' Return sleep:0.5
check terminal_cwd_project project cwd F6 sleep:1 'text:pwd > result' Return sleep:0.5
check terminal_hidden basic kept F6 sleep:1 'text:X=kept' Return F6 sleep:0.2 F6 sleep:0.2 'text:printf %s "$X" > result' Return sleep:0.5
check terminal_paste paste pasted ctrl+a ctrl+c F6 sleep:1 ctrl+shift+v Return sleep:0.5
check terminal_unicode unicode é界😀 ctrl+a ctrl+c F6 sleep:1 ctrl+shift+v Return sleep:0.5
check terminal_copy copy '-' F6 sleep:1 "text:printf '\\033[31mVISIBLE_MARKER\\033[0m\\n'" Return sleep:0.5 F12 ctrl+shift+c F9 ctrl+End ctrl+v
check terminal_interrupt basic interrupted F6 sleep:1 'text:sleep 30' Return sleep:0.3 ctrl+c 'text:printf interrupted > result' Return sleep:0.5
check terminal_suspend basic pid F6 sleep:1 'text:sleep 30' Return sleep:0.3 ctrl+z sleep:0.3 'text:jobs -p > result' Return sleep:0.5
check terminal_close basic '-' F6 sleep:1 'text:sleep 30' Return sleep:0.2 F7 sleep:0.5
check terminal_restart basic fresh F6 sleep:1 'text:X=old' Return F8 sleep:1 'text:printf %s "${X:-fresh}" > result' Return sleep:0.5
check terminal_editor_isolation basic ok F6 sleep:1 'text:printf ok > result' Return sleep:0.3 ctrl+a ctrl+z ctrl+f ctrl+c ctrl+l
check terminal_palette basic ok F6 sleep:1 ctrl+shift+p 'text:focus terminal' sleep:0.3 Return 'text:printf ok > result' Return sleep:0.5
check terminal_resize resize size F6 sleep:1
check terminal_exit exit '-' F6 sleep:1 'text:exit 7' Return sleep:0.8 F4
check terminal_exit_zero exit '-' F6 sleep:1 text:exit Return sleep:0.8 F4
check terminal_exit_eof exit '-' F6 sleep:1 ctrl+d sleep:0.8 F4
check terminal_exit_reopen basic fresh F6 sleep:1 'text:X=old; exit' Return sleep:0.8 F6 sleep:1 'text:printf %s "${X:-fresh}" > result' Return sleep:0.5
check terminal_exit_hidden basic fresh F6 sleep:1 'text:sleep 1; exit' Return F6 sleep:1.5 F6 sleep:1 'text:printf fresh > result' Return sleep:0.5
check terminal_exit_palette exit '-' F6 sleep:1 'text:sleep 1; exit' Return ctrl+shift+p sleep:1.5 Escape F4
check terminal_exit_menu exit '-' F6 sleep:1 'text:sleep 1; exit' Return F3 sleep:1.5 Escape F4
check terminal_bad_shell missing '-' F6 sleep:1 F4
check terminal_idle idle '-' F6 sleep:1.5
check terminal_keyboard basic ok ctrl+grave sleep:1 'text:printf ok > result' Return sleep:0.5
