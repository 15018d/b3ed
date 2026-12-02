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

# В Xvfb — только X11: на Wayland-рабочем столе SDL иначе выберет Wayland, и окно откроется
# на рабочем столе, а нажатия XTEST уйдут в пустой Xvfb.
if [[ -n "${B3ED_E2E_IN_XVFB:-}" ]]; then
    unset WAYLAND_DISPLAY
    export SDL_VIDEO_DRIVER=x11
fi

B3ED=${1:-build/debug/src/app/b3ed}
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
# Герметичность: личные настройки и сессия разработчика (~/.config/b3ed, ~/.local/state/b3ed)
# не влияют на сценарии.
export XDG_CONFIG_HOME="$WORK/config"
export XDG_STATE_HOME="$WORK/state"
export XDG_DATA_HOME="$WORK/data"  # корзина (Move to Trash) — не настоящая
STARTUP=${B3ED_E2E_STARTUP:-3}  # секунд на появление окна и получение фокуса
failed=0

# Каждый запуск — с чистой сессией (иначе окно восстановит файлы прошлого сценария);
# KEEP_SESSION=1 — перезапуск, который должен её восстановить.
fresh_session() { [[ -n "${KEEP_SESSION:-}" ]] || rm -rf "$XDG_STATE_HOME"; }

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
    fresh_session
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
scenario keyboard_column 'aXc\nxX\nAXC' 'text:abc' Return 'text:x' Return 'text:ABC' ctrl+Home Right alt+shift+Right alt+shift+Down alt+shift+Down text:X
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

# ---- палитра команд: выполнение, отмена, команда действует на основной редактор
scenario palette_run    'abc\nabc'                     text:abc ctrl+shift+p text:dupl sleep:0.2 Return
scenario palette_cancel 'ab'                           text:a ctrl+shift+p text:zz Escape text:b
scenario palette_target 'y'                            text:x ctrl+shift+p 'text:select all' sleep:0.2 Return text:y

# ---- автосохранение: проверяем файл, пока редактор ещё работает
# live <имя> <settings.json или ""> <шаги xkeys...> — запустить и выполнить шаги (без выхода).
live() {
    local name=$1 settings=$2; shift 2
    LIVE_FILE="$WORK/$name.txt"
    mkdir -p "$XDG_CONFIG_HOME/b3ed"
    rm -f "$XDG_CONFIG_HOME/b3ed/keybindings.json" "$XDG_CONFIG_HOME/b3ed/settings.json"
    [[ -n "$settings" ]] && printf '%s' "$settings" > "$XDG_CONFIG_HOME/b3ed/settings.json"
    fresh_session
    "$B3ED" "$LIVE_FILE" >"$WORK/$name.log" 2>&1 &
    LIVE_PID=$!
    sleep "$STARTUP"
    python3 "$HERE/xkeys.py" "$@"
}
# expect_file <имя> <ожидаемое содержимое (printf-формат)>
expect_file() {
    local got; got=$(cat "$LIVE_FILE" 2>/dev/null; printf x); got=${got%x}
    local want; want=$(printf "$2"; printf x); want=${want%x}
    if [[ "$got" != "$want" ]]; then
        echo "FAIL $1"; echo "  want: $(printf %q "$want")"; echo "  got:  $(printf %q "$got")"; failed=1
        kill -TERM "$LIVE_PID" 2>/dev/null; return 1
    fi
}
# finish <имя> <шаги выхода...> — редактор должен завершиться сам, без ошибок санитайзеров.
# LOG=<сценарий> — чей лог проверять (выход посреди сценария, например «<имя>_quit»).
finish() {
    local name=$1; shift
    local log="$WORK/${LOG:-$name}.log"
    python3 "$HERE/xkeys.py" "$@"
    for _ in 1 2 3 4 5 6 7 8 9 10; do kill -0 "$LIVE_PID" 2>/dev/null || break; sleep 0.3; done
    if kill -0 "$LIVE_PID" 2>/dev/null; then
        echo "FAIL $name: editor did not quit"; kill -TERM "$LIVE_PID"; failed=1; return
    fi
    wait "$LIVE_PID"; local code=$?
    if [[ $code -ne 0 ]] || grep -q Sanitizer "$log"; then echo "FAIL $name (exit $code)"; failed=1; return; fi
    echo "ok   $name"
}

