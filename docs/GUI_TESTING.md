# Проверки GUI

Автоматизация X11/Wayland ниже относится к Linux. Проверки Windows — [WINDOWS.md](WINDOWS.md).

## X11

```bash
tools/e2e/run.sh build/debug/src/app/b3ed
```

Прогон использует Xvfb, Mesa llvmpipe и XTEST, изолирует настройки, состояние,
файлы и корзину. Это X11-проверка, даже на рабочем столе Wayland.
Для параллельных наборов задавайте разные `xvfb-run -n`: одновременный `-a` может
выбрать общий дисплей. Бинарник во время прогона не должен перелинковываться.

Отдельные наборы запускаются из корня: `bash tools/e2e/<имя>.sh [бинарник]`,
Python-сценарии — `python3 tools/e2e/<имя>.py [бинарник]`.
Установленный редактор, CLI, встроенные ресурсы и GUI проверяет
`python3 tools/checks/installation.py build/release`; полный прогон без сети —
[tools/checks](../tools/checks/README.md).
Где поддержан фильтр: `B3ED_E2E_FILTER=rename_foreign_unsaved bash tools/e2e/rename.sh`.

| Область | Наборы в `tools/e2e/` |
|---|---|
| Ввод и редактирование | `graphemes.sh`, `indentation.sh`, `brackets.sh`, `smart_indent.sh` (включая Java и XML-теги/комментарии), `c_editing.py` (C без LSP: отступы, макросы, строки, указатели на функции и комментарии), `comments.sh`, `snippets.sh`, `wrap_navigation.py` (Home/End, выделение и вертикальное движение на мягком переносе) |
| Поиск | `find.sh`, `find_scope_history.sh` (области, черновики, флаги и сессия), `replace_async.py` (включая смену области), `search_results.sh`, `search_diagnostics.py`, `quick_selection.py` (выбор при фоновом обновлении, прокрученный список, новый запрос и исчезновение пункта), `file_index_refresh.py` (задержанный обход, устаревший список, переименование и смена настроек при открытой Ctrl+P), `gitignore.py` (Ctrl+P, вложенные правила, сохранение/внешняя правка, отключение фильтра, явный файл Where) |
| Клавиши | `keymap.py`: контекстные последовательности, перезагрузка и отключение использованных привязок |
| Вкладки и сплиты | `resize_cursor.py`: реальные указатели XFixes для дерева, вложенных сплитов, терминала и Markdown, захват, оверлей и уход из окна; `tab_drag.py`: отмена по Esc и потере фокуса до/после порога, сохранение выделения/порядка, повторный перенос, дополнительные кнопки мыши, прерывание выделения текста, открытие оверлея/скрытие вида и закрытие перетаскиваемой вкладки |
| Дерево и строка состояния | `editor_chrome.py` проверяет отметку активной вкладки без прокрутки дерева, подсказку пути и кнопки языка и окончания строк. `release_polish.py` проверяет мышь и клавиатуру на стартовом экране, отмену и сохранение при закрытии, постоянное предупреждение и сравнение с диском |
| Git | `git_display.sh` проверяет отметки в дереве и гаттере, вкладку blame и сохранность файла и индекса |
| Файлы и восстановление | `path_picker_refresh.py` (создание и переименование при открытом встроенном диалоге без изменения запроса), `recovery.sh`, `session_restore.py` (задержка метаданных, резервного текста и исходника, ранний ввод, конфликты, выход и ошибки), `history.sh`, `auto_save.py` (накопленный ввод и таймер без новых событий), `async_read.py` (медленное открытие и Reload, поздний ввод, отмена, ошибки, Undo, аргументы CLI), `async_save.py` (медленная запись, новые правки, конфликты, ошибки, Save As/All, отмена и закрытие) |
| Применение настроек | `settings.py`, `settings_dialog.py`: категории, явные переключатели Off/On (мышь и клавиатура), общий поиск и Modified, пустые результаты/сброс, списки значений с поиском/отменой/мышью, шрифты и темы, проверка ввода, языковые переопределения, переход к файлу проекта, раскрытие Details и независимые виды в сплитах |
| LSP | `lsp_feedback.py` (различимые причины недоступности сервера), `completion.sh`, `completion_colors.py`, `navigation.sh`, `rename.sh`, `formatting.sh`, `code_actions.sh`; `real_lsp.py` — отдельный прогон C/C++ с clangd и Java с JDT LS |
| Символы документа без LSP | `symbols.sh`: Ctrl+R, Unicode, история, отмена, несохранённые и внешние правки |
| Терминал и оформление | `terminal.sh`, `themes.sh`, `whitespace.py` (метки, выделения, языки, перенос и прокрутка), `file_icons.sh`, `icon_fonts.sh`, `font_fallback.py` (подстановка отсутствующих символов в надписях меню) |
| Плагины и ресурсы | `plugins.sh`, `plugin_resources.sh`, `plugin_languages.sh`, `plugin_settings.sh` |
| UI плагинов | `plugin_ui.sh`, `plugin_panels.sh`, `plugin_forms.py`, `plugin_decorations.sh` |
| Markdown и дополнения плагинов | `markdown.py`: чистый каталог, установка/удаление/reload с несохранённым текстом, предпросмотр вместе с терминалом и выводом другого плагина, независимое скрытие, оглавление и копирование |
| Меню плагинов | `plugin_menus.py`: правый щелчок, фильтры файлов/каталогов, обычные меню, несохранённый буфер, отключение/reload, задержка и отмена чтения |
| Встроенная подсветка без плагинов/LSP | `syntax_languages.py` (Makefile, Markdown, Java, XML/XSD/SVG/FXML) |
| Жизненный цикл | `plugin_lifecycle.sh`, `plugin_waits.sh` |
| I/O плагинов | `plugin_files.sh`, `plugin_notes.sh`, `plugin_processes.sh`, `plugin_http.sh` |

