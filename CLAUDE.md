# b3ed — как продолжать разработку

Этот файл — точка входа для нового разработчика или нового чата с AI-ассистентом.
Что за проект — [README.md](README.md); как устроен — [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md);
что сделано и что дальше — [docs/ROADMAP.md](docs/ROADMAP.md) (раздел «Текущее состояние»).

## Суть

Свободный компактный редактор кода на C++20 для ежедневной локальной работы:
удобная готовая база и широкая расширяемость. Ближайший релиз — для первых внешних
пользователей Linux. Windows доводим после стабилизации Linux, платформенные границы
сохраняем уже сейчас; macOS без обязательств по срокам. Свой GPU-рендер (SDL3 + OpenGL 3.3,
FreeType + HarfBuzz), tree-sitter, Lua-плагины в отдельных процессах. GPL-3.0-or-later.
Markdown с подсветкой и предпросмотром должен войти в стандартную поставку.
Полный Git-интерфейс, отладчик и runner — возможные расширения, а не обязательная база.
Общий C ABI отложен; подключение грамматик — отдельная задача.

Неизменные принципы:
- **Сам редактор никогда не ходит в сеть.** Никаких встроенных обновлений, телеметрии,
  отправки краш-репортов, обязательных аккаунтов, встроенного ИИ и рекламы.
  Это не запрещает сеть у доверенных плагинов и внешних программ пользователя.
- **Плагинам доверяем как обычным программам пользователя.** Целевая модель — файлы,
  процессы и сеть без системы разрешений. Текущий Lua API ещё ограничен: расширяем его
  отдельными проверенными шагами, не выдаём план за готовые возможности.
  Длительный I/O должен поддерживать отмену и сохранять отзывчивость; отдельный процесс
  защищает редактор от сбоя, а не от действий доверенного плагина в системе.
- **API плагинов пока в разработке:** обратная совместимость не требуется.
  Проверки версии и возможностей — задел на будущее; при изменениях обновлять
  контракт, примеры и проверки без слоёв legacy, миграций и алиасов старых API.
- **Гибкость через данные:** настройки, клавиши, меню — JSON-файлы (формат Sublime), всё
  поведение — именованные команды. Новое — сначала как команда + конфиг, а не жёсткий код.
- **UI-поток не блокируется:** I/O, разбор, поиск — в фоне. 0 % CPU в простое.
- **Целевые бюджеты:** первый кадр < 150 мс, клавиша → кадр < 8 мс.
  Фиксировать сценарий, сборку и окружение; различать холодный и повторный запуск,
  бенчмарк ядра и работу всего редактора. Регрессии запуска проверять (`B3ED_LOG=debug`).
- **Платформенный код — только в `src/platform/`.**

## Работа с автором

- Общение — по-русски. Комментарии в коде и документация — по-русски; сообщения коммитов,
  имена в коде, тексты интерфейса — по-английски.
- Качество важнее скорости: «профессионально, по стандартам и лучшим практикам, с расчётом
  на будущее развитие».
- **Коммиты и push делает автор сам.** Ассистент не коммитит. В конце каждого куска работы —
  готовое сообщение для коммита (по-английски, в стиле `git log`). Перед началом нового куска —
  `git status`: если есть незакоммиченное, попросить закоммитить, чтобы куски не смешивались.
- Работа идёт кусками (фича + тесты + документация + сообщение коммита). Крупные решения
  (зависимости, архитектура) — с обоснованием; спорные — спросить.

## Сборка и проверка (каждый кусок)

Ninja сам загружает все ядра; меньше — `-j N` (`cmake --build --preset debug -j 8`) или
`CMAKE_BUILD_PARALLEL_LEVEL`. Если ccache установлен, он подключается сам (`-DB3ED_CCACHE=OFF` —
без него); архивы зависимостей — в общем кеше `~/.cache/b3ed/downloads` (`B3ED_DOWNLOAD_DIR`):
новый каталог сборки не ходит в сеть. Мало памяти — `-DB3ED_LINK_JOBS=2`. Замеры и почему без
PCH и быстрого линкера — `cmake/BuildSpeed.cmake`.

