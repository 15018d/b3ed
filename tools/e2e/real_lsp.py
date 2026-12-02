#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Opt-in GUI checks with installed clangd/JDT LS, recording real protocol traffic.

python3 tools/e2e/real_lsp.py [binary] --clangd /path/to/clangd --jdtls /path/to/jdtls
Set JAVA_HOME to the JDK required by the installed JDT LS. Nothing is downloaded.
"""
import argparse
import json
import os
from pathlib import Path
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time


def proxy(log_path, command):
    child = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    lock = threading.Lock()

    def relay(source, target, direction):
        while True:
            header = bytearray()
            length = None
            while True:
                line = source.readline()
                if not line:
                    return
                header.extend(line)
                if line in (b"\r\n", b"\n"):
                    break
                name, _, value = line.partition(b":")
                if name.lower() == b"content-length":
                    length = int(value.strip())
            assert length is not None, header
            body = source.read(length)
            if len(body) != length:
                return
            with lock, open(log_path, "a") as log:
                log.write(json.dumps({"direction": direction, "message": json.loads(body)}) + "\n")
            target.write(header + body)
            target.flush()

    def stop(signum, frame):
        child.terminate()
        try:
            child.wait(timeout=5)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait()
        sys.exit(0)

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    threading.Thread(target=relay, args=(sys.stdin.buffer, child.stdin, "client"), daemon=True).start()
    relay(child.stdout, sys.stdout.buffer, "server")
    return child.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", nargs="?", default="build/debug/src/app/b3ed")
    parser.add_argument("--clangd", default=shutil.which("clangd"))
    parser.add_argument("--jdtls", default=shutil.which("jdtls"))
    parser.add_argument("--language", choices=("all", "c", "cpp", "java", "java-standalone"), default="all")
    parser.add_argument("--output", default="build/lsp-real-review/run")
    args = parser.parse_args()
    if not os.environ.get("B3ED_E2E_IN_XVFB"):
        os.environ["B3ED_E2E_IN_XVFB"] = "1"
        os.execvp("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1600x1000x24",
                              sys.executable, __file__, *sys.argv[1:]])
    os.environ.pop("WAYLAND_DISPLAY", None)
    os.environ["SDL_VIDEO_DRIVER"] = "x11"
    here = Path(__file__).resolve().parent
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    binary = Path(args.binary).resolve()

    def keys(*steps):
        subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)

    def until(predicate, description, timeout=90):
        deadline = time.monotonic() + timeout
        while not predicate():
            assert time.monotonic() < deadline, description
            time.sleep(.1)

    for language, executable in (("c", args.clangd), ("cpp", args.clangd),
                                 ("java", args.jdtls), ("java-standalone", args.jdtls)):
        if args.language not in ("all", language):
            continue
        if not executable:
            print(f"skip {language}: server not installed", flush=True)
            continue
        traffic = output / f"{language}.jsonl"
        traffic.write_text("")

        def messages():
            # The proxy appends complete lines; ignore an incomplete final write.
            return [json.loads(line) for line in traffic.read_text().splitlines() if line.endswith("}")]

        def response(method, nonempty=True):
            entries = messages()
            ids = {e["message"]["id"] for e in entries if e["direction"] == "client"
                   and e["message"].get("method") == method and "id" in e["message"]}
            return next((e["message"] for e in reversed(entries) if e["direction"] == "server"
                         and e["message"].get("id") in ids and "result" in e["message"]
                         and (not nonempty or e["message"]["result"])), None)

        with tempfile.TemporaryDirectory(prefix=f"b3ed-real-{language}-") as temporary:
            work = Path(temporary)
            config = work / "config/b3ed"
            config.mkdir(parents=True)
            (config / "settings.json").write_text(json.dumps({
                "lsp": True, "hot_exit": False, "caret_blink": False, "git": False,
                "plugins": False, "auto_complete": False, "file_dialogs": "builtin"}))
            shim = work / "bin"
            shim.mkdir()
            is_java = language.startswith("java")
            server_name = "jdtls" if is_java else "clangd"
            launcher = shim / server_name
            command = [sys.executable, str(Path(__file__).resolve()), "--proxy", str(traffic),
                       str(Path(executable).resolve())]
            launcher.write_text("#!/bin/sh\nexec " + shlex.join(command) + ' "$@"\n')
            launcher.chmod(0o755)
            project = work / "project"
            project.mkdir()
            if is_java:
                if language == "java":
                    (project / ".project").write_text(
                        '<projectDescription><name>Test</name><buildSpec><buildCommand>'
                        '<name>org.eclipse.jdt.core.javabuilder</name></buildCommand></buildSpec>'
                        '<natures><nature>org.eclipse.jdt.core.javanature</nature></natures></projectDescription>')
                    (project / ".classpath").write_text(
                        '<classpath><classpathentry kind="src" path="src"/>'
                        '<classpathentry kind="con" path="org.eclipse.jdt.launching.JRE_CONTAINER"/>'
                        '<classpathentry kind="output" path="bin"/></classpath>')
                    (project / "src").mkdir()
                document = project / ("src/Main.java" if language == "java" else "Main.java")
                document.write_text('public class Main {\n    static int answer = 42;\n'
                                    '    static int value() {\n        return answ;\n    }\n}\n')
                target_line = 3
            else:
                document = project / f"main.{language}"
                document.write_text('int answer = 42;\nint main(void) {\n    return answ;\n}\n')
                target_line = 2
                (project / "compile_commands.json").write_text(json.dumps([
                    {"directory": str(project), "file": str(document),
                     "arguments": ["clang++" if language == "cpp" else "clang", "-c", str(document)]}]))
            env = dict(os.environ, PATH=str(shim) + os.pathsep + os.environ["PATH"],
                       XDG_CONFIG_HOME=str(work / "config"), XDG_STATE_HOME=str(work / "state"),
                       XDG_DATA_HOME=str(work / "data"))
            editor_log = output / f"{language}-editor.log"
            with editor_log.open("w") as log:
                editor = subprocess.Popen([str(binary), "--no-session", str(project), str(document)],
                                          env=env, stdout=log, stderr=subprocess.STDOUT)
                try:
                    until(lambda: response("initialize"), f"{language}: initialize failed")
                    until(lambda: any(e["message"].get("method") == "textDocument/publishDiagnostics"
                                      and any("answ" in d.get("message", "")
                                              for d in e["message"].get("params", {}).get("diagnostics", []))
                                      for e in messages()), f"{language}: missing diagnostic")
                    print(f"ok   {language}: initialized and reported unresolved symbol", flush=True)
                    keys("ctrl+Home", *(["Down"] * target_line), "End", "Left", "ctrl+space")
                    until(lambda: response("textDocument/completion"), f"{language}: completion failed")
                    keys("sleep:0.3", "Tab", "ctrl+s")
                    until(lambda: "return answer;" in document.read_text(), f"{language}: completion not applied")
                    print(f"ok   {language}: completion applied to document", flush=True)
                    keys("ctrl+k", "ctrl+i")
                    until(lambda: response("textDocument/hover"), f"{language}: hover failed")
                    keys("Escape", "F12")
                    until(lambda: response("textDocument/definition"), f"{language}: definition failed")
                    keys("sleep:0.3", "text:/*jump*/", "ctrl+s")
                    until(lambda: "int /*jump*/answer" in document.read_text(),
                          f"{language}: definition did not move to declaration")
                    keys("ctrl+z", "ctrl+s", "shift+alt+f")
                    until(lambda: response("textDocument/formatting", nonempty=False),
                          f"{language}: formatting failed")
                    keys("ctrl+s", "sleep:0.3", "ctrl+q")
                    assert editor.wait(timeout=10) == 0
                    assert "Sanitizer" not in editor_log.read_text(), editor_log.read_text()
                    assert "runtime error:" not in editor_log.read_text(), editor_log.read_text()
                    (output / f"{language}-{document.name}").write_text(document.read_text())
                    print(f"ok   {language}: hover, definition and formatting", flush=True)
                except BaseException:
                    print(editor_log.read_text(), file=sys.stderr)
                    raise
                finally:
                    if editor.poll() is None:
                        editor.terminate()
                        editor.wait(timeout=10)


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--proxy":
        sys.exit(proxy(sys.argv[2], sys.argv[3:]))
    main()
