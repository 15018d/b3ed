#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Растеризация исходного SVG; обычная сборка этого не требует."""
from hashlib import sha256
from pathlib import Path
import shutil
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


if __name__ == "__main__":
    main()
