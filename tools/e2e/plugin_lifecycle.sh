#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# События и фоновые задачи Lua: ввод, отмена, версии, сплиты, watchdog и idle.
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
        pkill -TERM -P "$LIVE_PID" 2>/dev/null || true
        kill -TERM "$LIVE_PID" || true
        wait "$LIVE_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
CFG="$XDG_CONFIG_HOME/b3ed"
mkdir -p "$CFG/plugins/tasks" "$CFG/plugins/other"
printf 'base\n' > "$WORK/a.txt"
cp "$WORK/a.txt" "$WORK/original.txt"
printf 'other\n' > "$WORK/b.txt"
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/plugins/tasks/plugin.json" <<'JSON'
{"api_version":1,"id":"tasks","name":"Tasks","entry":"main.lua",
 "events":["document_opened","document_saved","document_changed","document_closed"],"commands":[
 {"name":"run","title":"Run"},{"name":"finite","title":"Finite"},{"name":"edit","title":"Edit"},
 {"name":"probe","title":"Probe"},{"name":"cancel","title":"Cancel"},{"name":"fail","title":"Fail"},
 {"name":"error","title":"Error"},{"name":"auto","title":"Auto"},{"name":"feedback","title":"Feedback"},
 {"name":"hang","title":"Hang"}]}
JSON
cat > "$CFG/plugins/tasks/main.lua" <<'LUA'
local api=require('b3ed')
local ticks,changed,opened,closed,saved=0,0,0,0,0
local auto,feedback=false,false
local function run(ctx,mode)
    api.start_task({id='scan'},function(original)
        if mode=='error' then error('work failed') end
        if mode=='finite' or mode=='edit' then
            local n=0;for i=1,2000000 do n=n+1;if i%40000==0 then api.task_yield() end end
            return {size=#original.text,n=n}
        end
        while true do pcall(function() while true do ticks=ticks+1 end end) end
    end,function(original,result)
        if not result.ok then api.log('work_error|'..result.error);return end
        assert(result.value.n==2000000)
        if mode=='edit' then api.edit({{start=0,finish=0,text='TASK:'}}) end
        api.log('done|'..original.buffer..'|'..result.value.size)
    end)
    api.log('start|'..ctx.buffer)
end
api.register_command('run',function(ctx) run(ctx,'loop') end)
api.register_command('finite',function(ctx) run(ctx,'finite') end)
api.register_command('edit',function(ctx) run(ctx,'edit') end)
api.register_command('error',function(ctx) run(ctx,'error') end)
api.register_command('probe',function() api.log('probe|'..ticks..'|'..changed..'|'..opened..'|'..closed..'|'..saved) end)
api.register_command('cancel',function() api.cancel_task('scan') end)
api.register_command('fail',function(ctx) run(ctx,'loop');error('task rollback') end)
api.register_command('auto',function() auto=not auto;if not auto then api.cancel_task('scan') end end)
api.register_command('feedback',function() feedback=not feedback end)
api.register_command('hang',function() while true do pcall(function() while true do end end) end end)
api.on('document_opened',function(ctx) opened=opened+1;assert(not ctx.closed);api.log('opened|'..ctx.buffer) end)
api.on('document_saved',function(ctx) saved=saved+1;assert(not ctx.closed);api.log('saved|'..ctx.buffer) end)
api.on('document_changed',function(ctx,event)
    changed=changed+1
    api.log('changed|'..event.cause..'|'..event.count..'|'..event.previous_version..'|'..event.version..'|'..#ctx.text..'|'..ctx.selections[1].start)
    if feedback then api.edit({{start=0,finish=0,text='!'}})
    elseif auto then run(ctx,'finite') end
end)
api.on('document_closed',function(ctx)
    closed=closed+1;assert(ctx.closed and ctx.read_only and ctx.text==nil)
    api.cancel_task('scan');api.log('closed|'..ctx.buffer)
end)
LUA
cat > "$CFG/plugins/other/plugin.json" <<'JSON'
{"api_version":1,"id":"other","name":"Other","entry":"main.lua","commands":[{"name":"probe","title":"Probe"}]}
JSON
cat > "$CFG/plugins/other/main.lua" <<'LUA'
b3ed.register_command('probe',function() b3ed.log('other_alive') end)
LUA
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"plugins.reload"},{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"plugin.tasks.run"},{"keys":["f7"],"command":"plugin.tasks.probe"},
 {"keys":["f8"],"command":"plugin.tasks.cancel"},{"keys":["f9"],"command":"plugins.cancel_tasks"},
 {"keys":["f10"],"command":"plugin.tasks.edit"},{"keys":["f11"],"command":"app.split_right"},
 {"keys":["f12"],"command":"plugin.tasks.fail"},
 {"keys":["ctrl+alt+e"],"command":"plugin.tasks.error"},{"keys":["ctrl+alt+a"],"command":"plugin.tasks.auto"},
 {"keys":["ctrl+alt+f"],"command":"plugin.tasks.feedback"},{"keys":["ctrl+alt+h"],"command":"plugin.tasks.hang"},
 {"keys":["ctrl+alt+o"],"command":"plugin.other.probe"},{"keys":["ctrl+alt+t"],"command":"plugin.tasks.finite"}]
