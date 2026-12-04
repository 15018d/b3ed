#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Цвета проверяются по пикселям настоящего окна; данные редактора и shell сохраняются.
set -euo pipefail
if [[ -z "${B3ED_E2E_IN_XVFB:-}" ]]; then
    export B3ED_E2E_IN_XVFB=1
    exec xvfb-run -a -s "-screen 0 1600x1000x24" bash "$0" "$@"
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
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then kill -TERM "$LIVE_PID"; fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
mkdir -p "$XDG_CONFIG_HOME/b3ed/themes" "$WORK/project"
CFG="$XDG_CONFIG_HOME/b3ed"
printf 'def demo():\n    return 42\n' > "$WORK/project/a.py"
printf "unset PROMPT_COMMAND\nPS1=''\nstty -echo\n" > "$WORK/bashrc"
python3 - "$CFG/settings.json" "$WORK/bashrc" <<'PY'
import json, shutil, sys
with open(sys.argv[1], 'w') as f:
    json.dump({'color_theme': 'dark', 'caret_blink': False, 'syntax_highlighting': True, 'lsp': False, 'hot_exit': False,
               'file_dialogs': 'builtin', 'terminal_shell': [shutil.which('bash'), '--noprofile', '--rcfile', sys.argv[2], '-i']}, f)
PY
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"terminal.toggle"},
 {"keys":["f9"],"command":"terminal.focus_editor"}]
JSON
cat > "$CFG/themes/custom.json" <<'JSON'
{"name":"Custom","base":"light","colors":{"background":"#F9F2E6","sidebar_background":"#EDE4D6"},
 "syntax":{"keyword":"#CC1255"},"terminal":{"background":"#101A20","foreground":"#ECDDBB",
 "palette":["#000000","#55AACC","#00CD00","#CDCD00","#0000EE","#CD00CD","#00CDCD","#E5E5E5",
            "#7F7F7F","#FF0000","#00FF00","#FFFF00","#5C5CFF","#FF00FF","#00FFFF","#FFFFFF"]}}
JSON
"$B3ED" --no-session "$WORK/project" "$WORK/project/a.py" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys() { python3 "$HERE/xkeys.py" "$@"; }
pixel() { python3 "$HERE/xpixels.py" pixel "$@"; }
count() { python3 "$HERE/xpixels.py" count "$@"; }
set_theme() {
    python3 - "$CFG/settings.json" "$1" <<'PY'
import json, sys
with open(sys.argv[1]) as f: settings = json.load(f)
settings['color_theme'] = sys.argv[2]
with open(sys.argv[1], 'w') as f: json.dump(settings, f)
PY
    keys F5 sleep:0.8
}
pixel 1000 300 1E1F22
pixel 20 400 2B2D30
echo 'ok   theme_dark'

cp "$CFG/settings.json" "$WORK/settings.before"
keys ctrl+k ctrl+t Down sleep:0.3
pixel 1000 300 FFFFFF
cmp "$WORK/settings.before" "$CFG/settings.json"
keys Escape sleep:0.2
pixel 1000 300 1E1F22
cmp "$WORK/settings.before" "$CFG/settings.json"
echo 'ok   theme_palette_preview_cancels_without_writing'

keys ctrl+k ctrl+t text:light sleep:0.3 Return sleep:0.8
pixel 1000 300 FFFFFF
pixel 20 400 F6F7F9
python3 - "$CFG/settings.json" <<'PY'
import json, sys
with open(sys.argv[1]) as f: assert json.load(f)['color_theme'] == 'light'
PY
echo 'ok   theme_select_light'

cp "$CFG/settings.json" "$WORK/settings.before"
keys ctrl+comma Return Down sleep:0.3
pixel 1170 300 282A36
cmp "$WORK/settings.before" "$CFG/settings.json"
keys Escape sleep:0.2
pixel 1170 300 FFFFFF
cmp "$WORK/settings.before" "$CFG/settings.json"
keys Return Down Return sleep:0.8
pixel 1170 300 282A36
python3 - "$CFG/settings.json" <<'PY_CHECK'
import json, sys
with open(sys.argv[1]) as f: assert json.load(f)['color_theme'] == 'dracula'
PY_CHECK
keys Escape
set_theme light
echo 'ok   theme_settings_preview_cancels_and_accepts'

cp "$CFG/settings.json" "$WORK/settings.before"
keys ctrl+k ctrl+t text:custom sleep:0.8
pixel 1000 300 F9F2E6
cmp "$WORK/settings.before" "$CFG/settings.json"
keys Escape sleep:0.5
pixel 1000 300 FFFFFF
cmp "$WORK/settings.before" "$CFG/settings.json"
keys ctrl+k ctrl+t text:custom Escape sleep:0.8
pixel 1000 300 FFFFFF
cmp "$WORK/settings.before" "$CFG/settings.json"
echo 'ok   theme_local_preview_cancels_without_writing'

keys ctrl+k ctrl+t text:dracula sleep:0.3 Return sleep:0.8
pixel 1000 300 282A36
pixel 20 400 21222C
set_theme one-dark
pixel 1000 300 282C34
set_theme nord
pixel 1000 300 2E3440
set_theme catppuccin-mocha
pixel 1000 300 1E1E2E
set_theme catppuccin-latte
pixel 1000 300 EFF1F5
set_theme light
echo 'ok   theme_extra_builtin_palettes'

keys F6 'text:printf "%s" $$ > shell.before; printf "\033[41m             \033[48;2;170;17;34m             \033[0m"' Return sleep:0.5
pixel 1000 740 FFFFFF
echo 'ok   theme_terminal_light'

set_theme themes/custom.json
pixel 1000 300 F9F2E6
pixel 20 400 EDE4D6
pixel 1000 740 101A20
count 260 500 900 280 55AACC 50
count 260 500 900 280 AA1122 50
keys 'text:printf "%s" $$ > shell.after' Return sleep:0.4
cmp "$WORK/project/shell.before" "$WORK/project/shell.after"
echo 'ok   theme_custom_terminal_palette'

printf '{"colors":{"background":"broken"}}' > "$CFG/themes/custom.json"
keys F5 sleep:0.8
pixel 1000 300 F9F2E6
pixel 1000 740 101A20
echo 'ok   theme_invalid_keeps_previous'

keys F9 ctrl+o ctrl+a "text:$CFG/themes/custom.json" Return sleep:0.5 ctrl+a \
    'text:{"base":"dark","colors":{"background":"#202830"},"terminal":{"background":"#091015"}}' ctrl+s sleep:0.8
pixel 1000 300 202830
pixel 1000 740 091015
echo 'ok   theme_save_reloads'

set_theme themes/missing.json
pixel 1000 300 202830
pixel 1000 740 091015
echo 'ok   theme_missing_keeps_previous'

keys ctrl+k ctrl+t text:light Escape sleep:0.3
pixel 1000 300 202830
echo 'ok   theme_cancel'
keys ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
if kill -0 "$LIVE_PID" 2>/dev/null; then cat "$WORK/editor.log"; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
printf 'def demo():\n    return 42\n' > "$WORK/expected.py"
cmp "$WORK/expected.py" "$WORK/project/a.py"
