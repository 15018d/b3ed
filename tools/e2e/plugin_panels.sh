#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Панели Lua: настоящий IPC, clipboard, фокус, владение, reload и остановка хоста.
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
    if [[ $code -ne 0 ]]; then cat "$WORK/editor.log"; fi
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
mkdir -p "$CFG/plugins/panels" "$CFG/plugins/other"
printf 'base\n' > "$WORK/a.txt"
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/plugins/panels/plugin.json" <<'JSON'
{"api_version":1,"id":"panels","name":"Panels","entry":"main.lua","commands":[
 {"name":"show","title":"Show"},{"name":"append","title":"Append"},
 {"name":"hidden","title":"Hidden"},{"name":"close","title":"Close"},
 {"name":"fail","title":"Fail"},{"name":"quota","title":"Quota"},
 {"name":"hang","title":"Hang"},{"name":"background","title":"Background"},
 {"name":"pick","title":"Pick"},{"name":"passive","title":"Passive"}]}
JSON
cat > "$CFG/plugins/panels/main.lua" <<'LUA'
local api=require('b3ed')
api.register_command('show',function() api.show_panel({id='report',title='Report',text='first\n',focus=true}) end)
api.register_command('passive',function() api.show_panel({id='report',title='Report',text='first\n'}) end)
api.register_command('append',function() api.show_panel({id='report',title='Report',text='next\n',append=true,focus=true}) end)
api.register_command('hidden',function() api.show_panel({id='hidden',title='Hidden',text='secret\n',show=false}) end)
api.register_command('background',function() api.show_panel({id='report',title='Report',text='back\n',append=true,show=false}) end)
api.register_command('close',function() api.close_panel('report') end)
api.register_command('fail',function() api.show_panel({id='report',title='Report',text='WRONG',focus=true});error('panel rollback') end)
api.register_command('quota',function() for i=1,9 do api.show_panel({id='p'..i,title='Quota',text='x'}) end end)
api.register_command('hang',function() while true do pcall(function() while true do end end) end end)
api.register_command('pick',function() api.quick_pick({items={{id='a',label='A'}}},function(ctx,result) api.log('pick:'..result.reason) end) end)
LUA
cat > "$CFG/plugins/other/plugin.json" <<'JSON'
{"api_version":1,"id":"other","name":"Other","entry":"main.lua","commands":[{"name":"show","title":"Show"},{"name":"hang","title":"Hang"}]}
JSON
cat > "$CFG/plugins/other/main.lua" <<'LUA'
b3ed.register_command('show',function() b3ed.show_panel({id='report',title='Other',text='other\n',focus=true}) end)
b3ed.register_command('hang',function() while true do pcall(function() while true do end end) end end)
LUA
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"plugins.reload"},{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"plugin.panels.show"},{"keys":["f7"],"command":"plugin.panels.append"},
 {"keys":["f8"],"command":"plugin.other.show"},{"keys":["f9"],"command":"plugin.panels.fail"},
 {"keys":["f10"],"command":"plugin.panels.hang"},{"keys":["f11"],"command":"plugins.show_panel"},
 {"keys":["f12"],"command":"plugin.panels.pick"},
 {"keys":["ctrl+alt+h"],"command":"plugin.panels.hidden"},{"keys":["ctrl+alt+c"],"command":"plugin.panels.close"},
 {"keys":["ctrl+alt+q"],"command":"plugin.panels.quota"},{"keys":["ctrl+alt+b"],"command":"plugin.panels.background"},
 {"keys":["ctrl+alt+s"],"command":"plugin.other.hang"},{"keys":["ctrl+alt+p"],"command":"plugin.panels.passive"},
 {"keys":["ctrl+alt+d"],"command":"plugins.close_panel"}]
JSON
keys() { python3 "$HERE/xkeys.py" "$@"; }
check() {
    python3 - "$WORK/a.txt" "$1" <<'PY'
import pathlib,sys
actual=pathlib.Path(sys.argv[1]).read_text();assert actual==sys.argv[2],(actual,sys.argv[2])
PY
}
log_has() {
    python3 - "$WORK/editor.log" "$1" <<'PY'
import pathlib,sys
text=pathlib.Path(sys.argv[1]).read_text();assert sys.argv[2] in text,(sys.argv[2],text)
PY
}
panel() {
    keys ctrl+a ctrl+c Escape ctrl+End ctrl+v ctrl+s sleep:0.2
    check "$(printf 'base\n')"$'\n'"$1"
    keys ctrl+z ctrl+s sleep:0.2
    check $'base\n'
}
choose() { keys F11 sleep:0.3 "text:$1" Return sleep:0.4; }
reset_base() { keys ctrl+a text:base Return ctrl+s sleep:0.2; check $'base\n'; }
"$B3ED" --no-session "$WORK/a.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys F6 sleep:0.6
panel $'first\n'
echo 'ok   panel_create_select_copy_hide'
keys F7 sleep:0.4
panel $'first\nnext\n'
echo 'ok   panel_append_retains_output'
keys F6 sleep:0.4 ctrl+Home shift+Right shift+Right shift+Right shift+Right shift+Right F7 sleep:0.4
keys ctrl+c Escape ctrl+End ctrl+v ctrl+s sleep:0.2
check $'base\nfirst'
keys ctrl+z ctrl+s sleep:0.2
check $'base\n'
echo 'ok   panel_append_preserves_selection'
keys F6 sleep:0.4 text:WRONG ctrl+z ctrl+y
panel $'first\n'
echo 'ok   panel_read_only_undo_redo'