# После задержки — сохранено; выход без вопросов (несохранённого нет).
live autosave_delay '{ "auto_save": "after_delay", "auto_save_delay": 200 }' text:hello sleep:1 &&
    expect_file autosave_delay 'hello' && finish autosave_delay ctrl+q

# Включение одной командой из палитры: пишет settings.json и сразу действует.
# Запас 4 с при задержке 1 с: под нагрузкой (debug + ASan + llvmpipe) цикл может
# простаивать дольше обычного — проверяем, что сохранение происходит само, а не скорость.
live autosave_toggle '' ctrl+shift+p 'text:toggle auto save' sleep:0.2 Return text:hi sleep:4 &&
    expect_file autosave_toggle 'hi' &&
    if grep -q '"auto_save": "after_delay"' "$XDG_CONFIG_HOME/b3ed/settings.json"; then
        finish autosave_toggle ctrl+q
    else
        echo "FAIL autosave_toggle: settings.json not updated"; failed=1; kill -TERM "$LIVE_PID"
    fi

# Файл изменён другой программой, пока есть несохранённые правки, — автосохранение
# его не перезаписывает (без правок файл просто перечитывается: см. external_reload).
live autosave_conflict '{ "auto_save": "after_delay", "auto_save_delay": 1500 }' text:a &&
    { printf 'external' > "$LIVE_FILE"; sleep 2.5; } &&
    expect_file autosave_conflict 'external' && finish autosave_conflict ctrl+q

# on_focus_change: открыли палитру — редактор потерял фокус — сохранено.
live autosave_focus '{ "auto_save": "on_focus_change" }' text:z ctrl+shift+p sleep:0.5 &&
    expect_file autosave_focus 'z' && finish autosave_focus Escape ctrl+q

# Выход с включённым автосохранением сохраняет несохранённое (задержка ещё не прошла).
live autosave_quit '{ "auto_save": "after_delay", "auto_save_delay": 600000 }' text:q &&
    finish autosave_quit ctrl+q && expect_file autosave_quit 'q'


# ---- вкладки: несколько файлов в одном окне
# tabs <имя> <settings.json или ""> <файлы через пробел> <шаги xkeys...> — запустить с
# файлами из $WORK/<имя>/ (активен последний) и выполнить шаги; выход — через finish.
# Файлов нет ("") — запуск без аргументов (с KEEP_SESSION=1 — восстановление сессии).
# Переменная KEYBINDINGS (JSON) — пользовательский keybindings.json.
tabs() {
    local name=$1 settings=$2 files=$3; shift 3
    TAB_DIR="$WORK/$name"; mkdir -p "$TAB_DIR" "$XDG_CONFIG_HOME/b3ed"
    rm -f "$XDG_CONFIG_HOME/b3ed/keybindings.json" "$XDG_CONFIG_HOME/b3ed/settings.json"
    [[ -n "$settings" ]] && printf '%s' "$settings" > "$XDG_CONFIG_HOME/b3ed/settings.json"
    [[ -n "${KEYBINDINGS:-}" ]] && printf '%s' "$KEYBINDINGS" > "$XDG_CONFIG_HOME/b3ed/keybindings.json"
    local args=(); for f in $files; do args+=("$TAB_DIR/$f"); done
    fresh_session
    "$B3ED" "${args[@]}" >>"$WORK/$name.log" 2>&1 &
    LIVE_PID=$!
    sleep "$STARTUP"
    python3 "$HERE/xkeys.py" "$@"
}
# expect_tab <имя> <файл> <ожидаемое содержимое или "-" — файла нет>
expect_tab() {
    local f="$TAB_DIR/$2"
    if [[ "$3" == "-" ]]; then
        [[ ! -e "$f" ]] && return 0
        echo "FAIL $1: $2 should not exist"; failed=1; kill -TERM "$LIVE_PID" 2>/dev/null; return 1
    fi
    LIVE_FILE=$f expect_file "$1" "$3"
}

# Переключение: Ctrl+PgUp — предыдущая вкладка, Alt+1 — первая.
tabs tabs_switch '' 'a.txt b.txt c.txt' text:C ctrl+s ctrl+Prior text:B ctrl+s alt+1 text:A ctrl+s sleep:0.3 &&
    expect_tab tabs_switch a.txt 'A' && expect_tab tabs_switch b.txt 'B' && expect_tab tabs_switch c.txt 'C' &&
    finish tabs_switch ctrl+q

