#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Оформление Lua: настоящий IPC и пиксели, владение, версии, сплиты и освобождение.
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
mkdir -p "$CFG/plugins/decorations" "$CFG/plugins/sibling" "$CFG/themes"
printf 'alpha beta\né😀x\nthird line\n' > "$WORK/a.txt"
cp "$WORK/a.txt" "$WORK/original.txt"
printf 'other\n' > "$WORK/b.txt"
python3 - "$WORK/long.txt" <<'PY'
import pathlib,sys
pathlib.Path(sys.argv[1]).write_text('a'*300+'\n')
PY
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,"file_dialogs":"builtin","color_theme":"themes/check.json"}
JSON
theme() {
    python3 - "$CFG/themes/check.json" "$1" <<'PY'
import json,sys
colors={'background':'#000000','current_line':'#000000','text':'#FFFFFF','selection':'#0000FF',
        'find_match':'#FFFF00','diag_error':sys.argv[2],'diag_info':'#00FF00','diag_warning':'#00FFFF'}
with open(sys.argv[1],'w') as f:json.dump({'base':'dark','colors':colors},f)
PY
}
theme '#FF0000'
cat > "$CFG/plugins/decorations/plugin.json" <<'JSON'
{"api_version":1,"id":"decorations","name":"Decorations","entry":"main.lua","commands":[
 {"name":"mark","title":"Mark"},{"name":"replace","title":"Replace"},{"name":"clear","title":"Clear"},
 {"name":"empty","title":"Empty"},{"name":"underline","title":"Underline"},{"name":"multiline","title":"Multiline"},
 {"name":"invalid","title":"Invalid"},{"name":"fail","title":"Fail"},{"name":"quota","title":"Quota"},
 {"name":"hang","title":"Hang"},{"name":"whole","title":"Whole"}]}
JSON
cat > "$CFG/plugins/decorations/main.lua" <<'LUA'
local api=require('b3ed')
local function mark(id,start,finish,style,color)
    api.set_decorations({id=id,ranges={{start=start,finish=finish}},style=style or 'background',color=color or 'error'})
