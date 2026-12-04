# Разработка b3ed

[Обзор и запуск](README.md) · [Архитектура](docs/ARCHITECTURE.md) ·
[Текущее состояние и планы](docs/ROADMAP.md)

## Суть

Расширяемый текстовый редактор C++20 для Linux (X11 и Wayland) и Windows 10 1809+, GPL-3.0-or-later.
Сборка Windows — MinGW-w64 UCRT64 из MSYS2, инструкции и границы проверки —
[WINDOWS.md](docs/WINDOWS.md).
SDL3/OpenGL, FreeType/HarfBuzz, отдельные Lua-хосты. Стандартная сборка исключает tree-sitter, LSP, Git, терминал и проектные службы.
Их прежняя реализация сохраняется для разработки с `B3ED_WITH_TOOLS=ON`
(`cmake --preset tools-debug`); перенос в устанавливаемые плагины ещё предстоит.
Принятое направление — [CONCEPT.md](docs/CONCEPT.md): из коробки удобный редактор
обычного текста; подсветка, предпросмотр, дерево проекта, LSP, Git и терминал —
отдельные явно устанавливаемые плагины. Концепция задаёт целевые границы базы;
архитектура и руководство пользователя описывают текущее реализованное поведение.
Ближайшая цель — проверить чистый редактор и расширить API для последовательного
переноса функций. Общий C ABI отложен до конкретного проверяемого сценария.

- Новые специализированные возможности реализуются плагинами через общий API.
  Недостающие механизмы добавляются в хост и доступны всем расширениям.
- Официальные плагины используют тот же публичный API, что пользовательские.
  Перенос завершён, когда базовая сборка работает без подсистемы и её зависимостей.
- Минимальность сохраняет качество редактирования, Unicode, сохранение и восстановление;
  отзывчивость и владение ресурсами обязательны и для ядра, и для расширений.
- Сам редактор не обращается в сеть: без обновлений, телеметрии, краш-репортов,
  аккаунтов, встроенного ИИ и рекламы. Доверенные плагины/внешние программы могут.
- Плагины работают с правами пользователя. Системный API расширяется поэтапно,
  без системы разрешений; длительный I/O требует отмены и явного владельца.
- API плагинов в разработке, обратная совместимость не требуется. Меняйте контракт,
  примеры и проверки вместе, без legacy-слоёв, миграций и алиасов старых API.
- Поведение — именованные команды и JSON-данные: настройки, клавиши, меню.
- UI не блокируется: I/O, разбор и поиск в фоне, в простое ожидание событий.
  Системный код — в `src/platform/`.
- Бюджеты: первый кадр < 150 мс, клавиша → кадр < 8 мс. Фиксируйте сборку,
  сценарий и окружение; различайте холодный/повторный запуск, ядро и кадр.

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

## Сборка и проверка

```bash
./scripts/install-deps-ubuntu.sh   # Arch: install-deps-arch.sh
cmake --preset debug -DB3ED_WERROR=ON
cmake --build --preset debug -j 8
ctest --preset debug

CC=clang CXX=clang++ cmake --preset debug -B build/clang-asan -DB3ED_WERROR=ON
cmake --build build/clang-asan -j 8
build/clang-asan/tests/b3ed_tests

cmake --preset release
cmake --build --preset release -j 8
build/release/tests/b3ed_tests

run-clang-tidy -p build/debug -quiet "^$PWD/src/"
tools/e2e/run.sh build/debug/src/app/b3ed
```

Проверяйте GCC/Clang, Debug с ASan/UBSan и Release: оптимизация даёт свои предупреждения.
Clang-tidy должен проходить без замечаний; существующие предупреждения отделяйте
сравнением с исходной ревизией. Сценарии GUI, отдельные наборы и Wayland —
[GUI_TESTING.md](docs/GUI_TESTING.md).

Пути к тестовым данным и примерам берите через `test::source_path(...)` из
`tests/source_path.hpp`. Корень задаёт CMake; `__FILE__` в тестах относительный
и не подходит для поиска файлов. Это проверяет и сборки с `CCACHE_BASEDIR`.

При изменении потоков обязателен TSan:

```bash
CC=clang CXX=clang++ cmake --preset debug -B build/tsan -DB3ED_SANITIZE=OFF -DB3ED_TSAN=ON
cmake --build build/tsan -j 8
TSAN_OPTIONS="suppressions=$PWD/tools/sanitizers/tsan.supp" build/tsan/tests/b3ed_tests
```

Ninja по умолчанию использует все ядра; ограничение — `-j N` или
`CMAKE_BUILD_PARALLEL_LEVEL`. Ccache подключается автоматически (`B3ED_CCACHE=OFF`
отключает). Архивы исходников зависимостей входят в `third_party/archives`:
сборка не использует сеть и кеш загрузок. Лимит линковок — `B3ED_LINK_JOBS=2`.
Обоснования настроек — [cmake/BuildSpeed.cmake](cmake/BuildSpeed.cmake).

Установка и лицензии — `cmake/Install.cmake`; проверка `DESTDIR`, компонентов и
установленного бинарника — `python3 tools/checks/installation.py build/release`.
Полная проверка чистой сборки без сети и кешей — `python3 tools/checks/offline_build.py`
(Linux; нужен новый каталог проверки). Инструкции — [tools/checks](tools/checks/README.md).

