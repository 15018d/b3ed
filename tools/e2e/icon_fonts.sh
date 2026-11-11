#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Внешние шрифты: настоящие пиксели дерева, ошибки, overrides и асинхронный zoom.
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
mkdir -p "$CFG/icon_themes/fonts" "$WORK/project"
printf 'int main() { return 0; }\n' > "$WORK/project/a.cpp"
printf '{}\n' > "$WORK/project/b.json"
FONT="$HERE/../../resources/fonts/fontawesome-free-6.7.2-solid.ttf"
cp "$FONT" "$CFG/icon_themes/fonts/symbols.ttf"
cat > "$CFG/settings.json" <<'JSON'
{"icon_theme":"icon_themes/custom.json","color_theme":"dark","caret_blink":false,"lsp":false,"git":false,"hot_exit":false}
JSON
cat > "$CFG/keybindings.json" <<'JSON'
[{"keys":["f5"],"command":"app.reload_config"},
 {"keys":["f7"],"command":"app.open_icon_theme"}]
JSON
cat > "$CFG/icon_themes/custom.json" <<'JSON'
{"fonts":{"symbols":{"path":"fonts/symbols.ttf"}},
 "icons":{"custom":{"font":"symbols","glyph":"U+F005","fallback":"source","color":"#FF00AA"}},
 "file_names":{"a.cpp":"custom"}}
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
settings[sys.argv[2]] = json.loads(sys.argv[3])
with open(sys.argv[1], 'w') as f: json.dump(settings, f)
PY
    keys F5 sleep:0.8
}
count FF00AA 20
count B3AE60
echo 'ok   icon_fonts_relative_resource'

printf 'broken font' > "$CFG/icon_themes/fonts/symbols.ttf"
keys F5 sleep:0.8
count FF00AA 20
echo 'ok   icon_fonts_invalid_keeps_previous'

cp "$FONT" "$CFG/icon_themes/fonts/symbols.ttf"
python3 - "$CFG/icon_themes/custom.json" <<'PY'
import json, sys
with open(sys.argv[1]) as f: theme = json.load(f)
theme['icons']['custom'].update(glyph='U+10FFFF', color='#00AACC')
with open(sys.argv[1], 'w') as f: json.dump(theme, f)
PY
keys F5 sleep:0.8
count 00AACC
absent FF00AA
echo 'ok   icon_fonts_missing_glyph_fallback'

keys F7 sleep:0.5 ctrl+a \
    'text:{"fonts":{"symbols":{"path":"fonts/symbols.ttf"}},"icons":{"custom":{"font":"symbols","glyph":"U+F004","color":"#FF00AA"}},"file_names":{"a.cpp":"custom"}}' \
    ctrl+s sleep:0.8
count FF00AA 20
absent 00AACC
echo 'ok   icon_fonts_save_reloads'

setting icon_theme_overrides '{"icons":{"custom":{"color":"#00AACC"}},"file_names":{"b.json":"custom"}}'
count 00AACC 40
absent FF00AA
absent B3AE60
echo 'ok   icon_fonts_user_overrides'

cp "$FONT" "$CFG/override.ttf"
rm "$CFG/icon_themes/fonts/symbols.ttf"
setting icon_theme_overrides '{"fonts":{"symbols":{"path":"override.ttf"}},"icons":{"custom":{"glyph":"U+F005","color":"#AA44FF"}},"file_names":{"b.json":"custom"}}'
count AA44FF 40
absent 00AACC
echo 'ok   icon_fonts_override_relative_resource'

setting icon_theme_overrides '{"file_names":{"a.cpp":"undefined"}}'
count AA44FF 40
echo 'ok   icon_fonts_bad_override_keeps_previous'

# None должен отключать значки даже при неверных overrides и удалённом шрифте.
setting icon_theme '"none"'
absent AA44FF
setting icon_theme_overrides '{"fonts":{"symbols":{"path":"override.ttf"}},"icons":{"custom":{"color":"#FF00AA"}}}'
setting icon_theme '"icon_themes/custom.json"'
count FF00AA 20
echo 'ok   icon_fonts_disable_restore'

keys ctrl+equal ctrl+equal ctrl+equal sleep:1
count FF00AA 40
keys ctrl+0 sleep:1
count FF00AA 20
echo 'ok   icon_fonts_zoom'

keys ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
if kill -0 "$LIVE_PID" 2>/dev/null; then cat "$WORK/editor.log"; exit 1; fi
wait "$LIVE_PID"
LIVE_PID=''
if grep -Eq 'Sanitizer|runtime error:' "$WORK/editor.log"; then cat "$WORK/editor.log"; exit 1; fi
printf 'int main() { return 0; }\n' > "$WORK/expected.cpp"
cmp "$WORK/expected.cpp" "$WORK/project/a.cpp"
echo 'ok   icon_fonts_clean_exit'
