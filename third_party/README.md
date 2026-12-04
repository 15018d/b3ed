# Исходники сторонних библиотек

Все 19 архивов в `archives/` — обычные файлы Git, включённые в поставку исходников
b3ed. Они занимают около 48 МиБ и содержат исходники, сгенерированные upstream-файлы
и лицензии. Git-подмодули, Git LFS и отдельная загрузка зависимостей не нужны.

CMake проверяет SHA-256 и распаковывает архивы в `_deps` внутри каталога сборки.
Исходные архивы не меняются; патчи SDL, libvterm, tree-sitter и XML применяются к копиям
в каталоге сборки. Неполная поставка или неверная контрольная сумма останавливает
конфигурацию. Сетевого запасного источника нет. Старый кеш `~/.cache/b3ed/downloads`
и параметр `B3ED_DOWNLOAD_DIR` больше не используются.

Версии, назначение библиотек, сведения о подписях и порядок обновления —
[docs/THIRD_PARTY.md](../docs/THIRD_PARTY.md). Хеши в `cmake/Dependencies*.cmake`
задают версии для сборки; [SHA256SUMS](SHA256SUMS) позволяет отдельно проверить
весь комплект из корня проекта:

```bash
(cd third_party && sha256sum -c SHA256SUMS)
```

## Оригиналы архивов и лицензии

Ссылки ниже нужны при ручном обновлении зависимостей. Сборка к ним не обращается.
Пути лицензий указаны относительно корня каждого распакованного архива.