Снимок окна: `b3ed файл --exec type:текст --screenshot out.png`.
`B3ED_LOG=debug` показывает этапы запуска. Состав CI — [.github/workflows/ci.yml](.github/workflows/ci.yml),
задачи и артефакты — [docs/CI.md](docs/CI.md).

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
| Настройка | схема в `src/config/builtin_settings.cpp` (ключ, умолчание, описание, ограничения; `per_language` — если относится к виду файла) + применение в `EditorApp::apply_settings`; параметры контроллера вида — `ui::EditorSettings` (ключ в `kKeys` и точечное применение в `apply`) |
| Клавиша | `src/ui/default_keybindings.json`; для `tools-debug` — `development_default_keybindings.json` в том же каталоге (позже — главнее; `"context"` — условия) |
| Пункт меню | `src/ui/default_menu.json`; для `tools-debug` — `development_default_menu.json` в том же каталоге (`"checkbox"` — те же условия, что `"context"`) |
| Ключ контекста состояния окна | `kAppStateKeys` в `src/ui/app_commands.hpp` + `state_context_.add` в `EditorApp::register_contexts` |
| Язык подсветки | описание в `resources/packages/*/package.json`; нативная грамматика — `b3ed_grammar(...)` с SHA-256, запросы — `src/syntax/CMakeLists.txt`, связи встроенных ресурсов — `src/syntax/builtin_resources.cpp`; общий формат и ограничения — `docs/LANGUAGE_PACKAGES.md` |
| Lua-расширение | `<user-config>/plugins/<id>/plugin.json` + локальные `.lua`; API/границы — `docs/PLUGINS.md`, пример — `examples/plugins/text_tools`; изменения API — `src/plugins/`, UI-адаптер — `app_plugins.cpp` |
| Зависимость | локальный исходный архив в `third_party/archives`, `b3ed_declare_dependency` с SHA-256 (подпись GPG — если проект подписывает); источник и лицензия — `third_party/README.md`, таблица — `docs/THIRD_PARTY.md`; сетевых загрузок при сборке нет |
| Сценарий e2e | `tools/e2e/run.sh`: `scenario` (один файл, сохранить и выйти), `tabs`/`live` + `expect_tab`/`expect_file` + `finish`; каждый запуск — с чистой сессией, `KEEP_SESSION=1 tabs имя '' ''` — перезапуск с восстановлением; мышь — шаг `drag:x1,y1,x2,y2` (пиксели окна) |
| Языковой сервер | описание в `language_servers` соответствующего `resources/packages/*/package.json`; `lsp::configured_servers` применяет пользовательский слой; новая возможность LSP — запрос через `lsp_target()` в `app_lsp.cpp` + capabilities клиента (`Client::start`) |
| Внешняя программа | `platform::run_process` (без оболочки, в фоновом потоке, с отменой); git — по образцу `GitService` |
| Что-то в сессии | модель и формат — `src/workspace/session.*` (`kFormatVersion` при несовместимой смене; каталоги сессий папок — `session_dir`); снятие/восстановление/переключение — `capture_session`/`restore_session`/`switch_session` в `EditorApp` |

Тесты встроенных конфигов: кеймап и меню проверяются против реестра команд и
`kAppStateKeys` (`tests/ui/keymap_layout_test.cpp`, `tests/ui/menu_test.cpp`) — опечатка
в имени команды или ключа ловится до запуска.

## Подводные камни

- В `highlights.scm` поздний шаблон главнее, запросы C++ идут после C.
- Удаляйте виджеты через `remove_child`; из обработчика мыши откладывайте удаление
  до `after_events()`, иначе теряются фокус/захват и живой обработчик.
- Объявление метода видит лишь ранее объявленные вложенные типы; тело — весь класс.
  Сравнивайте итераторы одного контейнера: `keys()` возвращает вектор по значению.
- Подавления ложных TSan deadlock в libX11/libGLX/libdbus ограничены этими библиотеками
  в `tools/sanitizers/tsan.supp`.
- GUI-прогонам нужны отдельные дисплеи: параллельный `xvfb-run -a` может выбрать один
  номер. Используйте разные `-n` или последовательный запуск.
- Для e2e одновременно со сборкой копируйте готовый бинарник в `/tmp` и передавайте
  путь сценарию: перелинковка может временно сделать исходный файл недоступным.
- В тестах подтверждения выхода ставьте `hot_exit: false`; изолируйте `XDG_STATE_HOME`.
  Необъяснённый сбой `autosave_toggle` под нагрузкой требует расследования при повторе.
- Накопленный ввод и пробуждение автосохранения без новых событий проверяет `tools/e2e/auto_save.py`;
  `B3ED_E2E_AUTOSAVE_LOAD=1` добавляет два конкурирующих процесса на одном CPU. Не подменяйте
  расследование увеличением таймаута.
- Новая подсистема приложения — `src/app/app_<имя>.cpp`, модель без UI — отдельная
  библиотека. Состояние `EditorApp` выделяется постепенно, вместе с изменением поведения.
