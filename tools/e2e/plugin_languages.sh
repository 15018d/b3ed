#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Языковой пакет: реальные пиксели, настройки/контексты, LSP, reload/rollback/disable.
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
    if [[ $code -ne 0 ]]; then cat "$WORK/editor.log"; fi
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then kill -TERM "$LIVE_PID"; fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
CFG="$XDG_CONFIG_HOME/b3ed"
PACK="$CFG/plugins/language_demo"
QUERY="$PACK/language/queries/highlights.scm"
mkdir -p "$PACK/language/queries" "$CFG/themes" "$CFG/plugins/observer" "$WORK/project"
cat > "$PACK/plugin.json" <<'JSON'
{"api_version":1,"id":"language_demo","name":"Language Demo",
 "contributes":{"language_packages":[{"id":"dsl","name":"Demo DSL","path":"language/package.json"}]}}
JSON
python3 - "$CFG" "$WORK" "$HERE/typescript_server.py" <<'PY'
import json,pathlib,sys
cfg,work=map(pathlib.Path,sys.argv[1:3])
source={'schema_version':1,'id':'demo.language','name':'Demo Language','languages':[
 {'id':'demo','name':'Demo DSL','scope':'source.demo','extensions':['demo'],'filenames':['Demofile'],
  'interpreters':['demo'],'grammar':'builtin/python','highlights':['builtin/python','queries/highlights.scm']}],
 'language_servers':[{'name':'demo-server','languages':['demo'],'command':[sys.executable,sys.argv[3],str(work/'lsp.jsonl')],
                      'root_markers':['.git'],'language_ids':{'demo':'python'}}]}
(cfg/'plugins/language_demo/language/package.json').write_text(json.dumps(source))
(work/'original-language.json').write_text(json.dumps(source))
(cfg/'settings.json').write_text(json.dumps({'color_theme':'themes/demo.json','caret_blink':False,'git':False,
 'hot_exit':False,'auto_complete':False,'detect_indentation':False,'translate_tabs_to_spaces':True,
 'file_dialogs':'builtin','[demo]':{'tab_size':2},'lsp_servers':{'pyright':False,
 'vscode-json-language-server':False,'other-server':{'command':[sys.executable,sys.argv[3],str(work/'other.jsonl')],'languages':['json']}}}))
for name in ('a.demo','Demofile','notes.txt'):(work/'project'/name).write_text('custom_name = 42\n')
(work/'project/script').write_text('#!/usr/bin/env demo\ncustom_name = 42\n')
(work/'project/other.json').write_text('{}\n')
PY
printf '(identifier) @constant\n' > "$QUERY"
cat > "$CFG/themes/demo.json" <<'JSON'
{"base":"dark","syntax":{"constant":"#EE22AA","type":"#22BBEE"}}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"plugins.reload"},{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"app.set_syntax"},
 {"keys":["f7"],"command":"editor.insert","args":{"text":"hook"},"context":[{"key":"selector","operand":"source.demo"}]}]
JSON
cat > "$CFG/plugins/observer/plugin.json" <<'JSON'
{"api_version":1,"id":"observer","name":"Observer","entry":"main.lua","activation_languages":["demo"],"events":["startup","document_opened"]}
JSON
cat > "$CFG/plugins/observer/main.lua" <<'LUA'
for _,event in ipairs({'startup','document_opened'}) do
    b3ed.on(event,function(ctx) b3ed.log('language-context:' .. (ctx.language or 'none')) end)
end
LUA
keys() { python3 "$HERE/xkeys.py" "$@"; }
pink() { python3 "$HERE/xpixels.py" count 260 75 700 200 EE22AA 5; }
cyan() { python3 "$HERE/xpixels.py" count 260 75 700 200 22BBEE 5; }
plain() {
    python3 "$HERE/xpixels.py" absent 260 75 700 200 EE22AA
    python3 "$HERE/xpixels.py" absent 260 75 700 200 22BBEE
}
check_file() {
    python3 - "$WORK/project/$1" "$2" <<'PY'
import pathlib,sys
actual=pathlib.Path(sys.argv[1]).read_text();assert actual==sys.argv[2],(sys.argv[1],actual,sys.argv[2])
PY
}
open_file() { keys ctrl+p sleep:0.3 "text:$1" sleep:0.2 Return sleep:0.6; }
setting() {
    python3 - "$CFG/settings.json" "$1" "$2" <<'PY'
import pathlib,json,sys
p=pathlib.Path(sys.argv[1]);value=json.loads(p.read_text());value[sys.argv[2]]=json.loads(sys.argv[3]);p.write_text(json.dumps(value))
PY
    keys F5 sleep:1
}
no_server() {
    python3 - "$LIVE_PID" "$HERE/typescript_server.py" <<'PY'
import pathlib,sys
for task in pathlib.Path(f'/proc/{sys.argv[1]}/task').iterdir():
    for pid in (task/'children').read_text().split():
        cmd=pathlib.Path(f'/proc/{pid}/cmdline')
        assert not cmd.exists() or b'/lsp.jsonl' not in cmd.read_bytes(), 'removed server is still alive'
PY
}
"$B3ED" --no-session "$WORK/project" "$WORK/project/a.demo" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
pink
echo 'ok   language_package_startup_highlights'
keys ctrl+End Tab F7 text:typed ctrl+s sleep:0.3
TEXT=$'custom_name = 42\n  hooktyped'
check_file a.demo "$TEXT"
echo 'ok   language_package_settings_and_context'
open_file other.json
open_file a.demo
python3 - "$WORK/editor.log" <<'PY'
import pathlib,sys
text=pathlib.Path(sys.argv[1]).read_text(); assert 'language-context:demo' in text
assert 'unknown language "demo"' not in text,text
PY
echo 'ok   language_package_startup_event_context'

