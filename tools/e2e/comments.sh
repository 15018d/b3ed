#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Ctrl+/: настоящие клавиши, языки, выделения, Undo и обновление метаданных плагина.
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
mkdir -p "$CFG/plugins/comments" "$WORK/project"
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,
 "detect_indentation":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"plugins.reload"},{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"app.set_syntax"},{"keys":["f8"],"command":"app.split_right"}]
JSON
cat > "$CFG/plugins/comments/plugin.json" <<'JSON'
{"api_version":1,"id":"comments","name":"Comments","contributes":{
 "language_packages":[{"id":"demo","name":"Demo","path":"package.json"}]}}
JSON
cat > "$CFG/plugins/comments/package.json" <<'JSON'
{"schema_version":1,"id":"demo.language","name":"Demo","languages":[{
 "id":"demo","name":"Demo","scope":"source.demo","extensions":["demo"],"line_comment":";;",
 "grammar":"builtin/python","highlights":["builtin/python"]}]}
JSON
printf '  α();\n    β();\nlast();\n' > "$WORK/project/a.cpp"
printf 'value=1\n' > "$WORK/project/b.py"
printf '#!/usr/bin/env bash\nprintf hi\n' > "$WORK/project/script"
printf '{}\n' > "$WORK/project/data.json"
printf 'note\n' > "$WORK/project/notes.txt"
printf 'value=1\n' > "$WORK/project/a.demo"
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
CPP=$'  α();\n    β();\nlast();\n'
FIRST=$'  // α();\n    β();\nlast();\n'
"$B3ED" --no-session "$WORK/project" "$WORK/project/a.cpp" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys ctrl+Home ctrl+slash ctrl+s
check_file a.cpp "$FIRST"
echo 'ok   comments_cpp_default_shortcut_after_indent'
keys ctrl+z ctrl+s
check_file a.cpp "$CPP"
keys ctrl+shift+z ctrl+s
check_file a.cpp "$FIRST"
echo 'ok   comments_undo_redo_are_atomic'
keys ctrl+z ctrl+Home shift+Down ctrl+slash ctrl+s
check_file a.cpp "$FIRST"
echo 'ok   comments_selection_excludes_next_line_start'
keys ctrl+z ctrl+Home ctrl+alt+Down ctrl+slash ctrl+s
check_file a.cpp $'  // α();\n    // β();\nlast();\n'
echo 'ok   comments_multicursor_touches_each_line_once'
keys ctrl+z Escape ctrl+s
check_file a.cpp "$CPP"
open_file b.py
keys ctrl+Home ctrl+slash ctrl+s
check_file b.py $'# value=1\n'
echo 'ok   comments_python_marker_from_package'
open_file script
keys ctrl+Home Down ctrl+slash ctrl+s
check_file script $'#!/usr/bin/env bash\n# printf hi\n'
echo 'ok   comments_shebang_language_marker'
open_file data.json
keys ctrl+Home ctrl+slash ctrl+s
check_file data.json $'{}\n'
echo 'ok   comments_json_does_not_invent_a_marker'
open_file notes.txt
keys ctrl+Home ctrl+slash ctrl+s
check_file notes.txt $'note\n'
keys F6 text:Python sleep:0.2 Return sleep:0.3 ctrl+slash ctrl+s
check_file notes.txt $'# note\n'
echo 'ok   comments_set_syntax_updates_current_document'
open_file a.cpp
keys ctrl+shift+s sleep:0.3 ctrl+a text:renamed.py Return sleep:0.5 ctrl+Home ctrl+slash ctrl+s
check_file renamed.py $'  # α();\n    β();\nlast();\n'
check_file a.cpp "$CPP"
echo 'ok   comments_save_as_updates_language_marker'
python3 - "$CFG/settings.json" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]);value=json.loads(p.read_text());value['syntax_highlighting']=False;p.write_text(json.dumps(value))
PY
keys F5 sleep:0.3
open_file b.py
keys ctrl+Home ctrl+slash ctrl+s
check_file b.py $'value=1\n'
echo 'ok   comments_work_with_highlighting_disabled'
open_file a.demo
keys ctrl+Home ctrl+slash ctrl+s
check_file a.demo $';; value=1\n'
echo 'ok   comments_plugin_language_uses_declared_marker'
set_marker() {
    python3 - "$CFG/plugins/comments/package.json" "$1" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]);value=json.loads(p.read_text());value['languages'][0]['line_comment']=sys.argv[2];p.write_text(json.dumps(value))
PY
    keys F4 sleep:0.8
}
set_marker '##'
keys ctrl+Home ctrl+slash ctrl+s
check_file a.demo $'## ;; value=1\n'
echo 'ok   comments_reload_updates_marker_without_language_id_change'
keys ctrl+z ctrl+s F8 sleep:0.3 ctrl+Home ctrl+slash ctrl+s
check_file a.demo $'## ;; value=1\n'
keys ctrl+1 ctrl+Home ctrl+slash ctrl+s
check_file a.demo $';; value=1\n'
echo 'ok   comments_split_views_share_language_and_document'
set_marker ''
keys ctrl+Home ctrl+slash ctrl+s ctrl+2 ctrl+Home ctrl+slash ctrl+s
check_file a.demo $';; value=1\n'
echo 'ok   comments_reload_can_disable_marker_in_all_splits'
keys ctrl+q
wait "$LIVE_PID"
LIVE_PID=''