# Esc и повторное Ctrl+W сохраняют правки; закрывает только явный выбор Discard Changes.
tabs tabs_close '' 'c.txt' ctrl+n text:lost ctrl+w Escape ctrl+w ctrl+w Down Down Return text:C ctrl+s sleep:0.3 &&
    expect_tab tabs_close c.txt 'C' && finish tabs_close ctrl+q

# Ctrl+Shift+T возвращает закрытую вкладку.
tabs tabs_reopen '' 'd.txt e.txt' ctrl+w text:D ctrl+shift+t text:E ctrl+s ctrl+Tab ctrl+s sleep:0.3 &&
    expect_tab tabs_reopen e.txt 'E' && expect_tab tabs_reopen d.txt 'D' && finish tabs_reopen ctrl+q

# Без hot exit: выход с двумя несохранёнными файлами — подтверждение вторым Ctrl+Q, на диск ничего не пишется.
tabs tabs_quit '{ "hot_exit": false }' 'h.txt i.txt' text:I ctrl+Tab text:H ctrl+q sleep:0.3 &&
    if kill -0 "$LIVE_PID" 2>/dev/null; then
        finish tabs_quit ctrl+q && expect_tab tabs_quit h.txt - && expect_tab tabs_quit i.txt -
    else
        echo "FAIL tabs_quit: quit without confirmation"; failed=1
    fi

# Автосохранение on_focus_change: переход на другую вкладку сохраняет покинутую.
tabs tabs_auto_save '{ "auto_save": "on_focus_change" }' 'j.txt k.txt' text:K ctrl+Tab sleep:0.5 &&
    expect_tab tabs_auto_save k.txt 'K' && expect_tab tabs_auto_save j.txt - && finish tabs_auto_save ctrl+q


# ---- диалоги, папка проекта, меню (встроенный диалог: результат не зависит от портала)
BUILTIN='{ "file_dialogs": "builtin" }'

# Ctrl+O: в каталоге текущего файла набираем начало имени — Enter открывает.
mkdir -p "$WORK/open_dialog" && printf 'old' > "$WORK/open_dialog/b.txt"
tabs open_dialog "$BUILTIN" 'a.txt' ctrl+o text:b.t sleep:0.2 Return text:B ctrl+s sleep:0.3 &&
    expect_tab open_dialog b.txt 'Bold' && finish open_dialog ctrl+q

# Ctrl+S в безымянном файле — «Сохранить как»: стираем предложенное имя, вводим своё.
tabs save_as "$BUILTIN" '.' ctrl+n text:hello ctrl+s sleep:0.2 \
    BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace \
    text:note.txt sleep:0.2 Return sleep:0.3 &&
    expect_tab save_as note.txt 'hello' && finish save_as ctrl+q

# Дерево проекта с клавиатуры: фокус (Ctrl+Shift+E), вниз к каталогу, раскрыть, открыть файл.
mkdir -p "$WORK/folder_tree/sub" && : > "$WORK/folder_tree/sub/c.txt" && : > "$WORK/folder_tree/a.txt"
tabs folder_tree '' '.' ctrl+shift+e Down Right Down Return text:C ctrl+s sleep:0.3 &&
    expect_tab folder_tree sub/c.txt 'C' && expect_tab folder_tree a.txt '' && finish folder_tree ctrl+q

# Меню с клавиатуры: Alt+F, вниз до «Save» (разделители пропускаются), Enter. Набранная при
# открытом меню буква в редактор не попадает.
tabs menu_keys '' 'x.txt' text:X alt+f text:z Down Down Down Down Down sleep:0.2 Return sleep:0.3 &&
    expect_tab menu_keys x.txt 'X' && finish menu_keys ctrl+q


# ---- Ctrl+P, сплиты, внешние изменения
# Ctrl+P: индекс строится в фоне — даём ему мгновение; нечёткий поиск по имени.
mkdir -p "$WORK/goto_file/sub/deep" && : > "$WORK/goto_file/sub/deep/target.txt" && : > "$WORK/goto_file/other.txt"
tabs goto_file '' '.' ctrl+p sleep:0.5 text:targ sleep:0.3 Return text:T ctrl+s sleep:0.3 &&
    expect_tab goto_file sub/deep/target.txt 'T' && finish goto_file ctrl+q

