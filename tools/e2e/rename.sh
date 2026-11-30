#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Переименование символов: обычные вкладки, отмена, undo и отклонение всего неверного плана.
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
# F6 сохраняет все вкладки, F7 вставляет маркер только при видимой панели Rename.
cat > "$XDG_CONFIG_HOME/b3ed/keybindings.json" <<'JSON'
[{"keys":["f6"],"command":"app.save_all"},
 {"keys":["f7"],"command":"editor.insert","args":{"text":"!"},"context":[{"key":"overlay_name","operand":"lsp_rename"}]}]
JSON
INITIAL=$'int café;\nint f() { return café; }\n'
OTHER=$'/* é😀 */ café\n'
RENAMED=$'int name;\nint f() { return name; }\n'
RENAMED_OTHER=$'/* é😀 */ name\n'
check() {
    local name=$1 mode=$2 expected_a=$3 expected_b=$4; shift 4
    if [[ "$name" != ${B3ED_E2E_FILTER:-*} ]]; then return 0; fi
    local dir="$WORK/$name" log="$WORK/$name.log"
    mkdir -p "$dir"
    printf '%s' "$INITIAL" > "$dir/a.c"
    local other_file="$dir/b.c"
    if [[ "$mode" == foreign ]]; then mkdir -p "$dir/sub"; other_file="$dir/sub/b.c"; fi
    printf '%s' "$OTHER" > "$other_file"
    python3 - "$HERE/rename_server.py" "$mode" "$XDG_CONFIG_HOME/b3ed/settings.json" <<'PY'
import json, sys
with open(sys.argv[3], 'w') as f:
    json.dump({"hot_exit": False, "auto_complete": False, "lsp": True, "lsp_servers": {
        "clangd": {"command": ["clangd"] if sys.argv[2] == "real" else [sys.executable, sys.argv[1], sys.argv[2]]}}}, f)
PY
    local files=("$dir/a.c")
    if [[ "$mode" == foreign ]]; then files=("$other_file" "$dir/a.c"); fi
    "$B3ED" --no-session "${files[@]}" > "$log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    python3 "$HERE/xkeys.py" ctrl+Home Right Right Right Right "$@"
    if [[ "$mode" == changed ]]; then
        printf 'external\n' > "$dir/a.c"
        python3 "$HERE/xkeys.py" sleep:1.5 Escape
    fi
    python3 "$HERE/xkeys.py" F6 sleep:0.3 ctrl+q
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
check rename_multi normal "$RENAMED" "$RENAMED_OTHER" F2 sleep:0.5 text:name Return sleep:1.5
check rename_metadata metadata $'// unsaved\n'"$RENAMED" "$RENAMED_OTHER" ctrl+Home 'text:// unsaved' Return Right Right Right Right F2 sleep:0.5 text:name Return sleep:1.5
check rename_plain plain "$RENAMED" "$RENAMED_OTHER" F2 sleep:0.5 text:name Return sleep:1.5
check rename_direct direct "$RENAMED" "$RENAMED_OTHER" F2 text:name Return sleep:1.5
check rename_default prepare_default "$RENAMED" "$RENAMED_OTHER" F2 sleep:0.5 text:name Return sleep:1.5
check rename_undo normal "$INITIAL" "$RENAMED_OTHER" F2 sleep:0.5 text:name Return sleep:1.5 ctrl+z
check rename_cancel delay "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return Escape sleep:1.5 F7
check rename_prepare_cancel prepare_delay "$INITIAL" "$OTHER" F2 Escape sleep:1.5 F7
check rename_prepare_null prepare_null "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return Escape
check rename_version version "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return sleep:1.5 Escape
check rename_ranges bad_range "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return sleep:1.5 Escape
check rename_surrogate surrogate "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return sleep:1.5 Escape
check rename_overlap overlap "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return sleep:1.5 Escape
check rename_resource resource "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return sleep:1.5 Escape
check rename_missing missing "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return sleep:1.5 Escape
check rename_error error "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return sleep:1.5 Escape
check rename_null null "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return sleep:1.5
check rename_unsupported unsupported "$INITIAL" "$OTHER" F2
check rename_name_changed name_changed "$INITIAL" "$OTHER" F2 sleep:0.5 text:name Return text:other sleep:1.5 Escape
check rename_changed changed $'external\n' "$OTHER" F2 sleep:0.5 text:name Return sleep:0.1
# Несохранённая вставка перед символом должна быть отправлена серверу до rename.
check rename_sync sync $'// unsaved\nint name;\nint f() { return name; }\n' "$RENAMED_OTHER" ctrl+Home 'text:// unsaved' Return Right Right Right Right F2 sleep:0.5 text:name Return sleep:1.5
if command -v clangd >/dev/null; then
    check rename_clangd real "$RENAMED" "$OTHER" F2 sleep:1 text:name Return sleep:2
else
    echo "skip rename_clangd: clangd is not installed"
fi
check rename_foreign_unsaved foreign "$INITIAL" "${OTHER}dirty" ctrl+Tab ctrl+End text:dirty ctrl+Tab ctrl+Home Right Right Right Right F2 sleep:0.5 text:name Return sleep:1.5 Escape
