#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Файловый I/O Lua-задач: UTF-8, создание/замена, конфликты, исходный документ и отмена.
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
mkdir -p "$CFG/plugins/files"
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false}
JSON
cat > "$CFG/plugins/files/plugin.json" <<'JSON'
{"api_version":1,"id":"files","name":"Files","entry":"main.lua","commands":[
 {"name":"read","title":"Read"},{"name":"write","title":"Write"},{"name":"probe","title":"Probe"}]}
JSON
python3 - "$WORK" "$CFG/plugins/files/main.lua" <<'PY'
import json,sys
from pathlib import Path
Path(sys.argv[2]).write_text('local base='+json.dumps(sys.argv[1])+'''\n
local api=require('b3ed')
local n=0
local writes=0
local write_ready=false
api.register_command('read',function(ctx,args)
    api.start_task({id='read'},function(original)
        n=n+1
        if args.delay then api.task_sleep(1200) end
        local path=args.file or 'import é.txt'
        local options={path=path,base=base,max_bytes=args.limit or 65536}
        local result=api.read_text_file(options)
        if args.twice then result=api.read_text_file(options) end
        return result
    end,function(original,result)
        if not result.ok then api.log('work_error|'..result.error);return end
        if not result.value.ok then api.log('io_error|'..result.value.error.code);return end
        api.edit({{start=0,finish=#original.text,text=result.value.text}})
        api.log('imported|'..original.buffer)
    end)
end)
api.register_command('write',function(ctx,args)
    write_ready=false
    api.start_task({id='write'},function(original)
        writes=writes+1
        local serial=writes
        local options={path='export é.txt',base=base,text=original.text}
        if args.replace then
            local before=api.read_text_file({path=options.path,base=base})
            if not before.ok then return {serial=serial,result=before} end
            options.expected_text=args.expected or before.text
        end
        write_ready=true
        if args.delay then api.task_sleep(1200) end
        local result
        if args.replace then result=api.replace_text_file(options)
        else result=api.create_text_file(options) end
        return {serial=serial,result=result}
    end,function(original,answer)
        if not answer.ok then api.log('work_error|'..answer.error);return end
        local value=answer.value
        if value.result.ok then api.log('written|'..value.serial..'|'..value.result.publication)
        else api.log('write_error|'..value.serial..'|'..value.result.error.code) end
    end)
end)
api.register_command('probe',function()
    api.log('alive|'..n)
    api.log('write_state|'..writes..'|'..tostring(write_ready))
end)
''')
PY
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"plugins.reload"},{"keys":["f5"],"command":"app.save_all"},
 {"keys":["f6"],"command":"plugin.files.read"},{"keys":["f7"],"command":"plugin.files.probe"},
 {"keys":["f8"],"command":"plugin.files.read","args":{"delay":true}},
 {"keys":["f9"],"command":"plugin.files.read","args":{"twice":true}},
 {"keys":["f10"],"command":"plugin.files.read","args":{"file":"missing"}},
 {"keys":["f11"],"command":"plugin.files.read","args":{"file":"invalid.txt"}},
 {"keys":["f12"],"command":"plugin.files.read","args":{"limit":1}},
 {"keys":["ctrl+alt+c"],"command":"plugins.cancel_tasks"},
 {"keys":["ctrl+alt+w"],"command":"plugin.files.write"},
 {"keys":["ctrl+alt+r"],"command":"plugin.files.write","args":{"replace":true}},
 {"keys":["ctrl+alt+e"],"command":"plugin.files.write","args":{"replace":true,"expected":"stale"}},
 {"keys":["ctrl+alt+d"],"command":"plugin.files.write","args":{"delay":true}},
 {"keys":["ctrl+alt+f"],"command":"plugin.files.write","args":{"replace":true,"delay":true}}]