end
api.register_command('mark',function() mark('marks',0,5) end)
api.register_command('replace',function() mark('marks',6,10) end)
api.register_command('clear',function() api.clear_decorations('marks') end)
api.register_command('empty',function() api.set_decorations({id='marks',ranges={}}) end)
api.register_command('underline',function() mark('line',0,5,'underline','warning') end)
api.register_command('multiline',function() mark('marks',0,18) end)
api.register_command('invalid',function() mark('marks',6,10);mark('bad',12,13) end)
api.register_command('fail',function() mark('marks',6,10);error('decoration rollback') end)
api.register_command('quota',function() for i=1,9 do mark('set'..i,0,5) end end)
api.register_command('hang',function() while true do pcall(function() while true do end end) end end)
api.register_command('whole',function(ctx) mark('marks',0,#ctx.text-1) end)
LUA
cat > "$CFG/plugins/sibling/plugin.json" <<'JSON'
{"api_version":1,"id":"sibling","name":"Sibling","entry":"main.lua","commands":[{"name":"mark","title":"Mark"},{"name":"hang","title":"Hang"}]}
JSON
cat > "$CFG/plugins/sibling/main.lua" <<'LUA'
b3ed.register_command('mark',function() b3ed.set_decorations({id='marks',ranges={{start=6,finish=10}},color='info'}) end)
b3ed.register_command('hang',function() while true do pcall(function() while true do end end) end end)
LUA
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f3"],"command":"app.join_groups"},{"keys":["f4"],"command":"plugins.reload"},
 {"keys":["f5"],"command":"app.reload_config"},{"keys":["f6"],"command":"plugin.decorations.mark"},
 {"keys":["f7"],"command":"plugin.decorations.clear"},{"keys":["f8"],"command":"plugin.sibling.mark"},
 {"keys":["f9"],"command":"plugin.decorations.fail"},{"keys":["f10"],"command":"plugin.sibling.hang"},
 {"keys":["f11"],"command":"app.split_right"},{"keys":["f12"],"command":"plugin.decorations.hang"},
 {"keys":["ctrl+alt+r"],"command":"plugin.decorations.replace"},{"keys":["ctrl+alt+u"],"command":"plugin.decorations.underline"},
 {"keys":["ctrl+alt+m"],"command":"plugin.decorations.multiline"},{"keys":["ctrl+alt+b"],"command":"plugin.decorations.invalid"},
 {"keys":["ctrl+alt+q"],"command":"plugin.decorations.quota"},{"keys":["ctrl+alt+e"],"command":"plugin.decorations.empty"},
 {"keys":["ctrl+alt+w"],"command":"plugin.decorations.whole"}]
JSON
keys() { python3 "$HERE/xkeys.py" "$@"; }
count() { python3 "$HERE/xpixels.py" count "$@"; }
absent() { python3 "$HERE/xpixels.py" absent "$@"; }
red() { count 50 70 55 24 330000 100; }
no_red() { absent 50 70 55 24 330000; }
green() { count 103 70 50 24 003300 100; }
log_has() { grep -Fq "$1" "$WORK/editor.log"; }
reload() { keys F4 sleep:0.6; }
open_file() { keys ctrl+o ctrl+a "text:$1" Return sleep:0.5; }
"$B3ED" --no-session "$WORK/b.txt" "$WORK/a.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"

keys F6 sleep:0.4 ctrl+z
red
cmp "$WORK/a.txt" "$WORK/original.txt"
echo 'ok   decorations_create_without_edit_or_undo'
keys ctrl+alt+r sleep:0.3
no_red
count 103 70 50 24 330000 100
echo 'ok   decorations_replace_set'
keys F6 F8 sleep:0.4
red; green
keys F7 sleep:0.3
no_red; green
echo 'ok   decorations_owned_sets_do_not_clobber_siblings'
keys F6 sleep:0.3 ctrl+alt+e sleep:0.3
no_red; green
echo 'ok   decorations_empty_table_clears_set'
reload
keys ctrl+alt+u sleep:0.3
count 50 70 55 24 00FFFF 20
echo 'ok   decorations_straight_underline'
reload
keys ctrl+alt+m sleep:0.3
red
count 50 92 100 24 330000 30
echo 'ok   decorations_multiline_unicode'
keys F6 sleep:0.3 ctrl+alt+b sleep:0.3
red
log_has 'splits UTF-8'
echo 'ok   decorations_invalid_utf8_batch_is_atomic'
keys F9 sleep:0.3
red
log_has 'decoration rollback'
echo 'ok   decorations_failed_handler_rolls_back'
keys ctrl+alt+q sleep:0.3
red
log_has 'decoration quota exceeded'
echo 'ok   decorations_quota_batch_is_atomic'

keys ctrl+Home shift+Right shift+Right shift+Right shift+Right shift+Right F6 sleep:0.3
count 50 70 55 24 0000FF 100
keys Right ctrl+f text:beta sleep:0.2 Escape Right
red
echo 'ok   decorations_preserve_selection_and_search_layer'
keys ctrl+End text:X sleep:0.2
no_red
keys ctrl+z ctrl+s sleep:0.2
no_red
cmp "$WORK/a.txt" "$WORK/original.txt"
echo 'ok   decorations_edit_and_undo_invalidate_snapshot'
keys F6 sleep:0.3
theme '#0000FF'
keys F5 sleep:0.6
count 50 70 55 24 000033 100
theme '#FF0000'
keys F5 sleep:0.6
red
echo 'ok   decorations_theme_reload_recolors_existing_sets'
reload
no_red
keys F6 sleep:0.3
red
echo 'ok   decorations_reload_releases_resources'

keys F11 sleep:0.3
red
count 650 70 55 24 330000 100
keys F7 sleep:0.3
no_red
absent 650 70 55 24 330000
keys F6 sleep:0.3
red
count 650 70 55 24 330000 100
keys ctrl+w sleep:0.2
red
echo 'ok   decorations_new_split_inherits_shared_layer'
keys ctrl+w sleep:0.2
open_file "$WORK/a.txt"
no_red
echo 'ok   decorations_last_view_close_releases_sets'

reload
keys F10 sleep:0.1 F6 ctrl+End text:Z sleep:1.4
no_red
log_has 'decorations discarded'
keys ctrl+z ctrl+s sleep:0.2
cmp "$WORK/a.txt" "$WORK/original.txt"
echo 'ok   decorations_late_changed_document_is_rejected'
reload
keys F10 sleep:0.1 F6 ctrl+Tab sleep:1.4 ctrl+End text:P ctrl+s sleep:0.2
python3 - "$WORK/b.txt" <<'PY'
import pathlib,sys
assert pathlib.Path(sys.argv[1]).read_text()=='other\nP'
PY
keys ctrl+Tab sleep:0.3
red
echo 'ok   decorations_background_result_keeps_target_and_focus'
reload
keys F10 sleep:0.1 F6 ctrl+w sleep:1.4
no_red
open_file "$WORK/a.txt"
no_red
echo 'ok   decorations_late_closed_document_cannot_target_reopened_file'
reload
keys F6 F8 sleep:0.3 F12 sleep:1.4
no_red; green
log_has 'exceeded its time limit'
echo 'ok   decorations_stopped_owner_preserves_sibling'
reload
keys F6 sleep:0.3
python3 - "$CFG/settings.json" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]);settings=json.loads(p.read_text());settings['disabled_plugins']=['decorations'];p.write_text(json.dumps(settings))
PY
keys F5 sleep:0.7
no_red
python3 - "$CFG/settings.json" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]);settings=json.loads(p.read_text());settings['disabled_plugins']=[];p.write_text(json.dumps(settings))
PY
keys F5 sleep:0.7
echo 'ok   decorations_disable_releases_resources'

open_file "$WORK/long.txt"
keys ctrl+alt+w sleep:0.3 alt+z sleep:0.3
count 50 94 150 24 330000 200
keys ctrl+equal sleep:0.3
count 70 105 150 30 330000 200
echo 'ok   decorations_wrap_and_zoom_use_view_geometry'

keys ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
if kill -0 "$LIVE_PID" 2>/dev/null; then echo 'FAIL decorations_shutdown'; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
cmp "$WORK/a.txt" "$WORK/original.txt"
echo 'ok   decorations_shutdown'
