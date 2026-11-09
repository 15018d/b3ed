# Сторонние компоненты

Все зависимости подключаются при сборке через CMake FetchContent с фиксированной версией:
ядро — [cmake/Dependencies.cmake](../cmake/Dependencies.cmake),
подсветка синтаксиса — [cmake/DependenciesSyntax.cmake](../cmake/DependenciesSyntax.cmake),
GUI — [cmake/DependenciesGui.cmake](../cmake/DependenciesGui.cmake) (только при `B3ED_BUILD_GUI=ON`).

| Компонент | Версия | Лицензия | Где используется | Как зафиксирован |
|---|---|---|---|---|
| [PCRE2](https://github.com/PCRE2Project/pcre2) (с [sljit](https://github.com/zherczeg/sljit)) | 10.45 | BSD-3-Clause | `b3ed_core`: регулярные выражения | архив релиза + SHA-256; подпись GPG проверена |
| [SDL3](https://github.com/libsdl-org/SDL) | 3.4.18 | Zlib | `b3ed_window`: окно, ввод, OpenGL-контекст | архив + SHA-256; подпись GPG проверена |
| [FreeType](https://freetype.org) | 2.15.0 | FTL (BSD-подобная) / GPLv2 | `b3ed_render`: растеризация глифов | архив + SHA-256; подпись GPG проверена |
| [HarfBuzz](https://github.com/harfbuzz/harfbuzz) | 14.6.0 | MIT | `b3ed_render`: шейпинг текста | архив + SHA-256 (релизы не подписываются) |
| [tree-sitter](https://github.com/tree-sitter/tree-sitter) (рантайм) | 0.25.10 | MIT | `b3ed_syntax`: разбор для подсветки | архив тега + SHA-256 |
| Грамматики tree-sitter: [C](https://github.com/tree-sitter/tree-sitter-c) 0.24.1, [C++](https://github.com/tree-sitter/tree-sitter-cpp) 0.23.4, [Python](https://github.com/tree-sitter/tree-sitter-python) 0.23.6, [JavaScript](https://github.com/tree-sitter/tree-sitter-javascript) 0.23.1, [JSON](https://github.com/tree-sitter/tree-sitter-json) 0.24.8, [Rust](https://github.com/tree-sitter/tree-sitter-rust) 0.24.0, [Bash](https://github.com/tree-sitter/tree-sitter-bash) 0.23.3, [Go](https://github.com/tree-sitter/tree-sitter-go) 0.23.4 | см. слева | MIT | `b3ed_syntax`: парсеры и запросы `queries/highlights.scm` | архивы тегов + SHA-256 |
| fontconfig | системная | MIT | `b3ed_render` (Linux): поиск шрифтов | пакет дистрибутива |
| [doctest](https://github.com/doctest/doctest) | 2.4.12 | MIT | только тесты | git-тег |

Все лицензии совместимы с GPL-3.0-or-later (FreeType используем под FTL). При распространении
бинарных сборок тексты лицензий PCRE2, sljit, SDL3, FreeType (`docs/FTL.TXT`), HarfBuzz,
tree-sitter и грамматик должны поставляться вместе с b3ed.

## Проверка подписей (ноябрь 2026)

| Архив | Ключ подписи | Почему доверяем |
|---|---|---|
| pcre2-10.45 | Nicholas Wilson, `A955 3620 4A3B B489 7152 3128 2A98 E77E B6F2 4CA8` | указан в `SECURITY.md` PCRE2 как ключ релизов с 10.45 |
| SDL3-3.4.18 | Sam Lantinga, `1528 635D 8053 A57F 77D1 E086 30A5 9377 A776 3BE6` (+ второй его ключ `0900 1043…`) | давний известный ключ релизов SDL |
| freetype-2.15.0 | Werner Lemberg, `E306 7470 7856 409F F194 8010 BE6C 3AAC 63AD 8E3F` | этим ключом подписаны все релизы с 2.12.1 (2022); до этого — его же ключом `58E0 C111…` |
| harfbuzz-14.6.0 | — | проект не подписывает релизы; только TLS GitHub + фиксированный SHA-256 |
| tree-sitter и грамматики | — | релизы не подписываются; архивы тегов GitHub (стабильны) + фиксированный SHA-256 |

## Как обновить зависимость

1. Скачать новый архив релиза и проверить его подпись ключом из `SECURITY.md` проекта.
2. Обновить `URL` и `URL_HASH` в `cmake/Dependencies.cmake` (`sha256sum <архив>`).
3. Обновить таблицу выше.