# Ctrl+G: ":строка" в текущем файле.
mkdir -p "$WORK/goto_line" && printf 'a\nb\nc\n' > "$WORK/goto_line/f.txt"
tabs goto_line '' 'f.txt' ctrl+g text:3 sleep:0.2 Return text:X ctrl+s sleep:0.3 &&
    expect_tab goto_line f.txt 'a\nb\nXc\n' && finish goto_line ctrl+q

# Сплит одного файла: оба вида правят один документ.
tabs split_view '' 's.txt' text:A ctrl+backslash ctrl+End text:B ctrl+1 ctrl+End text:C ctrl+s sleep:0.3 &&
    expect_tab split_view s.txt 'ABC' && finish split_view ctrl+q

# Перенос вкладки в новую группу справа и переход между группами (Ctrl+1 / Ctrl+2).
tabs split_move '' 'x.txt y.txt' ctrl+alt+Right ctrl+1 text:X ctrl+s ctrl+2 text:Y ctrl+s sleep:0.3 &&
    expect_tab split_move x.txt 'X' && expect_tab split_move y.txt 'Y' && finish split_move ctrl+q

# Файл изменён снаружи, правок нет — перечитывается сам (наблюдатель, без смены фокуса).
mkdir -p "$WORK/external_reload" && printf 'old' > "$WORK/external_reload/w.txt"
tabs external_reload '' 'w.txt' sleep:0.3 &&
    { printf 'new' > "$WORK/external_reload/w.txt"; sleep 0.7; } &&
    python3 "$HERE/xkeys.py" ctrl+End 'text:!' ctrl+s sleep:0.3 &&
    expect_tab external_reload w.txt 'new!' && finish external_reload ctrl+q

# Изменён снаружи при несохранённых правках — правки не теряются; Revert File берёт версию с диска.
mkdir -p "$WORK/external_revert" && printf 'old' > "$WORK/external_revert/v.txt"
tabs external_revert '' 'v.txt' text:mine sleep:0.3 &&
    { printf 'theirs' > "$WORK/external_revert/v.txt"; sleep 0.7; } &&
    expect_tab external_revert v.txt 'theirs' &&
    python3 "$HERE/xkeys.py" ctrl+shift+p 'text:revert file' sleep:0.2 Return ctrl+s sleep:0.3 &&
    expect_tab external_revert v.txt 'theirs' && finish external_revert ctrl+q

# Новый файл, созданный снаружи, появляется в дереве сам.
mkdir -p "$WORK/tree_watch" && : > "$WORK/tree_watch/a.txt"
tabs tree_watch '' '.' sleep:0.3 &&
    { : > "$WORK/tree_watch/zzz.txt"; sleep 0.7; } &&
    python3 "$HERE/xkeys.py" ctrl+shift+e End Return text:Z ctrl+s sleep:0.3 &&
    expect_tab tree_watch zzz.txt 'Z' && finish tree_watch ctrl+q


# ---- поиск и замена
mkdir -p "$WORK/find_next" && printf 'x1 x2 x3' > "$WORK/find_next/f.txt"
tabs find_next '' 'f.txt' ctrl+f text:x Return Return Escape text:Y ctrl+s sleep:0.3 &&
    expect_tab find_next f.txt 'x1 x2 Y3' && finish find_next ctrl+q

mkdir -p "$WORK/replace_all" && printf 'a b a b a' > "$WORK/replace_all/f.txt"
tabs replace_all '' 'f.txt' ctrl+h text:a Tab text:X ctrl+alt+Return ctrl+s sleep:0.3 &&
    expect_tab replace_all f.txt 'X b X b X' && finish replace_all ctrl+q

mkdir -p "$WORK/replace_regex" && printf 'x=1 y=22' > "$WORK/replace_regex/f.txt"
tabs replace_regex '' 'f.txt' ctrl+h alt+r 'text:(\w)=(\d+)' Tab 'text:$2:\U$1' ctrl+alt+Return ctrl+s sleep:0.3 &&
    expect_tab replace_regex f.txt '1:X 22:Y' && finish replace_regex ctrl+q

