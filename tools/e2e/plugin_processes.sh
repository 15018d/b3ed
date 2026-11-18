#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Процессы Lua: argv/stdin/окружение, отдельные потоки вывода, отмена дерева и фокус.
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
mkdir -p "$CFG/plugins/proc" "$CFG/plugins/other"
settings() {
    printf '{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,"disabled_plugins":%s}\n' "$1" > "$CFG/settings.json"
}
cat > "$CFG/plugins/proc/plugin.json" <<'JSON'
{"api_version":1,"id":"proc","name":"Process","entry":"main.lua","commands":[
 {"name":"run","title":"Run"},{"name":"probe","title":"Probe"},{"name":"cancel","title":"Cancel"}]}
JSON
cat > "$CFG/plugins/other/plugin.json" <<'JSON'
{"api_version":1,"id":"other","name":"Other","entry":"main.lua","commands":[{"name":"test","title":"Test"}]}
JSON
cat > "$CFG/plugins/other/main.lua" <<'LUA'
b3ed.register_command('test',function() b3ed.log('other_alive') end)
LUA
cat > "$WORK/process é driver.py" <<'PY'
import os,subprocess,sys,time
from pathlib import Path
mode=sys.argv[1]
assert sys.argv[2]=='$HOME ; "quote"'
source=sys.stdin.buffer.read()
if mode in ('wait','hang'):
    child=subprocess.Popen([sys.executable,'-c','import time;time.sleep(30)'])
    Path('pids').write_text(str(os.getpid())+' '+str(child.pid))
    time.sleep(1.5 if mode=='wait' else 30)
if mode=='overflow':
    sys.stdout.buffer.write(b'x'*10000)
elif mode=='invalid':
    sys.stderr.buffer.write(b'\xff')
elif mode=='exit':
    sys.stdout.write('nonzero');sys.stderr.write('error');sys.exit(7)
else:
    sys.stdout.buffer.write(os.environ['B3ED_TAG'].encode()+b'\n'+source)
    sys.stderr.write('stderr')
