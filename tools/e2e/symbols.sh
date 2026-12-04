#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Ctrl+R: встроенный разбор без LSP/плагинов/подсветки, история, отмена и обновления.
set -euo pipefail
if [[ -z "${B3ED_E2E_IN_XVFB:-}" ]]; then
    export B3ED_E2E_IN_XVFB=1
    exec xvfb-run -a -s '-screen 0 1600x1000x24' bash "$0" "$@"
fi
unset WAYLAND_DISPLAY
export SDL_VIDEO_DRIVER=x11
export B3ED_LOG=debug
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
mkdir -p "$XDG_CONFIG_HOME/b3ed" "$WORK/project"
cat > "$XDG_CONFIG_HOME/b3ed/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"plugins":false,"lsp":false,"git":false,
 "syntax_highlighting":false,"auto_complete":false,"detect_indentation":false,"file_dialogs":"builtin"}
JSON
cat > "$XDG_CONFIG_HOME/b3ed/keybindings.json" <<'JSON'
[{"keys":["f6"],"command":"editor.insert","args":{"text":"\nvoid newest() {}\n"}},
 {"keys":["f7"],"command":"editor.insert","args":{"text":"цель"},"context":[{"key":"overlay_name","operand":"goto_symbol"}]},
 {"keys":["f4"],"command":"app.set_syntax"},{"keys":["f8"],"command":"app.split_right"}]
JSON
python3 - "$WORK/project" <<'PY'
from pathlib import Path
import sys
root=Path(sys.argv[1])
files={
 'main.cpp':'namespace demo {\nclass Box { public: void target() {} };\n}\n',
 'Main.java':'class Main { void target() {} }\n',
 'sample.py':'# Unicode\nclass Пример:\n    def цель(self): pass\n',
 'view.xml':'<root><цель/></root>\n',
 'README.md':'# Root\n\n## Target\n\ntext\n',
 'sample.go':'package demo\nfunc Target() {}\n',
 'Makefile':'all: input\n\t@echo hello\n',
 'sample.sh':'target() { echo hello; }\n',
 'data.json':'{"root":{"target":1}}\n',
 'plain.txt':'plain\n', 'external.py':'def old(): pass\n',
 'syntax.txt':'class Main { void target() {} }\n',
 'large.py':''.join('def f%d(): pass\n'%i for i in range(20000)),
}
for name,source in files.items(): (root/name).write_text(source)
PY
keys() { python3 "$HERE/xkeys.py" "$@"; }
open_file() { keys ctrl+p "text:$1" sleep:0.2 Return sleep:0.4; }
check_file() {
    python3 - "$WORK/project/$1" "$2" <<'PY'
from pathlib import Path
import sys,time
p=Path(sys.argv[1]); deadline=time.monotonic()+5
while p.read_text()!=sys.argv[2]:
 assert time.monotonic()<deadline,(p.name,p.read_text(),sys.argv[2])
 time.sleep(.02)
PY
}
"$B3ED" --no-session "$WORK/project" "$WORK/project/plain.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
if grep -q 'syntax: parser worker started' "$WORK/editor.log"; then
    echo 'FAIL plain document started a parser worker'; exit 1
fi
keys ctrl+End ctrl+r text:CHECK ctrl+s
check_file plain.txt $'plain\nCHECK'
keys ctrl+z ctrl+s
check_file plain.txt $'plain\n'
if grep -q 'syntax: parser worker started' "$WORK/editor.log"; then
    echo 'FAIL plain editing started a parser worker'; exit 1
