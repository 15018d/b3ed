#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Сниппеты: настоящие клавиши, команды, фокус, несколько курсоров и Undo.
set -euo pipefail
if [[ -z "${B3ED_E2E_IN_XVFB:-}" ]]; then
    export B3ED_E2E_IN_XVFB=1
    exec xvfb-run -a -s '-screen 0 1600x1000x24' bash "$0" "$@"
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
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then
        kill -TERM "$LIVE_PID" || true
        wait "$LIVE_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
CFG="$XDG_CONFIG_HOME/b3ed"
mkdir -p "$CFG" "$WORK/project"
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,
 "detect_indentation":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f2"],"command":"editor.insert_snippet","args":{"text":"${1:name}=$1; ${2:value}$0!"}},
 {"keys":["f3"],"command":"editor.insert_snippet","args":{"text":"${1|one,two,three|}:$1$0"}},
 {"keys":["f4"],"command":"editor.insert_snippet","args":{"text":"${1:pre ${2:child}} / $1 / $2$0"}},
 {"keys":["f5"],"command":"editor.insert_snippet","args":{"text":"${1:old} ${1/(.*)/${1:/upcase}/} ${2:end}$0"}},
 {"keys":["f6"],"command":"editor.insert_snippet","args":{"text":"$CURSOR_NUMBER:${1:$TM_SELECTED_TEXT}=$1$0"}},
 {"keys":["f7"],"command":"editor.insert_snippet","args":{"text":"$TM_FILENAME:$TM_FILENAME_BASE:$RELATIVE_FILEPATH:$WORKSPACE_NAME:$TM_LINE_NUMBER:${1:x}$0"}},
 {"keys":["f8"],"command":"app.split_right"},
 {"keys":["f9"],"command":"editor.insert","args":{"text":"[active]"},"context":[{"key":"snippet_active"}]},
 {"keys":["f10"],"command":"editor.insert_snippet","args":{"text":"$1$1${2:}$0!"}}]
JSON
python3 - "$WORK/project" <<'PY'
from pathlib import Path
import sys
root=Path(sys.argv[1])
for name in ('navigation','choices','nested','transforms','undo','escape','split','focus','empty'):
 (root/(name+'.txt')).write_text('')
(root/'cursors.txt').write_text('word\nword')
(root/'variables.txt').write_text('')
PY
keys() { python3 "$HERE/xkeys.py" "$@"; }
open_file() { keys ctrl+p "text:$1" sleep:0.2 Return sleep:0.4; }
check_file() {
    keys ctrl+s sleep:0.2
    python3 - "$WORK/project/$1.txt" "$2" <<'PY'
import pathlib,sys,time
p=pathlib.Path(sys.argv[1]);deadline=time.monotonic()+5
while p.read_text()!=sys.argv[2]:
 assert time.monotonic()<deadline,(p.name,p.read_text(),sys.argv[2])
 time.sleep(.02)
PY
    echo "ok   snippet_$1"
}
"$B3ED" --no-session "$WORK/project" "$WORK/project/navigation.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys F2 text:alpha Tab text:beta shift+Tab text:gamma Tab Tab text:done
check_file navigation 'gamma=gamma; betadone!'
open_file choices.txt
keys F3 alt+Down alt+Down alt+Up Tab text:!
check_file choices 'two:two!'
open_file nested.txt
keys F4 Tab text:new shift+Tab text:whole Tab text:last
check_file nested 'whole / whole / last'
open_file transforms.txt
keys F5 text:hello Tab text:done
check_file transforms 'hello HELLO done'
open_file undo.txt
keys F2 text:edited ctrl+z ctrl+shift+z Tab text:next
check_file undo 'edited=edited; next!'
open_file escape.txt
keys F2 Escape text:only F9
check_file escape 'only=name; value!'
open_file cursors.txt
keys Home ctrl+d ctrl+d F6 text:x Tab text:!
check_file cursors $'1:x=x!\n2:x=x!'
open_file variables.txt
keys F7 text:body Tab
check_file variables 'variables.txt:variables:variables.txt:project:1:body'
open_file empty.txt
keys F10 text:ab Tab text:X Tab text:Z
check_file empty 'ababXZ!'
open_file focus.txt
keys F2 ctrl+f text:zzz Tab Escape text:new
check_file focus 'new=new; value!'
open_file split.txt
keys F2 F8 ctrl+Home text:! ctrl+1 F9
check_file split '!name=name; value!'
keys ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
if kill -0 "$LIVE_PID" 2>/dev/null; then echo 'FAIL did not quit'; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
if rg -q 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