open_file Demofile
pink
open_file script
pink
echo 'ok   language_package_filename_and_shebang'
open_file notes.txt
plain
keys F6 'text:Demo DSL' sleep:0.3 Return sleep:0.8
pink
echo 'ok   language_package_set_syntax'
open_file a.demo
keys ctrl+shift+s sleep:0.4 ctrl+a text:renamed.demo Return sleep:0.8
pink
check_file renamed.demo "$TEXT"
check_file a.demo "$TEXT"
echo 'ok   language_package_save_as'

printf '(identifier) @type\n' > "$QUERY"
keys F4 sleep:1.2
cyan
check_file renamed.demo "$TEXT"
echo 'ok   language_package_query_reload'
keys ctrl+o sleep:0.3 ctrl+a "text:$QUERY" Return sleep:0.5 ctrl+a 'text:(identifier) @constant' ctrl+s sleep:1.2 ctrl+w sleep:0.3
pink
echo 'ok   language_package_save_query_reloads'

printf '(invalid_python_node) @constant\n' > "$QUERY"
keys F4 sleep:1.2
pink
check_file renamed.demo "$TEXT"
echo 'ok   language_package_broken_query_retains_previous'
printf '(identifier) @type\n' > "$QUERY"
keys F4 sleep:1.2
cyan
echo 'ok   language_package_query_recovery'

setting disabled_plugins '["language_demo"]'
plain
keys ctrl+End F7 ctrl+s sleep:0.3
check_file renamed.demo "$TEXT"
no_server
echo 'ok   language_package_disable_unloads_syntax_and_server'
setting disabled_plugins '[]'
cyan
echo 'ok   language_package_reenable'

printf '{broken' > "$PACK/language/package.json"
keys F4 sleep:1.2
cyan
echo 'ok   language_package_broken_manifest_retains_previous'
cp "$WORK/original-language.json" "$PACK/language/package.json"
mv "$PACK" "$WORK/removed-package"
keys F4 sleep:1.2
plain
no_server
mv "$WORK/removed-package" "$PACK"
keys F4 sleep:1.2
cyan
echo 'ok   language_package_remove_and_restore'

setting file_associations '{"*.demo":"plain"}'
plain
setting file_associations '{}'
cyan
echo 'ok   language_package_user_associations'
python3 - "$WORK/other.jsonl" <<'PY'
import json,pathlib,sys
events=[json.loads(line) for line in pathlib.Path(sys.argv[1]).read_text().splitlines()]
assert sum(event.get('method')=='initialize' for event in events)==1, 'unrelated server was restarted'
PY
echo 'ok   language_package_preserves_unrelated_server'
setting lsp_servers '{"demo-server":false,"pyright":false,"vscode-json-language-server":false}'
cyan
no_server
echo 'ok   language_package_user_server_override'

keys ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
if kill -0 "$LIVE_PID" 2>/dev/null; then echo 'FAIL language_package_shutdown'; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
python3 - "$WORK/lsp.jsonl" <<'PY'
import json,pathlib,sys,urllib.parse
events=[json.loads(line) for line in pathlib.Path(sys.argv[1]).read_text().splitlines()]
opened={}
for event in events:
    if event.get('method')=='textDocument/didOpen':
        doc=event['params']['textDocument'];name=pathlib.PurePosixPath(urllib.parse.unquote(doc['uri'])).name
        opened.setdefault(name,[]).append(doc['languageId'])
for name in ('a.demo','Demofile','script','notes.txt','renamed.demo'):
    assert name in opened and set(opened[name])=={'python'},opened
assert opened['a.demo']==['python'], 'initial catalog must not send duplicate didOpen'
assert sum(e.get('method')=='initialize' for e in events)>=3
PY
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
echo 'ok   language_package_lsp_language_ids'
