#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Графемы: настоящие клавиши/мышь, выделения, Undo, переносы и внешние правки.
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
mkdir -p "$CFG/plugins/grapheme"
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f7"],"command":"plugin.grapheme.probe"},{"keys":["f9"],"command":"plugin.grapheme.join"}]
JSON
cat > "$CFG/plugins/grapheme/plugin.json" <<'JSON'
{"api_version":1,"id":"grapheme","name":"Grapheme","entry":"main.lua","commands":[
 {"name":"probe","title":"Probe"},{"name":"join","title":"Join"}]}
JSON
cat > "$CFG/plugins/grapheme/main.lua" <<'LUA'
b3ed.register_command('probe',function(ctx)
 local ranges={}
 for _,s in ipairs(ctx.selections) do ranges[#ranges+1]=s.start..':'..s.finish end
 b3ed.log('probe|'..#ctx.text..'|'..table.concat(ranges,','))
end)
b3ed.register_command('join',function()
 b3ed.edit({{start=4,finish=4,text='‍'}})
 b3ed.log('joined')
end)
LUA
python3 - "$WORK" <<'PY'
import pathlib,sys
root=pathlib.Path(sys.argv[1])
files={'accent.txt':'é','family.txt':'👩🏽‍💻tail','flag.txt':'A🇷🇺Z',
 'multi.txt':'éX\n👩🏽‍💻Y\n','left.txt':'A👩‍💻Z','word.txt':'.́abc',
 'mouse.txt':('é'*80+'\n')*2,'wrap.txt':'é'*200+'\n','type.txt':'́Z','join.txt':'👩💻'}
for name,text in files.items():(root/name).write_text(text)
(root/'invalid.txt').write_bytes(b'A\xff\xcc\x81Z')
PY
keys() { python3 "$HERE/xkeys.py" "$@"; }
open_file() { keys ctrl+o ctrl+a "text:$WORK/$1" Return sleep:0.3; }
check_file() {
    python3 - "$WORK/$1" "$2" <<'PY'
import pathlib,sys,time
p=pathlib.Path(sys.argv[1]);deadline=time.monotonic()+5
while p.read_text()!=sys.argv[2]:
 assert time.monotonic()<deadline,(p.name,p.read_text(),sys.argv[2])
 time.sleep(.02)
PY
}
PROBES=0
probe() {
    PROBES=$((PROBES+1))
    keys F7
    python3 - "$WORK/editor.log" "$PROBES" "$1" <<'PY'
import pathlib,sys,time
p=pathlib.Path(sys.argv[1]);deadline=time.monotonic()+8
while True:
 rows=[line.split('probe|',1)[1] for line in p.read_text().splitlines() if 'probe|' in line]
 if len(rows)>=int(sys.argv[2]):break
 assert time.monotonic()<deadline,'Missing probe'
 time.sleep(.02)
length,ranges=rows[-1].split('|');length=int(length);ranges=[list(map(int,item.split(':'))) for item in ranges.split(',')]
mode=sys.argv[3]
if mode in ('mouse','vertical','drag'):
 allowed=set(range(0,241,3))|set(range(241,482,3))|{482}
 assert all(a in allowed and b in allowed for a,b in ranges),ranges
 if mode=='vertical':assert ranges[0][0]>=241,ranges
 if mode=='drag':assert any(a<b for a,b in ranges),ranges
 else:assert 0<ranges[0][0]<481,ranges
elif mode=='wrap':
 assert all(a%3==0 and b%3==0 for a,b in ranges),ranges
 assert 0<ranges[0][0]<600,ranges
elif mode=='typed':assert ranges==[[3,3]],ranges
elif mode=='joined':assert length==11 and ranges==[[11,11]],(length,ranges)
else:raise AssertionError(mode)
PY
}
"$B3ED" --no-session "$WORK/accent.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys End BackSpace ctrl+s
check_file accent.txt ''
echo 'ok   grapheme_backspace_removes_base_and_combining_mark'
open_file family.txt
keys ctrl+Home Delete ctrl+s
check_file family.txt 'tail'
echo 'ok   grapheme_delete_removes_emoji_zwj_and_modifier'
keys ctrl+z ctrl+s
check_file family.txt '👩🏽‍💻tail'
keys ctrl+shift+z ctrl+s
check_file family.txt 'tail'
echo 'ok   grapheme_undo_redo_restore_complete_cluster'
open_file flag.txt
keys Home Right shift+Right BackSpace ctrl+s
check_file flag.txt 'AZ'
echo 'ok   grapheme_shift_selection_covers_a_whole_flag'
open_file multi.txt
keys ctrl+Home ctrl+alt+Down Delete ctrl+s
check_file multi.txt $'X\nY\n'
echo 'ok   grapheme_multicursor_deletion_is_atomic'
open_file left.txt
keys End Left Left text:x ctrl+s
check_file left.txt 'Ax👩‍💻Z'
open_file word.txt
keys Home ctrl+Delete ctrl+s
check_file word.txt 'abc'
echo 'ok   grapheme_horizontal_and_word_motion_preserve_cluster_boundaries'
open_file mouse.txt
keys drag:300,72,300,72
probe mouse
keys Down
probe vertical
echo 'ok   grapheme_mouse_and_vertical_motion_use_cluster_carets'
keys drag:110,72,360,72
probe drag
echo 'ok   grapheme_mouse_drag_selects_complete_clusters'
open_file wrap.txt
keys alt+z ctrl+Home Right Down
probe wrap
echo 'ok   grapheme_wrapped_rows_keep_cluster_boundaries'
open_file type.txt
keys Home text:e
probe typed
keys BackSpace ctrl+s
check_file type.txt 'Z'
echo 'ok   grapheme_typing_aligns_caret_after_newly_joined_marks'
open_file join.txt
keys Home Right F9
python3 - "$WORK/editor.log" <<'PY'
import pathlib,sys,time
p=pathlib.Path(sys.argv[1]);deadline=time.monotonic()+8
while 'grapheme: joined' not in p.read_text():
 assert time.monotonic()<deadline,'Missing joined edit'
 time.sleep(.02)
PY
probe joined
keys BackSpace ctrl+s
check_file join.txt ''
echo 'ok   grapheme_external_edit_realigns_caret_after_zwj_join'
open_file invalid.txt
keys End Left BackSpace ctrl+s
python3 - "$WORK/invalid.txt" <<'PY'
import pathlib,sys,time
p=pathlib.Path(sys.argv[1]);deadline=time.monotonic()+5
while p.read_bytes()!=b'A\xffZ':
 assert time.monotonic()<deadline,p.read_bytes()
 time.sleep(.02)
PY
keys BackSpace ctrl+s
check_file invalid.txt 'AZ'
echo 'ok   grapheme_invalid_utf8_bytes_remain_individually_editable'
keys ctrl+q
wait "$LIVE_PID"
LIVE_PID=''
