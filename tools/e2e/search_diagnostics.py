#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Find in Files: пояснения пропусков, ошибки, квоты, сброс и навигация."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

here = Path(__file__).resolve().parent
if not os.environ.get("B3ED_E2E_IN_XVFB"):
    os.environ["B3ED_E2E_IN_XVFB"] = "1"
    os.execvp("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1600x1000x24", sys.executable, __file__, *sys.argv[1:]])
os.environ.pop("WAYLAND_DISPLAY", None)
os.environ["SDL_VIDEO_DRIVER"] = "x11"
binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/debug/src/app/b3ed").resolve()


def keys(*steps):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)


def until(predicate, message):
    deadline = time.monotonic() + 10
    while not predicate():
        assert time.monotonic() < deadline, message
        time.sleep(0.03)


scenarios = ["search_report_skips", "search_report_regex", "search_report_missing", "search_report_cap",
             "search_report_reset", "search_report_links"]
with tempfile.TemporaryDirectory(prefix="b3ed-search-report-") as temporary:
    root = Path(temporary)
    for name in scenarios:
        if os.environ.get("B3ED_E2E_FILTER", "") not in name:
            continue
        work = root / name
        project, cfg = work / "project", work / "config/b3ed"
        project.mkdir(parents=True)
        cfg.mkdir(parents=True)
        good = project / "a_good.txt"
        good.write_text("before needle after\n")
        if name == "search_report_skips":
            (project / "binary\nname.dat").write_bytes(b"needle\0binary")
            with (project / "big.txt").open("wb") as large:
                large.truncate(32 * 1024 * 1024 + 1)
            os.mkfifo(project / "pipe")
        elif name == "search_report_regex":
            (project / "b_bad.txt").write_text("needle\n" + "a" * 100 + "!")
        elif name == "search_report_cap":
            for index in range(74):
                (project / f"binary{index}").write_bytes(b"\0binary")
        elif name == "search_report_links":
            (project / "loop").symlink_to(".", target_is_directory=True)
            (project / "dangling").symlink_to("missing")
        (cfg / "settings.json").write_text(json.dumps({"hot_exit": False, "caret_blink": False, "git": False,
            "lsp": False, "auto_complete": False, "file_dialogs": "builtin"}))
        (cfg / "keybindings.json").write_text(json.dumps([{"keys": ["f8"], "command": "app.save"}]))
        environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"), XDG_STATE_HOME=str(work / "state"),
                           XDG_DATA_HOME=str(work / "data"))
        log_path = work / "editor.log"
        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(project)], env=environment,
                                      stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))

                def search(where=".", regex=False):
                    setup = ["ctrl+shift+f"]
                    if regex:
                        setup.append("alt+r")
                    query = "(*LIMIT_MATCH=100)(*NO_START_OPT)(needle|(a+)+$)" if regex else "needle"
                    keys(*setup, f"text:{query}", "Tab", "ctrl+a", f"text:{where}", "Return", "sleep:0.5")

                def export_report(path):
                    keys("ctrl+shift+s", "ctrl+a", f"text:{path}", "Return")
                    until(path.exists, "Report was not saved")
                    until(lambda: "files searched)" in path.read_text(), "Search did not finish before report export")
                    return path.read_text()

                where = "missing" if name in {"search_report_missing", "search_report_reset"} else "."
                if name == "search_report_cap":
                    where = "., missing"
                search(where, name == "search_report_regex")
                # Enter на строке диагностики не должен открывать файл или создавать отсутствующий.
                keys("ctrl+End", "Up", "Return")
                text = export_report(work / "report.txt")
                assert "Results incomplete:" in text, text
                if name == "search_report_skips":
                    assert "0 errors; skipped 1 binary, 1 oversized and 1 other entries" in text, text
                    assert "binary\\nname.dat: Binary file skipped" in text, text
                    assert "32 MiB read limit" in text and "pipe: Not a regular file" in text, text
                elif name == "search_report_regex":
                    assert "1 matches in 1 files (1 files searched)" in text, text
                    assert "1 errors;" in text and "b_bad.txt: Cannot search file:" in text, text
                elif name == "search_report_cap":
                    assert "1 errors; skipped 74 binary" in text and "11 additional issues omitted" in text, text
                    issues = [line for line in text.splitlines() if line.startswith("  /")]
                    assert "missing:" in issues[0] and len(issues) == 64, text
                elif name == "search_report_links":
                    assert "1 errors; skipped 0 binary, 0 oversized and 1 other entries" in text, text
                    assert "Directory symlink not followed" in text and "Cannot inspect entry" in text, text
                else:
                    assert "0 matches in 0 files (0 files searched)" in text and "1 errors;" in text, text
                    assert not (project / "missing").exists()
                if name == "search_report_reset":
                    search()
                    clean = export_report(work / "clean.txt")
                    assert "1 matches in 1 files (1 files searched)" in clean, clean
                    assert "Results incomplete" not in clean and "Cannot inspect" not in clean, clean
                if name not in {"search_report_missing", "search_report_cap"}:
                    keys("F4", "sleep:0.5", "text:X", "ctrl+s", "sleep:0.2")
                    assert good.read_text() == "before X after\n", good.read_text()
                keys("ctrl+q")
                assert editor.wait(timeout=10) == 0, log_path.read_text()
                output = log_path.read_text()
                assert "Sanitizer" not in output and "runtime error:" not in output, output
                print("ok  ", name, flush=True)
            except BaseException:
                print(log_path.read_text(), file=sys.stderr)
                raise
            finally:
                if editor.poll() is None:
                    editor.kill()
                    editor.wait()
