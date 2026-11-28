# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Процессы тестируемого редактора: Linux procfs."""
import os
from pathlib import Path
import subprocess


def _stat(pid):
    return (Path('/proc') / str(pid) / 'stat').read_text().rsplit(')', 1)[1].split()


def alive(pid):
    try:
        return _stat(pid)[0] != 'Z'
    except FileNotFoundError:
        return False


def children(pid):
    result = subprocess.check_output(['ps', '-axo', 'pid=', '-o', 'ppid='], text=True)
    return sorted({int(child) for line in result.splitlines() for child, parent in [line.split()]
                   if int(parent) == int(pid)})


def command(pid):
    try:
        return (Path('/proc') / str(pid) / 'cmdline').read_bytes().replace(b'\0', b' ').decode(errors='replace')
    except FileNotFoundError:
        return ''


def ticks(pid):
    """Сотые доли CPU-секунды."""
    fields = _stat(pid)
    return (int(fields[11]) + int(fields[12])) * 100 // os.sysconf('SC_CLK_TCK')
