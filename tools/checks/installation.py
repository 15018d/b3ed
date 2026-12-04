#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Проверка полной установки, компонентов, DESTDIR и переноса установленного дерева."""
import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import sys
import tempfile

COMMON_LICENSES = {"LICENSE", "THIRD-PARTY-NOTICES.txt", "PCRE2.txt", "Lua.txt", "curl.txt", "Unicode.txt"}
TOOL_LICENSES = {"tree-sitter.txt", "tree-sitter-unicode.txt", "libvterm.txt"}
TOOL_LICENSES.update(f"tree-sitter-{name}.txt" for name in
                       ("c", "cpp", "python", "json", "bash", "go", "make", "java", "markdown", "xml"))
GUI_LICENSES = {"SDL3.txt", "SDL3-CREDITS.md", "SDL3-yuv2rgb.txt", "FreeType.txt", "FreeType-FTL.txt",
                "FreeType-BDF.txt", "FreeType-PCF.txt", "HarfBuzz.txt", "HarfBuzz-Microsoft.txt", "Font-Awesome.txt",
                "theme-dracula.txt", "theme-catppuccin.txt", "theme-nord.txt", "theme-one-dark.txt"}


def cache_values(build):
    result = {}
    for line in (build / "CMakeCache.txt").read_text().splitlines():
        if line and not line.startswith(("#", "//")) and "=" in line and ":" in line.split("=", 1)[0]:
            key, value = line.split("=", 1)
            result[key.split(":", 1)[0]] = value
    return result


def run(args, **options):
    try:
        return subprocess.run([str(arg) for arg in args], check=True, **options)
    except subprocess.CalledProcessError as error:
        if error.stdout:
            print(error.stdout, file=sys.stderr)
        if error.stderr:
            print(error.stderr, file=sys.stderr)
        raise