keys ctrl+alt+h sleep:0.4 text:! ctrl+s sleep:0.2
check $'base\n!'
reset_base
choose Hidden
panel $'secret\n'
echo 'ok   panel_hidden_create_and_picker'
keys ctrl+alt+p sleep:0.4 text:! ctrl+s sleep:0.2
check $'base\n!'
reset_base
choose Report
panel $'first\n'
echo 'ok   panel_show_without_focus'

keys F8 sleep:0.4
panel $'other\n'
keys ctrl+alt+c sleep:0.4
choose Other
panel $'other\n'
echo 'ok   panel_same_id_owned_by_plugin'
keys F6 sleep:0.4 F9 sleep:0.4
panel $'first\n'
log_has 'panel rollback'
echo 'ok   panel_failed_handler_rolls_back'
keys F6 sleep:0.4 ctrl+alt+q sleep:0.5
panel $'first\n'
log_has 'Plugin panel quota exceeded'
echo 'ok   panel_quota_batch_is_atomic'

keys F6 sleep:0.4 F12 sleep:0.4 ctrl+alt+b sleep:0.5 Escape sleep:0.3
panel $'first\nback\n'
log_has 'pick:cancelled'
echo 'ok   panel_update_preserves_overlay_return_focus'
keys F6 sleep:0.4 F12 sleep:0.4 ctrl+alt+c sleep:0.6 text:! ctrl+s sleep:0.2
check $'base\n!'
log_has 'pick:stale'
reset_base
echo 'ok   panel_close_cancels_dependent_picker'

keys F6 sleep:0.4 ctrl+shift+p sleep:0.3 F4 sleep:1 Escape text:R ctrl+s sleep:0.2
check $'base\nR'
reset_base
echo 'ok   panel_reload_releases_saved_focus'
keys F6 sleep:0.4 ctrl+alt+d sleep:0.4 text:C ctrl+s sleep:0.2
check $'base\nC'
reset_base
echo 'ok   panel_user_close_releases_resource'
keys F6 sleep:0.4 drag:1185,530,1185,530 sleep:0.4 text:M ctrl+s sleep:0.2
check $'base\nM'
reset_base
echo 'ok   panel_header_hide_restores_editor'

keys F6 sleep:0.4 ctrl+1 ctrl+End text:E ctrl+s sleep:0.2
check $'base\nE'
reset_base
choose Report
keys ctrl+alt+b sleep:0.4
panel $'first\nback\n'
echo 'ok   panel_focus_editor_and_background_update'

keys F6 sleep:0.4 ctrl+grave sleep:1 'text:printf "TERMINAL_OK\n"' Return sleep:0.4
keys ctrl+alt+p sleep:0.4 text:exit Return sleep:0.8 text:T ctrl+s sleep:0.2
check $'base\nT'
reset_base
choose Report
panel $'first\n'
echo 'ok   panel_and_terminal_share_dock_without_stopping_shell'

keys F8 sleep:0.4 Escape ctrl+alt+s sleep:0.1 F6 sleep:0.1 text:L sleep:1.4 text:M ctrl+s sleep:0.2
check $'base\nLM'
reset_base
choose Report
panel $'first\n'
echo 'ok   panel_late_result_cannot_steal_focus'

keys F4 sleep:1 F8 sleep:0.4 Escape F6 sleep:0.4 F10 sleep:1.5 text:H ctrl+s sleep:0.2
check $'base\nH'
reset_base
choose Other
panel $'other\n'
log_has 'exceeded its time limit'
echo 'ok   panel_stopped_owner_preserves_sibling'

keys F4 sleep:1 F6 sleep:0.4
python3 - "$CFG/settings.json" <<'PY'
import pathlib,json,sys
p=pathlib.Path(sys.argv[1]);s=json.loads(p.read_text());s['disabled_plugins']=['panels'];p.write_text(json.dumps(s))
PY
keys F5 sleep:1 text:D ctrl+s sleep:0.2
check $'base\nD'
reset_base
echo 'ok   panel_disable_releases_ui'
keys ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
if kill -0 "$LIVE_PID" 2>/dev/null; then echo 'FAIL panel_shutdown'; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
echo 'ok   panel_shutdown'