```bash
./scripts/install-deps-ubuntu.sh            # один раз: тулчейн, X11/Wayland, Xvfb
cmake --preset debug && cmake --build --preset debug   # GCC, ASan+UBSan, -Werror в CI
./build/debug/tests/b3ed_tests              # юнит-тесты (doctest)

# Clang + ASan (Clang ловит то, что пропускает GCC, и наоборот)
CC=clang CXX=clang++ cmake --preset debug -B build/clang-asan -DB3ED_WERROR=ON
cmake --build build/clang-asan && build/clang-asan/tests/b3ed_tests

cmake --preset release && cmake --build --preset release && build/release/tests/b3ed_tests
# (release с fortify даёт свои предупреждения — например, неиспользованный результат write())

# ThreadSanitizer — обязателен, если трогали потоки (наблюдатель, индекс, поиск, подсветка)
CC=clang CXX=clang++ cmake --preset debug -B build/tsan -DB3ED_SANITIZE=OFF -DB3ED_TSAN=ON
cmake --build build/tsan
export TSAN_OPTIONS="suppressions=$PWD/tools/sanitizers/tsan.supp"
build/tsan/tests/b3ed_tests

run-clang-tidy -p build/debug -quiet "^$PWD/src/"   # должно быть 0 замечаний

bash tools/e2e/graphemes.sh                 # Unicode: графемы, ввод/мышь, Undo, переносы и внешние правки
bash tools/e2e/indentation.sh               # отступы: Backspace/Tab/Shift+Tab, смешанные табы, настройки, Undo и сплиты
bash tools/e2e/brackets.sh                  # скобки: пары, выделения, Enter, буквальные вставки, Undo/Redo и сплиты
bash tools/e2e/smart_indent.sh              # контекст C/C++ и Python: блоки, строки/комментарии, скобки, Undo и reload правил
bash tools/e2e/comments.sh                  # Ctrl+/: языки, выделения, Undo, Set Syntax/Save As и reload
bash tools/e2e/snippets.sh                  # сниппеты: переходы, повторы, вложенность, выбор, переменные, фокус и сплиты
bash tools/e2e/recovery.sh                  # удаление/замена с сохранённым mtime: backup, hot exit, autosave и crash
bash tools/e2e/find.sh                      # фоновый поиск/переходы, повторные замены, regex, Unicode и Undo/Redo
python3 tools/e2e/replace_async.py          # отмена плана замен: текст, выделение, поля, вкладки и закрытие
bash tools/e2e/search_results.sh            # Find in Files: полные диапазоны, Unicode, история, сплиты и удалённые файлы
python3 tools/e2e/search_diagnostics.py     # ошибки/пропуски, FIFO, лимиты пояснений, сброс и навигация
python3 tools/e2e/wayland.py build/release/src/app/b3ed  # нативный Wayland в отдельном KWin: ввод, IME, clipboard, фокус и файлы
# Масштаб 200%, зависимости и санитайзеры — docs/GUI_TESTING.md
bash tools/e2e/completion.sh                # LSP e2e с управляемым Python-сервером (без clangd)
bash tools/e2e/navigation.sh                # ссылки, определения, отмена и UTF-16
bash tools/e2e/history.sh                   # история переходов, закрытые файлы и правки
bash tools/e2e/rename.sh                    # переименование, версии, конфликты, undo
bash tools/e2e/formatting.sh                # документ/выделение, отступы, отмена и undo
bash tools/e2e/code_actions.sh              # диагностики, resolve, команды сервера и applyEdit
bash tools/e2e/terminal.sh                  # настоящий PTY: shell, clipboard, resize, job control, idle
bash tools/e2e/themes.sh                    # пиксели окна: темы, live reload, терминальная палитра
bash tools/e2e/file_icons.sh                # значки дерева: правила, цвета, отключение, reload, zoom
bash tools/e2e/icon_fonts.sh                # внешние шрифты: глифы, fallback, overrides, пути, zoom
bash tools/e2e/typescript.sh                # TS/TSX: подсветка, настройки, Set Syntax, Save As, id в LSP
bash tools/e2e/plugins.sh                   # Lua: модули, команды, события, undo, reload, таймауты и idle
bash tools/e2e/plugin_resources.sh          # пакеты тем/иконок: выбор, шрифты, reload, disable, restart, без VM
bash tools/e2e/plugin_languages.sh          # языки плагинов: подсветка, настройки/контексты, LSP, rollback и disable
bash tools/e2e/plugin_ui.sh                 # Lua quick pick: выбор/отмена, исходный контекст, фокус, reload и watchdog
bash tools/e2e/plugin_panels.sh             # Lua-панели: вывод/copy, владение, фокус, лимиты, reload/disable и watchdog
python3 tools/e2e/plugin_forms.py           # формы Notes: поля/кнопки, фокус, busy, исходный буфер и отмена владельца
bash tools/e2e/plugin_decorations.sh        # Lua-декорации: пиксели, Unicode, версии, сплиты, квоты и освобождение
bash tools/e2e/plugin_lifecycle.sh          # Lua-события и задачи: ввод, coalescing, отмена, сплиты, watchdog и idle
bash tools/e2e/plugin_waits.sh              # Lua-ожидание: watchdog, ввод/фокус, отмена, reload/disable и простой
bash tools/e2e/plugin_files.sh              # Lua-файлы: UTF-8, создание/замена, конфликты, исходный документ, отмена и Undo
bash tools/e2e/plugin_notes.sh              # Notes: загрузка/создание/сохранение, исходная версия, конфликты, Undo и отмена/повтор
bash tools/e2e/plugin_processes.sh          # Lua-процессы: argv/stdin/env, вывод, watchdog, отмена потомков, фокус и выход
bash tools/e2e/plugin_http.sh               # HTTP(S): локальный сервер, статусы/ошибки, ввод/Undo, фокус и отмена соединений
# Один сценарий: B3ED_E2E_FILTER=rename_foreign_unsaved bash tools/e2e/rename.sh
bash tools/e2e/plugin_settings.sh           # Lua-настройки: слои/области, lazy activation, Set Syntax и Save As
tools/e2e/run.sh                            # e2e в изолированном Xvfb (~15 мин; можно в фоне)
tools/e2e/run.sh build/tsan/src/app/b3ed    # e2e на TSan-сборке (дольше)
```