| Архив в проекте | Оригинал | Лицензия и файл |
|---|---|---|
| [SDL3-3.4.18.tar.gz](archives/SDL3-3.4.18.tar.gz) | [upstream](https://github.com/libsdl-org/SDL/releases/download/release-3.4.18/SDL3-3.4.18.tar.gz) | Zlib — `LICENSE.txt` |
| [curl-8.23.0.tar.xz](archives/curl-8.23.0.tar.xz) | [upstream](https://curl.se/download/curl-8.23.0.tar.xz) | curl — `COPYING` |
| [doctest-v2.4.12.tar.gz](archives/doctest-v2.4.12.tar.gz) | [upstream](https://github.com/doctest/doctest/archive/refs/tags/v2.4.12.tar.gz) | MIT — `LICENSE.txt` |
| [freetype-2.15.0.tar.xz](archives/freetype-2.15.0.tar.xz) | [upstream](https://download.savannah.gnu.org/releases/freetype/freetype-2.15.0.tar.xz) | FTL — `docs/FTL.TXT` |
| [grammar-bash-v0.23.3.tar.gz](archives/grammar-bash-v0.23.3.tar.gz) | [upstream](https://github.com/tree-sitter/tree-sitter-bash/archive/refs/tags/v0.23.3.tar.gz) | MIT — `LICENSE` |
| [grammar-c-v0.24.1.tar.gz](archives/grammar-c-v0.24.1.tar.gz) | [upstream](https://github.com/tree-sitter/tree-sitter-c/archive/refs/tags/v0.24.1.tar.gz) | MIT — `LICENSE` |
| [grammar-cpp-v0.23.4.tar.gz](archives/grammar-cpp-v0.23.4.tar.gz) | [upstream](https://github.com/tree-sitter/tree-sitter-cpp/archive/refs/tags/v0.23.4.tar.gz) | MIT — `LICENSE` |
| [grammar-go-v0.23.4.tar.gz](archives/grammar-go-v0.23.4.tar.gz) | [upstream](https://github.com/tree-sitter/tree-sitter-go/archive/refs/tags/v0.23.4.tar.gz) | MIT — `LICENSE` |
| [grammar-java-v0.23.5.tar.gz](archives/grammar-java-v0.23.5.tar.gz) | [upstream](https://github.com/tree-sitter/tree-sitter-java/archive/refs/tags/v0.23.5.tar.gz) | MIT — `LICENSE` |
| [grammar-json-v0.24.8.tar.gz](archives/grammar-json-v0.24.8.tar.gz) | [upstream](https://github.com/tree-sitter/tree-sitter-json/archive/refs/tags/v0.24.8.tar.gz) | MIT — `LICENSE` |
| [grammar-make-v1.1.1.tar.gz](archives/grammar-make-v1.1.1.tar.gz) | [upstream](https://github.com/tree-sitter-grammars/tree-sitter-make/archive/refs/tags/v1.1.1.tar.gz) | MIT — `LICENSE` |
| [grammar-markdown-v0.5.4.tar.gz](archives/grammar-markdown-v0.5.4.tar.gz) | [upstream](https://github.com/tree-sitter-grammars/tree-sitter-markdown/archive/refs/tags/v0.5.4.tar.gz) | MIT — `LICENSE` |
| [grammar-python-v0.23.6.tar.gz](archives/grammar-python-v0.23.6.tar.gz) | [upstream](https://github.com/tree-sitter/tree-sitter-python/archive/refs/tags/v0.23.6.tar.gz) | MIT — `LICENSE` |
| [grammar-xml-v0.7.0.tar.gz](archives/grammar-xml-v0.7.0.tar.gz) | [upstream](https://github.com/tree-sitter-grammars/tree-sitter-xml/archive/refs/tags/v0.7.0.tar.gz) | MIT — `LICENSE` |
| [harfbuzz-14.6.0.tar.xz](archives/harfbuzz-14.6.0.tar.xz) | [upstream](https://github.com/harfbuzz/harfbuzz/releases/download/14.6.0/harfbuzz-14.6.0.tar.xz) | MIT — `COPYING` |
| [libvterm-0.3.3.tar.gz](archives/libvterm-0.3.3.tar.gz) | [upstream](https://www.leonerd.org.uk/code/libvterm/libvterm-0.3.3.tar.gz) | MIT — `LICENSE` |
| [lua-5.4.9.tar.gz](archives/lua-5.4.9.tar.gz) | [upstream](https://www.lua.org/ftp/lua-5.4.9.tar.gz) | MIT — `README`, `doc/readme.html` |
| [pcre2-10.45.tar.bz2](archives/pcre2-10.45.tar.bz2) | [upstream](https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.45/pcre2-10.45.tar.bz2) | BSD-3-Clause WITH PCRE2-exception, включая sljit — `LICENCE.md` |
| [tree-sitter-v0.25.10.tar.gz](archives/tree-sitter-v0.25.10.tar.gz) | [upstream](https://github.com/tree-sitter/tree-sitter/archive/refs/tags/v0.25.10.tar.gz) | MIT — `LICENSE` |

Лицензия FreeType выбирается FTL, как и раньше. Тексты лицензий и уведомления
upstream сохраняются в архивах; часть уже вынесена в `docs/` и `resources/` для
поставки вместе с бинарником. Этот перенос не меняет лицензирование библиотек.

## Системное окружение

Для сборки заранее устанавливаются компилятор, CMake, Ninja, pkg-config и системные
пакеты Linux: X11/Wayland, OpenGL/EGL, fontconfig и OpenSSL. Их список — в
[scripts/install-deps-ubuntu.sh](../scripts/install-deps-ubuntu.sh) и
[scripts/install-deps-arch.sh](../scripts/install-deps-arch.sh). Установка пакетов
может использовать сеть; конфигурация и сборка b3ed после установки её не требуют.
Unicode-таблицы и шрифты уже входят в проект и при сборке не генерируются из сети.

## Проверка чистой сборки без сети

Автоматический полный прогон, используемый в CI:

```bash
python3 tools/checks/offline_build.py --work-dir build/offline-check --jobs 8
```

Проверяет контрольные суммы, новую копию исходников, сборку без сети и кешей,
тесты, установку с лицензиями и запуск без проверочного дерева сборки/исходников.
Каталог проверки должен отсутствовать. Описание — [tools/checks](../tools/checks/README.md).

На Linux с разрешёнными user/network namespaces можно проверить полный GUI и тесты
в новом каталоге сборки, без компиляторного кеша и без доступа к сети:

```bash
unshare --user --map-root-user --net -- sh -c '
  cmake --preset debug -B build/offline -DB3ED_CCACHE=OFF -DB3ED_WERROR=ON &&
  cmake --build build/offline -j 8
'
ctest --test-dir build/offline --output-on-failure
```

Перед проверкой каталог `build/offline` должен отсутствовать. `unshare` нужен только
для этой проверки и не является требованием обычной сборки. Тесты запускаются
снаружи сетевого пространства: проверки HTTP-помощника используют локальный сервер.
Не включайте `FETCHCONTENT_FULLY_DISCONNECTED` для такой проверки: этот флаг может
скрыть этап распаковки и требует заранее подготовленных исходников.