mkdir -p "$WORK/find_all" && printf 'ab ab ab' > "$WORK/find_all/f.txt"
tabs find_all '' 'f.txt' ctrl+f text:ab alt+Return text:Z ctrl+s sleep:0.3 &&
    expect_tab find_all f.txt 'Z Z Z' && finish find_all ctrl+q

# Вкладку закрыли при открытой панели поиска (фокус переходит в оставшуюся вкладку) — подсветка
# совпадений не пишется в удалённый вид
# (было: use-after-free, в release — «double free or corruption»; санитайзер — провал сценария).
tabs find_close_tab '' 'a.txt b.txt' ctrl+f text:x sleep:0.3 ctrl+w sleep:0.5 text:A ctrl+s sleep:0.3 &&
    expect_tab find_close_tab a.txt 'A' && finish find_close_tab ctrl+q

# Find in Files: результаты во вкладке, F4 — к первому совпадению (оно выделено).
mkdir -p "$WORK/find_in_files/sub" && printf 'one needle' > "$WORK/find_in_files/a.txt" &&
    printf 'x\nneedle two' > "$WORK/find_in_files/sub/b.txt"
tabs find_in_files '' '.' ctrl+shift+f text:needle Return sleep:1 F4 text:N ctrl+s sleep:0.3 &&
    expect_tab find_in_files a.txt 'one N' && expect_tab find_in_files sub/b.txt 'x\nneedle two' &&
    finish find_in_files ctrl+q


# ---- подсветка синтаксиса: правки, отмена и смена синтаксиса при фоновом разборе
# (содержимое — точное; санитайзеры и TSan в логе — провал сценария).
mkdir -p "$WORK/syntax_edit" && printf 'def f(x):\n    return "s"  # c\n' > "$WORK/syntax_edit/a.py"
tabs syntax_edit '' 'a.py' ctrl+End 'text:print(f(1))' ctrl+z ctrl+shift+z ctrl+shift+p 'text:set syntax' sleep:0.2 Return \
    'text:plain' sleep:0.2 Return ctrl+shift+p 'text:set syntax' sleep:0.2 Return 'text:pyth' sleep:0.2 Return ctrl+s sleep:0.3 &&
    expect_tab syntax_edit a.py 'def f(x):\n    return "s"  # c\nprint(f(1))' && finish syntax_edit ctrl+q

# ---- языковые настройки и контекст языка
# "[python]": свой tab_size; привязка с "selector" срабатывает только в Python-файле.
KEYBINDINGS='[
    { "keys": ["ctrl+k", "ctrl+t"], "command": "editor.insert", "args": {"text": "#"},
      "context": [{ "key": "selector", "operand": "source.python" }] },
]' \
tabs language_settings '{ "tab_size": 4, "translate_tabs_to_spaces": true, "[python]": { "tab_size": 2 } }' 'b.txt a.py' \
    Tab text:x ctrl+k ctrl+t ctrl+s ctrl+Prior Tab text:y ctrl+k ctrl+t ctrl+s sleep:0.3 &&
    expect_tab language_settings a.py '  x#' && expect_tab language_settings b.txt '    y' &&
    finish language_settings ctrl+q

# ---- сессии: hot exit, восстановление раскладки и курсоров
# Hot exit: выход без вопросов, файл на диске не тронут; после перезапуска (без аргументов)
# правка и курсор на месте.
mkdir -p "$WORK/hot_exit" && printf 'abc' > "$WORK/hot_exit/h.txt"
tabs hot_exit '' 'h.txt' End text:1 && LOG=hot_exit finish hot_exit_quit ctrl+q && expect_tab hot_exit h.txt 'abc' &&
    KEEP_SESSION=1 tabs hot_exit '' '' text:2 ctrl+s sleep:0.3 &&
    expect_tab hot_exit h.txt 'abc12' && finish hot_exit ctrl+q

# Безымянный файл и папка проекта переживают перезапуск; «Сохранить как» — в папке проекта.
mkdir -p "$WORK/hot_exit_untitled"
tabs hot_exit_untitled "$BUILTIN" '.' ctrl+n text:draft && LOG=hot_exit_untitled finish hot_exit_untitled_quit ctrl+q &&
    KEEP_SESSION=1 tabs hot_exit_untitled "$BUILTIN" '' ctrl+s sleep:0.2 \
        BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace BackSpace \
        text:note.txt sleep:0.2 Return sleep:0.3 &&
    expect_tab hot_exit_untitled note.txt 'draft' && finish hot_exit_untitled ctrl+q

