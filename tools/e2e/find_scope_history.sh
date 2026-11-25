#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Области поиска, Undo и история: реальные поля, черновики, флаги и перезапуск сессии.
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
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then kill -TERM "$LIVE_PID" || true; wait "$LIVE_PID" 2>/dev/null || true; fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
mkdir -p "$XDG_CONFIG_HOME/b3ed" "$WORK/project"
cat > "$XDG_CONFIG_HOME/b3ed/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"plugins":false,"lsp":false,"git":false,"auto_complete":false,"file_dialogs":"builtin"}
JSON
cat > "$XDG_CONFIG_HOME/b3ed/keybindings.json" <<'JSON'
[{"keys":["f5"],"command":"find.clear_history"},{"keys":["f4"],"command":"app.open_folder"}]
JSON
python3 - "$WORK/project" <<'PY'
from pathlib import Path
import sys
p=Path(sys.argv[1])
for name,text in {'scope.txt':'foo OUT\nfoo foo\nfoo OUT\n','multi.txt':'one gap one gap one',
 'button.txt':'foo OUT\nfoo foo\nfoo OUT\n','empty.txt':'foo OUT\nfoo foo\nfoo OUT\n',
 'rewrite.txt':'foo OUT\nfoo foo\nfoo OUT\n','other.txt':'foo foo',
 'wrap.txt':'foo\nIN foo\nfoo\n', 'context.txt':'xfooX foo\n',
 'history.txt':'cat dog CAT\n','replace.txt':'a a\n','persist.txt':'cat dog CAT\n','restore.txt':'a a\n'}.items(): (p/name).write_text(text)
