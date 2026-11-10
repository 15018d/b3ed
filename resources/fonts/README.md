# Встроенный шрифт иконок

`fontawesome-free-6.7.2-solid.ttf` — оригинальный, не изменённый и не сокращённый
Font Awesome Free Solid 6.7.2, Copyright (c) 2024 Fonticons, Inc.

- Источник: [официальный файл релиза 6.7.2](https://raw.githubusercontent.com/FortAwesome/Font-Awesome/6.7.2/webfonts/fa-solid-900.ttf).
- Лицензия: SIL Open Font License 1.1; Reserved Font Name — Font Awesome.
- Полная исходная лицензия: [FONT-AWESOME-LICENSE.txt](FONT-AWESOME-LICENSE.txt),
  [официальный источник](https://github.com/FortAwesome/Font-Awesome/blob/6.7.2/LICENSE.txt).
- Размер: 426112 байт.
- SHA-256 TTF: `af19d135d3a935b3ebfbd80320716ffe1202052c5f68dc2c5f1abc57005ac605`.
- SHA-256 LICENSE.txt: `9b914eae88817d63b576eab5aafde7068c7a1abae125d7cdfb034f1da43a9afc`.

TTF проверяется и встраивается в `b3ed_ui` через `b3ed_embed_binary` при конфигурации.
Лицензия тоже встраивается; её можно открыть командой Preferences: File Icon Font License.
При распространении шрифта вместе с бинарником нужно сохранять текст лицензии и атрибуцию.

Встроенные категории используют глифы file (F15B), folder (F07B), folder-open (F07C),
file-code (F1C9), gear (F013), file-lines (F15C), file-image (F1C5), file-zipper (F1C6),
microchip (F2DB). Сами сопоставления расширений и имён находятся в
[src/ui/themes/file_icons.json](../../src/ui/themes/file_icons.json).

Для обновления скачать исходный TTF и лицензию из одного закреплённого релиза, проверить
лицензию и SHA-256, обновить ресурс, контрольную сумму в `src/ui/CMakeLists.txt` и эту справку.
Тесты проверяют наличие и растеризацию всех выбранных символов на разных размерах.
