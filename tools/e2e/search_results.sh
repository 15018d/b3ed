#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Find in Files: полные диапазоны, фоновые переходы, история и недоступные файлы.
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
[{"keys":["f6"],"command":"app.split_right"},
 {"keys":["f7"],"command":"app.navigate_back"},
 {"keys":["f8"],"command":"app.navigate_forward"},
 {"keys":["f9"],"command":"app.save_all"}]
JSON
check() {
    local name=$1 initial=$2 expected=$3 query=$4 mode=$5 action=$6; shift 6
    if [[ -n "${B3ED_E2E_FILTER:-}" && "$name" != *"$B3ED_E2E_FILTER"* ]]; then return; fi
    local dir="$WORK/$name" log="$WORK/logs/$name/editor.log"
    mkdir -p "$dir" "$WORK/logs/$name"
    printf '%s' "$initial" > "$dir/target.txt"
    "$B3ED" --no-session "$dir" > "$log" 2>&1 &
    LIVE_PID=$!
    sleep "${B3ED_E2E_STARTUP:-3}"
    if [[ "$action" == open || "$action" == open_remove ]]; then
        python3 "$HERE/xkeys.py" ctrl+p text:target.txt Return sleep:0.5 ctrl+End text:!
    fi
    local -a setup=(ctrl+shift+f)
    if [[ "$mode" == regex ]]; then setup+=(alt+r); fi
    python3 "$HERE/xkeys.py" "${setup[@]}" "text:$query" Return sleep:0.8
    case "$action" in
        remove|open_remove) rm "$dir/target.txt" ;;
        shorten) printf 'x\nkeep\ntail\n' > "$dir/target.txt" ;;
        unicode) printf 'aaé🙂tail\nkeep\n' > "$dir/target.txt" ;;
    esac
    python3 "$HERE/xkeys.py" "$@" F9 sleep:0.3 ctrl+q
    for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then echo "FAIL $name: did not quit"; return 1; fi
    wait "$LIVE_PID"
    LIVE_PID=''
    python3 - "$dir/target.txt" "$expected" <<'PY'
from pathlib import Path
import sys
p=Path(sys.argv[1])
if sys.argv[2]=='-':
    assert not p.exists(), 'Navigation recreated a deleted file'
else:
    actual=p.read_text()
    assert actual==sys.argv[2],(p.parent.name,actual,sys.argv[2])
PY
    if rg -q 'Sanitizer|runtime error:' "$log"; then cat "$log"; return 1; fi
    echo "ok   $name"
}
check results_closed 'before needle after' 'before X after' needle plain '' F4 sleep:0.5 text:X
check results_open 'before needle after' 'before X after!' needle plain open F4 sleep:0.5 text:X
check results_open_removed 'before needle after' 'before X after!' needle plain open_remove F4 sleep:0.5 text:X ctrl+s
check results_enter 'before needle after' 'before X after' needle plain '' ctrl+Home Down Return sleep:0.5 text:X
check results_unicode 'é🙂 needle tail' 'é🙂 X tail' needle plain '' F4 sleep:0.5 text:X
check results_multiline $'before foo\nbar after' 'before X after' 'foo\nbar' regex '' F4 sleep:0.5 text:X
check results_newline $'before\nafter' 'beforeXafter' '\n' regex '' F4 sleep:0.5 text:X
LONG=$(python3 -c 'print("a" * 700, end="")')
check results_long "before $LONG after" 'before X after' 'a{700}' regex '' F4 sleep:0.5 text:X
check results_next 'needle needle' 'needle X' needle plain '' F4 sleep:0.5 F4 text:X
check results_previous 'needle needle' 'needle X' needle plain '' shift+F4 sleep:0.5 text:X
check results_wrap 'needle needle' 'X needle' needle plain '' F4 sleep:0.5 F4 F4 text:X
check results_history 'before needle after' 'before X after' needle plain '' F4 sleep:0.5 F7 F8 text:X
check results_history_reopen 'before needle after' 'before X after' needle plain '' F4 sleep:0.5 F7 ctrl+Tab ctrl+w F8 sleep:0.5 text:X
check results_split 'before needle after' 'before X after' needle plain '' F6 F4 sleep:0.5 F7 F8 text:X
check results_removed 'before needle after' '-' needle plain remove F4 sleep:0.5 text:X
check results_closed_list 'before needle after' 'before needle after' needle plain '' ctrl+w F4 sleep:0.5 text:X
check results_shortened $'long before needle\nkeep\ntail\n' $'xX\nkeep\ntail\n' needle plain shorten F4 sleep:0.5 text:X
check results_changed_unicode 'aaaneedle' $'aaXail\nkeep\n' needle plain unicode F4 sleep:0.5 text:X
check results_changed_unicode_end 'needle' $'X🙂tail\nkeep\n' needle plain unicode F4 sleep:0.5 text:X
