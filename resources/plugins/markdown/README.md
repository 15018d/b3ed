# Markdown для b3ed

Отдельный Lua-плагин: предпросмотр, оглавление, теги, форматирование и дополнения.
Пакет использует публичный API плагинов; код загружается из этого каталога.

Распакуйте каталог `markdown` в `plugins` рядом с пользовательским `settings.json`.
При `--settings <file>` используется `plugins` рядом с указанным файлом.
Выполните **Plugins: Reload**, откройте `.md` и вызовите **Markdown: Open Preview**.

Linux: `${XDG_CONFIG_HOME:-~/.config}/b3ed/plugins/markdown`.
Windows: `%APPDATA%/b3ed/plugins/markdown`.

Отключение: `"disabled_plugins": ["markdown"]` и **Plugins: Reload**.
Удаление: удалите каталог пакета и выполните **Plugins: Reload**.

Лицензия GPL-3.0-or-later. Файл `LICENSE` включён в архив пакета.
Полное руководство: https://github.com/15018d/b3ed/blob/main/docs/MARKDOWN.md.
