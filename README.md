# b3ed

**b3ed** («би-три-эд», *be free editor*) — свободный модульный редактор кода на C++.
Из того же семейства, что и shell **b3sh**.

Цель — взять лучшее у трёх редакторов: скорость и отзывчивость Sublime Text,
кроссплатформенность (Linux, Windows, позже macOS — то, чего нет у Notepad++),
модульность и удобство VS Code. Без Electron: нативный код, собственный GPU-рендер,
плагины на Lua и C. И без телеметрии, встроенного ИИ, рекламы и прочего мусора.

> ⚠️ Проект в разработке (до 1.0). Уже можно работать: вкладки (перетаскиваются мышью) и
> сплиты, папка проекта с деревом файлов, меню, палитра команд, Ctrl+P, поиск и замена
> (в т. ч. regex) в файле и по файлам, подсветка синтаксиса (tree-sitter), мультикурсоры,
> автосохранение, сессии с восстановлением несохранённого (hot exit), слежение за внешними
> изменениями, настройки и клавиши в JSON (`b3ed <файлы или папка>`).
> Состояние и план — [docs/ROADMAP.md](docs/ROADMAP.md); как вести разработку — [CLAUDE.md](CLAUDE.md).

## Принципы

- **Свободный.** GPL-3.0-or-later, без телеметрии и сетевых запросов, без аккаунтов, без
  встроенного ИИ, без платных функций. Всё, что редактор знает о вас, — ваши конфиги.
- **Быстрый.** Старт < 150 мс, от нажатия до кадра < 8 мс, гигабайтные файлы без зависаний.
- **Модульный.** Всё, что делает редактор, — именованная команда; плагины на Lua и через стабильный C ABI.
- **Не блокирует ввод.** I/O, разбор, поиск (позже LSP и плагины) работают вне UI-потока.
- **Настраиваемый.** Настройки, клавиши и меню — JSON-файлы в формате Sublime Text.

