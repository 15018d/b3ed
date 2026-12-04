#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Автодополнение в настоящем окне с управляемым сервером (без установленного clangd).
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
# F6 доказывает, что подсказка параметров действительно видна, через контекст кеймапа.
cat > "$XDG_CONFIG_HOME/b3ed/keybindings.json" <<'JSON'
[{"keys":["f6"],"command":"editor.insert","args":{"text":"!"},"context":[{"key":"signature_help_visible"}]}]
JSON
check() {
    local name=$1 mode=$2 initial=$3 expected=$4; shift 4
    if [[ -n "${B3ED_E2E_FILTER:-}" && "$name" != *"$B3ED_E2E_FILTER"* ]]; then return; fi
    local file="$WORK/$name.c" log="$WORK/$name.log"
    printf '%s' "$initial" > "$file"
    python3 - "$HERE/completion_server.py" "$mode" "$XDG_CONFIG_HOME/b3ed/settings.json" <<'PY'
import json, sys
with open(sys.argv[3], 'w') as f:
    json.dump({"hot_exit": False, "auto_complete": sys.argv[2] == "automatic", "signature_help": True, "lsp": True, "lsp_servers": {
        "clangd": {"command": [sys.executable, sys.argv[1], sys.argv[2]]}}}, f)
PY
    "$B3ED" --no-session "$file" > "$log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    python3 "$HERE/xkeys.py" "$@" ctrl+s sleep:0.3 ctrl+q
    for _ in {1..20}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then cat "$log"; echo "FAIL $name: did not quit"; return 1; fi
    if ! wait "$LIVE_PID"; then cat "$log"; return 1; fi
    LIVE_PID=''
    local got; got=$(cat "$file"; printf x); got=${got%x}
    if [[ "$got" != "$expected" ]] || grep -Eq 'Sanitizer|runtime error:' "$log"; then
        printf 'FAIL %s\nwant: %q\ngot:  %q\n' "$name" "$expected" "$got"
        cat "$log"
        return 1
    fi
    echo "ok   $name"
}
check completion_snippet normal '' 'square(42)' text:squ ctrl+space sleep:1 Tab text:42
check completion_rebase edits '' $'// include\nsquare(42)\n// imported' text:squ ctrl+space sleep:1 text:a Tab text:42
check completion_pending delay '' 'square(42)' text:squ ctrl+space text:ar sleep:1.5 Tab text:42
check completion_cancel delay '' $'squ\n' text:squ ctrl+space Escape sleep:1.5 Return
check completion_suffix normal 'squTAIL' 'square(42)' Home Right Right Right ctrl+space sleep:1 Tab text:42
check completion_incomplete incomplete '' 'square(42)' text:squ ctrl+space sleep:1 text:a sleep:1 Tab text:42
check completion_undo edits '' 'squa' text:squ ctrl+space sleep:1 text:a Tab ctrl+z
check completion_signature normal '' 'square(!)' text:squ ctrl+space sleep:1 Tab sleep:1 F6

check completion_automatic automatic '' 'square(42)' text:squ sleep:1 Tab text:42
check completion_member automatic '' 'obj.square(42)' text:obj text:. sleep:1 Tab text:42
check completion_navigation choices '' 'squash' text:squ ctrl+space sleep:1 Down Tab
check completion_signature_close normal '' 'square(int x)' text:squ ctrl+space sleep:1 Tab sleep:1 End Left Right sleep:1 F6
check completion_incomplete_pending incomplete_delay '' 'square(42)' text:squ ctrl+space text:ar sleep:2.5 Tab text:42

check completion_snippet_navigation snippet '' 'square(x, x, two)X!' text:squ ctrl+space sleep:1 Tab text:x Tab alt+Down Tab text:!
check completion_snippet_extra_edits snippet_edits '' $'// include\nsquare(x, x, two)X!\n// imported' text:squ ctrl+space sleep:1 Tab text:x Tab alt+Down Tab text:!
check completion_snippet_utf16 snippet_utf16 '😀 squ' $'// include\n😀 square(x, x, one)X!\n// imported' End ctrl+space sleep:1 Tab text:x Tab Tab text:!
