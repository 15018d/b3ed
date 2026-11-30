#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Поиск ссылок/определений: настоящие команды и окно, управляемый LSP-сервер.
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
# F6 — маркер видимой панели ссылок: неверный поздний ответ не должен её воскресить.
cat > "$XDG_CONFIG_HOME/b3ed/keybindings.json" <<'JSON'
[{"keys":["f6"],"command":"editor.insert","args":{"text":"!"},
  "context":[{"key":"overlay_name","operand":"lsp_references"}]}]
JSON
INITIAL=$'int café;\nint f() { return café; }\n'
OTHER='/* é😀 */ café'
check() {
    local name=$1 mode=$2 expected_a=$3 expected_b=$4; shift 4
    local dir="$WORK/$name" log="$WORK/$name.log"
    mkdir -p "$dir"
    printf '%s' "$INITIAL" > "$dir/a.c"
    local other_file="$dir/b other.c"
    if [[ "$mode" == cross_root ]]; then mkdir -p "$dir/sub"; other_file="$dir/sub/b other.c"; fi
    printf '%s' "$OTHER" > "$other_file"
    python3 - "$HERE/navigation_server.py" "$mode" "$XDG_CONFIG_HOME/b3ed/settings.json" <<'PY'
import json, sys
with open(sys.argv[3], 'w') as f:
    json.dump({"hot_exit": False, "auto_complete": False, "lsp": True, "lsp_servers": {
        "clangd": {"command": [sys.executable, sys.argv[1], sys.argv[2]]}}}, f)
PY
    "$B3ED" --no-session "$dir/a.c" > "$log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    python3 "$HERE/xkeys.py" "$@"
    if [[ "$mode" == changed_pending || "$mode" == changed_ready ]]; then
        printf 'external\n' > "$dir/a.c"
        python3 "$HERE/xkeys.py" sleep:2 Return Escape text:X
    fi
    python3 "$HERE/xkeys.py" ctrl+s sleep:0.3 ctrl+q
    for _ in {1..20}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then cat "$log"; echo "FAIL $name: did not quit"; return 1; fi
    if ! wait "$LIVE_PID"; then cat "$log"; return 1; fi
    LIVE_PID=''
    local a b
    a=$(cat "$dir/a.c"; printf x); a=${a%x}
    b=$(cat "$other_file"; printf x); b=${b%x}
    if [[ "$a" != "$expected_a" || "$b" != "$expected_b" ]] || grep -Eq 'Sanitizer|runtime error:' "$log"; then
        printf 'FAIL %s\nwant a: %q\ngot a:  %q\nwant b: %q\ngot b:  %q\n' "$name" "$expected_a" "$a" "$expected_b" "$b"
        cat "$log"
        return 1
    fi
    echo "ok   $name"
}
check references_select basic $'int café;\nint f() { return name; }\n' "$OTHER" shift+F12 sleep:1 Down Return text:name
check references_filter basic "$INITIAL" '/* é😀 */ name' shift+F12 sleep:1 'text:b other.c' Return text:name
check references_cancel delay "${INITIAL}X" "$OTHER" ctrl+End shift+F12 Escape sleep:1.5 F6 text:X
check references_empty none "${INITIAL}X" "$OTHER" ctrl+End shift+F12 sleep:1 Return Escape text:X
check references_error error "${INITIAL}X" "$OTHER" ctrl+End shift+F12 sleep:1 Return Escape text:X
check references_unsupported unsupported "${INITIAL}X" "$OTHER" ctrl+End shift+F12 text:X
check references_sync sync $'// unsaved\nint café;\nint f() { return name; }\n' "$OTHER" ctrl+Home 'text:// unsaved' Return shift+F12 sleep:1 Down Return text:name
check definition_single single $'int Xcafé;\nint f() { return café; }\n' "$OTHER" ctrl+End F12 sleep:1 text:X
check definition_choose basic "$INITIAL" '/* é😀 */ Xcafé' F12 sleep:1 'text:b other.c' Return text:X
check definition_cancel delay "${INITIAL}X" "$OTHER" ctrl+End F12 Escape sleep:1.5 text:X
check references_replace delay "${INITIAL}X" "$OTHER" ctrl+End shift+F12 ctrl+shift+p sleep:1.5 Escape F6 text:X
check definition_other_root cross_root "$INITIAL" '/* é😀 */ Xcafé' F12 sleep:1.5 text:X
check references_changed_pending changed_pending $'external\nX' "$OTHER" ctrl+End shift+F12 sleep:0.1
check references_changed_ready changed_ready $'external\nX' "$OTHER" ctrl+End shift+F12 sleep:1
