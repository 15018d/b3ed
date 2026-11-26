# FreeBSD: сборка и нативная проверка

Порт рассчитан на FreeBSD 14.4+ с GCC или Clang, X11 или Wayland и OpenGL.
Нативная сборка и запуск проверяются на FreeBSD 14.4-RELEASE amd64 с UFS
в QEMU/KVM; результаты и границы проверки приведены ниже. Проверка на физической
машине автора остаётся отдельным этапом. Другие архитектуры, включая aarch64,
и другие выпуски FreeBSD требуют своего прогона.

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
или стандартной библиотеки нужен новый каталог сборки; не переиспользуйте старые
CMakeCache и объектные файлы.

### Clang с отдельной libc++

Clang разрешён наравне с GCC. В нативном прогоне проверены базовый Clang 19.1.7
и libc++/libc++abi 21.1.8, собранные в отдельный префикс без замены системных библиотек.
Для уже установленного согласованного набора библиотек, например `$HOME/libcxx21`:

```sh
env CC=cc CXX=c++ \
  CXXFLAGS="-nostdinc++ -isystem $HOME/libcxx21/include/c++/v1" \
  LDFLAGS="-L$HOME/libcxx21/lib -Wl,-rpath,$HOME/libcxx21/lib" \
  cmake --preset release -B build/freebsd-clang -DB3ED_WERROR=ON
cmake --build build/freebsd-clang -j 4
ctest --test-dir build/freebsd-clang --output-on-failure
```