# Сплиты, активная группа и курсоры восстанавливаются.
mkdir -p "$WORK/session_splits" && printf 'x' > "$WORK/session_splits/x.txt" && printf 'y' > "$WORK/session_splits/y.txt"
tabs session_splits '' 'x.txt y.txt' ctrl+alt+Right End && LOG=session_splits finish session_splits_quit ctrl+q &&
    KEEP_SESSION=1 tabs session_splits '' '' text:2 ctrl+s ctrl+1 text:1 ctrl+s sleep:0.3 &&
    expect_tab session_splits y.txt 'y2' && expect_tab session_splits x.txt '1x' && finish session_splits ctrl+q

# ---- проекты: настройки папки и сессия на папку
# <папка>/.b3ed/settings.json — поверх пользовательских настроек.
mkdir -p "$WORK/project_settings/.b3ed" &&
    printf '{ "tab_size": 2, "translate_tabs_to_spaces": true }' > "$WORK/project_settings/.b3ed/settings.json"
tabs project_settings '{ "tab_size": 8 }' '. f.txt' Tab text:x ctrl+s sleep:0.3 &&
    expect_tab project_settings f.txt '  x' && finish project_settings ctrl+q

# Open Folder переключает окно на сессию другой папки: несохранённое папки A уходит в её
# сессию (на диск не пишется), `b3ed A` возвращает его.
mkdir -p "$WORK/folder_switch/A" "$WORK/folder_switch/B" && printf 'b' > "$WORK/folder_switch/B/b.txt"
tabs folder_switch "$BUILTIN" 'A A/a.txt' text:1 ctrl+k ctrl+o sleep:0.3 'text:../B/' sleep:0.3 Return sleep:0.5 \
    ctrl+p sleep:0.5 text:b.txt sleep:0.3 Return End text:2 ctrl+s sleep:0.3 &&
    expect_tab folder_switch B/b.txt 'b2' && expect_tab folder_switch A/a.txt - &&
    LOG=folder_switch finish folder_switch_quit ctrl+q &&
    KEEP_SESSION=1 tabs folder_switch "$BUILTIN" 'A' ctrl+s sleep:0.3 &&
    expect_tab folder_switch A/a.txt '1' && finish folder_switch ctrl+q

# ---- операции с файлами в дереве проекта
# Ctrl+N в дереве: имя с подкаталогом — каталоги создаются, файл открывается.
mkdir -p "$WORK/tree_new_file"
tabs tree_new_file '' '.' ctrl+shift+e ctrl+n sleep:0.2 'text:sub/new.txt' sleep:0.2 Return sleep:0.3 text:N ctrl+s sleep:0.3 &&
    expect_tab tree_new_file sub/new.txt 'N' && finish tree_new_file ctrl+q

# F2: выделено имя без расширения — набор заменяет его; открытая вкладка (с несохранённым)
# следует за файлом.
mkdir -p "$WORK/tree_rename" && : > "$WORK/tree_rename/r.txt"
tabs tree_rename '' '. r.txt' text:X ctrl+shift+e F2 sleep:0.2 text:s sleep:0.2 Return sleep:0.3 ctrl+s sleep:0.3 &&
    expect_tab tree_rename s.txt 'X' && expect_tab tree_rename r.txt - && finish tree_rename ctrl+q

# Delete: подтверждение, файл — в корзину (восстанавливаемо), не удалён насовсем.
mkdir -p "$WORK/tree_delete" && printf 'D' > "$WORK/tree_delete/d.txt"
tabs tree_delete '' '.' ctrl+shift+e Down Delete sleep:0.2 Return sleep:0.3 &&
    expect_tab tree_delete d.txt - &&
    if [[ "$(cat "$XDG_DATA_HOME/Trash/files/d.txt" 2>/dev/null)" == D ]]; then finish tree_delete ctrl+q
    else echo "FAIL tree_delete: not in trash"; failed=1; kill -TERM "$LIVE_PID"; fi

