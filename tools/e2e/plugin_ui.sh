#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Lua quick pick: реальные IPC callbacks, фокус, отмена, stale/reload и освобождение UI.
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
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then
        pkill -TERM -P "$LIVE_PID" 2>/dev/null || true
        kill -TERM "$LIVE_PID"
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
CFG="$XDG_CONFIG_HOME/b3ed"
mkdir -p "$CFG/plugins/ui" "$CFG/plugins/other" "$WORK/project"
cp -R "$HERE/../../examples/plugins/quick_pick" "$CFG/plugins/quick_pick"
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/plugins/ui/plugin.json" <<'JSON'
{"api_version":1,"id":"ui","name":"UI Demo","entry":"main.lua","commands":[
 {"name":"pick","title":"Pick"},{"name":"core","title":"Core"},{"name":"error","title":"Error"},
 {"name":"chain","title":"Chain"},{"name":"hang","title":"Hang"},{"name":"inject","title":"Inject"},
 {"name":"large","title":"Large"},{"name":"redirect","title":"Redirect"}]}
JSON
cat > "$CFG/plugins/ui/main.lua" <<'LUA'
local api = require('b3ed')
local options={placeholder='Plugin choices',items={
 {id='alpha',label='Alpha',detail='First',hint='A'},
 {id='beta',label='Beta',detail='Second',hint='B'},
 {id='disabled',label='Unavailable',disabled=true},
 {id='unicode',label='Привет мир'}}}
local function show(ctx, mode, left)
    api.quick_pick(options,function(original,result)
        if result.cancelled then api.log('cancel:' .. result.reason); return end
        api.log('selected:' .. result.id .. ':' .. result.index .. ':' .. result.query)
        if mode=='error' then error('intentional UI callback error') end
        if mode=='chain' and left>0 then show(original,mode,left-1); return end
        if mode=='core' then api.run_command('editor.insert',{text='CORE'}); return end
        local text=mode=='chain' and 'CHAIN' or result.id
        local s=original.selections[1]
        api.edit({{start=s.start,finish=s.finish,text=text}})
    end)
end
for _,name in ipairs({'pick','core','error','chain'}) do
    api.register_command(name,function(ctx) show(ctx,name,11) end)
end
api.register_command('hang',function() while true do pcall(function() while true do end end) end end)
api.register_command('inject',function() api.run_command('editor.insert',{text='WRONG'}) end)
api.register_command('redirect',function()
    api.run_command('app.command_palette')
    api.run_command('editor.insert',{text='WRONG'})
end)
api.register_command('large',function(ctx)
    local items={}
    for i=1,250 do items[i]={id=tostring(i),label=string.rep('a',800)} end
    api.quick_pick({items=items,initial_text=string.rep('a',400)},function(ctx,result)
        api.log(result.cancelled and 'large-cancelled' or 'large-selected')
    end)
end)
LUA
cat > "$CFG/plugins/other/plugin.json" <<'JSON'
{"api_version":1,"id":"other","name":"Other","entry":"main.lua","commands":[{"name":"pick","title":"Pick"},{"name":"retry","title":"Retry"}]}
JSON
cat > "$CFG/plugins/other/main.lua" <<'LUA'
local function show(ctx,retry)
    b3ed.quick_pick({items={{id='other',label='Other'}}},function(ctx,result)
        if result.cancelled then
            b3ed.log('other-cancel:' .. result.reason)
            if retry then show(ctx,true) end
        else b3ed.log('other-selected') end
    end)
end
b3ed.register_command('pick',function(ctx) show(ctx,false) end)
b3ed.register_command('retry',function(ctx) show(ctx,true) end)
LUA
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"plugins.reload"},{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"plugin.ui.pick"},{"keys":["f7"],"command":"plugin.ui.core"},
 {"keys":["f8"],"command":"plugin.other.pick"},{"keys":["f9"],"command":"plugin.ui.error"},
 {"keys":["f10"],"command":"plugin.ui.hang"},{"keys":["f11"],"command":"plugin.ui.chain"},
 {"keys":["ctrl+alt+i"],"command":"plugin.ui.inject"},
 {"keys":["ctrl+alt+r"],"command":"plugin.other.retry"},
 {"keys":["ctrl+alt+l"],"command":"plugin.ui.large"},
 {"keys":["ctrl+alt+q"],"command":"plugin.quick_pick.surround"},
 {"keys":["ctrl+alt+x"],"command":"plugin.ui.redirect"}]