fi
echo 'ok   plain_editing_without_parser_worker'
open_file main.cpp
keys ctrl+Home ctrl+r text:trgt sleep:0.5 Return text:HERE ctrl+s
check_file main.cpp $'namespace demo {\nclass Box { public: void HEREtarget() {} };\n}\n'
grep -q 'syntax: parser worker started' "$WORK/editor.log"
keys ctrl+z ctrl+s alt+Left text:START ctrl+s
check_file main.cpp $'STARTnamespace demo {\nclass Box { public: void target() {} };\n}\n'
keys ctrl+z ctrl+s alt+Right text:HERE ctrl+s
check_file main.cpp $'namespace demo {\nclass Box { public: void HEREtarget() {} };\n}\n'
keys ctrl+z ctrl+s
echo 'ok   symbols_cpp_fuzzy_navigation_and_history'
keys ctrl+Home End ctrl+r text:target Escape text:CANCEL ctrl+s
check_file main.cpp $'namespace demo {CANCEL\nclass Box { public: void target() {} };\n}\n'
keys ctrl+z ctrl+s
keys ctrl+Home ctrl+r text:no_such_symbol sleep:0.4 Return Escape text:STAY ctrl+s
check_file main.cpp $'STAYnamespace demo {\nclass Box { public: void target() {} };\n}\n'
keys ctrl+z ctrl+s
echo 'ok   symbols_escape_and_no_matches_preserve_caret'
keys ctrl+End F6 ctrl+r text:newest sleep:0.4 Return text:HERE ctrl+s
check_file main.cpp $'namespace demo {\nclass Box { public: void target() {} };\n}\n\nvoid HEREnewest() {}\n'
echo 'ok   symbols_include_unsaved_declarations'
open_file Main.java
keys ctrl+Home ctrl+r text:target sleep:0.4 Return text:HERE ctrl+s
check_file Main.java $'class Main { void HEREtarget() {} }\n'
echo 'ok   symbols_java_method'
open_file sample.py
keys ctrl+Home ctrl+r F7 sleep:0.4 Return text:HERE ctrl+s
check_file sample.py $'# Unicode\nclass Пример:\n    def HEREцель(self): pass\n'
echo 'ok   symbols_python_unicode_byte_position'
open_file view.xml
keys ctrl+Home ctrl+r F7 sleep:0.4 Return text:HERE ctrl+s
check_file view.xml $'<root><HEREцель/></root>\n'
echo 'ok   symbols_xml_unicode_element'
open_file README.md
keys ctrl+Home ctrl+r text:Target sleep:0.4 Return text:HERE ctrl+s
check_file README.md $'# Root\n\n## HERETarget\n\ntext\n'
echo 'ok   symbols_markdown_heading'
open_file sample.go
keys ctrl+Home ctrl+r text:Target sleep:0.4 Return text:HERE ctrl+s
check_file sample.go $'package demo\nfunc HERETarget() {}\n'
open_file Makefile
keys ctrl+Home ctrl+r text:all sleep:0.4 Return text:HERE ctrl+s
check_file Makefile $'HEREall: input\n\t@echo hello\n'
open_file sample.sh
keys ctrl+Home ctrl+r text:target sleep:0.4 Return text:HERE ctrl+s
check_file sample.sh $'HEREtarget() { echo hello; }\n'
open_file data.json
keys ctrl+Home ctrl+r text:target sleep:0.4 Return text:HERE ctrl+s
check_file data.json $'{"root":{HERE"target":1}}\n'
echo 'ok   symbols_go_make_shell_json'
open_file plain.txt
keys ctrl+Home ctrl+r text:HERE ctrl+s
check_file plain.txt $'HEREplain\n'
echo 'ok   symbols_plain_text_keeps_focus'
open_file syntax.txt
keys F4 text:Java sleep:0.2 Return sleep:0.3 ctrl+r text:target sleep:0.4 Return text:HERE ctrl+s
check_file syntax.txt $'class Main { void HEREtarget() {} }\n'
echo 'ok   symbols_set_syntax_without_highlighting'
open_file external.py
keys ctrl+Home ctrl+r text:newer sleep:0.3
printf '# external\n\ndef newer(): pass\n' > "$WORK/project/external.py"
keys sleep:1 Return text:HERE ctrl+s
check_file external.py $'# external\n\ndef HEREnewer(): pass\n'
echo 'ok   symbols_external_edit_refreshes_filtered_outline'
open_file large.py
keys ctrl+r Escape ctrl+p text:plain.txt sleep:0.2 Return sleep:0.6 ctrl+End text:END ctrl+s
check_file plain.txt $'HEREplain\nEND'
echo 'ok   symbols_cancelled_parse_does_not_reopen_panel'
keys ctrl+q
wait "$LIVE_PID"
LIVE_PID=''
[[ $(grep -c 'syntax: parser worker started' "$WORK/editor.log") -eq 1 ]]
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
