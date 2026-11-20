#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Растеризация исходного SVG и упаковка PNG в ICO; обычная сборка этого не требует."""
from hashlib import sha256
from pathlib import Path
import shutil
import struct
import subprocess


def main():
    renderer = shutil.which("rsvg-convert")
    if not renderer:
        raise SystemExit("Install librsvg (rsvg-convert) to regenerate application icons")
    assets = Path(__file__).resolve().parents[2] / "resources/app"
    sizes = (16, 24, 32, 48, 64, 128, 256, 512)
    (assets / "png").mkdir(exist_ok=True)
    for size in sizes:
        target = assets / "png" / f"{size}.png"
        subprocess.run([renderer, "--width", str(size), "--height", str(size),
                        "--output", str(target), str(assets / "b3ed.svg")], check=True)
        print(f"{target.relative_to(assets)}: {sha256(target.read_bytes()).hexdigest()}")

    # PNG-кадры поддерживаются Windows Vista и новее; 0 в каталоге ICO означает 256.
    images = [(size, (assets / "png" / f"{size}.png").read_bytes()) for size in sizes if size <= 256]
    offset = 6 + (16 * len(images))
    directory = bytearray(struct.pack("<HHH", 0, 1, len(images)))
    for size, data in images:
        directory.extend(struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset))
        offset += len(data)
    (assets / "b3ed.ico").write_bytes(directory + b"".join(data for _, data in images))


if __name__ == "__main__":
    main()
