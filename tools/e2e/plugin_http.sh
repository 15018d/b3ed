#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# HTTP Lua в настоящем окне: локальная сеть, ввод/Undo, фокус и отмена соединений.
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
SERVER_PID=''
LOG=''
cleanup() {
    local code=$?
    if [[ $code -ne 0 && -f "$LOG" ]]; then cat "$LOG"; fi
    for pid in "$LIVE_PID" "$SERVER_PID"; do
        if [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null; then kill -TERM "$pid" || true; wait "$pid" 2>/dev/null || true; fi
    done
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
CFG="$XDG_CONFIG_HOME/b3ed"
mkdir -p "$CFG/plugins/http"
python3 "$HERE/http_server.py" "$WORK/server" > "$WORK/server.json" 2> "$WORK/server.log" &
SERVER_PID=$!
python3 - "$WORK/server.json" <<'PY'
from pathlib import Path
import sys,time
p=Path(sys.argv[1]);deadline=time.monotonic()+10
while not p.read_text().strip():
    assert time.monotonic()<deadline,'HTTP fixture did not start'
    time.sleep(0.02)
PY
cat > "$CFG/plugins/http/plugin.json" <<'JSON'
{"api_version":1,"id":"http","name":"HTTP","entry":"main.lua","commands":[
 {"name":"run","title":"Run"},{"name":"probe","title":"Probe"}]}
JSON
python3 - "$CFG/plugins/http/main.lua" "$WORK/server.json" <<'PY'
from pathlib import Path
import json,sys
url=json.loads(Path(sys.argv[2]).read_text())['http']
Path(sys.argv[1]).write_text('local base='+json.dumps(url)+'''
local api=require('b3ed')
local n=0
api.register_command('run',function(ctx,args)
    api.start_task({id='request'},function(original)
        n=n+1
        return api.http_request({url=base..(args.path or '/slow'),method=args.method or 'GET',
            body=args.method and original.text or '',timeout_ms=5000,max_response_bytes=65536})
    end,function(original,answer)
        assert(answer.ok,answer.error)
        if not answer.value.ok then api.log('error|'..answer.value.error.code);return end
        api.edit({{start=0,finish=#original.text,text=answer.value.body}})
        api.log('done|'..answer.value.status)
    end)
end)
api.register_command('probe',function() api.log('alive|'..n) end)
''')
PY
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
wait_marker() {
    python3 - "$WORK/server/$1" <<'PY'
from pathlib import Path
import sys,time
p=Path(sys.argv[1]);deadline=time.monotonic()+8
while not p.exists():
    assert time.monotonic()<deadline,str(p)
    time.sleep(0.02)
PY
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
    printf 'draft\n' > "$WORK/a.txt"
    printf 'other\n' > "$WORK/b.txt"
    cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false}
JSON
    python3 - "$CFG/keybindings.json" "$name" <<'PY'
from pathlib import Path
import json,sys
bindings=[('f4','plugins.reload',{}),('f5','app.save_all',{}),('f6','plugin.http.run',{}),
 ('f7','plugin.http.probe',{}),('f8','plugin.http.run',{'path':'/hold/'+sys.argv[2]}),
 ('f9','plugin.http.run',{'path':'/error'}),('f10','plugin.http.run',{'path':'/bad'}),
 ('f11','plugin.http.run',{'path':'/big'}),('f12','plugin.http.run',{'path':'/echo','method':'POST'}),
 ('ctrl+alt+c','plugins.cancel_tasks',{}),('ctrl+alt+d','app.reload_config',{})]
Path(sys.argv[1]).write_text(json.dumps([{'keys':[k],'command':c,'args':a} for k,c,a in bindings]))
PY
    "$B3ED" --no-session "$WORK/b.txt" "$WORK/a.txt" > "$LOG" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    case "$name" in
        http_response_undo)
            keys F6; wait_log 'http: done|200'
            keys F5 sleep:0.2; expect a $'Привет é🙂\n'
            keys ctrl+z F5 sleep:0.2; expect a $'draft\n'
            keys ctrl+shift+z F5 sleep:0.2; expect a $'Привет é🙂\n'
            ;;
        http_status)
            keys F9; wait_log 'http: done|503'
            keys F5 sleep:0.2; expect a $'Привет é🙂\n'
            ;;
        http_echo)
            keys F12; wait_log 'http: done|200'
            keys F5 sleep:0.2; expect a $'draft\n'
            ;;
        http_errors)
            keys F10; wait_log 'http: error|invalid_utf8'
            keys F11; wait_log 'http: error|too_large'
            keys F7; wait_log 'http: alive|2'
            keys F6; wait_log 'http: done|200'
            ;;
        http_focus)
            keys F6 ctrl+Tab ctrl+End text:P
            wait_log 'http: done|200'
            keys F5 sleep:0.2
            expect a $'Привет é🙂\n'; expect b $'other\nP'
            ;;
        *)
            keys F8; wait_marker "$name.started"
            case "$name" in
                http_cancel) keys ctrl+alt+c ;;
                http_replace) keys F6 ;;
                http_edit) keys ctrl+End text:X ;;
                http_close) keys ctrl+w ;;
                http_reload) keys F4 ;;
                http_disable)
                    python3 - "$CFG/settings.json" <<'PY'
from pathlib import Path
import json,sys
p=Path(sys.argv[1]);value=json.loads(p.read_text());value['disabled_plugins']=['http'];p.write_text(json.dumps(value))
PY
                    keys ctrl+alt+d
                    ;;
                http_quit) keys ctrl+q ;;
                *) echo "FAIL: unknown scenario $name"; return 1 ;;
            esac
            wait_marker "$name.closed"
            if [[ "$name" == http_replace ]]; then
                wait_log 'http: done|200'
            elif rg -q 'http: done\|' "$LOG"; then echo "FAIL $name: stale callback"; return 1; fi
            if [[ "$name" == http_cancel || "$name" == http_reload ]]; then
                keys F6; wait_log 'http: done|200'
            fi
            ;;
    esac
    if [[ "$name" != http_quit ]]; then keys F5 sleep:0.3 ctrl+q; fi
    for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then echo "FAIL $name: did not quit"; return 1; fi
    wait "$LIVE_PID"; LIVE_PID=''
    if rg -q 'Sanitizer|runtime error:|exceeded its time limit|assertion failed' "$LOG"; then cat "$LOG"; return 1; fi
    echo "ok   $name"
}
for name in http_response_undo http_status http_echo http_errors http_focus http_cancel http_replace http_edit \
            http_close http_reload http_disable http_quit; do check "$name"; done