def run_gui(args, environment, directory, timeout=45):
    command = [str(arg) for arg in args]
    process = subprocess.Popen(command, env=environment, cwd=directory, start_new_session=True,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        output, errors = process.communicate(timeout=timeout)
    except BaseException:
        # Даём переносимому Xvfb-launcher убрать отдельные группы потомков.
        try:
            os.killpg(process.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        try:
            output, errors = process.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            output, errors = process.communicate()
        print(output, errors, file=sys.stderr)
        raise
    if process.returncode:
        print(output, errors, file=sys.stderr)
        raise subprocess.CalledProcessError(process.returncode, command, output, errors)
    return subprocess.CompletedProcess(command, process.returncode, output, errors)


def destination(stage, prefix, directory):
    path = Path(directory)
    if not path.is_absolute():
        path = prefix / path
    result = (stage / path.relative_to(path.anchor)).resolve()
    assert result.is_relative_to(stage.resolve()), directory
    return result


def files_under(root):
    return {path.relative_to(root) for path in root.rglob("*") if path.is_file() or path.is_symlink()}


@dataclass
class Installation:
    binary: Path
    gui: bool
    manifest: str
    plugin: Path
    work: Path


def prepare_install(build, work, launcher=(), environment=None):
    build = build.resolve()
    work.mkdir(parents=True, exist_ok=False)
    cache = cache_values(build)
    gui = cache.get("B3ED_BUILD_GUI", "ON").upper() in ("ON", "YES", "TRUE", "1")
    prefix = Path("/opt/b3ed installation with spaces")
    # GNUInstallDirs допускает пустой кеш DATADIR: итог тогда равен DATAROOTDIR.
    data_dir = cache.get("CMAKE_INSTALL_DATADIR") or cache.get("CMAKE_INSTALL_DATAROOTDIR") or "share"
    bin_dir = cache.get("CMAKE_INSTALL_BINDIR") or "bin"
    tools = cache.get("B3ED_WITH_TOOLS", "OFF").upper() in ("ON", "YES", "TRUE", "1")
    licenses = COMMON_LICENSES | (GUI_LICENSES if gui else set()) | (TOOL_LICENSES if tools else set())
    for component in (None, "Runtime", "DesktopIntegration") if gui else (None, "Runtime"):
        stage = work / (component or "full")
        stage.mkdir()
        binary = destination(stage, prefix, bin_dir) / "b3ed"
        data = destination(stage, prefix, data_dir)
        license_dir = data / "licenses/b3ed"
        runtime_files = {binary.relative_to(stage)} | {(license_dir / name).relative_to(stage) for name in licenses}
        desktop_files = {Path(data.relative_to(stage), "applications/org.b3ed.editor.desktop"),
                         Path(data.relative_to(stage), "icons/hicolor/scalable/apps/org.b3ed.editor.svg")}
        desktop_files.update(Path(data.relative_to(stage), f"icons/hicolor/{size}x{size}/apps/org.b3ed.editor.png")
                             for size in (16, 24, 32, 48, 64, 128, 256, 512))
        command = ["cmake", "--install", build, "--prefix", prefix]
        if component:
            command += ["--component", component]
        run([*launcher, *command], env=dict(environment or os.environ, DESTDIR=str(stage)))
        expected = runtime_files
        if gui and component is None:
            expected |= desktop_files
        if component == "DesktopIntegration":
            expected = desktop_files
        actual = files_under(stage)
        assert actual == expected, {"component": component, "missing": expected - actual, "extra": actual - expected}
        assert not any((stage / path).is_symlink() for path in actual), "Installation must contain actual files"
        assert all((stage / path).stat().st_size for path in actual), "Empty installed file"
    print("ok   install_files_components_and_destdir", flush=True)

    stage = work / "full"
    license_dir = destination(stage, prefix, data_dir) / "licenses/b3ed"
    source = Path(cache["CMAKE_HOME_DIRECTORY"])
    assert (license_dir / "LICENSE").read_bytes() == (source / "LICENSE").read_bytes()
    notice = (license_dir / "THIRD-PARTY-NOTICES.txt").read_text()
    for name in licenses - {"THIRD-PARTY-NOTICES.txt"}:
        assert name in notice, ("Missing license index entry", name)
    if gui:
        run(["desktop-file-validate", destination(stage, prefix, data_dir) / "applications/org.b3ed.editor.desktop"])
        assert (license_dir / "Font-Awesome.txt").read_bytes() == (source / "resources/fonts/FONT-AWESOME-LICENSE.txt").read_bytes()
    print("ok   install_license_index_and_desktop_metadata", flush=True)

    relocated = work / "relocated installation"
    stage.rename(relocated)
    binary = destination(relocated, prefix, bin_dir) / "b3ed"
    assert binary.is_file() and os.access(binary, os.X_OK)
    manifest = (source / "resources/plugins/markdown/plugin.json").read_text()
    plugin = work / "optional plugins" / "markdown"
    shutil.copytree(source / "resources/plugins/markdown", plugin)
    return Installation(binary, gui, manifest, plugin, work)


def smoke_install(installation):
    work = installation.work / "smoke"
    work.mkdir()
    environment = dict(os.environ, PATH=str(installation.binary.parent) + os.pathsep + os.environ.get("PATH", ""))
    for name in ("CONFIG", "DATA", "STATE", "CACHE"):
        environment[f"XDG_{name}_HOME"] = str(work / name.lower())
    empty = work / "empty working directory"
    empty.mkdir()
    executable = shutil.which("b3ed", path=environment["PATH"])
    assert executable == str(installation.binary)

    def invoke(*args, **options):
        return run([executable, *args], env=environment, cwd=empty, capture_output=True, text=True, timeout=30, **options)

    assert invoke("--version").stdout.startswith("b3ed ")
    assert "usage: b3ed" in invoke("--help").stdout
    assert '"draw_white_space"' in invoke("--print-default-settings").stdout
    if installation.gui:
        assert "editor.toggle_word_wrap" in invoke("--print-default-keybindings").stdout
    print("ok   install_relocated_cli_and_defaults", flush=True)

    if installation.gui:
        cli_environment = dict(environment)
        cli_environment.pop("DISPLAY", None)
        cli_environment.pop("WAYLAND_DISPLAY", None)
        for option in ("--font-size", "--text-contrast", "--scroll"):
            for value in ("nan", "NaN", "-nan", "inf", "-inf", "infinity", "1e999"):
                result = subprocess.run([executable, option, value], env=cli_environment, cwd=empty,
                                        capture_output=True, text=True, timeout=30)
                assert result.returncode == 2, (option, value, result.returncode, result.stderr)
                assert f"invalid {option}" in result.stderr, (option, value, result.stderr)
        print("ok   install_cli_rejects_nonfinite_numbers_without_display", flush=True)

    # Без установленного пакета тот же манифест не может загрузить код из бинарника.
    context = {"buffer": 1, "version": 1, "language": "markdown", "text": "word",
               "selections": [{"start": 0, "finish": 4}]}
    activate = {"wire_version": 1, "manifest": installation.manifest, "root": str(work / "missing plugin root"),
                "method": "activate", "context": context, "args": {}}
    absent = invoke("--plugin-host", input=json.dumps(activate) + "\n")
    assert json.loads(absent.stdout).get("ok") is False, absent.stdout
    # Пакет находится вне установленного дерева редактора и переносится независимо.
    activate["root"] = str(installation.plugin)
    requests = [activate,
                {"wire_version": 1, "method": "command", "name": "bold", "context": context, "args": {}}]
    response = invoke("--plugin-host", input="".join(json.dumps(request) + "\n" for request in requests))
    replies = [json.loads(line) for line in response.stdout.splitlines()]
    assert len(replies) == 2 and all(reply.get("ok") for reply in replies), replies
    assert replies[1]["effects"][0]["edits"][0]["text"] == "**word**", replies
    print("ok   install_optional_lua_package_and_no_embedded_fallback", flush=True)

    if installation.gui:
        settings = Path(environment["XDG_CONFIG_HOME"]) / "b3ed"
        settings.mkdir(parents=True)
        (settings / "settings.json").write_text(json.dumps({"hot_exit": False,
            "caret_blink": False, "font_face": "DejaVu Sans Mono"}))
        document = work / "installed.md"
        document.write_text("# Installed editor\n\n**Markdown** and `code`.\n")
        screenshot = work / "installed.png"
        gui_env = dict(environment, SDL_VIDEO_DRIVER="x11")
        gui_env.pop("WAYLAND_DISPLAY", None)
        xvfb = ["xvfb-run", "-a", "-s", "-screen 0 1600x1000x24"] if shutil.which("xvfb-run") else [
            sys.executable, Path(__file__).resolve().with_name("xvfb.py")]
        result = run_gui([*xvfb, executable,
                          "--no-session", document, "--screenshot", screenshot], gui_env, empty)
        assert "Sanitizer" not in result.stderr and "runtime error:" not in result.stderr, result.stderr
        pixels = screenshot.read_bytes()
        assert pixels.startswith(b"\x89PNG\r\n\x1a\n") and len(pixels) > 2000
        width, height = struct.unpack(">II", pixels[16:24])
        assert width > 0 and height > 0
        print("ok   install_gui_screenshot_with_embedded_resources", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="b3ed-install-") as temporary:
        installation = prepare_install(args.build_dir, Path(temporary) / "installation")
        smoke_install(installation)


if __name__ == "__main__":
    main()
