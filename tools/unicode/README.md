# Данные графем Unicode 18.0.0

Расширенные графемные кластеры реализованы в `src/core/grapheme.*` по
[UAX #29, revision 49](https://www.unicode.org/reports/tr29/tr29-49.html).
Свойства встроены в `grapheme_data.inc`, слоги Hangul вычисляются формулой.
Таблицы и тестовые данные хранятся в репозитории; загрузка при запуске не нужна.

Генератор принимает локальные исходники; `--download` скачивает их для обновления
с проверкой закреплённого SHA-256:

```bash
python3 tools/unicode/generate_graphemes.py /tmp/b3ed-unicode-18 --download
python3 tools/unicode/generate_graphemes.py /tmp/b3ed-unicode-18 --check
```

Исходники — `https://www.unicode.org/Public/18.0.0/ucd/`:

| Файл | SHA-256 |
|---|---|
| `auxiliary/GraphemeBreakProperty.txt` | `0839dcb79e4ac639ecd538b1abf7c9d22e3f9dd265b7e182d33627aa4d75b45a` |
| `DerivedCoreProperties.txt` (InCB) | `09c928886a178fcafd93c29e4bd59073a058e5a100b716d425cb563ab50f68c9` |
| `emoji/emoji-data.txt` (Extended_Pictographic) | `80d00f8e616a0ef27fd6b8de3b758c06383b5d917e2977709578e68baf733bf1` |
| `auxiliary/GraphemeBreakTest.txt` | `b0cf047ee94485bbdc846de2b902f5f8a815f6b674f9d04223cddadd91c9df31` |

Официальный `GraphemeBreakTest.txt` сохранён без изменений в `tests/data/unicode/`.
Тесты проверяют границы, движение, округление и удаление для строки и снимка
с однобайтовыми кусками, а также невалидный UTF-8, случайные сочетания, Undo/Redo и ввод.

Производные таблицы и fixture распространяются по Unicode-3.0; текст лицензии —
[docs/UNICODE-LICENSE.txt](../../docs/UNICODE-LICENSE.txt). Код алгоритма — GPL-3.0-or-later.
Версию, таблицы и conformance fixture обновлять вместе; изменение UAX #29 требует
пересмотра алгоритма. В Unicode 18 правило GB9c отличается от Unicode 17.