JSON
printf 'base\n' > "$WORK/project/a.txt"
printf 'other\n' > "$WORK/project/b.txt"
printf 'пр м' > "$WORK/project/u.txt"
keys() { python3 "$HERE/xkeys.py" "$@"; }
check() {
    python3 - "$WORK/project/$1" "$2" <<'PY'
import pathlib,sys
actual=pathlib.Path(sys.argv[1]).read_text();assert actual==sys.argv[2],(sys.argv[1],actual,sys.argv[2])
PY
}
log_has() {
    python3 - "$WORK/editor.log" "$1" <<'PY'
import pathlib,sys
text=pathlib.Path(sys.argv[1]).read_text();assert sys.argv[2] in text,(sys.argv[2],text)
PY
}
open_file() { keys ctrl+p sleep:0.3 "text:$1" sleep:0.2 Return sleep:0.6; }
setting() {
    python3 - "$CFG/settings.json" "$1" "$2" <<'PY'
import pathlib,json,sys
p=pathlib.Path(sys.argv[1]);value=json.loads(p.read_text());value[sys.argv[2]]=json.loads(sys.argv[3]);p.write_text(json.dumps(value))
PY
    keys F5 sleep:0.8
}
"$B3ED" --no-session "$WORK/project" "$WORK/project/a.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"

keys ctrl+Home F6 sleep:0.8
python3 - "$LIVE_PID" <<'PY'
import pathlib,sys,time
pid=int(sys.argv[1])
def ticks(p):
    fields=pathlib.Path(f'/proc/{p}/stat').read_text().split(') ',1)[1].split()
    return int(fields[11])+int(fields[12])
pids=[pid]
for task in pathlib.Path(f'/proc/{pid}/task').iterdir():
    pids.extend(map(int,(task/'children').read_text().split()))
before={p:ticks(p) for p in pids}; time.sleep(1)
delta=sum(ticks(p)-t for p,t in before.items())
assert delta <= 4, f'quick pick idle CPU: {delta} ticks in 1s, pids={pids}'
PY
echo 'ok   quick_pick_idle_without_rpc_polling'
keys text:be Return sleep:0.5 ctrl+s sleep:0.2
check a.txt $'betabase\n'
log_has 'selected:beta:2:be'
echo 'ok   quick_pick_filter_and_original_index'
keys ctrl+z ctrl+s sleep:0.2
check a.txt $'base\n'
keys ctrl+shift+z ctrl+s sleep:0.2
check a.txt $'betabase\n'
echo 'ok   quick_pick_callback_atomic_undo'

keys F6 sleep:0.4 text:Unavailable Return 'text:still input' Escape sleep:0.4 ctrl+s sleep:0.2
check a.txt $'betabase\n'
log_has 'cancel:cancelled'
echo 'ok   quick_pick_disabled_and_empty_filter'
open_file u.txt
keys ctrl+a ctrl+c ctrl+w sleep:0.2
open_file a.txt
keys ctrl+Home F6 sleep:0.4 ctrl+v Return sleep:0.4 ctrl+s sleep:0.2
check a.txt $'unicodebetabase\n'
log_has 'selected:unicode:4:'
echo 'ok   quick_pick_unicode'

keys F6 sleep:0.4 Escape sleep:0.4 F6 sleep:0.4 drag:1100,600,1100,600 sleep:0.4
keys ctrl+End text:! ctrl+s sleep:0.2
check a.txt $'unicodebetabase\n!'
echo 'ok   quick_pick_escape_outside_click_restore_focus'
keys ctrl+Home F7 sleep:0.4 Return sleep:0.4 ctrl+s sleep:0.2
check a.txt $'COREunicodebetabase\n!'
echo 'ok   quick_pick_core_command_after_close'

keys F6 sleep:0.4 F8 sleep:0.7 Return sleep:0.4 ctrl+s sleep:0.2
check a.txt $'COREalphaunicodebetabase\n!'
log_has 'other-cancel:busy'
keys F8 sleep:0.4 Return sleep:0.4
log_has 'other-selected'
echo 'ok   quick_pick_busy_preserves_owner_and_releases_callback'

keys F6 sleep:0.4 ctrl+alt+i sleep:0.5 text:be Return sleep:0.4 ctrl+s sleep:0.2
check a.txt $'COREalphabetaunicodebetabase\n!'
echo 'ok   quick_pick_cannot_inject_into_ui_input'