Префикс в примере не устанавливается скриптом зависимостей. Заголовки и библиотеки
должны принадлежать одному выпуску libc++; путь к ним нужен и после установки
бинарника. Установка одного `llvm21` не гарантирует обновления базовой libc++.
Если подходящий набор уже выбран тулчейном по умолчанию, дополнительные флаги не нужны.
Исходники и инструкция libc++ — [LLVM](https://releases.llvm.org/19.1.0/projects/libcxx/docs/BuildingLibcxx.html).
Сборка самого b3ed по-прежнему использует локальные архивы зависимостей.

На FreeBSD с GCC у встроенного SDL отключены PCH: при системной ASLR GCC 14
останавливался с `PCH allocation failure`. Это настройка сборки SDL, ASLR системы
и исполняемого редактора остаётся включённой.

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
Наблюдатель занимает не более половины мягкого `RLIMIT_NOFILE` и не более 8192
дескрипторов подписок; остальным операциям редактора остаётся запас. Изменение
содержимого существующего файла обрабатывается без повторного обхода каталога.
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

## Результаты нативного прогона

26 ноября 2026: официальный образ FreeBSD 14.4-RELEASE amd64, UFS, QEMU/KVM,
4 vCPU, обычная учётная запись; сборки с `B3ED_WERROR=ON`.
Пакеты установлены `scripts/install-deps-freebsd.sh`. Для Clang использован
отдельный префикс libc++/libc++abi 21.1.8, системная libc++ не заменялась.

| Проверка | Результат |
|---|---|
| GCC 14.2.0, Release без GUI | 613 тестов прошли |
| Clang 19.1.7 / libc++ 21.1.8, Release без GUI | 613 тестов прошли |
| GCC и Clang, Release с GUI | По 790 тестов прошли |
| Clang, Debug ASan/UBSan без GUI | 613 тестов прошли |
| Clang, TSan: kqueue, PTY и owned processes | 23 теста прошли, сообщений TSan нет |
| GCC, Debug ASan/UBSan без GUI | 612 из 613; сбой TLS описан ниже |
| GCC, установка | Файлы, компоненты, лицензии, `DESTDIR`, перенос дерева, CLI, Lua и снимок GUI прошли |
| Clang, установка | Те же проверки прошли, включая запуск с отдельной libc++ |
| X11/Xvfb, `terminal.sh` и `plugin_processes.sh` | Все 24 и 11 сценариев прошли |
| X11/Xvfb, `plugins.sh` | Первые четыре сценария прошли; ложный конфликт UFS на `plugins_palette`, см. ниже |

Нативные проверки выявили и подтвердили исправления: ожидание `SIGCHLD` после
естественного выхода shell; наблюдение за записью файла без чтения его каталога;
запас дескрипторов для сохранения и запуска программ при росте каталога.
Оба новых сценария kqueue сначала воспроизвели ошибки старого backend, затем
прошли после исправления. Атомарная замена файла повторена 50 раз без сбоя.
GUI работает через Xvfb/X11 и Mesa llvmpipe; это проверка программного рендеринга.

Ограничение проверенного GCC ASan: с системным OpenSSL 3.0.16 локальный TLS 1.3
возвращает `SSL connect error`. Ошибка воспроизведена отдельным маленьким клиентом
OpenSSL без кода b3ed (`tls13_generate_secret: internal error`). Обычный GCC и
Clang ASan проходят тот же сценарий. Такой GCC-прогон не считается полностью
успешным; для полной проверки ASan/UBSan используйте проверенный Clang-тулчейн.
В первом полном Clang ASan-прогоне при одновременных сборках не прошли два
теста больших сообщений плагина; по отдельности и при повторном полном прогоне
они прошли без изменения таймаутов и без сообщений санитайзера.

**Открытая ошибка UFS:** при повторных атомарных сохранениях `plugins.sh` стабильно
останавливается на `plugins_palette`: плагин отклоняет правку с сообщением
`A file changed on disk; reload it before applying edits`. Трассировка показала
изменение `ctime` уже после собственного сохранения, при прежних inode, размере
и `mtime`, без внешней записи. Это согласуется с отложенными обновлениями числа
ссылок UFS soft updates: `handle_workitem_remove` выставляет `IN_CHANGE`.
С исходным backend kqueue до текущих исправлений ошибка также воспроизводится.
Дополнительный `fsync` опубликованного файла не устранил ошибку и в код не включён.
Сравнение ревизий пока консервативно: правка отклоняется, данные не перезаписываются.
Нужно отдельно разработать проверку содержимого при смене только метаданных,
с сохранением обнаружения внешней записи с восстановленным `mtime` и без чтения
большого файла в UI-потоке. Проверка порта не считается полностью завершённой.

На Linux все 788 тестов прошли в GCC/Clang ASan/UBSan, Release и TSan.
Остаются отдельные проверки ZFS, физической графики, нативного Wayland, IME,
clipboard/drag-and-drop рабочего стола, других версий ОС и архитектур.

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
   proccontrol -m aslr -s disable ctest --test-dir build/freebsd-asan --output-on-failure
   python3 tools/checks/installation.py build/release
   ```

   GCC 14 ASan на проверенной FreeBSD отказывается запускаться с ASLR.
   `proccontrol` меняет режим только запуска проверки и её потомков; системные
   настройки и обычный Release-запуск редактора не меняются. Для проверенного
   Clang ASan такой launcher не понадобился.
   Полный успешный прогон ASan/UBSan выполнен с Clang-тулчейном из раздела выше:
   используйте `--preset debug` и отдельный каталог сборки.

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
Не смешивайте ASan и TSan. Linux-прогон TSan проверяет общий код; поток kqueue
нужно проверять нативно. Отсутствующий runtime нельзя считать успешным тестом.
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
  [proccontrol(1)](https://man.freebsd.org/cgi/man.cgi?query=proccontrol&sektion=1),
  [cpuset(1)](https://man.freebsd.org/cgi/man.cgi?query=cpuset&sektion=1).
- [rename(2), ветка stable/14](https://github.com/freebsd/freebsd-src/blob/stable/14/lib/libc/sys/rename.2)
  и [заголовки flags stable/15](https://github.com/freebsd/freebsd-src/blob/stable/15/sys/sys/fcntl.h).
- [Отложенные удаления UFS](https://github.com/freebsd/freebsd-src/blob/releng/14.4/sys/ufs/ffs/ffs_softdep.c)
  и [обновление времён inode](https://github.com/freebsd/freebsd-src/blob/releng/14.4/sys/ufs/ufs/ufs_vnops.c).
- [X11](https://docs.freebsd.org/en/books/handbook/x11/) и
  [Wayland](https://docs.freebsd.org/en/books/handbook/wayland/).
- [Ограничения libc++ 19](https://releases.llvm.org/19.1.0/projects/libcxx/docs/UsingLibcxx.html).
