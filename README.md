# b3ed

[![CI](https://github.com/15018d/b3ed/actions/workflows/ci.yml/badge.svg)](https://github.com/15018d/b3ed/actions/workflows/ci.yml)

<img src="resources/app/b3ed.svg" width="96" height="96" alt="Значок b3ed">

**b3ed** (*be free editor*) — свободный редактор кода на C++20 для Linux
(X11 и Wayland) и Windows 10 1809+. Проект в разработке.

Вкладки и сплиты, подсветка tree-sitter, поиск и замена, мультикурсоры, LSP, Git
и встроенный терминал. Настройки, клавиши и меню — в JSON; расширения — на Lua.
Makefile, Markdown, Java и XML подсвечиваются из коробки. Ctrl+R находит символы
текущего файла без LSP. Встроенный Markdown-плагин добавляет
предпросмотр с таблицами, оглавление, теги и инструменты списков.

По умолчанию — компактное меню и окно настроек с категориями (Ctrl+,).
LSP подключается явно, дополнительные разделы меню включаются в настройках.
Расширения активируются по необходимости; сложные конфигурации доступны в JSONC.

Сам редактор не обращается в сеть и не собирает телеметрию.
Доверенные плагины и внешние инструменты могут использовать сеть.

## Сборка и запуск

Нужны CMake ≥ 3.25, Ninja и компилятор с C++20 (GCC ≥ 13 или Clang ≥ 17).
Скрипт установит системные зависимости. Исходники остальных библиотек, включая
libvterm, входят в репозиторий: конфигурация и сборка работают без сети и кеша загрузок.

```bash
./scripts/install-deps-ubuntu.sh   # для Arch: ./scripts/install-deps-arch.sh
cmake --preset release
cmake --build --preset release
./build/release/src/app/b3ed .
```

Можно передать путь к файлу или папке; без аргументов откроется последняя сессия.

Установка для текущего пользователя — бинарник, ярлык, иконки и лицензии:

```bash
cmake --install build/release --prefix "$HOME/.local"
```

Добавьте `~/.local/bin` в `PATH`. Системная установка, `DESTDIR` и проверки —
[INSTALL.md](docs/INSTALL.md).

Состав локальных архивов, проверка сборки без сети и порядок обновления —
[third_party/README.md](third_party/README.md). Системные заголовки и библиотеки
Linux (X11/Wayland, OpenGL, fontconfig, OpenSSL) нужно установить заранее.
Windows собирается MinGW-w64 UCRT64 из MSYS2; системные шрифты, TLS, файлы и
процессы обслуживаются Windows API. Команды сборки и границы проверки —
[WINDOWS.md](docs/WINDOWS.md).

## Документация

- [Руководство пользователя](docs/USAGE.md) — настройки, клавиши и работа с редактором.
- [Lua-плагины](docs/PLUGINS.md) — API и примеры расширений.
- [Markdown](docs/MARKDOWN.md) — предпросмотр и инструменты редактирования.
- [Планы и текущее состояние](docs/ROADMAP.md).
- [Разработка и проверки](CLAUDE.md), [архитектура](docs/ARCHITECTURE.md).
- [Сторонние компоненты](docs/THIRD_PARTY.md).
- [Участие в разработке](CONTRIBUTING.md), [проверки CI и готовые сборки](docs/CI.md).

Ошибки и предложения — в [GitHub Issues](https://github.com/15018d/b3ed/issues).
Архивы Linux x64 и Windows x64 доступны в разделе **Artifacts** успешного
запуска [GitHub Actions](https://github.com/15018d/b3ed/actions/workflows/ci.yml).

Лицензия: [GPL-3.0-or-later](LICENSE).
