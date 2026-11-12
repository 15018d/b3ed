#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Настройки по слоям и языку, ленивая активация и смена синтаксиса в настоящем окне.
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
mkdir -p "$CFG/plugins" "$WORK/project/.b3ed"
printf 'source\n' > "$WORK/project/a.txt"
printf 'source\n' > "$WORK/project/b.py"
python3 - "$CFG" "$WORK/project" <<'PY'
import json,pathlib,sys
cfg,project=map(pathlib.Path,sys.argv[1:])
settings={'hot_exit':False,'caret_blink':False,'git':False,'lsp':False,'auto_complete':False,
 'file_dialogs':'builtin','detect_indentation':False,'plugin_settings':{'demo':{'size':5,'label':'user','tool':'user'},'other':{'secret':42}},
 '[cpp]':{'tab_size':2,'plugin_settings':{'demo':{'size':6}}},'[python]':{'plugin_settings':{'demo':{'size':9}}}}
(cfg/'settings.json').write_text(json.dumps(settings))
(project/'.b3ed/settings.json').write_text(json.dumps({'tab_size':8,'plugin_settings':{'demo':{'size':7,'label':'project','tool':'untrusted'}},
 '[cpp]':{'plugin_settings':{'other':{}}}}))
for owner,language in [('demo',['cpp']),('manual',[]),('save_as',['json'])]:
 root=cfg/'plugins'/owner;root.mkdir()
 manifest={'api_version':1,'id':owner,'name':owner,'entry':'main.lua','activation_languages':language,
 'events':['startup','document_opened','document_saved'],'commands':[{'name':'probe','title':'Probe'},{'name':'run','title':'Run'}],
 'contributes':{'settings':[{'id':'size','default':4,'min':1,'max':16},{'id':'label','default':'default','scope':'window'},
 {'id':'tool','default':'safe','scope':'application'}]}}
 (root/'plugin.json').write_text(json.dumps(manifest))
 (root/'main.lua').write_text('local owner='+json.dumps(owner)+'''\nlocal n,ticks=0,0
b3ed.log('activated:'..owner)
local function report(kind,ctx)
 assert(ctx.settings.secret==nil and ctx.settings.other==nil)
 b3ed.log(kind..':'..owner..':'..n..':'..ctx.language..':'..ctx.settings.size..':'..ctx.settings.label..':'..ctx.settings.tool..':'..ctx.editor_settings.tab_size)
end
b3ed.on('startup',function(ctx) n=n+1;report('startup',ctx) end)
b3ed.on('document_opened',function(ctx) report('opened',ctx) end)
b3ed.on('document_saved',function(ctx) report('saved',ctx) end)
b3ed.register_command('probe',function(ctx) report('probe',ctx);b3ed.log('ticks:'..owner..':'..ticks) end)
b3ed.register_command('run',function(ctx)
 b3ed.start_task({id='scan'},function()
  while true do ticks=ticks+1;b3ed.task_yield() end
 end,function() b3ed.log('unexpected-task-completion') end)
 b3ed.log('running:'..owner)
end)
''')
PY
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"plugins.reload"},{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"app.set_syntax"},{"keys":["f7"],"command":"plugin.demo.probe"},
 {"keys":["f8"],"command":"plugin.manual.probe"},{"keys":["f9"],"command":"plugin.manual.run"}]
JSON
keys() { python3 "$HERE/xkeys.py" "$@"; }
wait_log() {
    python3 - "$WORK/editor.log" "$1" <<'PY'
import pathlib,sys,time
p=pathlib.Path(sys.argv[1]);deadline=time.monotonic()+8
while sys.argv[2] not in p.read_text():
 assert time.monotonic()<deadline,sys.argv[2]
 time.sleep(.02)
PY
}
count_log() {
    python3 - "$WORK/editor.log" "$1" "$2" <<'PY'
import pathlib,sys
text=pathlib.Path(sys.argv[1]).read_text();actual=text.count(sys.argv[2]);assert actual==int(sys.argv[3]),(sys.argv[2],actual,sys.argv[3])
PY
}
set_syntax() { keys F6 "text:$1" sleep:0.2 Return sleep:0.5; }
"$B3ED" --no-session "$WORK/project" "$WORK/project/a.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
count_log 'activated:demo' 0
count_log 'activated:manual' 0
count_log 'activated:save_as' 0
echo 'ok   plugin_activation_unrelated_language_stays_dormant'
keys F8
wait_log 'probe:manual:1:plain:4:default:safe:8'
count_log 'activated:manual' 1
echo 'ok   plugin_activation_manual_only_command'
keys F9 sleep:0.2
wait_log 'running:manual'
set_syntax 'C++'
wait_log 'startup:demo:1:cpp:6:project:user:2'
wait_log 'opened:demo:1:cpp:6:project:user:2'
echo 'ok   plugin_activation_set_syntax_deferred_startup'
keys F8 sleep:0.2 F8 sleep:0.2
python3 - "$WORK/editor.log" <<'PY_CHECK'
import pathlib,re,sys
text=pathlib.Path(sys.argv[1]).read_text();ticks=list(map(int,re.findall(r'ticks:manual:(\d+)',text)))
assert len(ticks)>=3 and ticks[-1]>0 and ticks[-1]==ticks[-2],ticks
assert 'unexpected-task-completion' not in text,text
PY_CHECK
echo 'ok   plugin_tasks_language_change_cancels_without_text_edit'
count_log 'activated:demo' 1
set_syntax 'C++'
count_log 'opened:demo:' 1
echo 'ok   plugin_activation_language_change_is_once'
wait_log 'Setting is not allowed in this scope: tool'
echo 'ok   plugin_settings_scope_and_language_precedence'
keys ctrl+p text:b.py sleep:0.2 Return
wait_log 'opened:demo:1:python:9:project:user:8'
echo 'ok   plugin_activation_subsequent_events_use_source_settings'
keys ctrl+shift+s sleep:0.3 ctrl+a text:b.json Return
wait_log 'startup:save_as:1:json:4:default:safe:8'
wait_log 'opened:save_as:1:json:4:default:safe:8'
echo 'ok   plugin_activation_save_as_language'
keys F7
wait_log 'probe:demo:1:json:7:project:user:8'
echo 'ok   plugin_settings_command_snapshot_on_other_language'
# Оба слоя содержат объект plugin_settings; изменение раннего слоя всё равно должно дать reload.
python3 - "$CFG/settings.json" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]);value=json.loads(p.read_text());value['[cpp]']['plugin_settings']['demo']['size']=10;p.write_text(json.dumps(value))
PY
keys F5
wait_log 'startup:demo:1:cpp:10:project:user:2'
echo 'ok   plugin_settings_reload_observes_masked_user_layer'
python3 - "$CFG/settings.json" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]);value=json.loads(p.read_text());value['[cpp]']['plugin_settings']['demo']['size']='invalid';p.write_text(json.dumps(value))
PY
keys F5
wait_log 'startup:demo:1:cpp:7:project:user:2'
wait_log 'size: expected integer'
echo 'ok   plugin_settings_invalid_override_preserves_lower_layer'
keys ctrl+q
wait "$LIVE_PID"
LIVE_PID=''
