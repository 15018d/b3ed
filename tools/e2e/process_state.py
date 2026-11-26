# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Процессы тестируемого редактора: Linux procfs или штатный ps FreeBSD."""
import os
from pathlib import Path
import subprocess
import sys


def _stat(pid):
    return (Path('/proc') / str(pid) / 'stat').read_text().rsplit(')', 1)[1].split()


def _ps(pid, field):
    result = subprocess.run(['ps', '-p', str(pid), '-o', field + '='], capture_output=True, text=True)
    if result.returncode not in (0, 1):
        raise RuntimeError(result.stderr)
    return result.stdout.strip()


def alive(pid):
    if sys.platform.startswith('linux'):
        try:
            return _stat(pid)[0] != 'Z'
        except FileNotFoundError:
            return False
    state = _ps(pid, 'state')
    return bool(state) and not state.startswith('Z')


def children(pid):
    result = subprocess.check_output(['ps', '-axo', 'pid=', '-o', 'ppid='], text=True)
    return sorted({int(child) for line in result.splitlines() for child, parent in [line.split()]
                   if int(parent) == int(pid)})


def command(pid):
    if sys.platform.startswith('linux'):
        try:
            return (Path('/proc') / str(pid) / 'cmdline').read_bytes().replace(b'\0', b' ').decode(errors='replace')
        except FileNotFoundError:
            return ''
    return _ps(pid, 'command')


def ticks(pid):
    """Сотые доли CPU-секунды; одинаковые бюджеты в тестах на обеих ОС."""
    if sys.platform.startswith('linux'):
        fields = _stat(pid)
        return (int(fields[11]) + int(fields[12])) * 100 // os.sysconf('SC_CLK_TCK')
    value = _ps(pid, 'time')
    if not value:
        raise ProcessLookupError(pid)
    parts = value.split(':')
    seconds = 0.0
    for part in parts:
        seconds = seconds * 60 + float(part)
    return round(seconds * 100)
