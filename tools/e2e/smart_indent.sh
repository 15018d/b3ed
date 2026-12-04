#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Синтаксические отступы и XML: реальные клавиши, Undo и языковые метаданные.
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
mkdir -p "$CFG/plugins/indent_demo" "$WORK/project/.b3ed"
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,
 "smart_indent":true,"auto_match_enabled":true,"indent_brackets":true,"syntax_highlighting":true,
 "detect_indentation":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"app.set_syntax"},{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"editor.insert","args":{"text":"}"}},
 {"keys":["f8"],"command":"app.split_right"},{"keys":["f9"],"command":"plugins.reload"}]
JSON
cat > "$WORK/project/.b3ed/settings.json" <<'JSON'
{"[c]":{"smart_indent":false},"[python]":{"tab_size":2}}
JSON
cat > "$CFG/plugins/indent_demo/plugin.json" <<'JSON'
{"api_version":1,"id":"indent_demo","name":"Indent Demo","contributes":{
 "language_packages":[{"id":"language","name":"Indent Demo","path":"package.json"}]}}
JSON
cat > "$CFG/plugins/indent_demo/package.json" <<'JSON'
{"schema_version":1,"id":"indent_demo.language","name":"Indent Demo","languages":[{
 "id":"indent_demo","name":"Indent Demo","scope":"source.indent_demo","extensions":["ind"],
 "indentation":"none","grammar":"builtin/python","highlights":["builtin/python"]}]}