Скриншот для визуальной проверки: `build/debug/src/app/b3ed <файл> --exec <команда>
--exec type:текст --scroll <строк> --screenshot out.png` (кадр рисуется до разбора в фоне —
для цветов подсветки смотрите release-сборку). CI (`.forgejo/workflows/ci.yml`): GCC и Clang
с санитайзерами + e2e, GCC 13 (минимальный), clang-tidy, TSan, кросс-сборка MinGW.

## Соглашения

- Файл начинается с `// SPDX-License-Identifier: GPL-3.0-or-later` и
  `// Copyright (C) 2026 The b3ed Authors`. Заголовок модуля — комментарий «что и зачем».
- `namespace b3ed` (+ `ui`, `syntax`, `config`, `commands`, `platform`, `app`); файлы `snake_case`,
  типы `PascalCase`, поля `name_`, константы `kName`. Ошибки — `Result<T>` / `Status`
  (`core/result.hpp`), не исключения.
- Агрегаты с designated init: GCC `-Wmissing-field-initializers` требует `= {}` у полей, а
  clang-tidy считает это лишним — оборачивать в `// NOLINTBEGIN(readability-redundant-member-init)`.
- clang-tidy строгий: const-корректность, без вложенных `?:`, без `do-while`, проверка
  `optional` перед `*` в той же функции, лишние временные строки при конкатенации.
- Порядок вычисления аргументов не определён: не передавать `std::move(x)` и `f(x)` в один вызов.
- Колбэки с фоновых потоков будят цикл событий через `Platform::wake()`; данные — под мьютексом,
  тексты документов — только через снапшоты (`TextSnapshot` неизменяем, копия — O(1)).

## Рецепты

