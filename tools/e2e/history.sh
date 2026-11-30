#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# История успешных переходов: клавиши, выделения, сплиты, правки и закрытые файлы.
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
[{"keys":["f6"],"command":"app.navigate_back"},
 {"keys":["f7"],"command":"app.navigate_forward"},
 {"keys":["f8"],"command":"app.split_right"},
 {"keys":["f10"],"command":"app.save_all"}]
JSON
A=$'/* é😀 */ a\nline two\n'
B=$'/* é😀 */ b\nline two\n'
C=$'/* é😀 */ c\nline two\n'
AX=$'/* é😀 */ Xa\nline two\n'
BX=$'/* é😀 */ Xb\nline two\n'
CX=$'/* é😀 */ Xc\nline two\n'
check() {
    local name=$1 mode=$2 want_a=$3 want_b=$4 want_c=$5; shift 5
    if [[ "$name" != ${B3ED_E2E_FILTER:-*} ]]; then return 0; fi
    local dir="$WORK/$name" log="$WORK/$name.log"
    mkdir -p "$dir"
    printf '%s' "$A" > "$dir/a.c"
    printf '%s' "$B" > "$dir/b.c"
    printf '%s' "$C" > "$dir/c.c"
    if [[ "$mode" == binary ]]; then printf '\0\0\0\0' >> "$dir/b.c"; fi
    if [[ "$mode" == real ]]; then printf 'int f() { return 1; }\nint x = f();\n' > "$dir/a.c"; fi
    python3 - "$HERE/history_server.py" "$mode" "$XDG_CONFIG_HOME/b3ed/settings.json" <<'PY'
import json, sys
with open(sys.argv[3], 'w') as f:
    json.dump({'hot_exit': False, 'auto_complete': False, 'lsp': True, 'lsp_servers': {
        'clangd': {'command': ['clangd'] if sys.argv[2] == 'real' else [sys.executable, sys.argv[1], sys.argv[2]]}}}, f)
PY
    "$B3ED" --no-session "$dir/a.c" > "$log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    python3 "$HERE/xkeys.py" ctrl+Home End Left "$@"
    if [[ "$mode" == missing_back ]]; then
        python3 - "$dir/b.c" <<'PY'
import pathlib, sys
pathlib.Path(sys.argv[1]).unlink()
PY
        python3 "$HERE/xkeys.py" F6 sleep:0.8 text:X
    elif [[ "$mode" == external ]]; then
        printf 'é\nother\n' > "$dir/a.c"
        python3 "$HERE/xkeys.py" F6 sleep:0.8 text:X
    fi
    python3 "$HERE/xkeys.py" Escape F10 sleep:0.4 ctrl+q
    for _ in {1..25}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then cat "$log"; echo "FAIL $name: did not quit"; return 1; fi
    if ! wait "$LIVE_PID"; then cat "$log"; return 1; fi
    LIVE_PID=''
    python3 - "$dir" "$want_a" "$want_b" "$want_c" "$mode" <<'PY'
import pathlib, sys
for name, expected in zip(('a.c', 'b.c', 'c.c'), sys.argv[2:]):
    path = pathlib.Path(sys.argv[1]) / name
    if name == 'b.c' and sys.argv[5] == 'binary':
        expected += '\0' * 4
    actual = path.read_text() if path.exists() else '-'
    assert actual == expected, f'{name}: expected {expected!r}, got {actual!r}'
assert not (pathlib.Path(sys.argv[1]) / 'missing.c').exists(), 'Navigation created a missing file'
PY
    if grep -Eq 'Sanitizer|runtime error:' "$log"; then cat "$log"; return 1; fi
    echo "ok   $name"
}
check history_back basic "$AX" "$B" "$C" F12 sleep:0.8 alt+Left text:X
check history_forward basic "$A" "$BX" "$C" F12 sleep:0.8 F6 alt+Right text:X
check history_chain basic "$AX" "$B" "$C" F12 sleep:0.8 F12 sleep:0.8 F6 F6 text:X
check history_chain_forward basic "$A" "$B" "$CX" F12 sleep:0.8 F12 sleep:0.8 F6 F6 F7 F7 text:X
check history_departure basic "$A" $'/* é😀 */ bX\nline two\n' "$C" F12 sleep:0.8 Right F6 F7 text:X
check history_selection basic $'/* é😀 */ X\nline two\n' "$B" "$C" shift+Right F12 sleep:0.8 F6 text:X
check history_multi_cursor basic $'/* é😀 */ Xa\nline twoX\n' "$B" "$C" ctrl+alt+Down F12 sleep:0.8 F6 text:X
check history_multi_definition multi "$AX" "$B" "$C" F12 sleep:0.4 Return sleep:0.8 F6 text:X
check history_reference basic "$A" $'/* é😀 */ X\nline two\n' "$C" shift+F12 sleep:0.4 Return sleep:0.8 F6 F7 text:X
check history_branch basic "$A" "$BX" "$C" F12 sleep:0.8 F12 sleep:0.8 F6 alt+1 F12 sleep:0.8 F7 text:X
check history_noop same "$AX" "$B" "$C" F12 sleep:0.8 F6 F7 text:X
check history_missing missing "$AX" "$B" "$C" F12 sleep:0.8 F6 text:X
check history_cancel delay "$AX" "$B" "$C" F12 Escape sleep:1.2 F6 text:X
check history_replace delay "$AX" "$B" "$C" F12 ctrl+shift+p sleep:1.2 Escape F6 text:X
check history_reopen_source basic "$AX" "$B" "$C" F12 sleep:0.8 ctrl+Tab ctrl+w F6 sleep:0.8 text:X
check history_reopen_target basic "$A" "$BX" "$C" F12 sleep:0.8 F6 ctrl+Tab ctrl+w F7 sleep:0.8 text:X
check history_rebase basic $'// header\n/* é😀 */ Xa\nline two\n' "$B" "$C" F12 sleep:0.8 ctrl+Tab ctrl+Home 'text:// header' Return ctrl+Tab F6 text:X
check history_rebase_undo basic "$AX" "$B" "$C" F12 sleep:0.8 ctrl+Tab ctrl+Home text:header ctrl+z ctrl+Tab F6 text:X
check history_split basic "$AX" "$B" "$C" F8 F12 sleep:0.8 F6 text:X
check history_split_origin basic "$A" "$BX" "$C" F8 F12 sleep:0.8 ctrl+1 F12 sleep:0.8 F6 ctrl+2 text:X
check history_split_closed basic "$AX" "$B" "$C" F8 F12 sleep:0.8 ctrl+Tab ctrl+w F6 sleep:0.8 text:X
check history_skip_missing missing_back "$AX" '-' "$C" F12 sleep:0.8 F12 sleep:0.8 alt+2 ctrl+w
check history_reopen_changed external $'éX\nother\n' "$B" "$C" F12 sleep:0.8 ctrl+Tab ctrl+w
check history_binary_target binary "$A" "$BX" "$C" F12 sleep:0.8 F6 F7 text:X
check history_binary_reopen binary "$A" "$BX" "$C" F12 sleep:0.8 F6 ctrl+Tab ctrl+w F7 sleep:0.8 text:X
if command -v clangd >/dev/null; then
    check history_clangd real $'int f() { return 1; }\nint x = Xf();\n' "$B" "$C" ctrl+End Up Home Right Right Right Right Right Right Right Right F12 sleep:1 F6 text:X
else
    echo 'skip history_clangd: clangd is not installed'
fi