keys ctrl+alt+x sleep:0.5 text:zzzz Return Escape sleep:0.4 ctrl+s sleep:0.2
check a.txt $'COREalphabetaunicodebetabase\n!'
log_has 'focus changed; remaining commands discarded'
echo 'ok   plugins_command_batch_cannot_redirect_into_ui_input'

keys F9 sleep:0.4 Return sleep:0.5
log_has 'intentional UI callback error'
keys F6 sleep:0.4 Escape sleep:0.4
echo 'ok   quick_pick_callback_error_is_recoverable'

keys F6 sleep:0.4 ctrl+shift+p sleep:0.5 text:zzzz Return sleep:0.3 Escape sleep:0.4
log_has 'cancel:replaced'
keys ctrl+End text:Z ctrl+s sleep:0.2
echo 'ok   quick_pick_replaced_by_core_palette'

keys ctrl+Home F11 sleep:0.4
for _ in {1..12}; do keys Return sleep:0.2; done
keys ctrl+s sleep:0.2
python3 - "$WORK/project/a.txt" <<'PY'
import pathlib,sys
assert pathlib.Path(sys.argv[1]).read_text().startswith('CHAIN')
PY
echo 'ok   quick_pick_user_chains_reset_depth'

keys F6 sleep:0.4 ctrl+alt+r sleep:1
log_has 'Plugin UI callback chain is too deep'
keys Escape sleep:0.4 F8 sleep:0.4 Return sleep:0.4
echo 'ok   quick_pick_automatic_cancel_chains_are_bounded'

keys ctrl+alt+l sleep:0.6 Escape sleep:0.4
log_has 'large-cancelled'
echo 'ok   quick_pick_large_filter_work_is_bounded'

cp "$WORK/project/a.txt" "$WORK/before-reload.txt"
keys F6 sleep:0.4 F4 sleep:0.9 text:R ctrl+s sleep:0.2
python3 - "$WORK/project/a.txt" "$WORK/before-reload.txt" <<'PY'
import pathlib,sys
actual,original=(pathlib.Path(path).read_text() for path in sys.argv[1:])
assert len(actual)==len(original)+1 and actual.count('R')==original.count('R')+1,(actual,original)
PY
keys F6 sleep:0.4 Escape sleep:0.4
echo 'ok   quick_pick_reload_closes_owned_ui'
keys F6 sleep:0.4
setting disabled_plugins '["ui"]'
keys ctrl+End text:D ctrl+s sleep:0.2
setting disabled_plugins '[]'
keys F6 sleep:0.4 Escape sleep:0.4
echo 'ok   quick_pick_disable_and_reenable'

open_file b.txt
open_file a.txt
keys F6 sleep:0.4 ctrl+Tab sleep:0.6 ctrl+End text:B ctrl+s sleep:0.2
check b.txt $'other\nB'
echo 'ok   quick_pick_changed_view_restores_new_focus'

open_file a.txt
keys F6 sleep:0.4 ctrl+w sleep:0.6 ctrl+End text:C ctrl+s sleep:0.2
check b.txt $'other\nBC'
echo 'ok   quick_pick_closed_source_cannot_edit_another_buffer'

open_file a.txt
keys ctrl+s sleep:0.2 F6 sleep:0.4
printf 'external\n' > "$WORK/project/a.txt"
keys sleep:1.2 ctrl+End text:E ctrl+s sleep:0.2
check a.txt $'external\nE'
log_has 'cancel:stale'
echo 'ok   quick_pick_document_change_cancels_stale_ui'

keys ctrl+Home shift+End ctrl+alt+q sleep:0.4 text:br Return sleep:0.4 ctrl+s sleep:0.2
check a.txt $'[external]\nE'
keys ctrl+z ctrl+s sleep:0.2
check a.txt $'external\nE'
echo 'ok   quick_pick_example_surround_and_undo'

keys F6 sleep:0.4 F10 sleep:1.5 ctrl+End text:H ctrl+s sleep:0.2
check a.txt $'external\nEH'
log_has 'exceeded its time limit'
keys F8 sleep:0.4 Return sleep:0.4
echo 'ok   quick_pick_stopped_host_releases_ui'

keys F4 sleep:0.9 F6 sleep:0.4 ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
if kill -0 "$LIVE_PID" 2>/dev/null; then echo 'FAIL quick_pick_shutdown'; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
echo 'ok   quick_pick_shutdown_with_pending_callback'
