#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Пример Notes: настоящий файловый API, буферы, конфликты и жизненный цикл задач.
set -euo pipefail
if [[ -z "${B3ED_E2E_IN_XVFB:-}" ]]; then
    export B3ED_E2E_IN_XVFB=1
    exec xvfb-run -a -s '-screen 0 1600x1000x24' bash "$0" "$@"
fi
unset WAYLAND_DISPLAY
export SDL_VIDEO_DRIVER=x11
B3ED=${1:-build/debug/src/app/b3ed}
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
WORK=$(mktemp -d)
LIVE_PID=''
LOG=''
cleanup() {
    local code=$?
    if [[ $code -ne 0 && -f "$LOG" ]]; then cat "$LOG"; fi
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then
        kill -TERM "$LIVE_PID" || true
        wait "$LIVE_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
CFG="$XDG_CONFIG_HOME/b3ed"
mkdir -p "$CFG/plugins"
keys() { python3 "$HERE/xkeys.py" "$@"; }
wait_log() {
    python3 - "$LOG" "$1" "${2:-1}" <<'PY'
from pathlib import Path
import sys,time
p=Path(sys.argv[1]);deadline=time.monotonic()+8
while p.read_text().count(sys.argv[2])<int(sys.argv[3]):
    assert time.monotonic()<deadline,sys.argv[2]
    time.sleep(0.02)
PY
}
expect() {
    python3 - "$WORK/$1" "$2" <<'PY'
from pathlib import Path
import sys
actual=Path(sys.argv[1]).read_text()
assert actual==sys.argv[2],(actual,sys.argv[2])
PY
}
install() {
    rm -rf "$CFG/plugins/notes"
    cp -r "$ROOT/examples/plugins/notes" "$CFG/plugins/notes"
    python3 - "$CFG" "$WORK" "$1" <<'PY'
from pathlib import Path
import json,sys
cfg=Path(sys.argv[1]);base=Path(sys.argv[2]);name=sys.argv[3]
(cfg/'settings.json').write_text(json.dumps({
    'hot_exit':False,'caret_blink':False,'git':False,'lsp':False,'auto_complete':False,
    'plugin_settings':{'notes':{'path':str(base/'note é.txt')}}}))
bindings=[('f4','plugins.reload',{}),('f5','app.save_all',{}),
          ('f6','plugin.notes.load',{}),('f7','plugin.notes.create',{}),
          ('f8','plugin.notes.save',{}),('f9','plugin.notes.load',{'path':'missing','base':str(base)}),
          ('f10','plugin.notes.load',{'path':'second.txt','base':str(base)}),
          ('f11','plugin.notes.probe',{}),('ctrl+alt+c','plugins.cancel_tasks',{}),
          ('ctrl+alt+d','app.reload_config',{})]
(cfg/'keybindings.json').write_text(json.dumps([
    {'keys':[key],'command':command,'args':args} for key,command,args in bindings]))
if name in {'notes_load_focus','notes_save_focus','notes_edit_cancels','notes_close_cancels',
            'notes_cancel_retry','notes_reload_cancels','notes_disable_cancels','notes_quit_cancels'}:
    # Только в этих сценариях ставим управляемую паузу перед настоящим файловым API.
    # Код примера остаётся тем же; probe подтверждает достижение точки ожидания.
    manifest=cfg/'plugins/notes/plugin.json';m=json.loads(manifest.read_text())
    m['commands'].append({'name':'probe','title':'Probe'})
    manifest.write_text(json.dumps(m))
    script=cfg/'plugins/notes/main.lua'
    script.write_text(script.read_text()+'''
local waiting = 0
for _, name in ipairs({"read_text_file", "create_text_file", "replace_text_file"}) do
    local operation = api[name]
    api[name] = function(options)
        waiting = waiting + 1
        api.task_sleep(1200)
        return operation(options)
    end
end
api.register_command("probe", function() api.log("waiting|" .. waiting) end)
''')
PY
}
wait_pending() {
    local count=$1
    for _ in {1..40}; do
        keys F11 sleep:0.03
        if rg -q "waiting\|$count" "$LOG"; then return; fi
    done
    echo 'FAIL: note task did not reach its wait'; return 1
}
check() {
    local name=$1
    if [[ -n "${B3ED_E2E_FILTER:-}" && "$name" != *"$B3ED_E2E_FILTER"* ]]; then return; fi
    install "$name"
    LOG="$WORK/$name.log"
    printf 'draft\n' > "$WORK/a.txt"
    printf 'other\n' > "$WORK/b.txt"
    printf 'Заметка é🙂\n' > "$WORK/note é.txt"
    printf 'second\n' > "$WORK/second.txt"
    if [[ "$name" == notes_create_save_roundtrip || "$name" == notes_edit_cancels ||
          "$name" == notes_close_cancels || "$name" == notes_cancel_retry ||
          "$name" == notes_reload_cancels || "$name" == notes_disable_cancels ||
          "$name" == notes_quit_cancels ]]; then rm "$WORK/note é.txt"; fi
    "$B3ED" --no-session "$WORK/b.txt" "$WORK/a.txt" > "$LOG" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    case "$name" in
        notes_create_save_roundtrip)
            keys F7; wait_log 'notes: Note created'
            expect 'note é.txt' $'draft\n'
            keys ctrl+End text:X F8; wait_log 'notes: Note saved'
            expect 'note é.txt' $'draft\nX'
            keys ctrl+End text:Y F8; wait_log 'notes: Note saved' 2
            expect 'note é.txt' $'draft\nXY'
            ;;
        notes_load_undo_redo)
            keys F6; wait_log 'notes: Note loaded'
            keys F5 sleep:0.2; expect a.txt $'Заметка é🙂\n'
            keys ctrl+z F5 sleep:0.2; expect a.txt $'draft\n'
            keys ctrl+shift+z F5 sleep:0.2; expect a.txt $'Заметка é🙂\n'
            ;;
        notes_external_conflict)
            keys F6; wait_log 'notes: Note loaded'
            keys ctrl+End text:X
            python3 - "$WORK/note é.txt" <<'PY'
