#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Значки проверяются по пикселям дерева: настройки, правила, цвета, reload и масштаб.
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
CFG="$XDG_CONFIG_HOME/b3ed"
mkdir -p "$CFG/icon_themes" "$WORK/project/alpha"
printf 'int main() { return 0; }\n' > "$WORK/project/a.cpp"
for file in b.json c.txt d.png e.tar.gz f.bin z.unknown; do printf 'data\n' > "$WORK/project/$file"; done
cat > "$CFG/settings.json" <<'JSON'
{"icon_theme":"builtin","color_theme":"dark","caret_blink":false,"lsp":false,"git":false,"hot_exit":false}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f6"],"command":"app.select_icon_theme"},
 {"keys":["f7"],"command":"app.open_icon_theme"}]
JSON
"$B3ED" --no-session "$WORK/project" "$WORK/project/a.cpp" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys() { python3 "$HERE/xkeys.py" "$@"; }
count() { python3 "$HERE/xpixels.py" count 0 32 250 400 "$1" "${2:-10}"; }
absent() { python3 "$HERE/xpixels.py" absent 0 32 250 400 "$1"; }
setting() {
    python3 - "$CFG/settings.json" "$1" "$2" <<'PY'
import json, sys
with open(sys.argv[1]) as f: settings = json.load(f)
settings[sys.argv[2]] = sys.argv[3]
with open(sys.argv[1], 'w') as f: json.dump(settings, f)
PY
    keys F5 sleep:0.8
}
for color in D5B778 56A8F5 B3AE60 A1A3AB 6AAB73 C77DBB 7A7E85; do count "$color"; done
echo 'ok   icons_builtin'

keys F6 text:none sleep:0.2 Return sleep:0.8
absent D5B778
absent 56A8F5
python3 - "$CFG/settings.json" <<'PY'
import json, sys
with open(sys.argv[1]) as f: assert json.load(f)['icon_theme'] == 'none'
PY
echo 'ok   icons_disable'

keys F6 'text:b3ed file icons' sleep:0.2 Return sleep:0.8
count D5B778
count 56A8F5
echo 'ok   icons_select_builtin'

cat > "$CFG/icon_themes/custom.json" <<'JSON'
{"name":"Custom","base":"builtin","icons":{"custom-source":{"builtin":"image","color":"#FF00AA"}},
 "file_names":{"a.cpp":"custom-source"},"extensions":{"CPP":"config","tar.gz":"binary"},
 "folder_names":{"alpha":"archive"},"file":"document"}
JSON
setting icon_theme icon_themes/custom.json
count FF00AA
absent 56A8F5
echo 'ok   icons_custom_rules'

setting color_theme light
count 986801
count 953800
count FF00AA
absent D5B778
echo 'ok   icons_light_colors'

printf '{"extensions":{"cpp":"undefined"}}' > "$CFG/icon_themes/custom.json"
keys F5 sleep:0.8
count FF00AA
echo 'ok   icons_invalid_keeps_previous'

keys F7 sleep:0.5 ctrl+a \
    'text:{"icons":{"custom":{"builtin":"source","color":"#00AACC"}},"file_names":{"a.cpp":"custom"}}' \
    ctrl+s sleep:0.8
count 00AACC
absent FF00AA
echo 'ok   icons_save_reloads'

setting icon_theme icon_themes/missing.json
count 00AACC
echo 'ok   icons_missing_keeps_previous'

setting color_theme missing-color.json
setting icon_theme icon_themes/custom.json
count 00AACC
python3 "$HERE/xpixels.py" pixel 1000 300 FFFFFF
echo 'ok   icons_color_error_independent'

keys ctrl+equal ctrl+equal sleep:0.5
count 00AACC
keys ctrl+0 sleep:0.5
echo 'ok   icons_zoom'

keys F6 text:none Escape sleep:0.3
count 00AACC
echo 'ok   icons_cancel'

# Строки и выделение после перестроений сохраняют обычную клавиатурную навигацию.
keys ctrl+shift+e Home Down Down Return 'text://' ctrl+s sleep:0.4
printf '//int main() { return 0; }\n' > "$WORK/expected.cpp"
cmp "$WORK/expected.cpp" "$WORK/project/a.cpp"
keys ctrl+z ctrl+s sleep:0.3 ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
if kill -0 "$LIVE_PID" 2>/dev/null; then cat "$WORK/editor.log"; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
printf 'int main() { return 0; }\n' > "$WORK/expected.cpp"
cmp "$WORK/expected.cpp" "$WORK/project/a.cpp"
echo 'ok   icons_navigation'
