#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Изолированный Xvfb с Xauthority; работает также без дистрибутивного xvfb-run."""
import os
from pathlib import Path
import secrets
import select
import signal
import subprocess
import sys
import tempfile


def stop(process):
    if process is None:
        return
    try:
        os.killpg(process.pid, signal.SIGTERM)
    except ProcessLookupError:
        pass
    try:
        process.wait(timeout=3)
    except subprocess.TimeoutExpired:
        pass
    # Сам лидер мог выйти раньше, оставив потомков в своей группе.
    try:
        os.killpg(process.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    process.wait()


def main():
    if len(sys.argv) < 2:
        raise SystemExit("usage: xvfb.py command [args...]")
    server = child = None
    with tempfile.TemporaryDirectory(prefix="b3ed-xvfb-") as directory:
        authority = Path(directory) / "authority"
        authority.touch(mode=0o600)
        cookie = secrets.token_hex(16)
        subprocess.run(["xauth", "-f", str(authority), "add", ":0", ".", cookie], check=True)
        read_fd, write_fd = os.pipe()
        with (Path(directory) / "server.log").open("w+") as log:
            try:
                server = subprocess.Popen(["Xvfb", "-displayfd", str(write_fd), "-screen", "0", "1600x1000x24",
                                           "-nolisten", "tcp", "-auth", str(authority)],
                                          pass_fds=(write_fd,), stdout=log, stderr=log, start_new_session=True)
                os.close(write_fd)
                write_fd = -1
                if not select.select([read_fd], [], [], 15)[0]:
                    raise RuntimeError("Xvfb did not report a display within 15 seconds")
                number = os.read(read_fd, 128).decode().strip()
                if not number.isdecimal():
                    log.seek(0)
                    raise RuntimeError("Xvfb failed to start: " + log.read())
                display = ":" + number
                subprocess.run(["xauth", "-f", str(authority), "add", display, ".", cookie], check=True)
                environment = dict(os.environ, DISPLAY=display, XAUTHORITY=str(authority),
                                   B3ED_E2E_IN_XVFB="1", SDL_VIDEO_DRIVER="x11")
                environment.pop("WAYLAND_DISPLAY", None)
                child = subprocess.Popen(sys.argv[1:], env=environment, start_new_session=True)
                return child.wait()
            finally:
                stop(child)
                stop(server)
                os.close(read_fd)
                if write_fd >= 0:
                    os.close(write_fd)


if __name__ == "__main__":
    # Включая таймаут installation.py: дочерние группы должны закрыться до выхода.
    def interrupted(signum, _frame):
        raise SystemExit(128 + signum)
    signal.signal(signal.SIGTERM, interrupted)
    signal.signal(signal.SIGINT, interrupted)
    raise SystemExit(main())
