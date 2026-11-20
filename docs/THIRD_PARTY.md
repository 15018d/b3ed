# Сторонние компоненты

Библиотечные зависимости подключаются при сборке через CMake FetchContent с фиксированной версией:
ядро — [cmake/Dependencies.cmake](../cmake/Dependencies.cmake),
подсветка синтаксиса — [cmake/DependenciesSyntax.cmake](../cmake/DependenciesSyntax.cmake),
Lua — [cmake/DependenciesLua.cmake](../cmake/DependenciesLua.cmake),
HTTP(S) — [cmake/DependenciesHttp.cmake](../cmake/DependenciesHttp.cmake),
GUI — [cmake/DependenciesGui.cmake](../cmake/DependenciesGui.cmake) (только при `B3ED_BUILD_GUI=ON`).
Таблицы Unicode и проверочные данные хранятся в репозитории; их источники и генератор
описаны в [tools/unicode](../tools/unicode/README.md).

| Компонент | Версия | Лицензия | Где используется | Как зафиксирован |
|---|---|---|---|---|
| [PCRE2](https://github.com/PCRE2Project/pcre2) (с [sljit](https://github.com/zherczeg/sljit)) | 10.45 | BSD-3-Clause | `b3ed_core`: регулярные выражения | архив релиза + SHA-256; подпись GPG проверена |
| [SDL3](https://github.com/libsdl-org/SDL) | 3.4.18 | Zlib | `b3ed_window`: окно, ввод, OpenGL-контекст | архив + SHA-256; подпись GPG проверена |
| [FreeType](https://freetype.org) | 2.15.0 | FTL (BSD-подобная) / GPLv2 | `b3ed_render`: растеризация глифов | архив + SHA-256; подпись GPG проверена |
| [HarfBuzz](https://github.com/harfbuzz/harfbuzz) | 14.6.0 | MIT | `b3ed_render`: шейпинг текста | архив + SHA-256 (релизы не подписываются) |
| [tree-sitter](https://github.com/tree-sitter/tree-sitter) (рантайм) | 0.25.10 + локальный ref_count-патч | MIT | `b3ed_syntax`: разбор для подсветки | архив тега + SHA-256, исправленная копия при конфигурации |
| [tree-sitter TypeScript/TSX](https://github.com/tree-sitter/tree-sitter-typescript/releases/tag/v0.23.2) | 0.23.2 | MIT | `b3ed_syntax`: парсеры TS и TSX, запросы типов поверх JS/JSX | один архив тега + SHA-256; GPG-подпись коммита проверена |
| Грамматики tree-sitter: [C](https://github.com/tree-sitter/tree-sitter-c) 0.24.1, [C++](https://github.com/tree-sitter/tree-sitter-cpp) 0.23.4, [Python](https://github.com/tree-sitter/tree-sitter-python) 0.23.6, [JavaScript](https://github.com/tree-sitter/tree-sitter-javascript) 0.23.1, [JSON](https://github.com/tree-sitter/tree-sitter-json) 0.24.8, [Rust](https://github.com/tree-sitter/tree-sitter-rust) 0.24.0, [Bash](https://github.com/tree-sitter/tree-sitter-bash) 0.23.3, [Go](https://github.com/tree-sitter/tree-sitter-go) 0.23.4 | см. слева | MIT | `b3ed_syntax`: парсеры и запросы `queries/highlights.scm` | архивы тегов + SHA-256 |
| [libvterm](https://www.leonerd.org.uk/code/libvterm/) | 0.3.3 + локальный bounds-патч | MIT | `b3ed_terminal`: VT-парсер и экран | официальный архив + SHA-256, исправленная копия parser.c при конфигурации |
| [Lua](https://www.lua.org/ftp/) | 5.4.9 | MIT | `b3ed_plugins`: отдельная VM на процесс плагина, ограниченные стандартные библиотеки | официальный архив + опубликованный SHA-256 `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6` |
| [Font Awesome Free Solid](https://github.com/FortAwesome/Font-Awesome/tree/6.7.2) | 6.7.2 | SIL OFL 1.1 (TTF) | `b3ed_ui`: встроенные значки дерева, общий атлас глифов | оригинальный TTF в `resources/fonts`, SHA-256 при конфигурации |
| [Unicode UCD](https://www.unicode.org/Public/18.0.0/ucd/) | 18.0.0 | Unicode-3.0 | `b3ed_core`: свойства графем; conformance fixture только в тестах | производная таблица и официальный тест, генератор с SHA-256 — [tools/unicode](../tools/unicode/README.md) |
| fontconfig | системная | MIT | `b3ed_render` (Linux): поиск шрифтов | пакет дистрибутива |
| [libcurl](https://curl.se/download.html) | 8.23.0 | curl (MIT-подобная) | `b3ed_platform`: только HTTP-помощник доверенных плагинов | официальный архив + SHA-256; подпись Daniel Stenberg проверена |
| [OpenSSL](https://openssl-library.org/) | системная, 3.x и новее | Apache-2.0 | libcurl на Linux: TLS и системное доверие; Windows использует Schannel | пакет дистрибутива (`libssl-dev`), динамическая линковка |
| [doctest](https://github.com/doctest/doctest) | 2.4.12 | MIT | только тесты | git-тег |

Все лицензии совместимы с GPL-3.0-or-later (FreeType используем под FTL). При распространении
бинарных сборок тексты лицензий PCRE2, sljit, SDL3, FreeType (`docs/FTL.TXT`), HarfBuzz,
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
| tree-sitter-typescript 0.23.2 | Amaan Qureshi, `FCC1 3F47 A690 0D64 239F F13B E678 90AD C422 7273` | подпись коммита `f975a621f4e7f532fe322e13c4f79495e0a7b2e7`, на который указывает тег, проверена GPG; ключ опубликован в [профиле сопровождающего](https://github.com/amaanq.gpg) |

У архива TypeScript/TSX нет отдельной подписи: SHA-256 закрепляет скачанный архив,
GPG-проверка относится к коммиту тега, а не к байтам архива.

## Как обновить зависимость

1. Скачать новый архив релиза и проверить его подпись ключом из `SECURITY.md` проекта.
2. Обновить `URL` и `URL_HASH` в `cmake/Dependencies.cmake` (`sha256sum <архив>`).
3. Обновить таблицу выше.

## tree-sitter: счётчики общих поддеревьев

Рантайм 0.25.10 меняет `ref_count` атомарно, но проверки читают его как `volatile`,
а `ts_subtree_clone` копирует счётчик общим `memcpy`. При изменении, клонировании
и удалении копий дерева в разных потоках это даёт гонки данных. Копии деревьев
используются согласно [контракту API](https://tree-sitter.github.io/tree-sitter/using-parsers/3-advanced-parsing.html#concurrency);
гонку выявил TSan в новом тесте TypeScript с быстрыми правками и undo.

[cmake/PatchTreeSitter.cmake](../cmake/PatchTreeSitter.cmake) собирает отдельную копию
рантайма: сравнения счётчика используют атомарную загрузку, клонирование копирует
байты до/после счётчика, а новый счётчик, как и раньше, устанавливается в 1.
Представление структур, API и версия грамматик сохраняются. Это позволяет разбирать
копии в фоне без общей блокировки парсера и UI. Исходники FetchContent не изменяются;
при изменении ожидаемых участков конфигурация останавливается для пересмотра патча.
Проверяются юнит-тесты и повторные прогоны подсветки под TSan.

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
