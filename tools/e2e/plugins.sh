#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Lua: реальные процессы, привязки до загрузки каталога, правки и отказоустойчивость.
set -euo pipefail
if [[ -z "${B3ED_E2E_IN_XVFB:-}" ]]; then
    export B3ED_E2E_IN_XVFB=1
    exec xvfb-run -a -s "-screen 0 1600x1000x24" bash "$0" "$@"
fi
unset WAYLAND_DISPLAY
export SDL_VIDEO_DRIVER=x11
B3ED=${1:-build/debug/src/app/b3ed}
HERE=$(cd "$(dirname "$0")" && pwd)
export PYTHONPATH="$HERE${PYTHONPATH:+:$PYTHONPATH}"
WORK=$(mktemp -d)
LIVE_PID=''
cleanup() {
    local code=$?
    if [[ $code -ne 0 ]]; then cat "$WORK/editor.log"; fi
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then kill -TERM "$LIVE_PID"; fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
CFG="$XDG_CONFIG_HOME/b3ed"
mkdir -p "$CFG/plugins/demo/lib" "$CFG/plugins/hung" "$CFG/plugins/broken" "$CFG/plugins/future" "$CFG/plugins/dependent" "$WORK/project"
cat > "$CFG/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f3"],"command":"plugin.demo.selections"},
 {"keys":["f4"],"command":"plugins.reload"},
 {"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"plugin.demo.upper"},
 {"keys":["f7"],"command":"plugin.demo.insert","args":{"text":"!"}},
 {"keys":["f8"],"command":"plugin.demo.fail"},
 {"keys":["f9"],"command":"plugins.show_log"},
 {"keys":["f10"],"command":"plugin.hung.loop"},
 {"keys":["f11"],"command":"plugin.demo.chain"},
 {"keys":["f12"],"command":"plugin.demo.probe"},
 {"keys":["alt+l"],"command":"app.open_menu","args":{"id":"lua"}}]
JSON
cat > "$CFG/menu.json" <<'JSON'
[{"id":"lua","caption":"Lua","children":[{"command":"plugin.demo.upper"}]}]
JSON
cat > "$CFG/plugins/demo/plugin.json" <<'JSON'
{"api_version":1,"id":"demo","name":"Lua Demo","entry":"main.lua",
 "requires_features":["editor.commands","editor.edits","editor.selections","events.documents","json"],
 "commands":[{"name":"upper","title":"Uppercase"},{"name":"insert","title":"Insert"},{"name":"fail","title":"Fail"},{"name":"chain","title":"Chain"},{"name":"probe","title":"Probe"},{"name":"selections","title":"Probe Selections"}],
 "events":["startup","document_opened","document_saved"]}