PY
keys() { python3 "$HERE/xkeys.py" "$@"; }
open_file() { keys ctrl+p "text:$1" sleep:0.2 Return sleep:0.3; }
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
select_middle() { keys ctrl+Home Down Home shift+End; }
quit_editor() { keys ctrl+q; wait "$LIVE_PID"; LIVE_PID=''; if rg -q 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi; }
"$B3ED" "$WORK/project" "$WORK/project/scope.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
select_middle
keys ctrl+alt+f text:foo ctrl+h Tab text:X ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file scope.txt $'foo OUT\nX X\nfoo OUT\n'
keys ctrl+z ctrl+s
check_file scope.txt $'foo OUT\nfoo foo\nfoo OUT\n'
keys ctrl+h Tab text:LONG ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file scope.txt $'foo OUT\nLONG LONG\nfoo OUT\n'
keys ctrl+z ctrl+s ctrl+f alt+Return text:BAR ctrl+s
check_file scope.txt $'foo OUT\nBAR BAR\nfoo OUT\n'
echo 'ok   find_scope_replace_all_undo_and_selections'
open_file multi.txt
keys ctrl+Home shift+Right shift+Right shift+Right ctrl+d ctrl+alt+f text:one ctrl+h Tab text:X ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file multi.txt 'X gap X gap one'
echo 'ok   find_scope_disjoint_regions'
open_file wrap.txt
keys ctrl+f alt+s Escape
select_middle
keys ctrl+alt+f text:foo Return F3 Escape text:X ctrl+s
check_file wrap.txt $'foo\nIN X\nfoo\n'
echo 'ok   find_scope_navigation_wraps_within_region'
open_file button.txt
keys ctrl+f alt+s Escape
select_middle
keys ctrl+f text:foo alt+s ctrl+h Tab text:X ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file button.txt $'foo OUT\nX X\nfoo OUT\n'
echo 'ok   find_scope_toggle_uses_initial_selection'
open_file empty.txt
select_middle
keys ctrl+alt+f text:foo Escape
select_middle
keys BackSpace ctrl+h Tab text:X ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file empty.txt $'foo OUT\n\nfoo OUT\n'
keys ctrl+z ctrl+s ctrl+h Tab text:X ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file empty.txt $'foo OUT\nX X\nfoo OUT\n'
echo 'ok   find_scope_empty_does_not_expand_and_undo_restores_it'
open_file rewrite.txt
select_middle
keys ctrl+alt+f text:foo Escape ctrl+a text:foo ctrl+h Tab text:X ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file rewrite.txt 'foo'
open_file other.txt
keys ctrl+h text:foo Tab text:X ctrl+alt+Return sleep:0.3 ctrl+s
check_file other.txt 'foo foo'
keys alt+s ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file other.txt 'X X'
echo 'ok   find_scope_rewrite_and_buffer_switch_stay_restricted'
open_file context.txt
keys ctrl+Home Right shift+Right shift+Right shift+Right ctrl+alt+f 'text:foo(?=(X))' alt+r ctrl+h Tab 'text:$1' ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file context.txt $'xXX foo\n'
keys ctrl+f alt+s alt+r Escape
echo 'ok   find_scope_regex_sees_context_outside_region'
open_file history.txt
keys F5 ctrl+f text:cat Return Escape ctrl+f ctrl+a text:dog alt+c Return Escape
keys ctrl+f ctrl+a text:draft alt+Up alt+Down ctrl+c Escape ctrl+End ctrl+v ctrl+s
check_file history.txt $'cat dog CAT\ndraft'
keys ctrl+z ctrl+s ctrl+f ctrl+a text:new alt+Up alt+Up alt+Up alt+Return text:X ctrl+s
check_file history.txt $'X dog X\n'
echo 'ok   find_history_restores_draft_and_query_flags'
open_file replace.txt
keys ctrl+h text:a Tab text:LONG ctrl+alt+Return sleep:0.3 ctrl+s Escape ctrl+z ctrl+s
check_file replace.txt $'a a\n'
keys ctrl+h Tab text:DRAFT alt+Up alt+Down ctrl+c Escape ctrl+End ctrl+v ctrl+s
check_file replace.txt $'a a\nDRAFT'
keys ctrl+z ctrl+s ctrl+h Tab BackSpace ctrl+alt+Return sleep:0.3 ctrl+s Escape ctrl+z ctrl+s
check_file replace.txt $'a a\n'
keys ctrl+h Tab text:BAD alt+Up ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file replace.txt $' \n'
echo 'ok   find_history_replacement_draft_and_empty_value'
keys ctrl+shift+f text:cat Tab 'text:*.txt' Return sleep:0.7
keys ctrl+shift+f Tab text:DRAFT alt+Up alt+Down ctrl+c Escape
open_file history.txt
keys ctrl+End ctrl+v ctrl+s
check_file history.txt $'X dog X\nDRAFT'
echo 'ok   find_history_where_field_has_independent_draft'
mkdir -p "$WORK/second"
printf 'second\n' > "$WORK/second/second.txt"
keys F4 ctrl+a "text:$WORK/second/" Return sleep:0.5
open_file second.txt
keys ctrl+f ctrl+a text:DRAFTB alt+Up ctrl+a ctrl+c Escape ctrl+End ctrl+v ctrl+s
python3 - "$WORK/second/second.txt" <<'PYSECOND'
from pathlib import Path
import sys
actual=Path(sys.argv[1]).read_text()
assert actual=='second\nDRAFTB',repr(actual)
PYSECOND
keys F4 ctrl+a "text:$WORK/project/" Return sleep:0.6
echo 'ok   find_history_isolated_when_switching_folders'
open_file persist.txt
keys ctrl+f ctrl+a text:dog
quit_editor
"$B3ED" "$WORK/project" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
open_file persist.txt
keys ctrl+Home ctrl+f alt+Up sleep:0.3 Escape text:PERSIST ctrl+s
check_file persist.txt $'cat PERSIST CAT\n'
open_file restore.txt
keys ctrl+h text:a Tab text:BAD alt+Up ctrl+alt+Return sleep:0.3 ctrl+s Escape
check_file restore.txt $' \n'
echo 'ok   find_history_survives_session_restart'
keys ctrl+f F5 Escape
quit_editor
python3 - "$XDG_STATE_HOME" "$WORK/project" <<'PY'
from pathlib import Path
import json,sys
sessions=list(Path(sys.argv[1]).rglob('session.json')); assert sessions
found=False
for p in sessions:
 data=json.loads(p.read_text())
 if data.get('folder')!=sys.argv[2]: continue
 found=True;h=data.get('search_history',{})
 assert all(not h.get(key) for key in ('queries','replacements','locations')),h
assert found
PY
echo 'ok   find_history_clear_is_persistent'