JSON
keys() { python3 "$HERE/xkeys.py" "$@"; }
log_has() { grep -Fq "$1" "$WORK/editor.log"; }
wait_log() {
    python3 - "$WORK/editor.log" "$1" <<'PY'
import pathlib,sys,time
p=pathlib.Path(sys.argv[1]);deadline=time.monotonic()+8
while sys.argv[2] not in p.read_text():
    assert time.monotonic()<deadline,sys.argv[2]
    time.sleep(0.02)
PY
}
wait_done() {
    python3 - "$WORK/editor.log" "$1" <<'PY'
import pathlib,sys,time
p=pathlib.Path(sys.argv[1]);deadline=time.monotonic()+8
while p.read_text().count('tasks: done|')<int(sys.argv[2]):
    assert time.monotonic()<deadline,'Task did not complete'
    time.sleep(0.02)
PY
}
probe() { keys F7 sleep:0.2; }
check_probe() {
    python3 - "$WORK/editor.log" "$1" <<'PY'
import pathlib,sys
rows=[line.split('probe|',1)[1].split('|') for line in pathlib.Path(sys.argv[1]).read_text().splitlines() if 'tasks: probe|' in line]
assert rows, 'No probe response'
values=list(map(int,rows[-1])); mode=sys.argv[2]
if mode=='running':assert values[0]>0,values
elif mode=='frozen':assert len(rows)>1 and rows[-1][0]==rows[-2][0],rows[-2:]
elif mode=='reset':assert values[0]==0,values
elif mode=='split':assert len(rows)>1 and rows[-1][2:4]==rows[-2][2:4],rows[-2:]
elif mode=='closed':assert len(rows)>1 and int(rows[-1][3])==int(rows[-2][3])+1,rows[-2:]
else:raise AssertionError(mode)
PY
}
reload() { keys F4 sleep:0.7; }
open_file() { keys ctrl+o ctrl+a "text:$1" Return sleep:0.4; }
"$B3ED" --no-session "$WORK/b.txt" "$WORK/a.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
probe
check_probe reset
python3 - "$WORK/editor.log" <<'PY'
import pathlib,sys
rows=[line for line in pathlib.Path(sys.argv[1]).read_text().splitlines() if 'tasks: opened|' in line]
assert len(rows)==2,rows
PY
echo 'ok   lifecycle_open_is_once_per_document'

keys ctrl+End text:abcdefghij sleep:0.4 ctrl+s sleep:0.2
python3 - "$WORK/editor.log" <<'PY'
import pathlib,sys
rows=[line.split('changed|',1)[1].split('|') for line in pathlib.Path(sys.argv[1]).read_text().splitlines() if 'tasks: changed|' in line]
assert rows and rows[-1][0]=='edit',rows
last=rows[-1];assert int(last[1])>=2,last
assert int(last[3])>int(last[2]) and int(last[4])==15 and int(last[5])==15,last
PY
echo 'ok   lifecycle_changes_coalesce_and_capture_final_selections'
keys ctrl+z sleep:0.3 ctrl+s sleep:0.2
log_has 'changed|undo|'
cmp "$WORK/a.txt" "$WORK/original.txt"
echo 'ok   lifecycle_undo_is_a_change'
keys ctrl+y sleep:0.3 ctrl+s sleep:0.2
log_has 'changed|redo|'
keys ctrl+z sleep:0.3 ctrl+s sleep:0.2
cmp "$WORK/a.txt" "$WORK/original.txt"
echo 'ok   lifecycle_redo_is_a_change'
log_has 'saved|'
echo 'ok   lifecycle_saved_event_remains_available'

keys F6 sleep:0.3
probe
check_probe running
echo 'ok   tasks_background_work_yields_to_commands'
keys F8 sleep:0.3
probe
keys sleep:0.2
probe
check_probe frozen
echo 'ok   tasks_explicit_cancel_keeps_vm_alive'
keys F6 sleep:0.3 F9 sleep:0.3
probe
keys sleep:0.2
probe
check_probe frozen
echo 'ok   tasks_cancel_all_command_releases_work'
keys F6 sleep:0.2 ctrl+End text:X sleep:0.3 ctrl+s
probe
keys sleep:0.2
probe
check_probe frozen
keys ctrl+z sleep:0.3 ctrl+s
cmp "$WORK/a.txt" "$WORK/original.txt"
echo 'ok   tasks_document_edit_automatically_cancels_work'

probe
keys F11 sleep:0.3
probe
check_probe split
keys ctrl+w sleep:0.3
probe
check_probe split
echo 'ok   lifecycle_split_open_close_does_not_duplicate_events'
keys F6 sleep:0.2
probe
keys ctrl+w sleep:0.4
probe
check_probe closed
keys sleep:0.2
probe
check_probe frozen
log_has 'closed|'
open_file "$WORK/a.txt"
echo 'ok   lifecycle_last_view_close_cancels_tasks_and_delivers_metadata'

