# FreeBSD: сборка и нативная проверка

Порт рассчитан на FreeBSD 14.4+ с GCC 14, X11 или Wayland и OpenGL.
Платформенные модули и их тесты скомпилированы в объектные файлы для FreeBSD
14.4 amd64: Clang, официальный sysroot, libc++ с `-fexperimental-library`, `-Werror`.
Это не полная сборка редактора и не заменяет запуск на FreeBSD. Нативную сборку, тесты, UFS/ZFS,
GUI и установку автор проверяет на отдельной машине. До этого подтверждённой
платформой остаётся Linux. Другие архитектуры, включая aarch64, требуют своего прогона.

## Системные пакеты

Из корня проекта, от root:

```sh
sh scripts/install-deps-freebsd.sh
```

Скрипт использует `pkg install`: ему нужна сеть либо заранее настроенный локальный
репозиторий пакетов. Сама конфигурация и сборка используют только архивы
`third_party/archives`; SDL3, libvterm, грамматики и Lua не скачиваются.
OpenSSL 3 и libutil берутся из базовой системы. `git-lite` нужен для Git-интеграции,
Bash, Python, ripgrep, Xvfb и XTEST — также для проверочных сценариев.
Скрипт не меняет службы, настройки графики, пользователя или его группы.

Работайте в обычной учётной записи. Команды ниже через `env` подходят и для tcsh:

```sh
env CC=gcc14 CXX=g++14 cmake --preset release -DB3ED_WERROR=ON
cmake --build --preset release -j 4
ctest --test-dir build/release --output-on-failure
```

Нужны CMake ≥ 3.25 и полная библиотека C++20: `std::jthread`, `std::format`,
`std::from_chars` для floating point. Одного номера Clang недостаточно: базовая
libc++ 19 в проверенных sysroot FreeBSD 14.4/15.1 не предоставляет весь этот API.
CMake проверяет компиляцию и линковку небольшого примера до сборки зависимостей.
GCC 14 из `pkg` использует libstdc++ и проходит эти требования. При смене компилятора
нужен новый каталог сборки; не переиспользуйте CMakeCache от другого тулчейна.

Для машины с малой памятью уменьшите `-j` и задайте `-DB3ED_LINK_JOBS=1`.
Без GUI: отдельный каталог с `-DB3ED_BUILD_GUI=OFF`; он проверяет ядро, плагины,
синтаксис, процессы и терминал, но не заменяет проверку окна.

## Что изменено в системном слое

| Подсистема | FreeBSD |
|---|---|
| Путь бинарника и umask | `sysctl`, `KERN_PROC_PATHNAME` / `KERN_PROC_UMASK`; procfs не нужна |
| Наблюдение за файлами | `kqueuex`, `EVFILT_VNODE`, сравнение состава каталогов; `EVFILT_USER` для остановки, без таймера опроса |
| Дочерние программы и хосты | `posix_spawn`, `pipe2`, `addchdir_np`, `addclosefrom_np`; отмена собственной process group |
| Терминал | `forkpty` из libutil; отдельный reaper завершает задания через `PROC_REAP_KILL` и собирает потомков, включая сменивших группу/сессию |
| Настройки, сессии, корзина | Те же XDG-каталоги и freedesktop Trash, что на Linux |
| Окно, буфер обмена, ввод, диалоги | Встроенный SDL3 с системными X11/Wayland и OpenGL; встроенный диалог при недоступности системного |
| Установка | GNUInstallDirs, `--prefix`, компоненты и `DESTDIR`; отдельный формат pkg пока не добавлен |

Kqueue требует открытого дескриптора для каждого наблюдаемого обычного файла, а не
только каталога. Проверяйте лимит `ulimit -n` в sh или `limit descriptors` в tcsh.
При нехватке fd или прав `watch()` сообщает отказ; проверка внешних изменений при
возврате фокуса сохраняется. Закрытые каталоги дерева не наблюдаются рекурсивно.
Для очень больших раскрытых каталогов может понадобиться увеличить лимит через
обычную настройку login class; редактор сам системные лимиты не меняет.

Обычное сохранение атомарно: временный файл в том же каталоге, `fsync`, `rename`,
`fsync` каталога. Права и символьные ссылки сохраняются; hard links остаются на старом
inode, расширенные атрибуты не копируются — те же границы, что на Linux.
Проверяемое создание файла публикуется через `link` и не перезаписывает существующее имя.
На FreeBSD без `renameat2` проверяемая замена использует повторный `lstat` и POSIX
`rename`; переименование без перезаписи — проверку назначения перед `rename`.
Между проверкой и `rename` остаётся короткое окно для внешнего изменения/создания/удаления
имени. Это не межпроцессный compare-and-swap; не следует считать такой fallback
строго атомарной операцией «заменить только существующий» или «не перезаписать».
При доступном `renameat2` используются `RENAME_EXCHANGE` / `RENAME_NOREPLACE`.

## Проверки на машине автора

Сначала сохраните сведения об окружении:

```sh
freebsd-version -ku
uname -m
g++14 --version
cmake --version
```

