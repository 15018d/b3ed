#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Таблица Unicode 18.0.0 для UAX #29. Сборка и редактор генератор не запускают."""
import argparse
import hashlib
from pathlib import Path
import urllib.request

VERSION = '18.0.0'
SOURCES = {
    'auxiliary/GraphemeBreakProperty.txt': '0839dcb79e4ac639ecd538b1abf7c9d22e3f9dd265b7e182d33627aa4d75b45a',
    'DerivedCoreProperties.txt': '09c928886a178fcafd93c29e4bd59073a058e5a100b716d425cb563ab50f68c9',
    'emoji/emoji-data.txt': '80d00f8e616a0ef27fd6b8de3b758c06383b5d917e2977709578e68baf733bf1',
    'auxiliary/GraphemeBreakTest.txt': 'b0cf047ee94485bbdc846de2b902f5f8a815f6b674f9d04223cddadd91c9df31',
}
GCB = {name: i for i, name in enumerate([
    'Other', 'CR', 'LF', 'Control', 'Extend', 'ZWJ', 'Regional_Indicator',
    'Prepend', 'SpacingMark', 'L', 'V', 'T', 'LV', 'LVT'])}
INCB = {'None': 0, 'Linker': 1, 'Extend': 2, 'Consonant': 3}


def records(text):
    for line in text.splitlines():
        fields = [p.strip() for p in line.split('#')[0].split(';')]
        if len(fields) < 2:
            continue
        bounds = fields[0].split('..')
        yield int(bounds[0], 16), int(bounds[-1], 16), fields[1:]


def generate(inputs):
    data = bytearray(0x110000)
    for lo, hi, fields in records(inputs['GraphemeBreakProperty.txt'].decode()):
        data[lo:hi+1] = bytes([GCB[fields[0]]]) * (hi-lo+1)
    for lo, hi, fields in records(inputs['DerivedCoreProperties.txt'].decode()):
        if fields[0] == 'InCB':
            for cp in range(lo, hi+1):
                data[cp] |= INCB[fields[1]] << 4
    for lo, hi, fields in records(inputs['emoji-data.txt'].decode()):
        if fields[0] == 'Extended_Pictographic':
            for cp in range(lo, hi+1):
                data[cp] |= 0x40
    # Слоги Hangul вычисляются формулой; их чередование LV/LVT раздувает таблицу.
    for cp in range(0xAC00, 0xD7A4):
        assert data[cp] == GCB['LV' if (cp-0xAC00) % 28 == 0 else 'LVT']
        data[cp] = 0
    ranges = []
    lo = 128  # ASCII разбирается без таблицы.
    while lo < len(data):
        hi = lo
        while hi+1 < len(data) and data[hi+1] == data[lo]:
            hi += 1
        if data[lo]:
            ranges.append((lo, hi, data[lo]))
        lo = hi+1
    lines = ['// SPDX-License-Identifier: Unicode-3.0',
             '// Copyright (C) 1991-2026 Unicode, Inc.',
             '// Сгенерировано tools/unicode/generate_graphemes.py; Unicode 18.0.0.',
             '// Данные: GCB (биты 0..3), InCB (4..5), Extended_Pictographic (6).',
             '// Лицензия и источники: docs/UNICODE-LICENSE.txt, tools/unicode/README.md.',
             f'constexpr std::array<PropertyRange, {len(ranges)}> kProperties = {{', '    {']
    lines += [f'        {{0x{lo:06X}, 0x{hi:06X}, 0x{bits:02X}}},' for lo, hi, bits in ranges]
    lines += ['    },', '};']
    return '\n'.join(lines)+'\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('data_dir', type=Path, help='Каталог исходных UCD-файлов')
    parser.add_argument('--download', action='store_true', help='Явно скачать закреплённые исходники')
    parser.add_argument('--check', action='store_true', help='Проверить сохранённую таблицу и fixture')
    args = parser.parse_args()
    args.data_dir.mkdir(parents=True, exist_ok=True)
    inputs = {}
    for relative, digest in SOURCES.items():
        name = Path(relative).name
        path = args.data_dir/name
        if args.download:
            with urllib.request.urlopen(f'https://www.unicode.org/Public/{VERSION}/ucd/{relative}', timeout=30) as response:
                payload = response.read(4*1024*1024)
            if hashlib.sha256(payload).hexdigest() != digest:
                raise SystemExit(f'SHA-256 mismatch: {name}')
            path.write_bytes(payload)
        payload = path.read_bytes()
        if hashlib.sha256(payload).hexdigest() != digest:
            raise SystemExit(f'SHA-256 mismatch: {name}')
        inputs[name] = payload
    root = Path(__file__).resolve().parents[2]
    outputs = {root/'src/core/grapheme_data.inc': generate(inputs).encode(),
               root/'tests/data/unicode/GraphemeBreakTest-18.0.0.txt': inputs['GraphemeBreakTest.txt']}
    for path, payload in outputs.items():
        if args.check:
            if path.read_bytes() != payload:
                raise SystemExit(f'Generated output differs: {path}')
        else:
            path.write_bytes(payload)
    print('Unicode 18.0.0 grapheme data verified' if args.check else 'Unicode 18.0.0 grapheme data generated')


if __name__ == '__main__':
    main()