DONE_BEFORE=$(grep -c 'tasks: done|' "$WORK/editor.log" || true)
keys F10 ctrl+Tab
wait_done "$((DONE_BEFORE+1))"
keys ctrl+End text:P ctrl+s sleep:0.2
python3 - "$WORK/b.txt" <<'PY'
import pathlib,sys
assert pathlib.Path(sys.argv[1]).read_text()=='other\nP'
PY
keys ctrl+Tab ctrl+s sleep:0.2
python3 - "$WORK/a.txt" <<'PY'
import pathlib,sys
assert pathlib.Path(sys.argv[1]).read_text()=='TASK:base\n'
PY
log_has 'done|'
keys ctrl+z sleep:0.3 ctrl+s
cmp "$WORK/a.txt" "$WORK/original.txt"
echo 'ok   tasks_completion_targets_original_document_without_stealing_focus'

probe
keys F12 sleep:0.3
log_has 'task rollback'
probe
check_probe frozen
echo 'ok   tasks_failed_handler_does_not_schedule_work'
keys ctrl+alt+e sleep:0.5
log_has 'work_error|'
probe
echo 'ok   tasks_worker_error_calls_completion_and_preserves_host'
keys F6 sleep:0.2
reload
probe
check_probe reset
echo 'ok   tasks_reload_discards_old_coroutines'

DONE_BEFORE=$(grep -c 'tasks: done|' "$WORK/editor.log" || true)
keys ctrl+alt+a ctrl+End text:latest
wait_done "$((DONE_BEFORE+1))"
python3 - "$WORK/editor.log" "$DONE_BEFORE" <<'PY'
import pathlib,sys
rows=[line.split('done|',1)[1].split('|') for line in pathlib.Path(sys.argv[1]).read_text().splitlines() if 'tasks: done|' in line]
assert len(rows)==int(sys.argv[2])+1 and int(rows[-1][1])==11,rows
PY
keys ctrl+alt+a ctrl+z sleep:0.3 ctrl+s
cmp "$WORK/a.txt" "$WORK/original.txt"
echo 'ok   lifecycle_changed_handler_can_start_cancellable_analysis'
keys ctrl+alt+f ctrl+End text:x
wait_log 'chain is too deep'
keys ctrl+alt+f ctrl+s sleep:0.2
log_has 'chain is too deep'
python3 - "$WORK/a.txt" <<'PY'
import pathlib,sys
text=pathlib.Path(sys.argv[1]).read_text();count=len(text)-len(text.lstrip('!'))
assert 1<=count<=9 and text.endswith('base\nx'),text
PY
keys ctrl+a text:base Return ctrl+s sleep:0.3
echo 'ok   lifecycle_plugin_edit_feedback_is_bounded'

keys F6 sleep:0.2 ctrl+End ctrl+alt+h text:H sleep:1.5 ctrl+s sleep:0.2 ctrl+alt+o sleep:0.3
log_has 'other_alive'
log_has 'exceeded its time limit'
python3 - "$WORK/a.txt" <<'PY'
import pathlib,sys
assert pathlib.Path(sys.argv[1]).read_text()=='base\nH'
PY
keys ctrl+z ctrl+s sleep:0.2
reload
echo 'ok   tasks_host_watchdog_preserves_input_and_other_plugins'

keys F6 sleep:0.2
python3 - "$CFG/settings.json" <<'PY'
import pathlib,json,sys
p=pathlib.Path(sys.argv[1]);settings=json.loads(p.read_text());settings['disabled_plugins']=['tasks'];p.write_text(json.dumps(settings))
PY
keys F5 sleep:0.7 ctrl+alt+o sleep:0.2
python3 - "$CFG/settings.json" <<'PY'
import pathlib,json,sys
p=pathlib.Path(sys.argv[1]);settings=json.loads(p.read_text());settings['disabled_plugins']=[];p.write_text(json.dumps(settings))
PY
keys F5 sleep:0.7
probe
check_probe reset
echo 'ok   tasks_disable_cancels_owned_work'

keys F9 sleep:0.4
python3 - "$LIVE_PID" <<'PY'
import pathlib,sys,time
p=pathlib.Path('/proc')/sys.argv[1]/'stat'
def ticks():
    fields=p.read_text().rsplit(')',1)[1].split();return int(fields[11])+int(fields[12])
before=ticks();time.sleep(0.8);assert ticks()-before<=4,'Editor busy-loops after task cancellation'
PY
echo 'ok   tasks_idle_after_cancellation_has_no_polling'
keys F6 sleep:0.2 ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
if kill -0 "$LIVE_PID" 2>/dev/null; then echo 'FAIL tasks_shutdown'; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
cmp "$WORK/a.txt" "$WORK/original.txt"
echo 'ok   tasks_shutdown_releases_running_work'
