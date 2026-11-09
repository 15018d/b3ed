# b3ed

**b3ed** («би-три-эд», *be free editor*) — свободный модульный редактор кода на C++.
Из того же семейства, что и shell **b3sh**.

Цель — взять лучшее у трёх редакторов: скорость и отзывчивость Sublime Text,
кроссплатформенность (Linux, Windows, позже macOS — то, чего нет у Notepad++),
модульность и удобство VS Code. Без Electron: нативный код, собственный GPU-рендер,
плагины на Lua и C. И без телеметрии, встроенного ИИ, рекламы и прочего мусора.

> ⚠️ Проект на ранней стадии. Готово ядро: хранение текста, документы, undo/redo,
> мультикурсоры, поиск и замена (в т. ч. regex), кодировки, атомарное сохранение.
> GUI: вкладки, папка проекта с деревом файлов, меню, палитра команд, диалоги
> «Открыть»/«Сохранить как», автосохранение (`b3ed <файлы или папка>`).
> План — в [docs/ROADMAP.md](docs/ROADMAP.md).

## Принципы

- **Свободный.** GPL-3.0-or-later, без телеметрии и сетевых запросов, без аккаунтов, без
  встроенного ИИ, без платных функций. Всё, что редактор знает о вас, — ваши конфиги.
- **Быстрый.** Старт < 150 мс, от нажатия до кадра < 8 мс, гигабайтные файлы без зависаний.
- **Модульный.** Всё, что делает редактор, — именованная команда; плагины на Lua и через стабильный C ABI.
- **Не блокирует ввод.** I/O, парсинг, поиск, LSP и плагины работают вне UI-потока.

Подробнее — в [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Сборка

Нужны CMake ≥ 3.25, Ninja и компилятор с C++20 (GCC ≥ 13, Clang ≥ 17, MSVC 2022).
Остальные зависимости CMake скачает сам (FetchContent).

```bash
# Ubuntu/Debian: тулчейн и системные заголовки
./scripts/install-deps-ubuntu.sh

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
}
```

### Папка проекта, диалоги, меню

- `b3ed путь/к/папке` (или File > Open Folder, Ctrl+K Ctrl+O, перетаскивание папки в окно) —
  дерево файлов слева. Ctrl+B — показать/скрыть, Ctrl+Shift+E — перейти в дерево
  (стрелки, Enter, буква — переход к имени, Esc — назад в редактор). Каталоги читаются
  при раскрытии, поэтому даже огромный репозиторий открывается мгновенно. Скрываемое —
  настройки `folder_exclude_patterns` и `file_exclude_patterns` (как в Sublime).
- Ctrl+O / Ctrl+Shift+S — системный диалог (xdg-портал на Linux, родной на Windows).
  Если его нет (минимальный WM, удалённая сессия) или `"file_dialogs": "builtin"` —
  встроенный: путь набирается с нечётким поиском, Tab дополняет, `~` — домой.
- Меню — тоже данные: Preferences > Menu открывает ваш `menu.json`, пункты с тем же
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

Ключи: `selection_empty`, `num_selections`, `has_multiple_selections`, `preceding_text`,
`following_text`, `text`, `word_wrap`, `overlay_visible`, `overlay_name`, `setting.<имя>`. Операторы: `equal`, `not_equal`,
`regex_match`, `not_regex_match`, `regex_contains`, `not_regex_contains`.

## Клавиши

| | |
|---|---|
| Ctrl+Shift+P, F1 | палитра команд (нечёткий поиск по всем командам) |
| Alt+F / E / S / V / P / H, F10 | меню |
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

# ThreadSanitizer (фоновые потоки: наблюдатель за файлами, индекс Ctrl+P)
CC=clang CXX=clang++ cmake --preset debug -B build/tsan -DB3ED_SANITIZE=OFF -DB3ED_TSAN=ON
cmake --build build/tsan
export TSAN_OPTIONS="suppressions=$PWD/tools/sanitizers/tsan.supp"
build/tsan/tests/b3ed_tests && tools/e2e/run.sh build/tsan/src/app/b3ed
```

## Структура

```
src/core/       ядро: piece tree, Document, undo, поиск, JSON(C), кодировки, UTF-8, лог
src/config/     настройки: схема, слои, проверка, settings.json
src/platform/   платформенный слой: файлы (POSIX / Win32), окно и ввод (SDL3)
src/render/     OpenGL-рендер, шрифты и текст
src/ui/         виджеты (редактор, палитра, статус-бар), кеймап, контексты, раскладка текста
src/workspace/  буферы (открытые файлы), загрузка и сохранение, автосохранение
tools/e2e/      end-to-end тесты GUI
src/app/        исполняемый файл b3ed
tests/          тесты (doctest)
bench/          бенчмарки
docs/           roadmap и архитектура
```

## Зависимости

Подтягиваются CMake автоматически, версии зафиксированы: PCRE2, SDL3, FreeType, HarfBuzz;
doctest — только для тестов. Системные: fontconfig и заголовки X11/Wayland (Linux).
Подробности и порядок обновления — [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md).

## Лицензия

b3ed распространяется под [GNU General Public License v3.0 или более поздней версии](LICENSE).

Copyright (C) 2026 The b3ed Authors.

Для плагинов планируется отдельное исключение: плагины, работающие только через
публичный Lua API или C ABI редактора, можно будет распространять под любой лицензией.
