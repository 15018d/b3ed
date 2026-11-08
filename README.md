# b3ed

**b3ed** («би-три-эд», *be free editor*) — свободный модульный редактор кода на C++.
Из того же семейства, что и shell **b3sh**.

Цель — редактор со скоростью и отзывчивостью Sublime Text и расширяемостью VS Code,
но без Electron: нативный код, собственный GPU-рендер, плагины на Lua.

> ⚠️ Проект на ранней стадии. Готово ядро: хранение текста, документы, undo/redo,
> кодировки, атомарное сохранение. GUI ещё нет.
> План — в [docs/ROADMAP.md](docs/ROADMAP.md).

## Принципы

- **Свободный.** GPL-3.0-or-later, без телеметрии, без аккаунтов, без платных функций.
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

## Структура

```
src/core/       ядро: piece tree, Document, undo, кодировки, UTF-8, лог, Result
src/platform/   платформенный слой: файлы (POSIX / Win32)
src/workspace/  загрузка и сохранение документов
src/app/        исполняемый файл b3ed
tests/          тесты (doctest)
bench/          бенчмарки
docs/           roadmap и архитектура
```

## Лицензия

b3ed распространяется под [GNU General Public License v3.0 или более поздней версии](LICENSE).

Copyright (C) 2026 The b3ed Authors.

Для плагинов планируется отдельное исключение: плагины, работающие только через
публичный Lua API или C ABI редактора, можно будет распространять под любой лицензией.