# Перетаскивание строки на каталог — перемещение (дерево: корень y≈46, sub y≈74, m.txt y≈102).
mkdir -p "$WORK/tree_drag/sub" && printf 'M' > "$WORK/tree_drag/m.txt"
tabs tree_drag '' '.' drag:60,102,60,74 sleep:0.5 &&
    expect_tab tree_drag sub/m.txt 'M' && expect_tab tree_drag m.txt - && finish tree_drag ctrl+q

# ---- git: отметки изменений (дифф с индексом), откат изменения, переход между изменениями
# git_repo <каталог> <файл> <закоммиченное (printf)> <рабочее (printf)> — репозиторий с одним коммитом.
git_repo() {
    mkdir -p "$1" && git -C "$1" init -q && printf "$3" > "$1/$2" && git -C "$1" add "$2" &&
        git -C "$1" -c user.name=E2E -c user.email=e2e@example.com -c commit.gpgsign=false commit -qm init &&
        printf "$4" > "$1/$2"
}
# Изменённая строка и удалённая строка — Revert Change возвращает обе (по одной).
git_repo "$WORK/git_revert" f.txt 'a\nb\nc\nd\n' 'a\nX\nc\n'
# Команда — клавишей (не палитрой): на медленных сборках (TSan) набор в палитре отстаёт от ввода.
KEYBINDINGS='[ { "keys": ["f6"], "command": "git.revert_change" } ]' \
tabs git_revert '' 'f.txt' sleep:2 ctrl+Home Down F6 ctrl+End F6 ctrl+s sleep:0.5 &&
    expect_tab git_revert f.txt 'a\nb\nc\nd\n' && finish git_revert ctrl+q

# Alt+F5 — к следующему изменению (строка 7).
git_repo "$WORK/git_next" g.txt '1\n2\n3\n4\n5\n6\n7\n8\n' '1\n2\n3\n4\n5\n6\nseven\n8\n'
tabs git_next '' 'g.txt' sleep:2 ctrl+Home alt+F5 'text:!' ctrl+s sleep:0.3 &&
    expect_tab git_next g.txt '1\n2\n3\n4\n5\n6\n!seven\n8\n' && finish git_next ctrl+q

# ---- языковой сервер (clangd, если установлен): правка до перехода — сервер видит текущий текст
if command -v clangd >/dev/null; then
    mkdir -p "$WORK/lsp_definition" &&
        printf 'int sq(int x) { return x; }\nint main(void) { return sq(2); }\n' > "$WORK/lsp_definition/m.c"
    # Вставили строку сверху (инкрементальная правка), F12 на вызове sq — к определению (строка 2).
    tabs lsp_definition '{ "lsp": true }' 'm.c' sleep:3 ctrl+Home Return Up 'text:int pad;' sleep:1 \
        ctrl+End Up Home Right Right Right Right Right Right Right Right Right Right Right Right \
        Right Right Right Right Right Right Right Right Right Right Right Right F12 sleep:1.5 text:X ctrl+s sleep:0.5 &&
        expect_tab lsp_definition m.c 'int pad;\nint Xsq(int x) { return x; }\nint main(void) { return sq(2); }\n' &&
        finish lsp_definition ctrl+q
else
    echo "skip lsp_definition: clangd is not installed"
fi

# ---- перетаскивание вкладок мышью (окно 1200×800; вкладки — в полосе на y≈52, шириной ~88 px)
# Вторую вкладку — к правому краю: новый сплит справа с ней; первая остаётся слева.
tabs tab_drag_split '' 'p.txt q.txt' drag:120,52,1150,400 sleep:0.3 text:Q ctrl+s ctrl+1 text:P ctrl+s sleep:0.3 &&
    expect_tab tab_drag_split q.txt 'Q' && expect_tab tab_drag_split p.txt 'P' && finish tab_drag_split ctrl+q

# Третью вкладку — в начало полосы: она становится первой (Alt+1).
tabs tab_drag_reorder '' 'r.txt s.txt t.txt' drag:210,52,5,52 sleep:0.3 ctrl+Tab alt+1 text:T ctrl+s sleep:0.3 &&
    expect_tab tab_drag_reorder t.txt 'T' && expect_tab tab_drag_reorder r.txt - && finish tab_drag_reorder ctrl+q

