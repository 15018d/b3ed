#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Изменения видны в дереве и гаттере, а blame открывается для чтения.
set -euo pipefail
if ! command -v git >/dev/null; then
    echo 'skip git_display: git is not installed'
    exit 0
fi
if [[ -z "${B3ED_E2E_IN_XVFB:-}" ]]; then
    export B3ED_E2E_IN_XVFB=1
    exec xvfb-run -a -s '-screen 0 1600x1000x24' bash "$0" "$@"
fi
unset WAYLAND_DISPLAY
export SDL_VIDEO_DRIVER=x11
export GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null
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
PROJECT="$WORK/project"
CFG="$XDG_CONFIG_HOME/b3ed"
mkdir -p "$PROJECT" "$CFG"
git -C "$PROJECT" init -q --template=
printf 'original\nold\n' > "$PROJECT/sample.txt"
git -C "$PROJECT" add sample.txt
git -C "$PROJECT" -c user.name='E2E Author' -c user.email=e2e@example.com -c commit.gpgsign=false commit -qm initial
cp "$PROJECT/.git/index" "$WORK/index.before"
printf 'original\nworking\n' > "$WORK/expected"
cp "$WORK/expected" "$PROJECT/sample.txt"
printf '%s\n' '{"git":true,"color_theme":"dark","file_dialogs":"builtin","caret_blink":false,"plugins":false}' > "$CFG/settings.json"
printf '%s\n' '[{"keys":["f6"],"command":"git.blame_file"}]' > "$CFG/keybindings.json"
"$B3ED" --no-session "$PROJECT" "$PROJECT/sample.txt" > "$WORK/editor.log" 2>&1 &
LIVE_PID=$!
sleep "${B3ED_E2E_STARTUP:-3}"
keys() { python3 "$HERE/xkeys.py" "$@"; }
wait_for_marker() {
    for _ in {1..25}; do
        if python3 "$HERE/xpixels.py" count "$@" 10 >/dev/null 2>&1; then return; fi
        sleep 0.15
    done
    python3 "$HERE/xpixels.py" count "$@" 10
}

wait_for_marker 0 38 250 140 6CA6E0
wait_for_marker 262 66 64 140 375FAD
echo 'ok   git_display_marks'

tab_bar() { python3 "$HERE/xpixels.py" hash 270 35 730 30; }
before=$(tab_bar)
keys F6
for _ in {1..25}; do [[ $(tab_bar) != "$before" ]] && break; sleep 0.15; done
if [[ $(tab_bar) == "$before" ]]; then
    echo 'FAIL git_display_blame_read_only: blame tab did not open'
    exit 1
fi
keys text:edited-blame ctrl+a ctrl+c ctrl+n ctrl+v ctrl+s ctrl+a "text:$WORK/blame.txt" Return
for _ in {1..30}; do [[ -f "$WORK/blame.txt" ]] && break; sleep 0.15; done
rg -q 'E2E Author.*original' "$WORK/blame.txt"
rg -q '\(uncommitted\).*working' "$WORK/blame.txt"
if rg -q 'edited-blame' "$WORK/blame.txt"; then
    echo 'FAIL git_display_blame_read_only: blame text was editable'
    exit 1
fi
cmp "$PROJECT/sample.txt" "$WORK/expected"
cmp "$PROJECT/.git/index" "$WORK/index.before"
echo 'ok   git_display_blame_read_only'

keys ctrl+q
for _ in {1..30}; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.2; done
if kill -0 "$LIVE_PID" 2>/dev/null; then
    echo 'FAIL git_display: editor did not quit'
    exit 1
fi
wait "$LIVE_PID"
LIVE_PID=''
if rg -q 'Sanitizer|runtime error:' "$WORK/editor.log"; then exit 1; fi