1. Выполните Release-сборку и все тесты выше. Тест наблюдателя требует работающий
   backend и не пропускается молча. По возможности повторите файловые проверки
   на UFS и ZFS, размещая временные каталоги через `TMPDIR`.
2. Проверьте Debug с ASan/UBSan, затем установку Release:

   ```sh
   env CC=gcc14 CXX=g++14 cmake --preset debug -B build/freebsd-asan -DB3ED_WERROR=ON
   cmake --build build/freebsd-asan -j 4
   ctest --test-dir build/freebsd-asan --output-on-failure
   python3 tools/checks/installation.py build/release
   ```

   Проверка установки сравнивает полный набор файлов, компоненты и лицензии,
   переносит дерево с префиксом с пробелами, запускает CLI, Lua-плагин и снимок GUI.
   Если `xvfb-run` не установлен, автоматически используется наш переносимый launcher.
3. Прогоните X11-сценарии, в том числе процессы, терминал, ресурсы и ожидание без опроса.
   Этот запуск не требует дистрибутивного `xvfb-run`:

   ```sh
   python3 tools/checks/xvfb.py bash tools/e2e/run.sh build/release/src/app/b3ed
   python3 tools/checks/xvfb.py bash tools/e2e/terminal.sh build/release/src/app/b3ed
   python3 tools/checks/xvfb.py bash tools/e2e/plugin_processes.sh build/release/src/app/b3ed
   python3 tools/checks/xvfb.py bash tools/e2e/plugins.sh build/release/src/app/b3ed
   ```

   Нагрузочный режим `B3ED_E2E_AUTOSAVE_LOAD=1` на FreeBSD использует базовый
   `cpuset` вместо Linux affinity API.

   Остальные наборы из [GUI_TESTING.md](GUI_TESTING.md) запускаются через тот же
   launcher. Он создаёт отдельный дисплей и Xauthority, устанавливает X11-backend SDL
   и убирает процессы. На существующем рабочем столе не подменяйте DISPLAY этим Xvfb.
4. На настоящем X11/Wayland-рабочем столе проверьте ввод Unicode/IME, clipboard,
   drag-and-drop, масштаб, изменение размеров окна, диалоги и терминал с job control.
   Для Wayland нужны рабочий compositor и корректный `XDG_RUNTIME_DIR`; настройка
   рабочего стола описана в официальном Handbook. Набор `wayland.py` требует KWin
   и его отдельного окружения; Xvfb не проверяет нативный Wayland.
5. Вручную: внешняя перезапись и атомарная замена открытого файла; переименование и
   удаление каталога; конфликт с несохранёнными правками; сессия после перезапуска;
   Makefile с табуляцией; символьные ссылки, права нового файла при umask 077,
   корзина на том же и другом разделе; терминал с foreground/background заданиями.
6. Установите в пользовательский префикс и запустите из другого каталога:

   ```sh
   cmake --install build/release --prefix "$HOME/.local"
   "$HOME/.local/bin/b3ed" --version
   ```

GCC 14 для FreeBSD поставляет ASan/UBSan, но не TSan. Для отдельной проверки TSan
нужен Clang с совместимой полной C++20-библиотекой и compiler-rt для архитектуры.
Не смешивайте ASan и TSan. Linux-прогон TSan проверяет общий код; поток kqueue всё ещё
требует нативной проверки. Отсутствующий runtime нельзя считать успешным тестом.
`tools/checks/offline_build.py` использует Linux seccomp и на FreeBSD не запускается;
проверка чистой сборки без сети на FreeBSD выполняется отдельно в подготовленной
машине/jail с установленными пакетами и отключённой внешней сетью.

Для разбора ошибки приложите версию ОС/архитектуру/компилятор, команду конфигурации,
лог сборки или `build/.../Testing/Temporary/LastTest.log`, а для GUI — `B3ED_LOG=debug`.
Не отмечайте весь порт проверенным по одному успешному запуску окна.

## Официальные источники

- [Выпуски FreeBSD](https://www.freebsd.org/releases/) и
  [установка пакетов](https://docs.freebsd.org/en/books/handbook/ports/).
- [sysctl(3)](https://man.freebsd.org/cgi/man.cgi?query=sysctl&sektion=3),
  [kqueue(2)](https://man.freebsd.org/cgi/man.cgi?query=kqueue&sektion=2),
  [procctl(2)](https://man.freebsd.org/cgi/man.cgi?query=procctl&sektion=2),
  [forkpty(3)](https://man.freebsd.org/cgi/man.cgi?query=forkpty&sektion=3),
  [cpuset(1)](https://man.freebsd.org/cgi/man.cgi?query=cpuset&sektion=1).
- [rename(2), ветка stable/14](https://github.com/freebsd/freebsd-src/blob/stable/14/lib/libc/sys/rename.2)
  и [заголовки flags stable/15](https://github.com/freebsd/freebsd-src/blob/stable/15/sys/sys/fcntl.h).
- [X11](https://docs.freebsd.org/en/books/handbook/x11/) и
  [Wayland](https://docs.freebsd.org/en/books/handbook/wayland/).
- [Ограничения libc++ 19](https://releases.llvm.org/19.1.0/projects/libcxx/docs/UsingLibcxx.html).
