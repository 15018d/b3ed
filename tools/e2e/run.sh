#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# End-to-end проверки редактора: живое окно, настоящий ввод с клавиатуры (XTEST),
# сохранение на диск, сравнение файла с ожидаемым.
#   tools/e2e/run.sh [путь к b3ed]     (нужен X11-дисплей: рабочий стол, WSLg или Xvfb)
set -uo pipefail

# По умолчанию — в изолированном виртуальном X-сервере (Xvfb): ввод пользователя на
# рабочем столе не вмешивается в сценарии. На живом дисплее (смотреть глазами):
# B3ED_E2E_LIVE=1 tools/e2e/run.sh
if [[ -z "${B3ED_E2E_LIVE:-}" && -z "${B3ED_E2E_IN_XVFB:-}" ]]; then
    if command -v xvfb-run >/dev/null; then
        export B3ED_E2E_IN_XVFB=1
        exec xvfb-run -a -s "-screen 0 1600x1000x24" "$0" "$@"
    fi
    echo "note: xvfb-run not found — running on the live display (don't touch the keyboard)" >&2
fi

B3ED=${1:-build/debug/src/app/b3ed}
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
# Герметичность: личные настройки разработчика (~/.config/b3ed) не влияют на сценарии.
export XDG_CONFIG_HOME="$WORK/config"
STARTUP=${B3ED_E2E_STARTUP:-3}  # секунд на появление окна и получение фокуса
failed=0

# scenario <имя> <ожидаемое содержимое (printf-формат)> <шаги xkeys...>
# Переменная KEYBINDINGS (JSON) — пользовательский keybindings.json для этого сценария.
scenario() {
    local name=$1 expected=$2; shift 2
    local file="$WORK/$name.txt"
    mkdir -p "$XDG_CONFIG_HOME/b3ed"
    if [[ -n "${KEYBINDINGS:-}" ]]; then
        printf '%s' "$KEYBINDINGS" > "$XDG_CONFIG_HOME/b3ed/keybindings.json"
    else
        rm -f "$XDG_CONFIG_HOME/b3ed/keybindings.json"
    fi
    "$B3ED" "$file" >"$WORK/$name.log" 2>&1 &
    local pid=$!
    sleep "$STARTUP"
    python3 "$HERE/xkeys.py" "$@" ctrl+s sleep:0.5 "${QUIT_KEY:-ctrl+q}"
    for _ in 1 2 3 4 5 6 7 8 9 10; do kill -0 "$pid" 2>/dev/null || break; sleep 0.3; done
    if kill -0 "$pid" 2>/dev/null; then
        echo "FAIL $name: editor did not quit"; kill -TERM "$pid"; failed=1; return
    fi
    wait "$pid"; local code=$?
    local got; got=$(cat "$file" 2>/dev/null; printf x); got=${got%x}
    local want; want=$(printf "$expected"; printf x); want=${want%x}
    if [[ $code -ne 0 || "$got" != "$want" ]] || grep -q Sanitizer "$WORK/$name.log"; then
        echo "FAIL $name (exit $code)"; echo "  want: $(printf %q "$want")"; echo "  got:  $(printf %q "$got")"
        failed=1
    else
        echo "ok   $name"
    fi
}

scenario typing         'Hello, World!\nsecond line'   'text:Hello, World!' Return 'text:second line'
scenario undo_by_word   'one '                         'text:one two' ctrl+z
scenario auto_indent    '    x\n    y'                 Tab text:x Return text:y
scenario multi_cursor   'aa!\nbb!\ncc!'                text:aa Return text:bb Return text:cc ctrl+Home ctrl+alt+Down ctrl+alt+Down End 'text:!'
scenario next_occurrence 'Z Z x'                       'text:ab ab x' Home ctrl+d ctrl+d text:Z
scenario line_ops       'b\na\nb'                      text:a Return text:b ctrl+shift+d ctrl+Home ctrl+shift+k End Return text:a
scenario copy_line      'a\na\nb'                      text:a Return text:b ctrl+Home ctrl+c ctrl+v

# Пользовательский keybindings.json: аккорд с аргументами, переназначение, отключение.
KEYBINDINGS='[
    { "keys": ["ctrl+k", "ctrl+t"], "command": "editor.insert", "args": {"text": "TODO: "} },
    { "keys": ["ctrl+d"], "command": "editor.duplicate_line" },
    { "keys": ["ctrl+q"], "command": "" },
    { "keys": ["ctrl+alt+q"], "command": "app.quit" },
]' QUIT_KEY=ctrl+alt+q \
scenario user_keybindings 'TODO: x\nTODO: x'           ctrl+k ctrl+t text:x ctrl+d ctrl+q

# Контекст: Tab после буквы вставляет "()", в остальных случаях — обычный отступ.
KEYBINDINGS='[
    { "keys": ["tab"], "command": "editor.insert", "args": {"text": "()"},
      "context": [{ "key": "preceding_text", "operator": "regex_match", "operand": ".*\\w$", "match_all": true }] },
]' \
scenario context_tab    '    ab()'                      text:ab Tab Home Tab
exit $failed