PY
python3 - "$WORK" "$CFG/plugins/proc/main.lua" <<'PY'
import json,sys
from pathlib import Path
Path(sys.argv[2]).write_text('local base='+json.dumps(sys.argv[1])+'''\n
local api=require('b3ed')
local n=0
api.register_command('run',function(ctx,args)
    api.start_task({id='process'},function(original)
        n=n+1
        local serial=n
        local result=api.run_process({
            argv={'python3',base..'/process é driver.py',args.mode or 'echo','$HOME ; "quote"'},
            cwd=base,env={B3ED_TAG='Привет é🙂'},stdin=original.text,
            timeout_ms=args.timeout or 5000,max_output_bytes=args.limit or 65536,
        })
        return {serial=serial,result=result}
    end,function(original,answer)
        if not answer.ok then api.log('work_error|'..answer.error);return end
        local value=answer.value
        if not value.result.ok then api.log('io_error|'..value.serial..'|'..value.result.error.code);return end
        if value.result.exit_code~=0 then
            assert(value.result.stdout=='nonzero' and value.result.stderr=='error')
            api.log('exit|'..value.serial..'|'..value.result.exit_code);return
        end
        assert(value.result.stderr=='stderr')
        api.edit({{start=0,finish=#original.text,text=value.result.stdout}})
        api.log('done|'..value.serial..'|'..original.buffer)
    end)
end)
api.register_command('probe',function() api.log('alive|'..n) end)
api.register_command('cancel',function() api.cancel_task('process') end)
''')
PY
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"plugins.reload"},{"keys":["f5"],"command":"app.save_all"},
 {"keys":["f6"],"command":"plugin.proc.run"},{"keys":["f7"],"command":"plugin.proc.probe"},
 {"keys":["f8"],"command":"plugin.proc.run","args":{"mode":"wait"}},
 {"keys":["f9"],"command":"plugin.proc.run","args":{"mode":"exit"}},
 {"keys":["f10"],"command":"plugin.proc.run","args":{"mode":"hang","timeout":300}},
 {"keys":["f11"],"command":"plugin.proc.run","args":{"mode":"overflow","limit":64}},
 {"keys":["f12"],"command":"plugin.proc.run","args":{"mode":"invalid"}},
 {"keys":["ctrl+alt+h"],"command":"plugin.proc.run","args":{"mode":"hang","timeout":30000}},
 {"keys":["ctrl+alt+c"],"command":"plugins.cancel_tasks"},
 {"keys":["ctrl+alt+x"],"command":"plugin.proc.cancel"},
 {"keys":["ctrl+alt+o"],"command":"plugin.other.test"}]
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
wait_started() {
    python3 - "$WORK/pids" <<'PY'
from pathlib import Path
import sys,time
p=Path(sys.argv[1]);deadline=time.monotonic()+8
while not p.exists() or len(p.read_text().split())!=2:
    assert time.monotonic()<deadline,'Process did not start'
    time.sleep(0.02)
PY
}
expect() {
    python3 - "$WORK/$1.txt" "$2" <<'PY'
from pathlib import Path
import sys,time
p=Path(sys.argv[1]);expected=sys.argv[2];deadline=time.monotonic()+5
while True:
    actual=p.read_text()
    if actual==expected:break
    assert time.monotonic()<deadline,(actual,expected)
    time.sleep(0.02)
PY
}
expect_dead() {
    python3 - "$WORK/pids" <<'PY'
from pathlib import Path
import sys,time
p=Path(sys.argv[1])
if not p.exists():sys.exit(0)
pids=p.read_text().split()
def alive(pid):
    try:return (Path('/proc')/pid/'stat').read_text().rsplit(')',1)[1].split()[0]!='Z'
    except FileNotFoundError:return False
deadline=time.monotonic()+4
while any(map(alive,pids)):
    assert time.monotonic()<deadline,'Owned child processes survived cancellation/exit'
    time.sleep(0.02)
PY
}
check() {
    local name=$1
    if [[ -n "${B3ED_E2E_FILTER:-}" && "$name" != *"$B3ED_E2E_FILTER"* ]]; then return; fi
    LOG="$WORK/$name.log"
    settings '[]'
    rm -f "$WORK/pids"
    printf 'base\n' > "$WORK/a.txt"
    printf 'other\n' > "$WORK/b.txt"
    "$B3ED" --no-session "$WORK/b.txt" "$WORK/a.txt" > "$LOG" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    case "$name" in
        processes_output_and_undo)
            keys F6
            wait_log 'proc: done|1|'
            keys F5 sleep:0.2
            expect a $'Привет é🙂\nbase\n'
            keys ctrl+z F5 sleep:0.2
            expect a $'base\n'
            ;;
        processes_original_context_and_focus)
            keys F8
            wait_started
            keys ctrl+Tab ctrl+End text:P ctrl+alt+o
            wait_log 'other_alive'
            wait_log 'proc: done|1|'
            keys F5 sleep:0.2
            expect a $'Привет é🙂\nbase\n'
            expect b $'other\nP'
            expect_dead
            ;;
        processes_errors_preserve_host)
            keys F9
            wait_log 'exit|1|7'
            keys F10
            wait_log 'io_error|2|timeout'
            expect_dead
            keys F11
            wait_log 'io_error|3|too_large'
            keys F12
            wait_log 'io_error|4|invalid_utf8'
            keys F6
            wait_log 'proc: done|5|'
            keys F5 sleep:0.2
            expect a $'Привет é🙂\nbase\n'
            ;;
        *)
            keys ctrl+alt+h
            wait_started
            keys F7 ctrl+alt+o
            wait_log 'alive|1'
            wait_log 'other_alive'
            case "$name" in
                processes_edit_cancels) keys ctrl+End text:X F5 sleep:0.2; expect a $'base\nX' ;;
                processes_close_cancels) keys ctrl+w ;;
                processes_explicit_cancel) keys ctrl+alt+x ;;
                processes_cancel_all) keys ctrl+alt+c ;;
                processes_replace) keys F6; wait_log 'proc: done|2|'; keys F5 sleep:0.2; expect a $'Привет é🙂\nbase\n' ;;
                processes_reload) keys F4 sleep:0.5 F7; wait_log 'alive|0' ;;
                processes_disable)
                    settings '["proc"]'
                    keys F4 sleep:0.5 ctrl+alt+o
                    wait_log 'other_alive'
                    ;;
                processes_idle_and_shutdown)
                    python3 - "$LIVE_PID" <<'PY'
from pathlib import Path
import sys,time
pid=sys.argv[1];root=Path('/proc')/pid
children=set()
for task in (root/'task').iterdir():
    try:children.update((task/'children').read_text().split())
    except FileNotFoundError:pass
pids=[pid,*children]
def ticks(pid):
    fields=(Path('/proc')/pid/'stat').read_text().rsplit(')',1)[1].split()
    return int(fields[11])+int(fields[12])
before=sum(map(ticks,pids));time.sleep(0.8)
assert sum(map(ticks,pids))-before<=4,'Process wait busy-loops in editor or Lua host'
PY
                    ;;
            esac
            if [[ "$name" != processes_idle_and_shutdown ]]; then expect_dead; fi
            if rg -q 'proc: done\|1\|' "$LOG"; then echo "FAIL $name: stale completion applied"; return 1; fi
            ;;
    esac
    keys ctrl+q
    for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then echo "FAIL $name: shutdown waited for child process"; return 1; fi
    wait "$LIVE_PID"
    LIVE_PID=''
    expect_dead
    if rg -q 'Sanitizer|runtime error:|exceeded its time limit|work_error\|' "$LOG"; then cat "$LOG"; return 1; fi
    echo "ok   $name"
}
for name in processes_output_and_undo processes_original_context_and_focus processes_errors_preserve_host \
            processes_edit_cancels processes_close_cancels processes_explicit_cancel processes_cancel_all \
            processes_replace processes_reload processes_disable processes_idle_and_shutdown; do
    check "$name"
done
