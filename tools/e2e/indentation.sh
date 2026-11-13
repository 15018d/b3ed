#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Отступы: настоящие Tab/Shift+Tab/Backspace, Undo, настройки и общие виды.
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
mkdir -p "$CFG" "$WORK/project/.b3ed"
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,
 "detect_indentation":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f8"],"command":"app.split_right"}]
JSON
cat > "$WORK/project/.b3ed/settings.json" <<'JSON'
{"[python]":{"smart_backspace":false,"tab_size":2}}
JSON
printf '      x' > "$WORK/project/spaces.cpp"
printf '\t  x' > "$WORK/project/mixed.cpp"
printf '      α\n\t  β\n\nlast\n' > "$WORK/project/lines.cpp"
printf '      x' > "$WORK/project/disabled.py"
printf 'a' > "$WORK/project/tab.cpp"
printf '  x' > "$WORK/project/split.cpp"
printf '    x' > "$WORK/project/enter.cpp"
printf '      x\n      y' > "$WORK/project/multiple.cpp"
printf 'root\n  child\n    nested\n' > "$WORK/project/detect.cpp"
keys() { python3 "$HERE/xkeys.py" "$@"; }
open_file() { keys ctrl+p "text:$1" sleep:0.2 Return sleep:0.5; }
check_file() {
    python3 - "$WORK/project/$1" "$2" <<'PY'
import pathlib,sys,time
p=pathlib.Path(sys.argv[1]);deadline=time.monotonic()+5
while p.read_text()!=sys.argv[2]:
 assert time.monotonic()<deadline,(p.name,p.read_text(),sys.argv[2])
 time.sleep(.02)
PY
}
set_option() {
    python3 - "$CFG/settings.json" "$1" "$2" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]);value=json.loads(p.read_text())
value[sys.argv[2]]=json.loads(sys.argv[3]);p.write_text(json.dumps(value))
PY
    keys F5 sleep:0.4
}
"$B3ED" --no-session "$WORK/project" "$WORK/project/spaces.cpp" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys End Left BackSpace ctrl+s
check_file spaces.cpp '    x'
echo 'ok   indentation_backspace_to_previous_stop'
keys ctrl+z ctrl+s
check_file spaces.cpp '      x'
keys ctrl+shift+z ctrl+s
check_file spaces.cpp '    x'
echo 'ok   indentation_backspace_undo_redo'
open_file mixed.cpp
keys End Left BackSpace ctrl+s
check_file mixed.cpp $'\tx'
echo 'ok   indentation_mixed_tabs_use_visual_columns'
open_file lines.cpp
keys ctrl+a shift+Tab ctrl+s
check_file lines.cpp $'    α\n\tβ\n\nlast\n'
keys ctrl+z ctrl+s
check_file lines.cpp $'      α\n\t  β\n\nlast\n'
echo 'ok   indentation_outdent_selection_and_undo'
open_file multiple.cpp
keys ctrl+Home End Left ctrl+alt+Down BackSpace ctrl+s
check_file multiple.cpp $'    x\n    y'
keys ctrl+z ctrl+s
check_file multiple.cpp $'      x\n      y'
echo 'ok   indentation_multicursor_backspace_is_atomic'
open_file disabled.py
keys End Left BackSpace ctrl+s
check_file disabled.py '     x'
echo 'ok   indentation_project_language_can_disable_smart_backspace'
open_file tab.cpp
keys End text:b Tab text:c ctrl+z ctrl+s
check_file tab.cpp 'ab  '
keys ctrl+z ctrl+s
check_file tab.cpp 'ab'
keys ctrl+z ctrl+s
check_file tab.cpp 'a'
echo 'ok   indentation_tab_has_separate_undo_step'
open_file enter.cpp
keys End Return text:y ctrl+s
check_file enter.cpp $'    x\n    y'
echo 'ok   indentation_enter_keeps_current_indent'
open_file spaces.cpp
set_option smart_backspace false
keys End Left BackSpace ctrl+s
check_file spaces.cpp '   x'
echo 'ok   indentation_reload_can_disable_smart_backspace'
set_option smart_backspace true
set_option tab_size 2
keys BackSpace ctrl+s
check_file spaces.cpp '  x'
echo 'ok   indentation_reload_changes_width_and_backspace'
open_file split.cpp
keys F8 sleep:0.3 End Left BackSpace ctrl+s
check_file split.cpp 'x'
keys ctrl+1 ctrl+z ctrl+s
check_file split.cpp '  x'
echo 'ok   indentation_split_views_share_edits_and_undo'
set_option tab_size 4
set_option detect_indentation true
open_file detect.cpp
keys ctrl+Home Down End Left Left Left Left Left BackSpace ctrl+s
check_file detect.cpp $'root\nchild\n    nested\n'
echo 'ok   indentation_detected_width_controls_backspace'
keys ctrl+q
wait "$LIVE_PID"
LIVE_PID=''
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then
    cat "$WORK/editor.log"
    exit 1
fi