python3 "$HERE/tab_drag.py" "$B3ED" || failed=1
python3 "$HERE/editor_chrome.py" "$B3ED" || failed=1
python3 "$HERE/release_polish.py" "$B3ED" || failed=1
python3 "$HERE/resize_cursor.py" "$B3ED" || failed=1
python3 "$HERE/keymap.py" "$B3ED" || failed=1
python3 "$HERE/wrap_navigation.py" "$B3ED" || failed=1
bash "$HERE/comments.sh" "$B3ED" || failed=1
bash "$HERE/graphemes.sh" "$B3ED" || failed=1
bash "$HERE/indentation.sh" "$B3ED" || failed=1
bash "$HERE/brackets.sh" "$B3ED" || failed=1
bash "$HERE/smart_indent.sh" "$B3ED" || failed=1
bash "$HERE/symbols.sh" "$B3ED" || failed=1
bash "$HERE/snippets.sh" "$B3ED" || failed=1
bash "$HERE/recovery.sh" "$B3ED" || failed=1
bash "$HERE/find.sh" "$B3ED" || failed=1
python3 "$HERE/replace_async.py" "$B3ED" || failed=1
bash "$HERE/find_scope_history.sh" "$B3ED" || failed=1
bash "$HERE/search_results.sh" "$B3ED" || failed=1
python3 "$HERE/search_diagnostics.py" "$B3ED" || failed=1
python3 "$HERE/project_replace.py" "$B3ED" || failed=1
python3 "$HERE/gitignore.py" "$B3ED" || failed=1
python3 "$HERE/file_index_refresh.py" "$B3ED" || failed=1
python3 "$HERE/quick_selection.py" "$B3ED" || failed=1

# Управляемый LSP-сервер: дополнение, сниппеты, диапазоны, отмена, подсказки параметров.
bash "$HERE/completion.sh" "$B3ED" || failed=1
python3 "$HERE/completion_colors.py" "$B3ED" || failed=1
bash "$HERE/navigation.sh" "$B3ED" || failed=1
bash "$HERE/history.sh" "$B3ED" || failed=1
bash "$HERE/rename.sh" "$B3ED" || failed=1
bash "$HERE/formatting.sh" "$B3ED" || failed=1
bash "$HERE/code_actions.sh" "$B3ED" || failed=1
bash "$HERE/terminal.sh" "$B3ED" || failed=1
bash "$HERE/themes.sh" "$B3ED" || failed=1
python3 "$HERE/settings.py" "$B3ED" || failed=1
python3 "$HERE/settings_dialog.py" "$B3ED" || failed=1
python3 "$HERE/auto_save.py" "$B3ED" || failed=1
python3 "$HERE/async_save.py" "$B3ED" || failed=1
python3 "$HERE/async_read.py" "$B3ED" || failed=1
python3 "$HERE/session_restore.py" "$B3ED" || failed=1
python3 "$HERE/whitespace.py" "$B3ED" || failed=1
bash "$HERE/file_icons.sh" "$B3ED" || failed=1
bash "$HERE/icon_fonts.sh" "$B3ED" || failed=1
python3 "$HERE/font_fallback.py" "$B3ED" || failed=1
bash "$HERE/plugins.sh" "$B3ED" || failed=1
bash "$HERE/plugin_resources.sh" "$B3ED" || failed=1
bash "$HERE/plugin_languages.sh" "$B3ED" || failed=1
bash "$HERE/plugin_ui.sh" "$B3ED" || failed=1
bash "$HERE/plugin_panels.sh" "$B3ED" || failed=1
python3 "$HERE/plugin_forms.py" "$B3ED" || failed=1
python3 "$HERE/markdown.py" "$B3ED" || failed=1
python3 "$HERE/syntax_languages.py" "$B3ED" || failed=1
bash "$HERE/plugin_decorations.sh" "$B3ED" || failed=1
bash "$HERE/plugin_lifecycle.sh" "$B3ED" || failed=1
bash "$HERE/plugin_waits.sh" "$B3ED" || failed=1
bash "$HERE/plugin_files.sh" "$B3ED" || failed=1
bash "$HERE/plugin_notes.sh" "$B3ED" || failed=1
bash "$HERE/plugin_processes.sh" "$B3ED" || failed=1
bash "$HERE/plugin_http.sh" "$B3ED" || failed=1
bash "$HERE/plugin_settings.sh" "$B3ED" || failed=1

exit $failed
