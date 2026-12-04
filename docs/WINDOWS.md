# Windows

Цель — Windows 10 1809+ и Windows 11, x64. Редактор — обычный Win32 executable,
без WSL и MSYS runtime. Инструменты сборки: MinGW-w64 UCRT64 из MSYS2;
MSVC и 32-битная Windows пока не поддерживаются. Нужен драйвер с OpenGL 3.3.

## Сборка и установка

Установите [MSYS2](https://www.msys2.org/), обновите пакеты (`pacman -Syu`;
при запросе перезапустите терминал и повторите обновление). Откройте **MSYS2 UCRT64**,
перейдите в checkout и выполните:

```bash
./scripts/install-deps-windows.sh
cmake --preset windows-release -DB3ED_WERROR=ON
cmake --build --preset windows-release -j 8
ctest --preset windows-release
./build/windows-release/src/app/b3ed.exe .
cmake --install build/windows-release --prefix C:/b3ed
```

Отладочная сборка: `windows-debug` (без Linux ASan/UBSan). Не смешивайте компиляторы
и ABI в одном каталоге сборки. Нужны CMake ≥ 3.25, Ninja и GCC ≥ 13 с полной
библиотекой C++20. Скрипт установки пакетов использует сеть; CMake берёт исходники
библиотек из `third_party/archives` и ничего не скачивает.

Установка содержит `bin/b3ed.exe` и `share/licenses/b3ed/`. Ресурсы встроены;
рантаймы GCC, libstdc++ и потоков линкуются статически. Папку установки можно
переносить целиком. Linux desktop-файлы и hicolor-иконки на Windows не устанавливаются.
Ассоциации файлов и ярлыки установщик не создаёт.

## Платформенное поведение

- Пути и командная строка проходят через UTF-16 Win32 API и UTF-8 внутри редактора.
  Рабочие пути используют букву диска. UNC и device namespace отвергаются до
  нормализации: используемая libstdc++ не распознаёт их корень
  ([ограничения std::filesystem MinGW](https://gcc.gnu.org/onlinedocs/gcc-16.1.0/libstdc++/manual/manual/status.html)).
  Сетевой ресурс можно подключить как диск. Преобразование UNC URI для LSP
  сохраняет имя сервера, но не включает поддержку открытия таких каталогов.
  Сохранение: временный файл рядом с целью, `FlushFileBuffers`, затем `ReplaceFileW`
  для существующего файла или `MoveFileExW` без перезаписи для создания. Замена
  сохраняет ACL оригинала. Проверка версии перед публикацией не является CAS
  относительно стороннего писателя. Атомарность/надёжность сетевых файловых систем
  зависят от провайдера; `fsync` каталога на Windows не выполняется.
- Конфигурация: `%APPDATA%/b3ed`; состояние и сессии: `%LOCALAPPDATA%/b3ed`;
  домашний каталог: `%USERPROFILE%`. XDG-переменные относятся к Linux.
  Сессии используют канонический путь: разный регистр имени одной папки и
  ссылочные алиасы разделяют данные сессии и её межпроцессную блокировку.
- Наблюдение за каталогами: `ReadDirectoryChangesW`, один поток IOCP;
  переполнение очереди требует перечитать состояние. Переименование самого
  наблюдаемого каталога дополнительно проверяется при возврате фокуса.
- Процессы: `CreateProcessW`, ограниченный список наследуемых HANDLE, отдельные
  каналы stdin/stdout/stderr. Suspended-запуск помещает ребёнка в Job Object до
  исполнения пользовательского кода; отмена и выход лидера завершают потомков.
  Аргументы экранируются по правилам CRT. `.cmd`/`.bat` запускаются только через
  явно выбранную оболочку, например `cmd.exe /d /c ...`.
  Каталоги в явно переданном `PATH` могут быть заключены в кавычки.
- Терминал: [ConPTY](https://learn.microsoft.com/en-us/windows/console/creating-a-pseudoconsole-session),
  по умолчанию `%COMSPEC%` (`cmd.exe`). `terminal_shell` может задавать, например,
  `["pwsh.exe", "-NoLogo"]`. Терминал передаёт UTF-8/VT.
- Системные шрифты: DirectWrite (`monospace` → Consolas); семейства, `:bold`,
  `:italic` и пути к файлам поддерживаются. Полный синтаксис fontconfig относится к Linux.
- HTTPS плагинов использует Schannel и системное хранилище доверия; SHA-256 — CNG.
  OpenSSL и fontconfig на Windows не нужны. Корзина — `IFileOperation`.
- LSP URI с NUL или некорректным UTF-8 отвергаются до преобразования в путь;
  схема `file` и имя `localhost` распознаются независимо от регистра.

## Проверки

Общий набор проверяет ядро, модели, конфигурацию, UI и плагины. POSIX-сценарии
с Unix shell, Unix-правами и LD_PRELOAD заменены тестами `platform/windows_test.cpp`:
Unicode и пустые аргументы, кавычки/backslash, cwd/env, бинарные каналы, квоты,
отмена, таймауты, завершение потомков, файловые снимки, атомарная публикация,
межпроцессная блокировка и URI с буквой диска/UNC. Для HTTP-тестов нужен Python 3.
ConPTY и проверка доверия Schannel требуют настоящую Windows и явно пропускаются
в Wine. Ссылочные сценарии явно пропускаются, если среда не позволяет создать symlink.
В [GitHub Actions](CI.md) включены нативная сборка MSYS2 UCRT64 и весь CTest на
Windows Server 2025, включая ConPTY. Проверяется запуск установленного редактора
из PowerShell без MSYS2 в PATH, сохраняется ZIP с бинарником и лицензиями.
Linux проверяется GCC/Clang, ASan/UBSan, TSan и GUI-прогонами X11/Wayland.

Кросс-сборка и Wine полезны для проверки PE-бинарников, но не заменяют нативный
прогон. Перед выпуском нужны `ctest` на Windows 10/11 и ручные проверки:
открытие/сохранение Unicode-путей, Git/LSP, восстановление сессии, IME, DPI и
несколько мониторов, интерактивный терминал/resize/закрытие с дочерними процессами,
корзина и запуск перенесённой установки из обычного PowerShell.

Кросс-сборка x64 на Linux (с MinGW-w64):

```bash
cmake -S . -B build/windows-cross -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/mingw-w64.cmake \
  -DCMAKE_BUILD_TYPE=Debug -DB3ED_WERROR=ON
cmake --build build/windows-cross -j 8
```
