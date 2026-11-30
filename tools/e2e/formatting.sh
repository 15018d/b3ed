#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Форматирование документа/выделения: реальные команды, undo и защита от старых ответов.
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
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then kill -TERM "$LIVE_PID"; fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
mkdir -p "$XDG_CONFIG_HOME/b3ed"
cat > "$XDG_CONFIG_HOME/b3ed/keybindings.json" <<'JSON'
[{"keys":["f6"],"command":"lsp.format_document"},
 {"keys":["f7"],"command":"lsp.format_selection"},
 {"keys":["f8"],"command":"editor.insert","args":{"text":"!"},"context":[{"key":"formatting_pending"}]},
 {"keys":["f9"],"command":"lsp.restart"},
 {"keys":["f10"],"command":"app.save_all"}]
JSON
INITIAL=$'/* é😀 */ int x=1;\nint y=2;\n'
FORMATTED=$'/* é😀 */ int x = 1;\nint y = 2;\n'
SELECTION=$'/* é😀 */ int x = 1;\nint y=2;\n'
OTHER=$'other\n'
check() {
    local name=$1 mode=$2 expected_a=$3 expected_b=$4; shift 4
    if [[ "$name" != ${B3ED_E2E_FILTER:-*} ]]; then return 0; fi
    local dir="$WORK/$name" log="$WORK/$name.log"
    mkdir -p "$dir"
    printf '%s' "$INITIAL" > "$dir/a.c"
    if [[ "$mode" == crlf ]]; then printf '%s' "${INITIAL//$'\n'/$'\r\n'}" > "$dir/a.c"; fi
    if [[ "$mode" == detected ]]; then printf '/* é😀 */ int x=1;\n\tint y=2;\n' > "$dir/a.c"; fi
    if [[ "$mode" == real ]]; then
        printf 'int f(){return 1;}\n' > "$dir/a.c"
        printf 'BasedOnStyle: LLVM\nIndentWidth: 2\nColumnLimit: 100\n' > "$dir/.clang-format"
    fi
    printf '%s' "$OTHER" > "$dir/b.c"
    python3 - "$HERE/formatting_server.py" "$mode" "$XDG_CONFIG_HOME/b3ed/settings.json" <<'PY'
import json, sys
settings = {"hot_exit": False, "auto_complete": False, "lsp": True, "lsp_servers": {
    "clangd": {"command": ["clangd"] if sys.argv[2] == "real" else [sys.executable, sys.argv[1], sys.argv[2]]}}}
if sys.argv[2] == "options":
    settings.update({"tab_size": 8, "detect_indentation": False,
                     "[c]": {"tab_size": 2, "translate_tabs_to_spaces": False}})
with open(sys.argv[3], 'w') as f:
    json.dump(settings, f)
PY
    "$B3ED" --no-session "$dir/b.c" "$dir/a.c" > "$log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    python3 "$HERE/xkeys.py" "$@"
    if [[ "$mode" == external ]]; then
        printf 'external\n' > "$dir/a.c"
        python3 "$HERE/xkeys.py" sleep:1.5
    fi
    python3 "$HERE/xkeys.py" F10 sleep:0.3 ctrl+q
    for _ in {1..20}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then cat "$log"; echo "FAIL $name: did not quit"; return 1; fi
    if ! wait "$LIVE_PID"; then cat "$log"; return 1; fi
    LIVE_PID=''
    local a b
    a=$(cat "$dir/a.c"; printf x); a=${a%x}
    b=$(cat "$dir/b.c"; printf x); b=${b%x}
    if [[ "$a" != "$expected_a" || "$b" != "$expected_b" ]] || grep -Eq 'Sanitizer|runtime error:' "$log"; then
        printf 'FAIL %s\nwant a: %q\ngot a:  %q\nwant b: %q\ngot b:  %q\n' "$name" "$expected_a" "$a" "$expected_b" "$b"
        cat "$log"
        return 1
    fi
    echo "ok   $name"
}
check format_document normal "$FORMATTED" "$OTHER" F6 sleep:1
check format_metadata metadata "${FORMATTED}X" "$OTHER" ctrl+End text:X F6 sleep:1
check format_selection normal "$SELECTION" "$OTHER" ctrl+Home End shift+Home F7 sleep:1
check format_selection_utf8 selection_utf8 "$SELECTION" "$OTHER" ctrl+Home End shift+Home F7 sleep:1
check format_empty_selection normal "$INITIAL" "$OTHER" F7 sleep:1
check format_multi_selection normal "$INITIAL" "$OTHER" ctrl+Home ctrl+alt+Down shift+Right F7 sleep:1
check format_undo normal "$INITIAL" "$OTHER" F6 sleep:1 ctrl+z
check format_noop_undo noop "$INITIAL" "$OTHER" ctrl+End text:X F6 sleep:1 ctrl+z
check format_cancel delay "$INITIAL" "$OTHER" F6 Escape sleep:1.5 F8
check format_typing delay "${INITIAL}X" "$OTHER" F6 ctrl+End text:X sleep:1.5 F8
check format_selection_changed delay "$INITIAL" "$OTHER" ctrl+Home End shift+Home F7 Right sleep:1.5
check format_cursor_move delay "${FORMATTED:0:1}X${FORMATTED:1}" "$OTHER" F6 ctrl+Home Right sleep:1.5 text:X
check format_switch delay "$INITIAL" "Z${OTHER}" F6 ctrl+Tab sleep:1.5 text:Z
check format_restart delay "X${INITIAL}" "$OTHER" F6 F9 sleep:2 F8 text:X
check format_close delay "$INITIAL" "$OTHER" F6 ctrl+w sleep:1.5 ctrl+shift+t
check format_supersede supersede "$FORMATTED" "$OTHER" F6 F6 sleep:2.5
check format_external external $'external\n' "$OTHER" F6 sleep:0.1
check format_error error "$INITIAL" "$OTHER" F6 sleep:1 F8
check format_null null "$INITIAL" "$OTHER" F6 sleep:1 F8
check format_malformed malformed "$INITIAL" "$OTHER" F6 sleep:1
check format_bad_range bad_range "$INITIAL" "$OTHER" F6 sleep:1
check format_surrogate surrogate "$INITIAL" "$OTHER" F6 sleep:1
check format_overlap overlap "$INITIAL" "$OTHER" F6 sleep:1
check format_object object "$INITIAL" "$OTHER" F6 sleep:1
check format_unsupported unsupported "$INITIAL" "$OTHER" F6 sleep:1
check format_options options "$FORMATTED" "$OTHER" F6 sleep:1
check format_detected detected $'/* é😀 */ int x = 1;\n\tint y = 2;\n' "$OTHER" F6 sleep:1
check format_crlf crlf "${FORMATTED//$'\n'/$'\r\n'}" "$OTHER" F6 sleep:1
check format_sync sync "${FORMATTED}int z = 3;"$'\n' "$OTHER" ctrl+End 'text:int z=3;' Return F6 sleep:1
check format_keyboard normal "$FORMATTED" "$OTHER" shift+alt+f sleep:1
check format_selection_keyboard normal "$SELECTION" "$OTHER" ctrl+Home End shift+Home ctrl+k ctrl+f sleep:1
check format_multi_cursor_undo normal $'!/* é😀 */ int x=1;\n!int y=2;\n' "$OTHER" ctrl+Home ctrl+alt+Down F6 sleep:1 ctrl+z text:!
if command -v clangd >/dev/null; then
    check format_clangd real $'int f() { return 1; }\n' "$OTHER" F6 sleep:1.5
else
    echo "skip format_clangd: clangd is not installed"
fi