`recovery.sh` проверяет принудительное завершение после записи черновика.
В одном сценарии фоновая задача плагина правит документ после первого снимка,
а восстановление должно вернуть текст с обеими правками.

Проверка с установленными языковыми серверами (не скачивает зависимости):

```bash
JAVA_HOME=/path/to/jdk-25 python3 tools/e2e/real_lsp.py build/debug/src/app/b3ed \
    --clangd /path/to/clangd --jdtls /path/to/jdtls
```

Для JDT LS нужен совместимый с установленной версией сервера JDK. Прогон проверяет
встроенную регистрацию и запуск серверов через `PATH`, диагностику, применение
автодополнения к файлу, hover, переход к определению и форматирование в настоящем окне.
Сохраняются журналы редактора и протокола в `build/lsp-real-review/run`; отсутствующие
серверы помечаются `skip`. Java проверяется в изолированном Eclipse-проекте и в
отдельном файле без метаданных сборки; Maven/Gradle-зависимости не загружаются.
`--language java-standalone` ограничивает прогон одним сценарием.

Отдельный прогон повседневной работы с C требует установленных clangd, Clang и GCC:

```bash
python3 tools/e2e/c_workflow.py build/debug/src/app/b3ed
```

Он создаёт проект с несколькими `.c`/`.h`, сгенерированным заголовком и базой
`build/compile_commands.json`, путями с пробелами и Unicode. Проверяются include/define,
диагностика несохранённых правок, дополнение полей структуры, параметры указателей,
переходы и ссылки между файлами, переход к макросу в сгенерированном заголовке,
переименование с независимым Undo, форматирование
документа/выделения с CRLF и исправление пропущенной `;`. После переименования проект
собирается и запускается Clang и GCC в режимах C11, C17 и C23. Журналы протокола,
редактора и результаты остаются в `build/c-audit/workflow`.

`async_save.py` использует Linux-перехватчик `fsync` только для файлов временного
проекта: отдельно задерживает запись до замены имени и синхронизацию каталога после
неё, а также моделирует ошибки диска. На других ОС этот сценарий пропускается.
Во время задержанного автосохранения сценарий проверяет, что видимые строки
дерева остаются на месте.

## Нативный Wayland

```bash
python3 tools/e2e/wayland.py build/release/src/app/b3ed
B3ED_E2E_WAYLAND_SCALE=2 python3 tools/e2e/wayland.py build/release/src/app/b3ed
B3ED_E2E_FILTER=ime_autosave python3 tools/e2e/wayland.py build/release/src/app/b3ed
```

Сценарий поднимает отдельный виртуальный KWin без Xwayland, со своими Wayland-сокетом,
D-Bus, IME, настройками и состоянием. `DISPLAY` удалён, драйвер и масштаб проверяются
по журналу. Рабочий сеанс пользователя не получает ввод; дочерние процессы завершаются
с прогоном. Для тестового fake-input только у виртуального KWin включён
`KWIN_WAYLAND_NO_PERMISSION_CHECKS=1`.

Нужны `kwin_wayland`, `dbus-run-session`, Python 3, C-компилятор, `pkg-config`,
`wayland-scanner`, заголовки wayland-client/xkbcommon, системные Mesa/EGL и
wayland-protocols с `staging/ext-data-control/ext-data-control-v1.xml`.
Для масштаба 200% нужен `kscreen-doctor`. KWin должен предоставлять
`org_kde_kwin_fake_input` ≥ 4, `ext_data_control_manager_v1` и доверенный `zwp_input_method_v1`.
Тест ничего не скачивает и не устанавливает.

[wayland_client.c](../tools/e2e/wayland_client.c) собирается во временный каталог
с `-Wall -Wextra -Werror`, протоколы генерируются из системных XML. Клиент посылает
физические клавиши через KWin, держит clipboard/PRIMARY и тестовый IME; ввод проходит
композитор и SDL. Проверяются раскладки/Ctrl-команды, Unicode-обмен, IME/Undo,
фокус/автосохранение, внешние изменения, hot exit и многострочный Find in Files.
Отдельная задача CI запускает Debug с ASan/UBSan.

### Санитайзеры и EGL

```bash
B3ED_E2E_PIN_MESA=1 python3 tools/e2e/wayland.py build/debug/src/app/b3ed
B3ED_E2E_PIN_MESA=1 CC=clang python3 tools/e2e/wayland.py build/clang-asan/src/app/b3ed
TSAN_OPTIONS="suppressions=$PWD/tools/sanitizers/tsan.supp" \
    python3 tools/e2e/wayland.py build/tsan/src/app/b3ed
```

Выгрузка EGL может лишить глобальные кеши Mesa имён модулей в отчёте LSan.
`B3ED_E2E_PIN_MESA=1` удерживает `libEGL_mesa.so.0` через `LD_PRELOAD` только в редакторе,
чтобы работали штатные узкие подавления. Runtime GCC ASan при наличии идёт первым.
Проверка утечек сохраняется; на системах без этой проблемы флаг не нужен.

## Ручная проверка перед релизом

Автопрогон покрывает KWin и программный рендер. Дополнительно проверьте X11,
GNOME/Mutter и wlroots, реальный GPU, AltGr, IBus/Fcitx с выбором кандидатов,
clipboard/PRIMARY, фокус, системные диалоги, разные мониторы и дробный масштаб,
сохранение/внешние правки и hot exit. В автопрогоне настроены встроенные диалоги;
системные порталы не запускаются.
