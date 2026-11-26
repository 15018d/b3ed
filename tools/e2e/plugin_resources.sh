#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Декларативные ресурсы: реальные цвета/глифы, lifecycle пакетов и отсутствие Lua-хостов.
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
PACK="$CFG/plugins/assets"
mkdir -p "$PACK/fonts" "$CFG/plugins/lazy" "$WORK/project"
cp "$HERE/../../resources/fonts/fontawesome-free-6.7.2-solid.ttf" "$PACK/fonts/symbols.ttf"
cat > "$PACK/plugin.json" <<'JSON'
{"api_version":1,"id":"assets","name":"Assets","contributes":{
 "color_themes":[{"id":"ocean","name":"Ocean","path":"ocean.json"}],
 "icon_themes":[{"id":"stars","name":"Stars","path":"icons.json"}]}}
JSON
cat > "$PACK/ocean.json" <<'JSON'
{"name":"Ocean","colors":{"background":"#142536","sidebar_background":"#253647"}}
JSON
cat > "$PACK/icons.json" <<'JSON'
{"fonts":{"symbols":{"path":"fonts/symbols.ttf"}},
 "icons":{"star":{"font":"symbols","glyph":"U+F005","color":"#F03AC8"}},"extensions":{"cpp":"star"}}
JSON
cat > "$CFG/plugins/lazy/plugin.json" <<'JSON'
{"api_version":1,"id":"lazy","name":"Lazy","entry":"main.lua",
 "contributes":{"color_themes":[{"id":"violet","name":"Violet","path":"violet.json"}]}}
JSON
printf 'error("resource discovery must not activate Lua")\n' > "$CFG/plugins/lazy/main.lua"
printf '{"colors":{"background":"#352147"}}\n' > "$CFG/plugins/lazy/violet.json"
cat > "$CFG/settings.json" <<'JSON'
{"color_theme":"plugin:assets/ocean","icon_theme":"plugin:assets/stars","caret_blink":false,
 "lsp":false,"git":false,"hot_exit":false,"file_dialogs":"builtin"}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f4"],"command":"plugins.reload"},
 {"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"app.select_color_theme"},
 {"keys":["f7"],"command":"app.select_icon_theme"},
 {"keys":["f8"],"command":"app.open_color_theme"}]
JSON
printf 'int main() { return 0; }\n' > "$WORK/project/a.cpp"
keys() { python3 "$HERE/xkeys.py" "$@"; }
pixel() { python3 "$HERE/xpixels.py" pixel "$@"; }
pink() { python3 "$HERE/xpixels.py" count 5 60 210 180 F03AC8 5; }
no_pink() { python3 "$HERE/xpixels.py" absent 5 60 210 180 F03AC8; }
start() {
    "$B3ED" --no-session "$WORK/project" "$WORK/project/a.cpp" >> "$WORK/editor.log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
}
stop() {
    keys ctrl+q
    for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then echo 'FAIL resources_shutdown'; exit 1; fi
    wait "$LIVE_PID"
    LIVE_PID=''
}
setting() {
    python3 - "$CFG/settings.json" "$1" "$2" <<'PY'
import json,pathlib,sys
p=pathlib.Path(sys.argv[1]); value=json.loads(p.read_text()); value[sys.argv[2]]=json.loads(sys.argv[3]); p.write_text(json.dumps(value))
PY
    keys F5 sleep:0.8
}
no_hosts() {
    python3 - "$LIVE_PID" <<'PY'
import pathlib,sys
from process_state import children
assert not children(sys.argv[1]), 'assets must not start hosts'
PY
}
start
pixel 1000 300 142536
pixel 20 400 253647
pink
echo 'ok   resources_startup_theme_and_font'
no_hosts
echo 'ok   resources_data_only_no_lua_process'

keys F6 'text:Lazy: Violet' sleep:0.3 Return sleep:0.8
pixel 1000 300 352147
no_hosts
python3 - "$CFG/settings.json" <<'PY'
import json,sys
assert json.load(open(sys.argv[1]))['color_theme']=='plugin:lazy/violet'
PY
echo 'ok   resources_color_picker_stable_id_lazy_code'
keys F6 'text:Assets: Ocean' sleep:0.3 Return sleep:0.8
pixel 1000 300 142536
setting icon_theme '"builtin"'
no_pink
keys F7 'text:Assets: Stars' sleep:0.3 Return sleep:0.8
pink
echo 'ok   resources_icon_picker'

setting icon_theme_overrides '{"icons":{"star":{"color":"#22CBAA"}}}'
python3 "$HERE/xpixels.py" count 5 60 210 180 22CBAA 5
setting icon_theme_overrides '{}'
pink
echo 'ok   resources_user_overrides'

printf '{"colors":{"background":"#172C43","sidebar_background":"#253647"}}\n' > "$PACK/ocean.json"
keys F4 sleep:0.9
pixel 1000 300 172C43
pink
echo 'ok   resources_reload_snapshot'

keys F8 sleep:0.5 ctrl+a 'text:{"colors":{"background":"#314159","sidebar_background":"#253647"}}' ctrl+s sleep:0.9
pixel 1000 300 314159
keys ctrl+w sleep:0.3
echo 'ok   resources_open_and_save_reload'

printf '{"colors":{"background":"wrong"}}\n' > "$PACK/ocean.json"
keys F4 sleep:0.9
# Ошибка схемы сохраняет действующую палитру; набор иконок обновляется независимо.
pixel 1000 300 314159
pink
echo 'ok   resources_invalid_color_does_not_block_icons'
printf '{"colors":{"background":"#314159","sidebar_background":"#253647"}}\n' > "$PACK/ocean.json"
keys F4 sleep:0.9
pixel 1000 300 314159
echo 'ok   resources_recover'

setting disabled_plugins '["assets"]'
pixel 1000 300 1E1F22
no_pink
no_hosts
echo 'ok   resources_disable_owner_fallback'
setting disabled_plugins '[]'
pixel 1000 300 314159
pink
echo 'ok   resources_reenable_owner'

# Временно убранный пакет не должен остаться в меню или в действующей палитре.
mv "$PACK" "$WORK/removed-assets"
keys F4 sleep:0.9
pixel 1000 300 1E1F22
no_pink
mv "$WORK/removed-assets" "$PACK"
keys F4 sleep:0.9
pixel 1000 300 314159
pink
echo 'ok   resources_remove_and_restore_package'

mv "$PACK" "$CFG/plugins/moved-assets"
keys F4 sleep:0.9
pixel 1000 300 314159
pink
no_hosts
echo 'ok   resources_stable_ids_after_directory_move'

stop
start
pixel 1000 300 314159
pink
no_hosts
echo 'ok   resources_persist_across_restart'
stop
if grep -Eq 'Sanitizer|runtime error:|resource discovery must not activate Lua' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
echo 'ok   resources_shutdown'