| Что добавить | Где |
|---|---|
| Команда приложения | X-макрос в `src/ui/app_commands.hpp` + обработчик в `EditorApp::register_*_commands` (`src/app/app_commands.cpp` и файлы подсистем); при старте проверяется, что у каждого имени есть обработчик |
| Команда редактора | X-макрос в `src/ui/editor_commands.hpp` + `EditorController::execute` |
| Настройка | схема в `src/config/builtin_settings.cpp` (ключ, умолчание, описание, ограничения; `per_language` — если относится к виду файла) + применение в `EditorApp::apply_settings` (настройки вида — через `editor_options_from_settings(..., language)`) |
| Клавиша | `src/ui/default_keybindings.json` (позже — главнее; `"context"` — условия) |
| Пункт меню | `src/ui/default_menu.json` (`"checkbox"` — те же условия, что `"context"`) |
| Ключ контекста состояния окна | `kAppStateKeys` в `src/ui/app_commands.hpp` + `state_context_.add` в `EditorApp::register_contexts` |
| Язык подсветки | описание в `resources/packages/*/package.json`; нативная грамматика — `b3ed_grammar(...)` с SHA-256, запросы — `src/syntax/CMakeLists.txt`, связи встроенных ресурсов — `src/syntax/builtin_resources.cpp`; общий формат и ограничения — `docs/LANGUAGE_PACKAGES.md` |
| Lua-расширение | `<user-config>/plugins/<id>/plugin.json` + локальные `.lua`; API/границы — `docs/PLUGINS.md`, пример — `examples/plugins/text_tools`; изменения API — `src/plugins/`, UI-адаптер — `app_plugins.cpp` |
| Зависимость | FetchContent с `URL_HASH SHA256=…` (подпись GPG — если проект подписывает), таблица в `docs/THIRD_PARTY.md` |
| Сценарий e2e | `tools/e2e/run.sh`: `scenario` (один файл, сохранить и выйти), `tabs`/`live` + `expect_tab`/`expect_file` + `finish`; каждый запуск — с чистой сессией, `KEEP_SESSION=1 tabs имя '' ''` — перезапуск с восстановлением; мышь — шаг `drag:x1,y1,x2,y2` (пиксели окна) |
| Языковой сервер | описание в `language_servers` соответствующего `resources/packages/*/package.json`; `lsp::configured_servers` применяет пользовательский слой; новая возможность LSP — запрос через `lsp_target()` в `app_lsp.cpp` + capabilities клиента (`Client::start`) |
| Внешняя программа | `platform::run_process` (без оболочки, в фоновом потоке, с отменой); git — по образцу `GitService` |
| Что-то в сессии | модель и формат — `src/workspace/session.*` (`kFormatVersion` при несовместимой смене; каталоги сессий папок — `session_dir`); снятие/восстановление/переключение — `capture_session`/`restore_session`/`switch_session` в `EditorApp` |

Тесты встроенных конфигов: кеймап и меню проверяются против реестра команд и
`kAppStateKeys` (`tests/ui/keymap_layout_test.cpp`, `tests/ui/menu_test.cpp`) — опечатка
в имени команды или ключа ловится до запуска.

## Подводные камни (уже наступали)

- Порядок шаблонов в `highlights.scm`: **позже — главнее** (запросы грамматик начинаются с
  общего `(identifier) @variable`); C++ склеивается после C.
- `WidgetHost`: удаление виджета — через `remove_child` (сбрасывает фокус/захват/наведение);
  во время обработки мыши не удалять виджет под курсором — откладывать (`pending_*` в `after_events`).
- Объявления методов видят только уже объявленные вложенные типы (тела — весь класс).
- Сравнивать итераторы одного контейнера: `keys()` возвращает вектор по значению.
- TSan в GUI-сборке видит ложные «инверсии блокировок» внутри libX11/libGLX/libdbus —
  подавлены в `tools/sanitizers/tsan.supp` (только `deadlock:` и только для этих библиотек).
- Параллельным GUI-прогонам нужны разные X-дисплеи: `xvfb-run -a` при одновременном
  старте может выбрать один номер. Запускайте последовательно или задавайте разные `-n`.
- Для e2e одновременно со сборкой используйте отдельную копию готового бинарника
  (например, в `/tmp`): следующий запуск перелинковываемого файла может получить
  `Permission denied`. Передайте путь к копии аргументом `tools/e2e/run.sh`.
- e2e `autosave_toggle` однажды падал под сильной нагрузкой (цикл событий не просыпался
  ~2 с); причина не найдена, запас времени увеличен — если повторится, расследовать.
- Сессия (`hot_exit`): выход **не спрашивает** о несохранённом. В e2e, проверяющих вопрос при
  выходе, — `{ "hot_exit": false }`; каталог состояния e2e изолирован (`XDG_STATE_HOME`).
- `EditorApp` — объявление в `src/app/editor_app.hpp`, методы — по файлам подсистем
  (`editor_app.cpp` — цикл и события, `app_views`, `app_project`, `app_find`, `app_files`,
  `app_commands`, `app_settings`, `app_session`). Новая подсистема (git, LSP, терминал) — свой
  файл `src/app/app_<имя>.cpp` (+ логика без UI — в своей библиотеке): каждый файл
  компилируется 5–8 с, правка в нём — это 7–9 с ожидания, а не полсотни.