JSON
keys() { python3 "$HERE/xkeys.py" "$@"; }
wait_log() {
    python3 - "$LOG" "$1" <<'PY'
from pathlib import Path
import sys,time
p=Path(sys.argv[1]);deadline=time.monotonic()+8
while sys.argv[2] not in p.read_text():
    assert time.monotonic()<deadline,sys.argv[2]
    time.sleep(0.02)
PY
}
wait_write_ready() {
    for _ in {1..50}; do
        keys F7 sleep:0.05
        if rg -q 'write_state\|1\|true' "$LOG"; then return; fi
    done
    echo 'FAIL: write did not reach its cancellable wait'; return 1
}
expect() {
    python3 - "$WORK/$1.txt" "$2" <<'PY'
from pathlib import Path
import sys
actual=Path(sys.argv[1]).read_text()
assert actual==sys.argv[2],(actual,sys.argv[2])
PY
}
check() {
    local name=$1
    if [[ -n "${B3ED_E2E_FILTER:-}" && "$name" != *"$B3ED_E2E_FILTER"* ]]; then return; fi
    LOG="$WORK/$name.log"
    printf 'base\n' > "$WORK/a.txt"
    printf 'other\n' > "$WORK/b.txt"
    printf 'Привет é🙂\n' > "$WORK/import é.txt"
    printf '\xff' > "$WORK/invalid.txt"
    rm -f "$WORK/export é.txt"
    "$B3ED" --no-session "$WORK/b.txt" "$WORK/a.txt" > "$LOG" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    case "$name" in
        files_import_and_undo)
            keys F6
            wait_log 'files: imported|'
            keys F5 sleep:0.2
            expect a $'Привет é🙂\n'
            keys ctrl+z F5 sleep:0.2
            expect a $'base\n'
            ;;
        files_original_document_and_focus)
            keys F8 ctrl+Tab ctrl+End text:P
            wait_log 'files: imported|'
            keys F5 sleep:0.2
            expect a $'Привет é🙂\n'
            expect b $'other\nP'
            ;;
        files_multiple_reads)
            keys F9
            wait_log 'files: imported|'
            keys F5 sleep:0.2
            expect a $'Привет é🙂\n'
            ;;
        files_errors_preserve_host)
            keys F10
            wait_log 'io_error|io'
            keys F11
            wait_log 'io_error|invalid_utf8'
            keys F12
            wait_log 'io_error|too_large'
            keys F7
            wait_log 'alive|3'
            keys F6
            wait_log 'files: imported|'
            keys F5 sleep:0.2
            expect a $'Привет é🙂\n'
            ;;
        files_edit_cancels)
            keys F8 ctrl+End text:X F5 sleep:1.5 F7
            wait_log 'alive|'
            expect a $'base\nX'
            ;;
        files_close_cancels)
            keys F8 ctrl+w sleep:1.5 F7
            wait_log 'alive|'
            expect a $'base\n'
            expect b $'other\n'
            ;;
        files_cancel_all)
            keys F8 ctrl+alt+c sleep:1.5 F7
            wait_log 'alive|'
            expect a $'base\n'
            ;;
        files_reload)
            keys F8 F4 sleep:1.5 F7
            wait_log 'alive|0'
            expect a $'base\n'
            ;;
        writes_create_replace_errors)
            keys ctrl+alt+w
            wait_log 'written|1|complete'
            expect 'export é' $'base\n'
            keys ctrl+alt+w
            wait_log 'write_error|2|exists'
            keys ctrl+alt+e
            wait_log 'write_error|3|conflict'
            keys ctrl+alt+r
            wait_log 'written|4|complete'
            expect 'export é' $'base\n'
            expect a $'base\n'
            ;;
        writes_original_document_and_focus)
            keys ctrl+alt+d ctrl+Tab ctrl+End text:P
            wait_log 'written|1|complete'
            keys F5 sleep:0.2
            expect 'export é' $'base\n'
            expect a $'base\n'
            expect b $'other\nP'
            ;;
        writes_external_conflict)
            printf 'old\n' > "$WORK/export é.txt"
            keys ctrl+alt+f
            wait_write_ready
            python3 - "$WORK/export é.txt" <<'PY'
from pathlib import Path
import os,sys
p=Path(sys.argv[1]); stamp=p.stat(); p.write_text('external\n')
os.utime(p,ns=(stamp.st_atime_ns,stamp.st_mtime_ns))
PY
            wait_log 'write_error|1|conflict'
            expect 'export é' $'external\n'
            ;;
        writes_edit_cancels|writes_close_cancels|writes_cancel_all|writes_reload)
            keys ctrl+alt+d
            wait_write_ready
            case "$name" in
                writes_edit_cancels) keys ctrl+End text:X F5 ;;
                writes_close_cancels) keys ctrl+w ;;
                writes_cancel_all) keys ctrl+alt+c ;;
                writes_reload) keys F4 ;;
            esac
            keys sleep:1.5 F7
            wait_log 'alive|'
            if [[ -e "$WORK/export é.txt" ]] || rg -q 'files: written\|' "$LOG"; then
                echo "FAIL $name: cancelled write was published"; return 1
            fi
            ;;
    esac
    if [[ "$name" == files_edit_cancels || "$name" == files_close_cancels || "$name" == files_cancel_all || "$name" == files_reload ]]; then
        if rg -q 'files: imported\|' "$LOG"; then echo "FAIL $name: stale read applied"; return 1; fi
    fi
    keys ctrl+q
    for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then echo "FAIL $name: did not quit"; return 1; fi
    wait "$LIVE_PID"
    LIVE_PID=''
    if rg -q 'Sanitizer|runtime error:|exceeded its time limit|work_error\|' "$LOG"; then cat "$LOG"; return 1; fi
    echo "ok   $name"
}
for name in files_import_and_undo files_original_document_and_focus files_multiple_reads files_errors_preserve_host \
            files_edit_cancels files_close_cancels files_cancel_all files_reload \
            writes_create_replace_errors writes_original_document_and_focus writes_external_conflict \
            writes_edit_cancels writes_close_cancels writes_cancel_all writes_reload; do
    check "$name"
done
