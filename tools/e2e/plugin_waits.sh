#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Отменяемое ожидание Lua: watchdog, ввод, соседние плагины, простой и жизненный цикл.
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
mkdir -p "$CFG/plugins/waits" "$CFG/plugins/other"
settings() {
    printf '{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,"disabled_plugins":%s}\n' "$1" > "$CFG/settings.json"
}
cat > "$CFG/plugins/waits/plugin.json" <<'JSON'
{"api_version":1,"id":"waits","name":"Waits","entry":"main.lua","commands":[
 {"name":"short","title":"Short"},{"name":"long","title":"Long"},
 {"name":"probe","title":"Probe"},{"name":"cancel","title":"Cancel"}]}
JSON
cat > "$CFG/plugins/waits/main.lua" <<'LUA'
local api=require('b3ed')
local phase=0
local function run(ctx,delay)
    api.start_task({id='wait'},function(original)
        phase=1;api.task_sleep(delay);phase=2
        return #original.text
    end,function(original,result)
        assert(result.ok and result.value==#original.text)
        api.edit({{start=0,finish=0,text='AWAKE:'}})
        api.log('awake|'..original.buffer)
    end)
end
api.register_command('short',function(ctx) run(ctx,1200) end)
api.register_command('long',function(ctx) run(ctx,20000) end)
api.register_command('probe',function() api.log('phase|'..phase) end)
api.register_command('cancel',function() api.cancel_task('wait');api.log('cancelled') end)
LUA
cat > "$CFG/plugins/other/plugin.json" <<'JSON'
{"api_version":1,"id":"other","name":"Other","entry":"main.lua","commands":[{"name":"probe","title":"Probe"}]}
JSON
cat > "$CFG/plugins/other/main.lua" <<'LUA'
b3ed.register_command('probe',function() b3ed.log('other_alive') end)
LUA
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"app.reload_config"},{"keys":["f5"],"command":"app.save_all"},
 {"keys":["f6"],"command":"plugin.waits.short"},{"keys":["f7"],"command":"plugin.waits.probe"},
 {"keys":["f8"],"command":"plugin.waits.cancel"},{"keys":["f9"],"command":"plugins.cancel_tasks"},
 {"keys":["f10"],"command":"plugin.waits.long"},{"keys":["f12"],"command":"plugins.reload"},
 {"keys":["ctrl+alt+o"],"command":"plugin.other.probe"}]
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
expect_file() {
    python3 - "$WORK/$1.txt" "$2" <<'PY'
from pathlib import Path
import sys
actual=Path(sys.argv[1]).read_text()
assert actual==sys.argv[2],(actual,sys.argv[2])
PY
}
sleeping() {
    keys F10
    for _ in {1..20}; do
        keys F7 sleep:0.05
        if rg -q 'waits: phase\|1' "$LOG"; then return; fi
    done
    echo 'FAIL task never suspended'; return 1
}
check() {
    local name=$1
    if [[ -n "${B3ED_E2E_FILTER:-}" && "$name" != *"$B3ED_E2E_FILTER"* ]]; then return; fi
    LOG="$WORK/$name.log"
    settings '[]'
    printf 'base\n' > "$WORK/a.txt"
    printf 'other\n' > "$WORK/b.txt"
    "$B3ED" --no-session "$WORK/b.txt" "$WORK/a.txt" > "$LOG" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    case "$name" in
        waits_watchdog_and_undo)
            keys F6
            wait_log 'waits: awake|'
            keys F5 sleep:0.2
            expect_file a $'AWAKE:base\n'
            keys ctrl+z F5 sleep:0.2
            expect_file a $'base\n'
            ;;
        waits_original_context_and_input)
            keys F6 ctrl+Tab ctrl+End text:P
            wait_log 'waits: awake|'
            keys F5 sleep:0.2
            expect_file a $'AWAKE:base\n'
            expect_file b $'other\nP'
            ;;
        waits_commands_and_edit_cancel)
            sleeping
            keys ctrl+alt+o ctrl+End text:X F5 sleep:0.2
            wait_log 'other_alive'
            expect_file a $'base\nX'
            ;;
        waits_explicit_cancel|waits_cancel_all)
            sleeping
            if [[ "$name" == waits_explicit_cancel ]]; then keys F8; else keys F9; fi
            keys F6
            wait_log 'waits: awake|'
            keys F5 sleep:0.2
            expect_file a $'AWAKE:base\n'
            ;;
        waits_close_document)
            sleeping
            keys ctrl+w F7 sleep:0.2 ctrl+End text:P F5 sleep:0.2
            expect_file a $'base\n'
            expect_file b $'other\nP'
            ;;
        waits_reload)
            sleeping
            keys F12 sleep:0.5 F7
            wait_log 'waits: phase|0'
            ;;
        waits_disable)
            sleeping
            settings '["waits"]'
            keys F4 sleep:0.5 ctrl+alt+o
            wait_log 'other_alive'
            settings '[]'
            keys F4 sleep:0.5 F7
            wait_log 'waits: phase|0'
            ;;
        waits_idle_and_shutdown)
            sleeping
            python3 - "$LIVE_PID" <<'PY'
from pathlib import Path
import sys,time
root=Path('/proc')/sys.argv[1]
children=(root/'task'/sys.argv[1]/'children').read_text().split()
def ticks(pid):
    fields=(Path('/proc')/pid/'stat').read_text().rsplit(')',1)[1].split()
    return int(fields[11])+int(fields[12])
pids=[sys.argv[1],*children];before=sum(map(ticks,pids))
time.sleep(0.8)
assert sum(map(ticks,pids))-before<=4,'Waiting tasks busy-loop in editor or host'
PY
            ;;
    esac
    if [[ "$name" != waits_watchdog_and_undo && "$name" != waits_original_context_and_input && "$name" != waits_explicit_cancel && "$name" != waits_cancel_all ]]; then
        if rg -q 'waits: awake\|' "$LOG"; then echo "FAIL $name: stale completion"; return 1; fi
    fi
    keys ctrl+q
    for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then echo "FAIL $name: shutdown waited for a timer"; return 1; fi
    wait "$LIVE_PID"
    LIVE_PID=''
    if rg -q 'Sanitizer|runtime error:|exceeded its time limit' "$LOG"; then cat "$LOG"; return 1; fi
    echo "ok   $name"
}
for name in waits_watchdog_and_undo waits_original_context_and_input waits_commands_and_edit_cancel \
            waits_explicit_cancel waits_cancel_all waits_close_document waits_reload waits_disable waits_idle_and_shutdown; do
    check "$name"
done
