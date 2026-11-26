# Значок приложения

[b3ed.svg](b3ed.svg) — монограмма `b3` на тёмной плитке: `b` — `#eff7f3`,
`3` — `#78e4bf`, фон — `#18252f`, внешний отступ — 32/512.
Только контуры, без шрифтов и внешних ресурсов. GPL-3.0-or-later,
Copyright (C) 2026 The b3ed Authors.

`png/` содержит размеры 16, 24, 32, 48, 64, 128, 256 и 512 px с альфа-каналом.
PNG 256 px встроен в `b3ed_window`, поэтому значок не зависит от рабочего каталога.

## Перегенерация

```bash
python3 tools/icons/generate.py   # нужен rsvg-convert из librsvg
```

После изменения обновите SHA-256 `png/256.png` в
[CMakeLists.txt](../../src/platform/window/CMakeLists.txt).
Обычная сборка использует готовые ресурсы, без Python/librsvg.

## Интеграция рабочего стола

`org.b3ed.editor` объединяет SDL app id, desktop-файл, значок, X11 WM_CLASS
и Wayland app_id. Полная установка включает бинарник, лицензии, desktop-файл
и SVG/PNG в hicolor. Компонент `Runtime` содержит бинарник с лицензиями,
`DesktopIntegration` — только ярлык и значки. Ассоциации не меняются.
Команды — [руководство](../../docs/USAGE.md#ярлык-приложения).

X11 получает значок через SDL, Wayland — через `xdg_toplevel_icon_v1` или
установленный desktop-файл по app_id. Метаданные заданы до инициализации видео;
`SDL_APP_ID` позволяет их переопределить.
