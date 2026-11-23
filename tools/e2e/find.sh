#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Поиск и замена: фоновые результаты, каретка, полный контекст regex и Undo.
set -euo pipefail
if [[ -z "${B3ED_E2E_IN_XVFB:-}" ]]; then
    export B3ED_E2E_IN_XVFB=1
    exec xvfb-run -a -s '-screen 0 1600x1000x24' bash "$0" "$@"
fi
unset WAYLAND_DISPLAY
export SDL_VIDEO_DRIVER=x11
B3ED=${1:-build/debug/src/app/b3ed}
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
LIVE_PID=''
cleanup() {
    local code=$?
    if [[ $code -ne 0 ]]; then find "$WORK" -name editor.log -exec cat {} +; fi
    if [[ -n "$LIVE_PID" ]] && kill -0 "$LIVE_PID" 2>/dev/null; then
        kill -TERM "$LIVE_PID" || true
        wait "$LIVE_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT
export XDG_CONFIG_HOME="$WORK/config" XDG_STATE_HOME="$WORK/state" XDG_DATA_HOME="$WORK/data"
mkdir -p "$XDG_CONFIG_HOME/b3ed"
cat > "$XDG_CONFIG_HOME/b3ed/settings.json" <<'JSON'
{"hot_exit":false,"caret_blink":false,"git":false,"lsp":false,"auto_complete":false}
JSON
cat > "$XDG_CONFIG_HOME/b3ed/keybindings.json" <<'JSON'
[{"keys":["f6"],"command":"editor.insert","args":{"text":"é🙂"}}]
JSON
check() {
    local name=$1 initial=$2 expected=$3 mode=$4 query=$5 replacement=$6; shift 6
    if [[ -n "${B3ED_E2E_FILTER:-}" && "$name" != *"$B3ED_E2E_FILTER"* ]]; then return; fi
    local file="$WORK/$name.txt" log="$WORK/editor.log"
    printf '%s' "$initial" > "$file"
    "$B3ED" --no-session "$file" > "$log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    local -a setup=(ctrl+h)
    if [[ "$mode" == find* ]]; then setup=(ctrl+f); fi
    if [[ "$mode" == *regex ]]; then setup+=(alt+r); fi
    setup+=("text:$query")
    if [[ "$mode" != find* ]]; then
        setup+=(Tab)
        if [[ "$replacement" == unicode ]]; then setup+=(F6); else setup+=("text:$replacement"); fi
    fi
    python3 "$HERE/xkeys.py" "${setup[@]}" "$@" ctrl+s sleep:0.3 ctrl+q
    for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then echo "FAIL $name: did not quit"; return 1; fi
    wait "$LIVE_PID"
    LIVE_PID=''
    python3 - "$file" "$expected" <<'PY'
from pathlib import Path
import sys
p=Path(sys.argv[1]);actual=p.read_text()
assert actual==sys.argv[2],(p.name,actual,sys.argv[2])
PY
    if rg -q 'Sanitizer|runtime error:' "$log"; then cat "$log"; return 1; fi
    echo "ok   $name"
}
check replace_long 'cat cat cat' 'elephant X cat' plain cat elephant Return sleep:0.2 Escape text:X
check replace_lookahead 'foobar foobar' 'Xbar Ybar' regex 'foo(?=bar)' X Return sleep:0.2 Escape text:Y
check replace_lookahead_capture 'foobar foobar' 'barbar Ybar' regex 'foo(?=(bar))' '$1' Return sleep:0.2 Escape text:Y
check replace_full_context_branch 'foo foo' '-foo Y' regex '(foo$)|(foo(?= ))' '$1-$2' Return sleep:0.2 Escape text:Y
check replace_long_undo 'cat cat cat' 'X cat cat' plain cat elephant Return sleep:0.2 Escape ctrl+z text:X
check replace_long_redo 'cat cat cat' 'elephant! cat cat' plain cat elephant Return sleep:0.2 Escape ctrl+z ctrl+shift+z text:!
check replace_delete_adjacent 'catcatcat' 'Xcat' plain cat '' Return sleep:0.2 Escape text:X
check replace_inserted_match 'cat cat cat' 'cat! X cat' plain cat 'cat!' Return sleep:0.2 Escape text:X
check replace_unicode 'cat cat cat' 'é🙂 X cat' plain cat unicode Return sleep:0.2 Escape text:X
check replace_all_regression 'cat cat cat' 'elephant elephant elephant' plain cat elephant ctrl+alt+Return sleep:0.2 Escape
check find_next_queue 'x1 x2 x3' 'x1 x2 Y3' find x '' Return Return sleep:0.3 Escape text:Y
check find_previous_nonoverlap 'aaaaa' 'aaZa' find aa '' shift+Return sleep:0.3 Escape text:Z
check find_regex_context 'xfoo foo' 'xfoo Z' find_regex '\bfoo' '' shift+Return sleep:0.3 Escape text:Z
check find_query_change 'ab cd ab' 'ab Z ab' find ab '' ctrl+a text:cd sleep:0.3 Escape text:Z
check find_invalid_recovery 'ab ab' 'ab Z' find_regex '(' '' ctrl+a text:ab Return sleep:0.3 Escape text:Z
check find_multicursors 'ab ab ab' 'Z Z Z' find ab '' alt+Return sleep:0.3 text:Z
check find_after_close 'ab ab ab' 'ab Z ab' find ab '' Escape F3 sleep:0.3 text:Z
check find_undo_refresh 'ab ab' 'Z ab' find ab '' Escape text:X ctrl+z ctrl+f text:ab sleep:0.3 Escape text:Z

check replace_repeated 'cat cat cat' 'X X cat' plain cat X Return Return sleep:0.3 Escape
check replace_all_undo 'cat cat cat' 'Z cat cat' plain cat X ctrl+alt+Return sleep:0.3 Escape ctrl+z text:Z
check replace_invalid_recovery 'cat cat' 'X cat' regex '(cat)' '$9' Return sleep:0.2 ctrl+a text:X Return sleep:0.3 Escape
