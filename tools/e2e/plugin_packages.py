# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Явная установка официального пакета в изолированное окружение GUI-теста."""
from pathlib import Path
import shutil


def install_plugin(config, name):
    source = Path(__file__).resolve().parents[2] / "resources" / "plugins" / name
    target = config / "plugins" / name
    shutil.copytree(source, target)
    return target