JSON
python3 - "$WORK/project" <<'PY'
from pathlib import Path
import sys
root=Path(sys.argv[1])
files={
 'block.cpp':'if (ready) {', 'suite.py':'if ready: # explanation',
 'multiline.py':'def f(\n    arg,\n):', 'string.cpp':'const char *s = "{";',
 'comment.cpp':'/*\n    if (x) {', 'raw.cpp':'auto s = R"tag(\n{ } //\n)tag";\nif (ready) {',
 'directive.cpp':' #define X {', 'expression.py':'value = lambda x:',
 'close.cpp':'  if (ready) {\n        ', 'close.py':'values = [\n        ',
 'quoted.cpp':'auto s = R"(\n        ', 'spaced.cpp':'  {   }',
 'carets.py':'if x:\nif y:', 'split.py':'if ready:',
 'literal.cpp':'if (ready) {\n        ', 'paste.cpp':'if (ready) {\n        ', 'clipboard.txt':'}',
 'disabled.c':'if (ready) {', 'disabled.py':'if ready:', 'highlight.py':'if ready:',
 'syntax.txt':'if ready:', 'save.txt':'if ready:', 'demo.ind':'if ready:',
 'tabs.cpp':'\tif (ready) {',
 'Main.java':'class Main {', 'Block.java':'String s = """\n    {',
 'close.java':'  class Main {\n        ', 'view.xml':"  <p:root a='v'",
 'comments.xml':'<root>\n  <child/>\n</root>', 'literal.xml':'<![CDATA[<fake',
 'close.xml':'  <root>\n        </root', 'disabled.xml':'<root', 'tag.txt':'<node',
}
for name,text in files.items(): (root/name).write_text(text)
PY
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
"$B3ED" --no-session "$WORK/project" "$WORK/project/block.cpp" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys End Return 'text:work();' ctrl+s
check_file block.cpp $'if (ready) {\n    work();'
echo 'ok   smart_indent_cpp_block'
open_file suite.py
keys End Return 'text:work()' ctrl+s
check_file suite.py $'if ready: # explanation\n  work()'
echo 'ok   smart_indent_python_header_comment_and_project_width'
open_file multiline.py
keys ctrl+End Return text:pass Return ctrl+s
check_file multiline.py $'def f(\n    arg,\n):\n  pass\n'
echo 'ok   smart_indent_multiline_python_header_and_dedent'
open_file string.cpp
keys End Return text:x ctrl+s
check_file string.cpp $'const char *s = "{";\nx'
echo 'ok   smart_indent_cpp_quoted_brace_is_ignored'
open_file comment.cpp
keys ctrl+End Return text:x ctrl+s
check_file comment.cpp $'/*\n    if (x) {\n    x'
echo 'ok   smart_indent_multiline_comment_preserves_manual_indent'
open_file raw.cpp
keys ctrl+End Return text:x ctrl+s
check_file raw.cpp $'auto s = R"tag(\n{ } //\n)tag";\nif (ready) {\n    x'
echo 'ok   smart_indent_cpp_raw_literal_context'
open_file directive.cpp
keys End Return text:x ctrl+s
check_file directive.cpp $' #define X {\n x'
echo 'ok   smart_indent_cpp_directives_do_not_open_blocks'
open_file expression.py
keys End Return text:x ctrl+s
check_file expression.py $'value = lambda x:\nx'
echo 'ok   smart_indent_python_expression_colon_is_ignored'
open_file close.cpp
keys ctrl+End 'text:}' ctrl+s
check_file close.cpp $'  if (ready) {\n  }'
keys ctrl+z ctrl+s
check_file close.cpp $'  if (ready) {\n        '
echo 'ok   smart_indent_cpp_closer_alignment_and_atomic_undo'
open_file close.py
keys ctrl+End 'text:]' ctrl+s
check_file close.py $'values = [\n]'
echo 'ok   smart_indent_python_continuation_closer'
open_file quoted.cpp
keys ctrl+End 'text:}' ctrl+s
check_file quoted.cpp $'auto s = R"(\n        }'
echo 'ok   smart_indent_closer_in_raw_string_stays_literal'
open_file spaced.cpp
keys ctrl+Home Right Right Right Return text:x ctrl+s
check_file spaced.cpp $'  {\n      x\n  }'
keys ctrl+z ctrl+z ctrl+s
check_file spaced.cpp '  {   }'
echo 'ok   smart_indent_spaced_pair_expansion_and_undo'
open_file Main.java
keys End Return ctrl+s
check_file Main.java $'class Main {\n    '
keys ctrl+z ctrl+s
check_file Main.java 'class Main {'
echo 'ok   smart_indent_java_block_and_undo'
open_file Block.java
keys ctrl+End Return ctrl+s
check_file Block.java $'String s = """\n    {\n    '
open_file close.java
keys ctrl+End 'text:}' ctrl+s
check_file close.java $'  class Main {\n  }'
echo 'ok   smart_indent_java_text_block_and_closer'
open_file view.xml
keys End 'text:>' ctrl+s
check_file view.xml "  <p:root a='v'></p:root>"
keys ctrl+z ctrl+s
check_file view.xml "  <p:root a='v'"
keys ctrl+shift+z Return ctrl+s
check_file view.xml $'  <p:root a=\'v\'>\n      \n  </p:root>'
keys ctrl+z ctrl+s
check_file view.xml "  <p:root a='v'></p:root>"
echo 'ok   xml_close_tag_enter_and_atomic_undo'
open_file comments.xml
keys ctrl+a ctrl+slash ctrl+s
check_file comments.xml $'<!-- <root>\n  <child/>\n</root> -->'
keys ctrl+slash ctrl+s
check_file comments.xml $'<root>\n  <child/>\n</root>'
echo 'ok   xml_comment_selected_block_toggle'
open_file literal.xml
keys ctrl+End 'text:>' ctrl+s
check_file literal.xml '<![CDATA[<fake>'
open_file close.xml
keys ctrl+End 'text:>' ctrl+s
check_file close.xml $'  <root>\n  </root>'
echo 'ok   xml_cdata_is_literal_and_closer_aligns'
set_option auto_match_enabled false
open_file disabled.xml
keys End 'text:>' ctrl+s
check_file disabled.xml '<root>'
set_option auto_match_enabled true
echo 'ok   xml_autoclose_can_be_disabled'
open_file carets.py
keys ctrl+Home End ctrl+alt+Down Return ctrl+s
check_file carets.py $'if x:\n  \nif y:\n  '
keys ctrl+z ctrl+s
check_file carets.py $'if x:\nif y:'
echo 'ok   smart_indent_multicursor_enter_is_atomic'
open_file split.py
keys F8 sleep:0.3 End Return ctrl+s
check_file split.py $'if ready:\n  '
keys ctrl+1 ctrl+z ctrl+s
check_file split.py 'if ready:'
echo 'ok   smart_indent_split_undo_preserves_context'
open_file literal.cpp
keys ctrl+End F6 ctrl+s
check_file literal.cpp $'if (ready) {\n        }'
open_file clipboard.txt
keys ctrl+a ctrl+c
open_file paste.cpp
keys ctrl+End ctrl+v ctrl+s
check_file paste.cpp $'if (ready) {\n        }'
echo 'ok   smart_indent_commands_and_paste_are_literal'
open_file disabled.c
keys End Return text:x ctrl+s
check_file disabled.c $'if (ready) {\nx'
echo 'ok   smart_indent_project_language_can_disable_rules'
set_option smart_indent false
open_file disabled.py
keys End Return text:x ctrl+s
check_file disabled.py $'if ready:\nx'
set_option smart_indent true
echo 'ok   smart_indent_reload_can_disable_rules'
set_option syntax_highlighting false
open_file highlight.py
keys End Return text:x ctrl+s
check_file highlight.py $'if ready:\n  x'
echo 'ok   smart_indent_is_independent_of_highlighting'
open_file syntax.txt
keys F4 text:Python sleep:0.2 Return sleep:0.3 End Return text:x ctrl+s
check_file syntax.txt $'if ready:\n  x'
echo 'ok   smart_indent_set_syntax_updates_rules'
open_file tag.txt
keys F4 text:XML sleep:0.2 Return sleep:0.3 End 'text:>' Return ctrl+s
check_file tag.txt $'<node>\n    \n</node>'
echo 'ok   xml_set_syntax_and_disabled_highlighting_keep_editing_rules'
open_file save.txt
keys ctrl+shift+s sleep:0.3 ctrl+a text:saved.py Return sleep:0.4 End Return text:x ctrl+s
check_file saved.py $'if ready:\n  x'
check_file save.txt 'if ready:'
echo 'ok   smart_indent_save_as_updates_rules'
open_file demo.ind
keys F8 sleep:0.3 End Return ctrl+s
check_file demo.ind $'if ready:\n'
keys ctrl+z
python3 - "$CFG/plugins/indent_demo/package.json" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]);value=json.loads(p.read_text())
value['languages'][0]['indentation']='python';p.write_text(json.dumps(value))
PY
keys F9 sleep:0.9 End Return ctrl+s
check_file demo.ind $'if ready:\n    '
keys ctrl+1 ctrl+z End Return ctrl+s
check_file demo.ind $'if ready:\n    '
echo 'ok   smart_indent_language_package_reload_updates_all_split_views'
set_option translate_tabs_to_spaces false
open_file tabs.cpp
keys ctrl+End Return text:x ctrl+s
check_file tabs.cpp $'\tif (ready) {\n\t\tx'
echo 'ok   smart_indent_preserves_hard_tab_indentation'
keys ctrl+q
wait "$LIVE_PID"
LIVE_PID=''
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
