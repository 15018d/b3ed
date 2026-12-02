#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Внешнее удаление/замена: резервная копия, перезапуск, автосохранение и явное решение.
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
    if [[ $code -ne 0 ]]; then find "$WORK" -name editor.log -exec cat {} +; fi
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then
        kill -TERM "$LIVE_PID" || true
        wait "$LIVE_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT
keys() { python3 "$HERE/xkeys.py" "$@"; }
setup() {
    CASE="$WORK/$1"
    export XDG_CONFIG_HOME="$CASE/config" XDG_STATE_HOME="$CASE/state" XDG_DATA_HOME="$CASE/data"
    mkdir -p "$XDG_CONFIG_HOME/b3ed"
    FILE="$CASE/source.txt"
    printf '%s' "$2" > "$FILE"
    printf '%s' "$3" > "$XDG_CONFIG_HOME/b3ed/settings.json"
    cat > "$XDG_CONFIG_HOME/b3ed/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"app.revert_file"}]
JSON
}
start() {
    "$B3ED" "$@" > "$CASE/editor.log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    kill -0 "$LIVE_PID"
}
quit() {
    keys ctrl+q
    for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then echo 'FAIL did not quit'; return 1; fi
    wait "$LIVE_PID"
    LIVE_PID=''
    if rg -q 'Sanitizer|runtime error:' "$CASE/editor.log"; then cat "$CASE/editor.log"; return 1; fi
}
check_file() {
    python3 - "$FILE" "$1" <<'PY'
from pathlib import Path
import sys,time
p=Path(sys.argv[1]);deadline=time.monotonic()+5
while not p.exists() or p.read_text()!=sys.argv[2]:
 assert time.monotonic()<deadline,(p,p.read_text() if p.exists() else '<missing>',sys.argv[2])
 time.sleep(.02)
PY
}
backup() {
    python3 - "$XDG_STATE_HOME" "$FILE" "$1" "${2:-missing}" <<'PY'
import json,sys,time
from pathlib import Path
root,file,expected=Path(sys.argv[1]),sys.argv[2],sys.argv[3]
missing=sys.argv[4]=='missing'
deadline=time.monotonic()+6
while True:
 for path in root.rglob('session.json'):
  try:
   s=json.loads(path.read_text())
   for b in s.get('buffers',[]):
    u=b.get('unsaved',{})
    if b.get('path')==file and u and u.get('disk_missing',False)==missing:
     content=(path.parent/'buffers'/(u['key']+'.txt')).read_text()
     if content==expected: sys.exit(0)
  except (OSError,ValueError,KeyError): pass
 assert time.monotonic()<deadline,('missing expected recovery snapshot',file,expected)
 time.sleep(.05)
PY
}
BASE='"caret_blink":false,"git":false,"lsp":false,"file_dialogs":"builtin"'
setup deleted_clean 'original' "{$BASE,\"hot_exit\":true}"
start "$FILE"
rm "$FILE"
backup original
quit
start
keys ctrl+s
check_file original
quit
echo 'ok   recovery_deleted_clean'

setup deleted_empty '' "{$BASE,\"hot_exit\":true}"
start "$FILE"
rm "$FILE"
backup ''
quit
start
quit
backup ''
start
keys ctrl+s
check_file ''
quit
echo 'ok   recovery_deleted_empty_twice'

setup deleted_autosave 'original' "{$BASE,\"hot_exit\":true,\"auto_save\":\"after_delay\",\"auto_save_delay\":250}"
start "$FILE"
rm "$FILE"
backup original
keys End text:! sleep:0.7
[[ ! -e "$FILE" ]]
quit
[[ ! -e "$FILE" ]]
start
keys End text:? sleep:0.7
[[ ! -e "$FILE" ]]
keys ctrl+s
check_file 'original!?'
quit
echo 'ok   recovery_deleted_autosave_paused'

setup deleted_close 'keep' "{$BASE,\"hot_exit\":false}"
start "$FILE"
rm "$FILE"
sleep 0.5
keys ctrl+w Escape ctrl+s
check_file keep
quit
echo 'ok   recovery_deleted_close_confirmation'

setup deleted_quit 'keep' "{$BASE,\"hot_exit\":false}"
start "$FILE"
rm "$FILE"
sleep 0.5
keys ctrl+q sleep:0.2
kill -0 "$LIVE_PID"
keys Escape ctrl+s
check_file keep
quit
echo 'ok   recovery_deleted_quit_confirmation'

setup deleted_reappear 'original' "{$BASE,\"hot_exit\":true,\"auto_save\":\"after_delay\",\"auto_save_delay\":250}"
start "$FILE"
rm "$FILE"
backup original
printf 'external' > "$FILE"
sleep 0.5
quit
check_file external
start
keys ctrl+s
check_file original
quit
echo 'ok   recovery_deleted_reappeared_keeps_snapshot'

setup deleted_revert 'original' "{$BASE,\"hot_exit\":true}"
start "$FILE"
rm "$FILE"
backup original
printf 'external' > "$FILE"
sleep 0.5
keys F4
quit
start
keys End text:! ctrl+s
check_file 'external!'
quit
echo 'ok   recovery_deleted_revert_accepts_disk'

setup deleted_crash 'recover' "{$BASE,\"hot_exit\":true}"
start "$FILE"
rm "$FILE"
backup recover
kill -KILL "$LIVE_PID"
wait "$LIVE_PID" 2>/dev/null || true
LIVE_PID=''
start
keys ctrl+s
check_file recover
quit
echo 'ok   recovery_deleted_idle_crash'

