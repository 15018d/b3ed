#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# GUI-набор стандартной поставки: редактирование, восстановление и общий API хоста.
set -euo pipefail
B3ED=${1:-build/debug/src/app/b3ed}
HERE=$(cd "$(dirname "$0")" && pwd)
for test in plain_editor.py tab_drag.py resize_cursor.py wrap_navigation.py graphemes.sh recovery.sh find.sh auto_save.py async_save.py async_read.py session_restore.py whitespace.py font_fallback.py plugin_forms.py command_owners.py plugin_owners.py; do
    case "$test" in
        *.py) python3 "$HERE/$test" "$B3ED" ;;
        *.sh) bash "$HERE/$test" "$B3ED" ;;
    esac
done
