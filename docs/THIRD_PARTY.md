# Сторонние компоненты

Исходные архивы зависимостей включены в [third_party/archives](../third_party/archives).
Они закреплены по версии и SHA-256; CMake FetchContent только распаковывает локальные
файлы в каталог сборки. Конфигурация и сборка не используют сеть, Git-подмодули,
Git LFS или предварительно заполненный кеш. Источники архивов, лицензии и проверка
сборки без сети — [third_party/README.md](../third_party/README.md).
Настройки сборки:
ядро — [cmake/Dependencies.cmake](../cmake/Dependencies.cmake),
подсветка синтаксиса — [cmake/DependenciesSyntax.cmake](../cmake/DependenciesSyntax.cmake),
Lua — [cmake/DependenciesLua.cmake](../cmake/DependenciesLua.cmake),
HTTP(S) — [cmake/DependenciesHttp.cmake](../cmake/DependenciesHttp.cmake),
GUI — [cmake/DependenciesGui.cmake](../cmake/DependenciesGui.cmake) (только при `B3ED_BUILD_GUI=ON`).
Таблицы Unicode и проверочные данные хранятся в репозитории; их источники и генератор
описаны в [tools/unicode](../tools/unicode/README.md).

| Компонент | Версия | Лицензия | Где используется | Как зафиксирован |
|---|---|---|---|---|
| [PCRE2](https://github.com/PCRE2Project/pcre2) (с [sljit](https://github.com/zherczeg/sljit)) | 10.45 | BSD-3-Clause WITH PCRE2-exception | `b3ed_core`: регулярные выражения | архив релиза + SHA-256; подпись GPG проверена |
| [SDL3](https://github.com/libsdl-org/SDL) | 3.4.18 + локальный Wayland-патч | Zlib | `b3ed_window`: окно, ввод, OpenGL-контекст | архив + SHA-256; подпись GPG проверена, исправленная копия при конфигурации |
| [FreeType](https://freetype.org) | 2.15.0 | FTL (BSD-подобная) / GPLv2 | `b3ed_render`: растеризация глифов | архив + SHA-256; подпись GPG проверена |
| [HarfBuzz](https://github.com/harfbuzz/harfbuzz) | 14.6.0 | MIT | `b3ed_render`: шейпинг текста | архив + SHA-256 (релизы не подписываются) |
| [tree-sitter](https://github.com/tree-sitter/tree-sitter) (рантайм) | 0.25.10 + локальный ref_count-патч | MIT | `b3ed_syntax`: разбор для подсветки | архив тега + SHA-256, исправленная копия при конфигурации |
| Грамматики tree-sitter: [C](https://github.com/tree-sitter/tree-sitter-c) 0.24.1, [C++](https://github.com/tree-sitter/tree-sitter-cpp) 0.23.4, [Python](https://github.com/tree-sitter/tree-sitter-python) 0.23.6, [JSON](https://github.com/tree-sitter/tree-sitter-json) 0.24.8, [Bash](https://github.com/tree-sitter/tree-sitter-bash) 0.23.3, [Go](https://github.com/tree-sitter/tree-sitter-go) 0.23.4 | см. слева | MIT | `b3ed_syntax`: парсеры и запросы `queries/highlights.scm` | архивы тегов + SHA-256 |
| [tree-sitter-markdown](https://github.com/tree-sitter-grammars/tree-sitter-markdown) | 0.5.4 | MIT | `b3ed_syntax`: block/inline-разбор Markdown, встроенные запросы и кодовые блоки | архив тега + SHA-256; [лицензия](../resources/packages/markdown/LICENSE.txt) |
| [tree-sitter-make](https://github.com/tree-sitter-grammars/tree-sitter-make) | 1.1.1 | MIT | `b3ed_syntax`: Makefile; запрос адаптирован к стилям редактора | архив тега + SHA-256; [лицензия](../resources/packages/make/LICENSE.txt) |
| [tree-sitter-java](https://github.com/tree-sitter/tree-sitter-java) | 0.23.5 | MIT | `b3ed_syntax`: Java, upstream-запрос и локальные уточнения для record/двоичных чисел | архив тега + SHA-256; [лицензия](../resources/packages/java/LICENSE.txt) |
| [tree-sitter-xml](https://github.com/tree-sitter-grammars/tree-sitter-xml) | 0.7.0 + [Unicode-патч](../cmake/PatchXml.cmake) | MIT | `b3ed_syntax`: XML, namespace, декларации, сущности и CDATA | архив тега + SHA-256; [лицензия](../resources/packages/xml/LICENSE.txt) |
| [libvterm](https://www.leonerd.org.uk/code/libvterm/) | 0.3.3 + локальный bounds-патч | MIT | `b3ed_terminal`: VT-парсер и экран | официальный архив + SHA-256, исправленная копия parser.c при конфигурации |
| [Lua](https://www.lua.org/ftp/) | 5.4.9 | MIT | `b3ed_plugins`: отдельная VM на процесс плагина, ограниченные стандартные библиотеки | официальный архив + опубликованный SHA-256 `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6` |
| [Font Awesome Free Solid](https://github.com/FortAwesome/Font-Awesome/tree/6.7.2) | 6.7.2 | SIL OFL 1.1 (TTF) | `b3ed_ui`: встроенные значки дерева, общий атлас глифов | оригинальный TTF в `resources/fonts`, SHA-256 при конфигурации |
| [Unicode UCD](https://www.unicode.org/Public/18.0.0/ucd/) | 18.0.0 | Unicode-3.0 | `b3ed_core`: свойства графем; conformance fixture только в тестах | производная таблица и официальный тест, генератор с SHA-256 — [tools/unicode](../tools/unicode/README.md) |
| fontconfig | системная | MIT | `b3ed_render`: поиск шрифтов (Linux) | пакет дистрибутива |
| [libcurl](https://curl.se/download.html) | 8.23.0 | curl (MIT-подобная) | `b3ed_platform`: только HTTP-помощник доверенных плагинов | официальный архив + SHA-256; подпись Daniel Stenberg проверена |
| [OpenSSL](https://openssl-library.org/) | системная, 3.x и новее | Apache-2.0 | Linux: libcurl TLS и SHA-256 файлов | пакет дистрибутива (`libssl-dev`), динамическая линковка |
| [doctest](https://github.com/doctest/doctest) | 2.4.12 | MIT | только тесты | локальный архив тега + SHA-256 |

Windows использует системные DirectWrite, Schannel и CNG вместо fontconfig/OpenSSL.
Рантаймы GCC и MinGW-w64/winpthreads линкуются статически; уведомления:
[GCC runtime exception](GCC-RUNTIME-LICENSE.txt), [MinGW-w64](MINGW-RUNTIME-LICENSE.txt),
[winpthreads](WINPTHREADS-LICENSE.txt). Они устанавливаются только на Windows.

Встроенные темы b3ed используют палитры [Dracula](https://github.com/dracula/dracula-theme),
[One Dark](https://github.com/atom/one-dark-syntax), [Nord](https://www.nordtheme.com/docs/colors-and-palettes)
и [Catppuccin](https://github.com/catppuccin/palette). Цвета сопоставлены ролям
редактора, интерфейса и терминала b3ed. Тексты лицензий MIT хранятся в
[каталоге тем](../src/ui/themes/licenses) и устанавливаются вместе с GUI.

`cmake --install` устанавливает тексты лицензий, уведомления и общий указатель
`THIRD-PARTY-NOTICES.txt` в `share/licenses/b3ed` (с учётом `CMAKE_INSTALL_DATADIR`).
Они входят в компонент `Runtime` вместе с бинарником; собственные SDK и библиотеки
зависимостей не устанавливаются. Покрытие проверяет `tools/checks/installation.py`.
Состав и правила — [cmake/Install.cmake](../cmake/Install.cmake).

Все лицензии совместимы с GPL-3.0-or-later (FreeType используем под FTL). При распространении
бинарных сборок тексты лицензий PCRE2, sljit, SDL3, FreeType (FTL), HarfBuzz,
tree-sitter, Lua (`docs/LUA-LICENSE.txt`), libvterm (`docs/LIBVTERM-LICENSE.txt`), грамматик, Font Awesome
(`resources/fonts/FONT-AWESOME-LICENSE.txt`) и Unicode (`docs/UNICODE-LICENSE.txt`)
должны поставляться вместе с b3ed. Лицензия libcurl включена в
[CURL-LICENSE.txt](CURL-LICENSE.txt); при поставке OpenSSL вместе с бинарником
также требуется его лицензия Apache-2.0 и уведомления выбранного пакета.
Шрифт и его лицензия также встроены в бинарник; источник и контрольные суммы —
[resources/fonts/README.md](../resources/fonts/README.md).

## Проверка подписей (ноябрь 2026)

| Архив | Ключ подписи | Почему доверяем |
|---|---|---|
| pcre2-10.45 | Nicholas Wilson, `A955 3620 4A3B B489 7152 3128 2A98 E77E B6F2 4CA8` | указан в `SECURITY.md` PCRE2 как ключ релизов с 10.45 |
| SDL3-3.4.18 | Sam Lantinga, `1528 635D 8053 A57F 77D1 E086 30A5 9377 A776 3BE6` (+ второй его ключ `0900 1043…`) | давний известный ключ релизов SDL |
| freetype-2.15.0 | Werner Lemberg, `E306 7470 7856 409F F194 8010 BE6C 3AAC 63AD 8E3F` | этим ключом подписаны все релизы с 2.12.1 (2022); до этого — его же ключом `58E0 C111…` |
| harfbuzz-14.6.0 | — | проект не подписывает релизы; только TLS GitHub + фиксированный SHA-256 |
| curl-8.23.0 | Daniel Stenberg, `27ED EAF2 2F3A BCEB 50DB 9A12 5CC9 08FD B71E 12C2` | ключ указан в [официальной инструкции проверки](https://curl.se/docs/verify.html); подпись архива проверена |
| lua-5.4.9 | — | официальный HTTPS-архив lua.org и опубликованный на странице загрузки SHA-256; отдельная подпись архива не опубликована |
| tree-sitter и грамматики | — | релизы не подписываются; архивы тегов GitHub (стабильны) + фиксированный SHA-256 |

## Как обновить зависимость

1. Скачать новый архив релиза и проверить его подпись ключом из `SECURITY.md` проекта,
   если проект подписывает релизы. Сохранить неизменённый архив с лицензиями в `third_party/archives`.
2. Обновить имя архива и SHA-256 в вызове `b3ed_declare_dependency` или `b3ed_grammar`
   в соответствующем `cmake/Dependencies*.cmake`; пересмотреть локальные патчи.
3. Обновить `third_party/SHA256SUMS`, таблицу источников в `third_party/README.md` и таблицу выше.
4. Проверить чистую конфигурацию, сборку и тесты; как минимум один полный прогон
   конфигурации и сборки выполнить без доступа к сети и без кеша.

## tree-sitter: счётчики общих поддеревьев

В 0.25.10 проверки читают `ref_count` как volatile, а clone копирует его через memcpy;
при edit/clone/delete копий из разных потоков это даёт гонку. Использование копий
соответствует [контракту API](https://tree-sitter.github.io/tree-sitter/using-parsers/3-advanced-parsing.html#concurrency).

[PatchTreeSitter.cmake](../cmake/PatchTreeSitter.cmake) собирает отдельную копию:
атомарная загрузка счётчика, копирование остальных полей, новый счётчик равен 1.
API/ABI сохраняются, исходник FetchContent не меняется. Изменение ожидаемых участков
останавливает конфигурацию для пересмотра патча. Проверки — тесты подсветки под TSan.

## SDL: освобождение Wayland frame callback

В SDL 3.4.18 обработка отказа композитора от серверного оформления переключает
окно на libdecor и повторно вызывает `Wayland_ShowWindow` во время первого показа.
Повторная регистрация `surface_frame_callback` перезаписывает существующий указатель.
Два callback продолжают запрашивать кадры; при закрытии окна освобождается только один.
Сбой воспроизведён и подтверждён трассировкой под ASan/LSan в Ubuntu 26.04 с виртуальным
KWin без плагина оформления: утечка 96 байт из `wl_surface_frame` / `surface_frame_done`.

[PatchSDL.cmake](../cmake/PatchSDL.cmake) освобождает прежний callback перед
регистрацией нового в `Wayland_ShowWindow`. Собирается отдельная копия исходника;
архив с проверяемым
SHA-256 и распакованный оригинал сохраняются. Изменение ожидаемого участка останавливает
конфигурацию для пересмотра патча. Проверка — полный Wayland e2e с включённым LSan.

## libvterm: ограничения парсера

Релиз 0.3.3 не ограничивает число CSI-аргументов и умножает числовые CSI/OSC-параметры
без проверки переполнения. [Исправление числовых CSI в Vim](https://github.com/vim/vim/pull/19903)
и [актуальный parser.c Vim](https://github.com/vim/vim/blob/master/src/libvterm/src/parser.c)
использованы как ориентир. Наш [cmake/PatchVterm.cmake](../cmake/PatchVterm.cmake) собирает
исправленную копию: не более 16 CSI-аргументов и значения до 65535 для CSI/OSC, включая
подпараметры. Это больше геометрии редактора и сохраняет диапазоны ANSI-цветов, а также
защищает последующие операции с int-координатами. Проверяются длинные числа и массивы
параметров, раздробленные UTF-8 и OSC — под ASan/UBSan и TSan. Если оригинальные участки
изменятся, конфигурация остановится для ревью патча; распакованный исходник не меняется.

Официальный архив libvterm не предлагает подпись; доверие — TLS сайта автора и
зафиксированный SHA-256. Лицензия MIT включена в [LIBVTERM-LICENSE.txt](LIBVTERM-LICENSE.txt).