Подробнее — в [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Сборка

Нужны CMake ≥ 3.25, Ninja и компилятор с C++20 (GCC ≥ 13, Clang ≥ 17, MSVC 2022).
Остальные зависимости CMake скачает сам (FetchContent).

```bash
# Ubuntu/Debian или Arch Linux: тулчейн и системные заголовки
./scripts/install-deps-ubuntu.sh   # или ./scripts/install-deps-arch.sh

cmake --preset debug             # Debug + ASan/UBSan
cmake --build --preset debug
ctest --preset debug

cmake --preset mingw && cmake --build --preset mingw   # кросс-сборка под Windows

cmake --preset release && cmake --build --preset release
./build/release/bench/b3ed_bench 256   # бенчмарк piece tree на 256 МБ
```

## Настройка

Как в Sublime Text — файлами JSON с комментариями и висячими запятыми:

- `~/.config/b3ed/settings.json` (Windows: `%APPDATA%\b3ed\settings.json`) — ваши настройки
  поверх встроенных. Изменения применяются на лету (при возврате в окно или сохранении
  файла в самом b3ed).
- `b3ed --print-default-settings` — все настройки с описаниями и значениями по умолчанию.
- Опечатка в ключе или неверный тип не ломают остальное: проблемный ключ пропускается,
  в статус-баре — подсказка (`unknown setting "tab_szie" (did you mean "tab_size"?)`).

```jsonc
{
    "font_face": "JetBrains Mono",
    "font_size": 16,
    "word_wrap": true,      // Alt+Z переключает на ходу
    "tab_size": 2,
    // Для языка (id — как в "file_associations"; "plain" — файлы без языка):
    "[python]": { "tab_size": 4 },
    "[c][cpp]": { "tab_size": 8, "translate_tabs_to_spaces": false },
    "[plain]": { "word_wrap": true },
}
```

Для языка задаются настройки вида — отступы, перенос, прокрутка (в
`--print-default-settings` они помечены `[per language]`); секция языка главнее общего
значения. Язык файла — по расширению, имени, shebang или выбранный командой Set Syntax.

### Папка проекта, диалоги, меню

- `b3ed путь/к/папке` (или File > Open Folder, Ctrl+K Ctrl+O, перетаскивание папки в окно) —
  дерево файлов слева. Ctrl+B — показать/скрыть, Ctrl+Shift+E — перейти в дерево
  (стрелки, Enter, буква — переход к имени, Esc — назад в редактор). Каталоги читаются
  при раскрытии, поэтому даже огромный репозиторий открывается мгновенно. Скрываемое —
  настройки `folder_exclude_patterns` и `file_exclude_patterns` (как в Sublime).
- Ctrl+O / Ctrl+Shift+S — системный диалог (xdg-портал на Linux, родной на Windows).
  Если его нет (минимальный WM, удалённая сессия) или `"file_dialogs": "builtin"` —
  встроенный: путь набирается с нечётким поиском, Tab дополняет, `~` — домой.
- Меню — тоже данные (Alt+F… или F10): Preferences > Menu открывает ваш `menu.json`, пункты с тем же
  `"id"` дописываются в существующее меню. Сочетания в меню берутся из кеймапа,
  галочки задаются условиями как `"context"` в `keybindings.json`.

```jsonc
[ { "id": "file", "children": [ { "caption": "-" }, { "caption": "Go to Tab 3", "command": "app.select_file", "args": { "index": 2 } } ] } ]
```

### Подсветка синтаксиса

tree-sitter, разбор в фоне (ввод не ждёт даже в огромных файлах): C, C++, Python, JavaScript,
JSON, Rust, Bash, Go. Язык — по расширению, имени файла или shebang; View > Set Syntax —
вручную; свои сопоставления — `"file_associations": { "*.h": "cpp" }`.

### Поиск

- Ctrl+F — поиск по мере набора: все совпадения подсвечены, счётчик «3 of 17», Enter /
  Shift+Enter — дальше / назад по кругу, Alt+Enter — все совпадения мультикурсором.
- Ctrl+H — замена: Enter в поле Replace — заменить и к следующему, Ctrl+Alt+Enter — все
  разом (один шаг undo). С регулярными выражениями: `$1`, `${name}`, `\U$1\E`.
- Ctrl+Shift+F — по файлам папки, в фоне; результаты появляются по мере нахождения во
  вкладке «Find Results». Открытые файлы ищутся с несохранёнными правками. Поле Where:
  `src, *.cpp, -build, -*.min.js` (каталоги, шаблоны имён, исключения).

### Сплиты и внешние изменения

- Сетка групп вкладок любой формы (меню Layout): каждую границу можно тянуть мышью,
  пустая группа закрывается сама, «Close All Splits» собирает всё в одну.
- Вкладку можно перетащить мышью: по полосе вкладок — поменять порядок или перенести в
  другую группу, в середину группы — перенести туда, к краю группы — открыть новый сплит
  с этой стороны. Куда она встанет, подсвечивается.
- Файл изменили снаружи (git checkout, форматтер, другой редактор): без несохранённых
  правок он перечитывается сам — одной правкой, Ctrl+Z вернёт прежний текст; с правками —
  ничего не теряется: предупреждение, автосохранение на паузе, File > Revert File берёт
  версию с диска. Дерево проекта тоже обновляется само (Linux — inotify; на других
  системах пока — при возврате в окно).

### Автосохранение

Включается одной командой: Ctrl+Shift+P → **Toggle Auto Save** (записывает `"auto_save"`
в ваш `settings.json`, сохраняя комментарии и оформление). Или вручную:

```jsonc
{
    "auto_save": "after_delay",   // "off" | "after_delay" | "on_focus_change" | "on_window_change"
    "auto_save_delay": 1000,      // мс после последней правки (для "after_delay")
}
```

- Файл, изменённый на диске другой программой, автосохранение **не перезаписывает**:
  пауза и сообщение в статус-баре; Ctrl+S — осознанная перезапись.
- Не сохраняет во время набора через IME и безымянные файлы; курсор и история undo не меняются.
- Ошибка записи (нет прав, нет места) — одно сообщение, повтор после следующей правки.
- При выходе несохранённые правки сохраняются; в статус-баре — индикатор «Auto Save».

### Сессии и hot exit

Как в Sublime Text: закрыли редактор — при следующем запуске открыта та же папка, те же
файлы в тех же сплитах, курсоры и прокрутка на месте. Несохранённые правки (и безымянные
файлы) тоже возвращаются, поэтому выход **не спрашивает** о несохранённом.

```jsonc
{
    "hot_exit": true,              // помнить несохранённое между запусками (false — спрашивать при выходе)
    "remember_open_files": true,   // восстанавливать папку, файлы, сплиты, курсоры
}
```

- Сессия пишется в фоне через пару секунд после действий и при выходе — переживает и
  аварийное завершение. Хранится в `~/.local/state/b3ed/` (`$XDG_STATE_HOME`; на Windows —
  `%LOCALAPPDATA%\b3ed`): `session.json` и тексты несохранённых файлов в `buffers/`.
- Восстановленные правки — одна правка поверх файла с диска: Ctrl+Z возвращает версию с
  диска. Если файл изменили, пока редактор был закрыт, — предупреждение, автосохранение на
  паузе (Revert File / Ctrl+S — как при внешних изменениях).
- Сессию ведёт одно окно: второе запущенное окно работает без неё (и спрашивает при выходе).
- `b3ed файл` добавляет файл к восстановленной сессии; `--no-session` — запуск без неё.

### Клавиши и контексты

Клавиши — `keybindings.json` рядом с `settings.json`, в формате Sublime Text. Записи
дополняют и переопределяют встроенные (`b3ed --print-default-keybindings`):

```jsonc
[
    { "keys": ["ctrl+k", "ctrl+t"], "command": "editor.insert", "args": {"text": "TODO: "} },
    { "keys": ["ctrl+d"], "command": "editor.duplicate_line" },   // переназначить
    { "keys": ["ctrl+q"], "command": "" },                        // отключить
]
```

Неизвестная команда, неверное сочетание или опечатка в имени — предупреждение с подсказкой;
остальные привязки работают.

Привязка может быть условной — `"context"`, как в Sublime. Привязки одного сочетания
с разными контекстами сосуществуют, срабатывает последняя подходящая:

```jsonc
// Tab сразу после буквы вставляет "()", в остальных случаях — обычный отступ.
{ "keys": ["tab"], "command": "editor.insert", "args": {"text": "()"},
  "context": [{ "key": "preceding_text", "operator": "regex_match", "operand": ".*\\w$", "match_all": true }] }
```

Ключи редактора: `selection_empty`, `num_selections`, `has_multiple_selections`,
`preceding_text`, `following_text`, `text`, `word_wrap`; языка файла: `language` (id: `"cpp"`,
`"python"`, `"plain"`), `selector` (как в Sublime: `"source.python"`, `"source.c, source.c++"`);
настроек: `setting.<имя>`; окна:
`overlay_visible`, `overlay_name`, `sidebar_visible`, `sidebar_has_focus`, `folder_open`,
`find_panel_visible`, `find_panel_has_focus`, `find_panel_field`, `find_panel_mode`,
`find_regex`, `find_case_sensitive`, `find_whole_word`, `view_is_find_results`.
Операторы: `equal`, `not_equal`, `regex_match`, `not_regex_match`, `regex_contains`,
`not_regex_contains`. Все встроенные привязки — `b3ed --print-default-keybindings`.

## Клавиши

| | |
|---|---|
| Ctrl+Shift+P, F1 | палитра команд (нечёткий поиск по всем командам) |
| Alt+F / E / S / I / V / L / P / H, F10 | меню (File, Edit, Selection, Find, View, Layout, Preferences, Help) |
| Ctrl+F / Ctrl+H | найти / заменить (панель снизу; Alt+R regex, Alt+C регистр, Alt+W слово) |
| F3 / Shift+F3, Alt+Enter | следующее / предыдущее совпадение, выделить все |
| Ctrl+Shift+F | найти в файлах (результаты — во вкладке, Enter / F4 — к совпадению) |
| Ctrl+P | перейти к файлу папки (нечёткий поиск; `имя:42` — сразу к строке) |
| Ctrl+G | перейти к строке |
| Ctrl+O / Ctrl+K Ctrl+O | открыть файл / папку |
| Ctrl+\\ / Ctrl+K Ctrl+\\ | разделить вправо / вниз (второй вид того же файла) |
| Ctrl+1…9, Ctrl+K Ctrl+стрелка | перейти в группу по номеру / в соседнюю |
| Ctrl+Alt+← / → | перенести вкладку в соседнюю группу (нет её — создать) |
| Ctrl+Shift+S | сохранить как |
| Ctrl+B, Ctrl+Shift+E | боковая панель: показать/скрыть, перейти в неё |
| Ctrl+, | настройки (settings.json) |
| Ctrl+N / Ctrl+W | новый файл / закрыть вкладку (несохранённую — по второму нажатию) |
| Ctrl+Tab, Ctrl+PgDn / Ctrl+Shift+Tab, Ctrl+PgUp | следующая / предыдущая вкладка |
| Alt+1…9, Alt+0 | вкладка по номеру |
| Ctrl+Shift+T | вернуть закрытую вкладку |
| Ctrl+S / Ctrl+Q | сохранить / выйти |
| Ctrl+Z, Ctrl+Shift+Z | отменить / повторить |
| Ctrl+C / X / V | копировать / вырезать / вставить (без выделения — вся строка) |
| Ctrl+D | выделить слово / следующее вхождение |
| Ctrl+Alt+↑/↓, Ctrl+клик | добавить курсор |
| Alt+Shift+протягивание | колоночное выделение |
| Ctrl+L, Ctrl+Shift+L | выделить строку / разбить выделение на строки |
| Ctrl+Shift+K / Ctrl+Shift+D | удалить / дублировать строку |
| Tab / Shift+Tab | отступ |
| Alt+Z | мягкий перенос строк |
| Ctrl+= / Ctrl+- / Ctrl+0 | масштаб |

`B3ED_LOG=debug` — подробный лог (в т. ч. время этапов запуска).

## Тесты

```bash
ctest --preset debug          # юнит-тесты
tools/e2e/run.sh              # end-to-end GUI в изолированном Xvfb (B3ED_E2E_LIVE=1 — на живом дисплее)
run-clang-tidy -p build/debug -quiet "^$PWD/src/"   # статический анализ (0 замечаний)

# ThreadSanitizer (фоновые потоки: наблюдатель, индекс Ctrl+P, поиск по файлам, подсветка)
CC=clang CXX=clang++ cmake --preset debug -B build/tsan -DB3ED_SANITIZE=OFF -DB3ED_TSAN=ON
cmake --build build/tsan
export TSAN_OPTIONS="suppressions=$PWD/tools/sanitizers/tsan.supp"
build/tsan/tests/b3ed_tests && tools/e2e/run.sh build/tsan/src/app/b3ed
```

## Структура

```
src/core/       ядро: piece tree, Document, undo, курсоры, поиск/regex/замена, JSONC, UTF-8, лог
src/platform/   файлы (POSIX / Win32), наблюдение за каталогами; window/ — окно, ввод, диалоги (SDL3)
src/render/     OpenGL-рендер, шрифты и текст (FreeType + HarfBuzz)
src/config/     настройки: схема, слои, проверка, запись settings.json
src/commands/   реестр именованных команд
src/workspace/  буферы ↔ файлы, автосохранение, папка проекта, индекс Ctrl+P, поиск по файлам
src/syntax/     подсветка: языки (tree-sitter + запросы), фоновый разбор
src/ui/         виджеты (редактор, вкладки, сплиты, дерево, меню, панели), кеймап, контексты
src/app/        исполняемый файл b3ed (EditorApp, раскладка окна, main)
tests/          юнит-тесты (doctest)
tools/          e2e-тесты GUI (XTEST в Xvfb), подавления санитайзеров
bench/          бенчмарки
cmake/          зависимости, предупреждения, встраивание конфигов
docs/           roadmap, архитектура, сторонние компоненты
```

## Зависимости

Подтягиваются CMake автоматически, версии зафиксированы по SHA-256: PCRE2, SDL3, FreeType,
HarfBuzz, tree-sitter и грамматики; doctest — только для тестов. Системные: fontconfig и
заголовки X11/Wayland (Linux).
Подробности и порядок обновления — [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md).

## Лицензия

b3ed распространяется под [GNU General Public License v3.0 или более поздней версии](LICENSE).

Copyright (C) 2026 The b3ed Authors.

Для плагинов планируется отдельное исключение: плагины, работающие только через
публичный Lua API или C ABI редактора, можно будет распространять под любой лицензией.
