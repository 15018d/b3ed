#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Чистая сборка Linux без сети и кешей, тесты и проверка самостоятельной установки."""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import sys

from installation import prepare_install, smoke_install
from minimal_build import check as check_minimal


def run(command, **options):
    print("+", shlex.join(str(part) for part in command), flush=True)
    subprocess.run([str(part) for part in command], check=True, **options)


def snapshot(source, target):
    def ignore(directory, names):
        excluded = {"__pycache__", "compile_commands.json"}
        if Path(directory) == source:
            excluded |= {"build", ".git", ".cache", ".codex", ".agents", ".aws"}
        return set(names) & excluded
    shutil.copytree(source, target, ignore=ignore, symlinks=True)


def verify_archives(source):
    root = source / "third_party"
    for line in (root / "SHA256SUMS").read_text().splitlines():
        expected, name = line.split(maxsplit=1)
        digest = hashlib.sha256()
        with (root / name.strip()).open("rb") as archive:
            for block in iter(lambda: archive.read(1024 * 1024), b""):
                digest.update(block)
        assert digest.hexdigest() == expected, ("Bundled archive checksum mismatch", name)
    print("ok   offline_source_archives", flush=True)


def verify_network_launcher(launcher, environment):
    # Используем только loopback: даже неисправная проверка не обращается в Интернет.
    probe = """
import ctypes, errno, socket, subprocess, sys
s = socket.socket()
assert s.connect_ex(('127.0.0.1', 9)) == errno.ENETUNREACH
u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
for send in (lambda: u.sendto(b'x', ('127.0.0.1', 9)),
             lambda: u.sendmsg([b'x'], [], 0, ('127.0.0.1', 9))):
    try: send()
    except OSError as error: assert error.errno == errno.ENETUNREACH
    else: raise AssertionError('Network send was allowed')
libc = ctypes.CDLL(None, use_errno=True)
assert libc.sendmmsg(-1, None, 0, 0) == -1 and ctypes.get_errno() == errno.ENETUNREACH
subprocess.run([sys.executable, '-c',
    "import socket,errno; assert socket.socket().connect_ex(('127.0.0.1',9))==errno.ENETUNREACH"], check=True)
print('ok   offline_network_denial_and_child_inheritance')
"""
    run([launcher, sys.executable, "-c", probe], env=environment)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = Path(__file__).resolve().parents[2]
    parser.add_argument("--work-dir", type=Path, default=source / "build/offline-check")
    parser.add_argument("--jobs", type=int, default=min(os.cpu_count() or 1, 8))
    parser.add_argument("--headless", action="store_true", help="Verify B3ED_BUILD_GUI=OFF")
    args = parser.parse_args()
    if platform.system() != "Linux":
        parser.error("This offline build verifier currently supports Linux only")
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    work = args.work_dir.resolve()
    if work.exists():
        parser.error(f"A clean verification needs a new directory: {work}")
    if work.is_relative_to(source) and not work.is_relative_to(source / "build"):
        parser.error("Inside the source tree, --work-dir must be under build/")
    work.mkdir(parents=True)
    copied = work / "source"
    snapshot(source, copied)
    verify_archives(copied)
    environment = dict(os.environ, CCACHE_DISABLE="1")
    for name in ("CACHE", "CONFIG", "STATE", "DATA"):
        environment[f"XDG_{name}_HOME"] = str(work / name.lower())

    launcher = work / "no-network"
    compiler = shlex.split(environment.get("CC", "cc"))
    run([*compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wpedantic",
         copied / "tools/checks/no_network_linux.c", "-o", launcher], env=environment)
    verify_network_launcher(launcher, environment)
    build = work / "build"
    run([launcher, "cmake", "-S", copied, "-B", build, "-G", "Ninja",
         "-DCMAKE_BUILD_TYPE=RelWithDebInfo", "-DB3ED_WERROR=ON", "-DB3ED_CCACHE=OFF",
         "-DCMAKE_C_COMPILER_LAUNCHER=", "-DCMAKE_CXX_COMPILER_LAUNCHER=",
         "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF", "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF",
         "-DB3ED_BUILD_TESTS=ON", "-DB3ED_BUILD_BENCH=OFF",
         "-DB3ED_BUILD_GUI=" + ("OFF" if args.headless else "ON")], env=environment, cwd=work)
    run([launcher, "cmake", "--build", build, "-j", args.jobs], env=environment, cwd=work)
    print("ok   offline_clean_configure_and_build", flush=True)
    check_minimal(build)
    # Тестам HTTP нужны локальные серверы; запрет относится к конфигурации, сборке и установке.
    run(["ctest", "--test-dir", build, "--output-on-failure"], env=environment, cwd=work)
    installed = prepare_install(build, work / "installation", launcher=(launcher,), environment=environment)
    # Переименовываем только созданные этой проверкой копии; рабочий проект не меняется.
    hidden_source, hidden_build = work / "source.hidden", work / "build.hidden"
    copied.rename(hidden_source)
    try:
        build.rename(hidden_build)
        try:
            smoke_install(installed)
            print("ok   install_runs_without_source_or_build_tree", flush=True)
        finally:
            hidden_build.rename(build)
    finally:
        hidden_source.rename(copied)
    print("Verification artifacts:", work, flush=True)


if __name__ == "__main__":
    main()