# Фоновая правка приходит после записи первого черновика и без нового ввода.
setup task_crash 'base' "{$BASE,\"hot_exit\":true,\"plugins\":true,\"auto_save\":\"off\"}"
PLUGIN="$XDG_CONFIG_HOME/b3ed/plugins/late_edit"
mkdir -p "$PLUGIN"
cat > "$PLUGIN/plugin.json" <<'JSON'
{"api_version":1,"id":"late_edit","name":"Late Edit","entry":"main.lua",
 "requires_features":["editor.edits","tasks","process.run"],"commands":[{"name":"append","title":"Append"}]}
JSON
cat > "$PLUGIN/main.lua" <<'LUA'
local api = require("b3ed")
api.register_command("append", function(ctx)
    local directory = assert(ctx.path:match("^(.*)/[^/]+$"))
    api.start_task({id = "append"}, function()
        return api.run_process({argv = {"sh", "-c", "while [ ! -f continue ]; do sleep 0.05; done"},
            cwd = directory, timeout_ms = 10000})
    end, function(original, result)
        assert(result.ok and result.value.ok and result.value.exit_code == 0)
        local position = #original.text
        api.edit({{start = position, finish = position, text = "B"}})
        api.log("Background edit applied")
    end)
end)
LUA
cat > "$XDG_CONFIG_HOME/b3ed/keybindings.json" <<'JSON'
[{"keys":["f6"],"command":"plugin.late_edit.append"}]
JSON
start "$FILE"
keys End text:A F6
backup baseA present
touch "$CASE/continue"
backup baseAB present
check_file base
kill -KILL "$LIVE_PID"
wait "$LIVE_PID" 2>/dev/null || true
LIVE_PID=''
start
keys ctrl+s
check_file baseAB
quit
echo 'ok   recovery_background_edit_idle_crash'

setup deleted_between_launches 'original' "{$BASE,\"hot_exit\":true}"
start "$FILE"
keys ctrl+a BackSpace
quit
check_file original
rm "$FILE"
start
quit
backup ''
start
keys ctrl+s
check_file ''
quit
echo 'ok   recovery_deleted_between_launches_empty_edit'

# Размер и mtime совпадают с прежними; меняется inode или только ctime.
rewrite_preserving_mtime() {
    python3 - "$FILE" "$1" <<'PY'
from pathlib import Path
import os,sys
p=Path(sys.argv[1]);s=p.stat()
if sys.argv[2]=='replace':
 tmp=p.with_suffix('.tmp');tmp.write_text('external')
 os.utime(tmp,ns=(s.st_atime_ns,s.st_mtime_ns));os.replace(tmp,p)
else:
 p.write_text('external');os.utime(p,ns=(s.st_atime_ns,s.st_mtime_ns))
assert p.stat().st_mtime_ns==s.st_mtime_ns
PY
}
auto_save_after_restart() {
    python3 - "$XDG_CONFIG_HOME/b3ed/settings.json" <<'PY'
import json,sys
from pathlib import Path
p=Path(sys.argv[1]);s=json.loads(p.read_text())
s.update(auto_save='after_delay',auto_save_delay=250);p.write_text(json.dumps(s))
PY
}
for mode in replace inplace; do
 setup "preserved_mtime_$mode" 'original' "{$BASE,\"hot_exit\":true}"
 start "$FILE"
 rewrite_preserving_mtime "$mode"
 sleep 0.5
 keys End text:! ctrl+s
 check_file 'external!'
 quit
 echo "ok   recovery_preserved_mtime_$mode"
done

setup preserved_mtime_dirty 'original' "{$BASE,\"hot_exit\":true,\"auto_save\":\"after_delay\",\"auto_save_delay\":2500}"
start "$FILE"
keys End text:!
rewrite_preserving_mtime replace
sleep 3
check_file external
quit
check_file external
auto_save_after_restart
start
sleep 0.7
check_file external
quit
start
sleep 0.7
check_file external
keys ctrl+s
check_file 'original!'
quit
echo 'ok   recovery_preserved_mtime_dirty_restarts'

setup preserved_mtime_offline 'original' "{$BASE,\"hot_exit\":true}"
start "$FILE"
keys End text:!
quit
rewrite_preserving_mtime replace
auto_save_after_restart
start
sleep 0.7
check_file external
quit
start
sleep 0.7
check_file external
keys ctrl+s
check_file 'original!'
quit
echo 'ok   recovery_preserved_mtime_offline_restarts'

setup new_file_offline '' "{$BASE,\"hot_exit\":true}"
rm "$FILE"
start "$FILE"
keys text:draft
quit
[[ ! -e "$FILE" ]]
printf external > "$FILE"
auto_save_after_restart
start
sleep 0.7
check_file external
quit
start
sleep 0.7
check_file external
keys ctrl+s
check_file draft
quit
echo 'ok   recovery_new_file_created_offline'

setup legacy_conflict 'original' "{$BASE,\"hot_exit\":true}"
start "$FILE"
keys End text:!
quit
python3 - "$XDG_STATE_HOME" "$FILE" <<'PY'
from pathlib import Path
import json,os,sys
for p in Path(sys.argv[1]).rglob('session.json'):
 s=json.loads(p.read_text())
 for b in s.get('buffers',[]): b.get('unsaved',{}).pop('disk_revision',None)
 p.write_text(json.dumps(s))
f=Path(sys.argv[2]);before=f.stat();f.write_text('external')
os.utime(f,ns=(before.st_atime_ns,before.st_mtime_ns+2_000_000_000))
PY
auto_save_after_restart
start
sleep 0.7
check_file external
quit
start
sleep 0.7
check_file external
keys ctrl+s
check_file 'original!'
quit
echo 'ok   recovery_legacy_conflict_restarts'
