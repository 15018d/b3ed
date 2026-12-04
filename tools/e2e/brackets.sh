#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Парные скобки: настоящий ввод, Undo/Redo, сплиты, вставка и языковые настройки.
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
 "auto_match_enabled":true,"indent_brackets":true,"detect_indentation":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"app.set_syntax"},
 {"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"editor.insert","args":{"text":"("}},
 {"keys":["f7"],"command":"editor.insert","args":{"text":")"}},
 {"keys":["f8"],"command":"app.split_right"}]
JSON
cat > "$WORK/project/.b3ed/settings.json" <<'JSON'
{"[python]":{"auto_match_enabled":false,"indent_brackets":false},
 "[json]":{"tab_size":2}}
JSON
for file in nested.cpp delete.cpp raw.cpp split.cpp enter.cpp tabs.cpp disabled.py reload.cpp language.txt saved.cpp; do
    : > "$WORK/project/$file"
done
printf ')' > "$WORK/project/existing.cpp"
printf 'ά' > "$WORK/project/wrap.cpp"
printf '\n' > "$WORK/project/multiple.cpp"
printf '{}' > "$WORK/project/config.json"
keys() { python3 "$HERE/xkeys.py" "$@"; }
open_file() { keys ctrl+p "text:$1" sleep:0.2 Return sleep:0.4; }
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
"$B3ED" --no-session "$WORK/project" "$WORK/project/nested.cpp" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys 'text:([{}])' text:x ctrl+s
check_file nested.cpp '([{}])x'
echo 'ok   brackets_nested_pairs_and_generated_closer_skips'
open_file delete.cpp
keys 'text:(' BackSpace ctrl+s
check_file delete.cpp ''
keys ctrl+z 'text:)' text:x ctrl+s
check_file delete.cpp '()x'
echo 'ok   brackets_empty_pair_backspace_and_undo_restore_ownership'
keys ctrl+Home ctrl+shift+End BackSpace ctrl+z ctrl+shift+z ctrl+s
check_file delete.cpp ''
echo 'ok   brackets_selection_deletion_undo_redo'
open_file existing.cpp
keys Home 'text:)' ctrl+s
check_file existing.cpp '))'
echo 'ok   brackets_existing_closers_are_literal'
open_file wrap.cpp
keys ctrl+a 'text:[' ctrl+s
check_file wrap.cpp '[ά]'
keys text:x ctrl+s
check_file wrap.cpp '[x]'
keys ctrl+z ctrl+z ctrl+s
check_file wrap.cpp 'ά'
echo 'ok   brackets_wrap_unicode_selection_and_atomic_undo'
open_file multiple.cpp
keys ctrl+Home ctrl+alt+Down 'text:{' ctrl+s
check_file multiple.cpp $'{}\n{}'
keys BackSpace ctrl+s
check_file multiple.cpp $'\n'
keys ctrl+z ctrl+s
check_file multiple.cpp $'{}\n{}'
echo 'ok   brackets_multicursor_insertion_and_pair_deletion'
open_file raw.cpp
keys F6 ctrl+s
check_file raw.cpp '('
keys ctrl+a ctrl+c End ctrl+v ctrl+s
check_file raw.cpp '(('
keys 'text:[' F7 ctrl+s
check_file raw.cpp '(([)]'
echo 'ok   brackets_commands_and_clipboard_preserve_literal_text'
open_file split.cpp
keys 'text:(' F8 sleep:0.3 'text:)' text:x ctrl+s
check_file split.cpp '()x'
keys ctrl+1 ctrl+z ctrl+s
check_file split.cpp '()'
keys ctrl+z ctrl+s
check_file split.cpp ''
keys ctrl+2 ctrl+shift+z 'text:)' text:x ctrl+s
check_file split.cpp '()x'
echo 'ok   brackets_split_views_share_pairs_and_redo'
open_file enter.cpp
keys Tab 'text:{' Return text:x ctrl+s
check_file enter.cpp $'    {\n        x\n    }'
echo 'ok   brackets_enter_indents_and_moves_closer_to_own_line'
open_file config.json
keys Home Right Return text:x ctrl+s
check_file config.json $'{\n  x\n}'
echo 'ok   brackets_enter_uses_project_language_indent_width'
open_file disabled.py
keys 'text:(' ctrl+s
check_file disabled.py '('
keys 'text:)' Home Right Return ctrl+s
check_file disabled.py $'(\n)'
echo 'ok   brackets_project_language_can_disable_matching_and_indent'
open_file language.txt
keys F4 text:Python sleep:0.2 Return sleep:0.3 'text:[' ctrl+s
check_file language.txt '['
echo 'ok   brackets_set_syntax_applies_language_options'
open_file saved.cpp
keys ctrl+shift+s sleep:0.3 ctrl+a text:saved.py Return sleep:0.4 'text:{' ctrl+s
check_file saved.py '{'
echo 'ok   brackets_save_as_applies_new_language_options'
open_file reload.cpp
set_option auto_match_enabled false
keys 'text:(' ctrl+s
check_file reload.cpp '('
set_option auto_match_enabled true
keys 'text:[' ctrl+s
check_file reload.cpp '([]'
echo 'ok   brackets_reload_changes_matching_without_reopening'
set_option indent_brackets false
keys Return ctrl+s
check_file reload.cpp $'([\n]'
echo 'ok   brackets_reload_can_disable_pair_expansion'
set_option translate_tabs_to_spaces false
set_option indent_brackets true
open_file tabs.cpp
keys Tab 'text:{' Return text:x ctrl+s
check_file tabs.cpp $'\t{\n\t\tx\n\t}'
echo 'ok   brackets_enter_preserves_hard_tab_style'
keys ctrl+q
wait "$LIVE_PID"
LIVE_PID=''
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