from pathlib import Path
import os,sys
p=Path(sys.argv[1]);stamp=p.stat();p.write_text('Внешняя é🙂\n')
os.utime(p,ns=(stamp.st_atime_ns,stamp.st_mtime_ns))
PY
            keys F8; wait_log 'notes: Note save failed (conflict)'
            expect 'note é.txt' $'Внешняя é🙂\n'
            keys F5 sleep:0.2; expect a.txt $'Заметка é🙂\nX'
            # Явная загрузка разрешает конфликт; Undo возвращает локальные правки.
            keys F6; wait_log 'notes: Note loaded' 2
            keys ctrl+z F8; wait_log 'notes: Note saved'
            expect 'note é.txt' $'Заметка é🙂\nX'
            ;;
        notes_create_exists)
            keys F7; wait_log 'notes: Note create failed (exists)'
            keys F8; wait_log 'notes: Load or create a note in this buffer before saving'
            expect 'note é.txt' $'Заметка é🙂\n'
            ;;
        notes_failed_load_preserves_binding)
            keys F6; wait_log 'notes: Note loaded'
            keys F9; wait_log 'notes: Note load failed (io)'
            keys ctrl+End text:X F8; wait_log 'notes: Note saved'
            expect 'note é.txt' $'Заметка é🙂\nX'
            ;;
        notes_deleted_save)
            keys F6; wait_log 'notes: Note loaded'
            rm "$WORK/note é.txt"
            keys ctrl+End text:X F8; wait_log 'notes: Note save failed ('
            [[ ! -e "$WORK/note é.txt" ]]
            ;;
        notes_buffer_ownership)
            keys F6; wait_log 'notes: Note loaded'
            keys ctrl+Tab F8; wait_log 'notes: Load or create a note in this buffer before saving'
            keys F10; wait_log 'notes: Note loaded' 2
            keys ctrl+End text:B F8; wait_log 'notes: Note saved'
            keys ctrl+Tab ctrl+End text:A F8; wait_log 'notes: Note saved' 2
            expect 'note é.txt' $'Заметка é🙂\nA'
            expect second.txt $'second\nB'
            ;;
        notes_reload_requires_load)
            keys F6; wait_log 'notes: Note loaded'
            keys ctrl+End text:X F4 sleep:0.3 F8
            wait_log 'notes: Load or create a note in this buffer before saving'
            keys F5 sleep:0.2; expect a.txt $'Заметка é🙂\nX'
            expect 'note é.txt' $'Заметка é🙂\n'
            ;;
        notes_load_focus)
            keys F6; wait_pending 1
            keys ctrl+Tab ctrl+End text:P
            wait_log 'notes: Note loaded'
            keys F5 sleep:0.2
            expect a.txt $'Заметка é🙂\n'
            expect b.txt $'other\nP'
            ;;
        notes_save_focus)
            keys F6; wait_log 'notes: Note loaded'
            keys ctrl+End text:X F8; wait_pending 2
            keys ctrl+Tab ctrl+End text:P
            wait_log 'notes: Note saved'
            keys F5 sleep:0.2
            expect 'note é.txt' $'Заметка é🙂\nX'
            expect b.txt $'other\nP'
            ;;
        notes_edit_cancels|notes_close_cancels|notes_cancel_retry|notes_reload_cancels|notes_disable_cancels|notes_quit_cancels)
            keys F7; wait_pending 1
            case "$name" in
                notes_edit_cancels) keys ctrl+End text:X ;;
                notes_close_cancels) keys ctrl+w ;;
                notes_cancel_retry) keys ctrl+alt+c ;;
                notes_reload_cancels) keys F4 ;;
                notes_disable_cancels)
                    python3 - "$CFG/settings.json" <<'PY'
from pathlib import Path
import json,sys
p=Path(sys.argv[1]);settings=json.loads(p.read_text());settings['disabled_plugins']=['notes']
p.write_text(json.dumps(settings))
PY
                    keys ctrl+alt+d
                    ;;
                notes_quit_cancels) keys ctrl+q ;;
            esac
            keys sleep:1.5
            [[ ! -e "$WORK/note é.txt" ]]
            if rg -q 'notes: Note created' "$LOG"; then echo 'FAIL: cancelled note created'; return 1; fi
            if [[ "$name" == notes_cancel_retry ]]; then
                keys F7; wait_log 'notes: Note created'
                expect 'note é.txt' $'draft\n'
            fi
            ;;
    esac
    if [[ "$name" != notes_quit_cancels ]]; then keys F5 sleep:0.3 ctrl+q; fi
    for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then echo "FAIL $name: did not quit"; return 1; fi
    wait "$LIVE_PID"
    LIVE_PID=''
    if rg -q 'Sanitizer|runtime error:|exceeded its time limit|task failed:' "$LOG"; then cat "$LOG"; return 1; fi
    echo "ok   $name"
}
for name in notes_create_save_roundtrip notes_load_undo_redo notes_external_conflict notes_create_exists \
            notes_failed_load_preserves_binding notes_deleted_save notes_buffer_ownership notes_reload_requires_load \
            notes_load_focus notes_save_focus notes_edit_cancels notes_close_cancels notes_cancel_retry \
            notes_reload_cancels notes_disable_cancels notes_quit_cancels; do
    check "$name"
done
