# GitHub Actions

Обычные задания и выпускаемые пакеты используют стандартную сборку без нативных
инструментов. Linux GCC дополнительно проверяет `B3ED_WITH_TOOLS=ON`; этот
вариант не публикуется как стандартный пакет. `minimal_build.py` проверяет граф
исходников/зависимостей, настройки, клавиши и отказ открытия папки до GUI.
`run.sh` выбирает отдельный базовый или полный набор GUI по составу бинарника.


Основной репозиторий — [15018d/b3ed](https://github.com/15018d/b3ed).
[CI](https://github.com/15018d/b3ed/actions/workflows/ci.yml) запускается при push
в `main` и для pull request в `main`. Вкладка **Actions → CI → Run workflow**
позволяет запустить проверки вручную после появления workflow в основной ветке.
Конфигурация — [.github/workflows/ci.yml](../.github/workflows/ci.yml).

## Проверки

| Задача | Что проверяет |
|---|---|
| Linux / GCC / ASan + UBSan | Debug, предупреждения как ошибки, общий набор CTest и полный GUI-прогон X11 под Xvfb/Mesa |
| Linux / Clang / ASan + UBSan | Debug вторым компилятором и общий набор CTest |
| Linux / GCC 13 / Release, offline and install | Минимальный GCC на Ubuntu 24.04, чистая конфигурация/сборка без сети и кешей, тесты, установка, лицензии, desktop-файл, запуск перенесённой установки |
| Windows x64 / MSYS2 UCRT64 / Release | Стандартная сборка и CTest на Windows Server 2025, Win32 API, проверка состава, установка и запуск из PowerShell без MSYS2 в PATH |
| Linux / native Wayland | Debug с ASan/UBSan, виртуальный KWin без Xwayland, клавиатура, clipboard/PRIMARY, IME и восстановление |
| Linux / clang-tidy | Статический анализ `src/` и отчёт с замечаниями; сторонние библиотеки исключены |
| Linux / ThreadSanitizer | Отдельная сборка Clang с TSan и общий набор CTest |

Основные Linux-задачи используют Ubuntu 26.04; проверка минимального GCC — Ubuntu 24.04.
Параллельность сборки ограничена четырьмя задачами и одной линковкой для санитайзеров.
Ccache ускоряет повторные Debug/TSan-сборки; проверка Release без сети всегда чистая.
Новый запуск той же ветки отменяет предыдущий. Ошибка одной задачи не отменяет
проверку другого компилятора. У каждой задачи есть ограничение времени.

Корень тестовых данных передаётся из CMake через `B3ED_TEST_SOURCE_DIR`;
[tests/source_path.hpp](../tests/source_path.hpp) строит абсолютные пути к примерам,
HTTP-серверу и данным Unicode. Для тестовой цели `__FILE__` намеренно делается
относительным: так зависимость от рабочего каталога обнаруживается и без ccache.
Сам CTest может запускать набор из своего каталога, а бинарник — из любой папки.

Предупреждения GCC/Clang считаются ошибками сборки (`B3ED_WERROR=ON`). У clang-tidy
есть накопленные замечания: они сохраняются в артефакте `clang-tidy`, ошибки разбора
останавливают задачу. При изменениях кода сравнивайте замечания с исходной ревизией,
как описано в руководстве разработки.

GUI Windows требует ручной проверки на Windows 10/11: CI на Windows Server
проверяет модели и системные API, X11/Wayland-сценарии относятся к Linux.
Реальные clangd/JDT LS и GPU не входят в этот прогон; инструкции —
[GUI_TESTING.md](GUI_TESTING.md) и [WINDOWS.md](WINDOWS.md).

## Сборки и журналы

Откройте завершённый запуск CI и раздел **Artifacts**:

- `b3ed-linux-x86_64` содержит `b3ed-linux-x86_64.tar.gz` с установленным редактором,
  значками, desktop-файлом и лицензиями. Бинарник собран на Ubuntu 24.04, системные
  библиотеки и шрифты остаются требованиями окружения — [INSTALL.md](INSTALL.md).
- `b3ed-windows-x86_64` содержит `b3ed-windows-x86_64.zip` с `bin/b3ed.exe` и
  лицензиями. Распакуйте каталог целиком; MSYS2 для запуска не требуется.
- `b3ed-plugin-markdown` содержит отдельный ZIP с Lua-пакетом Markdown и лицензией.
  Пакет одинаков для Linux и Windows и устанавливается по [инструкции](MARKDOWN.md).
- `tests-*` и `clang-tidy` содержат отчёты CTest/JUnit и журналы GUI/анализа,
  которые успели появиться к моменту завершения задачи, в том числе при ошибке.

Сборки хранятся 14 дней, журналы — 7 дней. В интерфейсе GitHub для скачивания
артефактов нужна авторизация. Каждый архив относится к коммиту соответствующего запуска.

## Изменение CI

Actions закреплены полными SHA; Dependabot ежемесячно предлагает обновления одним PR.
Токен workflow имеет только `contents: read`, checkout не сохраняет учётные данные.
Обычные PR, включая PR из fork, проверяются без пользовательских секретов.

Локальные команды сборки и проверок — в [CLAUDE.md](../CLAUDE.md), проверка установки
и автономной сборки — в [tools/checks](../tools/checks/README.md).
Синтаксис workflow можно проверить [actionlint](https://github.com/rhysd/actionlint):

```bash
actionlint .github/workflows/ci.yml
```

Документация платформы:
[образы раннеров](https://github.com/actions/runner-images),
[MSYS2 UCRT64](https://github.com/msys2/setup-msys2),
[артефакты workflow](https://docs.github.com/en/actions/managing-workflow-runs/downloading-workflow-artifacts),
[обновление Actions через Dependabot](https://docs.github.com/en/code-security/dependabot/working-with-dependabot/keeping-your-actions-up-to-date-with-dependabot).