JSON
cat > "$CFG/plugins/demo/main.lua" <<'LUA'
local api = require('b3ed')
local transform = require('lib.transform')
assert(api.has_feature('editor.edits'))
api.register_command('selections', function(ctx)
    local primary
    for i, s in ipairs(ctx.selections) do
        assert(s.start == math.min(s.anchor, s.head) and s.finish == math.max(s.anchor, s.head))
        assert(type(s.primary) == 'boolean')
        if s.primary then assert(not primary); primary = i end
    end
    local s = ctx.selections[primary]
    api.log(('ranges|%d|%s|%d|%d|%d'):format(#ctx.selections, tostring(ctx.selections_truncated), primary, s.anchor, s.head))
end)
api.register_command('probe', function()
    local features=api.features();assert(api.json.type(features)=='array')
    for i,id in ipairs(features) do assert(api.has_feature(id));if i>1 then assert(features[i-1]<id) end end
    features[1]='future.fake';assert(not api.has_feature('future.fake') and api.features()[1]~='future.fake')
    api.log('feature-probe:ready')
end)
api.register_command('upper', function(ctx)
    local edits = {}
    for _, s in ipairs(ctx.selections) do
        if s.finish > s.start then
            edits[#edits+1] = {start=s.start, finish=s.finish, text=transform(ctx.text:sub(s.start+1,s.finish))}
        end
    end
    if #edits > 0 then api.edit(edits) end
end)
api.register_command('insert', function(ctx,args) api.run_command('editor.insert',{text=args.text}) end)
api.register_command('fail', function(ctx)
    api.edit({{start=0,finish=#ctx.text,text='CORRUPTED'}})
    error('intentional callback failure')
end)
api.register_command('chain', function(ctx)
    api.edit({{start=#ctx.text,finish=#ctx.text,text='C'}})
    api.run_command('plugin.demo.chain')
end)
for _, event in ipairs({'startup','document_opened','document_saved'}) do
    api.on(event, function(ctx) api.log(event .. ':' .. (ctx.path or '')) end)
end
LUA
printf 'return string.upper\n' > "$CFG/plugins/demo/lib/transform.lua"
cat > "$CFG/plugins/hung/plugin.json" <<'JSON'
{"api_version":1,"id":"hung","name":"Hung","entry":"main.lua","commands":[{"name":"loop","title":"Loop"}]}
JSON
cat > "$CFG/plugins/hung/main.lua" <<'LUA'
b3ed.register_command('loop',function() while true do pcall(function() while true do end end) end end)
LUA
printf '{"api_version":99}\n' > "$CFG/plugins/broken/plugin.json"
cat > "$CFG/plugins/future/plugin.json" <<'JSON'
{"api_version":1,"id":"future","name":"Future","entry":"main.lua","events":["startup"],"requires_features":["future.api"]}
JSON
printf 'while true do end\n' > "$CFG/plugins/future/main.lua"
cat > "$CFG/plugins/dependent/plugin.json" <<'JSON'
{"api_version":1,"id":"dependent","name":"Dependent","dependencies":["future"]}
JSON
printf 'hello\nworld\n' > "$WORK/project/a.txt"
printf 'second\n' > "$WORK/project/b.txt"
python3 - "$WORK/project/utf8.fixture" <<'PY'
import pathlib, sys
pathlib.Path(sys.argv[1]).write_text('\n'.join(['é'] * 1026), encoding='utf-8')
PY
"$B3ED" --no-session "$WORK/project" "$WORK/project/a.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys() { python3 "$HERE/xkeys.py" "$@"; }
check_file() {
    python3 - "$WORK/project/$1" "$2" <<'PY'
import pathlib, sys
actual = pathlib.Path(sys.argv[1]).read_text()
assert actual == sys.argv[2], f'{sys.argv[1]}: expected {sys.argv[2]!r}, got {actual!r}'
PY
}
log_has() { python3 - "$WORK/editor.log" "$1" <<'PY'
import pathlib,sys
text=pathlib.Path(sys.argv[1]).read_text()
assert sys.argv[2] in text, (sys.argv[2],text)
PY
}
open_file() { keys ctrl+p sleep:0.3 "text:$1" sleep:0.2 Return sleep:0.6; }

keys F12 sleep:0.4
log_has 'feature-probe:ready'
echo 'ok   plugins_feature_queries'
log_has 'future: Required API features unavailable: future.api'
log_has 'dependent: missing, disabled or cyclic dependency future'
echo 'ok   plugins_feature_requirements_isolate_dependents'

open_file utf8.fixture
keys ctrl+Home shift+Right F3 sleep:0.3
log_has 'ranges|1|false|1|0|2'
keys ctrl+Home Right shift+Left F3 sleep:0.3
log_has 'ranges|1|false|1|2|0'
keys ctrl+End Home ctrl+shift+Home ctrl+shift+l ctrl+d F3 sleep:0.5
log_has 'ranges|1024|true|1024|3075|3077'
echo 'ok   plugins_directed_utf8_selections_and_truncated_primary'
keys ctrl+w

keys ctrl+a F6 sleep:0.5 ctrl+s sleep:0.3
check_file a.txt $'HELLO\nWORLD\n'
echo 'ok   plugins_local_module_deferred_keymap'
keys ctrl+z ctrl+s sleep:0.3
check_file a.txt $'hello\nworld\n'
keys ctrl+shift+z ctrl+s sleep:0.3
check_file a.txt $'HELLO\nWORLD\n'
echo 'ok   plugins_atomic_undo_redo'

keys ctrl+a 'text:palette' ctrl+a ctrl+shift+p 'text:Lua Demo: Uppercase' sleep:0.3 Return sleep:0.5 ctrl+s sleep:0.3
check_file a.txt PALETTE
echo 'ok   plugins_palette'

# Смена только метаданных не блокирует правки: исходные байты сверяются в фоне.
keys ctrl+a text:metadata ctrl+a
python3 - "$WORK/project/a.txt" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
p.chmod(p.stat().st_mode ^ 0o100)
PY
keys F6 sleep:0.5 ctrl+s sleep:0.3
check_file a.txt METADATA
echo 'ok   plugins_metadata_only_change'

# Даже с восстановленным mtime другая запись не становится исходной версией.
keys ctrl+a text:local ctrl+a
python3 - "$WORK/project/a.txt" <<'PY'
import os, pathlib, sys
p = pathlib.Path(sys.argv[1]); before = p.stat()
p.write_text('external')
os.utime(p, ns=(before.st_atime_ns, before.st_mtime_ns))
PY
keys F6 sleep:0.5
check_file a.txt external
log_has 'A file changed on disk; reload it before applying edits'
keys ctrl+s sleep:0.3
check_file a.txt local
echo 'ok   plugins_external_change_with_restored_mtime'

keys ctrl+a text:menu ctrl+a alt+l Down Return sleep:0.5 ctrl+s sleep:0.3
check_file a.txt MENU
echo 'ok   plugins_deferred_menu'
keys ctrl+End F7 sleep:0.5 ctrl+s sleep:0.3
check_file a.txt 'MENU!'
echo 'ok   plugins_core_command_args'

keys F8 sleep:0.5 ctrl+s sleep:0.3
check_file a.txt 'MENU!'
log_has 'intentional callback failure'
keys F7 sleep:0.5 ctrl+s sleep:0.3
check_file a.txt 'MENU!!'
echo 'ok   plugins_callback_error_rollback'
log_has 'startup:'
log_has 'document_opened:'
log_has 'document_saved:'
log_has 'unsupported api_version'
echo 'ok   plugins_events_broken_manifest_isolation'

python3 - "$CFG/plugins/demo/plugin.json" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]);value=json.loads(p.read_text());value['requires_features'].append('future.api');p.write_text(json.dumps(value))
PY
keys F4 sleep:0.7 ctrl+a F6 sleep:0.3 ctrl+s sleep:0.3
check_file a.txt 'MENU!!'
log_has 'demo: Required API features unavailable: future.api'
python3 - "$CFG/plugins/demo/plugin.json" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]);value=json.loads(p.read_text());value['requires_features'].remove('future.api');p.write_text(json.dumps(value))
PY
keys F4 sleep:0.7 ctrl+a text:recover ctrl+a F6 sleep:0.5 ctrl+s sleep:0.3
check_file a.txt RECOVER
echo 'ok   plugins_feature_requirements_reload'

# Зависший сосед задерживает ответ, но UI продолжает менять документ. Старый снимок отклоняется.
keys ctrl+a text:before ctrl+a F10 sleep:0.1 F6 ctrl+End 'text:-typed' sleep:2 ctrl+s sleep:0.3
check_file a.txt before-typed
log_has 'exceeded its time limit'
log_has 'document changed; result discarded'
echo 'ok   plugins_hang_ui_responsive_stale_result'
keys ctrl+a F6 sleep:0.5 ctrl+s sleep:0.3
check_file a.txt BEFORE-TYPED
echo 'ok   plugins_sibling_survives_timeout'

printf 'return function(text) return text .. ":reload" end\n' > "$CFG/plugins/demo/lib/transform.lua"
keys F4 sleep:0.7 ctrl+a F6 sleep:0.5 ctrl+s sleep:0.3
check_file a.txt BEFORE-TYPED:reload
echo 'ok   plugins_reload_module_cache'

python3 - "$CFG/settings.json" <<'PY'
import json,sys,pathlib
p=pathlib.Path(sys.argv[1]); value=json.loads(p.read_text()); value['disabled_plugins']=['demo']; p.write_text(json.dumps(value))
PY
keys F5 sleep:0.7 ctrl+a F6 sleep:0.3 ctrl+s sleep:0.3
check_file a.txt BEFORE-TYPED:reload
echo 'ok   plugins_disable_removes_commands'
python3 - "$CFG/settings.json" <<'PY'
import json,sys,pathlib
p=pathlib.Path(sys.argv[1]); value=json.loads(p.read_text()); value['disabled_plugins']=[]; p.write_text(json.dumps(value))
PY
keys F5 sleep:0.7 ctrl+a F6 sleep:0.5 ctrl+s sleep:0.3
check_file a.txt BEFORE-TYPED:reload:reload
echo 'ok   plugins_reenable'

python3 - "$CFG/settings.json" <<'PY'
import json,sys,pathlib
p=pathlib.Path(sys.argv[1]); value=json.loads(p.read_text()); value['plugins']=False; p.write_text(json.dumps(value))
PY
keys F5 sleep:0.7 ctrl+a F6 sleep:0.3 ctrl+s sleep:0.3
check_file a.txt BEFORE-TYPED:reload:reload
python3 - "$LIVE_PID" <<'PY'
import pathlib,sys
from process_state import children
assert not children(sys.argv[1]), 'disabled plugins must release hosts'
PY
python3 - "$CFG/settings.json" <<'PY'
import json,sys,pathlib
p=pathlib.Path(sys.argv[1]); value=json.loads(p.read_text()); value['plugins']=True; p.write_text(json.dumps(value))
PY
keys F5 sleep:0.7
echo 'ok   plugins_disable_all_releases_hosts'

# Закрытие целевого буфера до ответа не переносит правку в следующую вкладку.
open_file b.txt
open_file a.txt
keys ctrl+a F10 sleep:0.1 F6 ctrl+w sleep:2 ctrl+s sleep:0.3
check_file b.txt $'second\n'
check_file a.txt BEFORE-TYPED:reload:reload
echo 'ok   plugins_closed_target'

# За время запроса поменялось только направление диапазона [0, 1).
keys F4 sleep:0.7 ctrl+Home shift+Right F10 sleep:0.1 F7 ctrl+Home Right shift+Left sleep:2 ctrl+s sleep:0.3
check_file b.txt $'second\n'
log_has 'active view changed; commands discarded'
echo 'ok   plugins_changed_selection_command'

# Save As меняет путь без изменения версии текста: старый результат тоже устарел.
open_file a.txt
printf 'while true do pcall(function() while true do end end) end\n' > "$CFG/plugins/hung/main.lua"
keys F4 sleep:0.7 ctrl+a F10 sleep:0.1 F6 ctrl+shift+s sleep:0.4 ctrl+a text:renamed.txt Return sleep:3.5 ctrl+s sleep:0.3
check_file a.txt BEFORE-TYPED:reload:reload
check_file renamed.txt BEFORE-TYPED:reload:reload
cat > "$CFG/plugins/hung/main.lua" <<'LUA'
b3ed.register_command('loop',function() while true do pcall(function() while true do end end) end end)
LUA
open_file b.txt
echo 'ok   plugins_save_as_discards_result'

keys F9 sleep:0.4 ctrl+a text:CORRUPTED ctrl+s sleep:0.2 Escape ctrl+w sleep:0.2
check_file b.txt $'second\n'
echo 'ok   plugins_readonly_log'

# Перезагрузка отменяет активный запрос, не ждёт полного таймаута.
keys F4 sleep:0.7 F10 sleep:0.2 F4 sleep:0.7 ctrl+a F6 sleep:0.5 ctrl+s sleep:0.3
check_file b.txt $'second\n:reload'
echo 'ok   plugins_reload_cancels_active_request'

keys F11 sleep:2 ctrl+s sleep:0.3
check_file b.txt $'second\n:reloadCCCCCCCCC'
echo 'ok   plugins_command_chain_limit'

# Поколения reload не должны обнулять глубину startup → reload → startup.
mkdir -p "$CFG/plugins/cycle"
cat > "$CFG/plugins/cycle/plugin.json" <<'JSON'
{"api_version":1,"id":"cycle","name":"Cycle","entry":"main.lua","events":["startup"]}
JSON
cat > "$CFG/plugins/cycle/main.lua" <<'LUA'
b3ed.on('startup',function() b3ed.run_command('plugins.reload') end)
LUA
keys F4 sleep:4
log_has 'Plugin command/event chain is too deep'
keys ctrl+End F7 sleep:0.5 ctrl+s sleep:0.3
check_file b.txt $'second\n:reloadCCCCCCCCC!'
echo 'ok   plugins_reload_chain_limit'

# Нет опроса в простое: UI, worker, reader и ожидающие Lua-хосты спят.
sleep 1
python3 - "$LIVE_PID" <<'PY'
import pathlib,sys,time
pid=int(sys.argv[1])
from process_state import children,ticks
pids=[pid,*children(pid)]
before={p:ticks(p) for p in pids}; time.sleep(1)
delta=sum(ticks(p)-t for p,t in before.items())
assert delta <= 4, f'idle CPU: {delta} ticks in 1s, pids={pids}'
PY
echo 'ok   plugins_idle'

keys F10 sleep:0.2
HOST_PIDS=$(python3 - "$LIVE_PID" <<'PY'
import pathlib,sys
from process_state import children
print(*children(sys.argv[1]))
PY
)
keys ctrl+q
for _ in {1..20}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
if kill -0 "$LIVE_PID" 2>/dev/null; then echo 'FAIL plugins_shutdown'; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
for pid in $HOST_PIDS; do
    if kill -0 "$pid" 2>/dev/null; then echo "FAIL plugins_shutdown_orphan: $pid"; exit 1; fi
done
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
echo 'ok   plugins_shutdown_running_host'
