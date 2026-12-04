#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Нативный Wayland e2e в отдельном виртуальном KWin, без Xwayland и XTEST.

Запуск: python3 tools/e2e/wayland.py [build/debug/src/app/b3ed]
Нужны KWin Wayland, dbus-run-session, C-компилятор, pkg-config, wayland-scanner,
заголовки wayland-client/xkbcommon и wayland-protocols с ext-data-control-v1.
"""
import contextlib
import json
import os
from pathlib import Path
import re
import select
import shlex
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from plugin_packages import install_plugin

HERE = Path(__file__).resolve().parent
BINARY = Path(sys.argv[1] if len(sys.argv) > 1 else 'build/debug/src/app/b3ed').resolve()
NATIVE_TOOLS = '"syntax_highlighting"' in subprocess.check_output(
    [str(BINARY), '--print-default-settings'], text=True)


def wait_for(predicate, description, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(0.03)
    raise AssertionError(f'timeout: {description}')


def stop(process):
    # Дочерние процессы могут пережить ведущий процесс своей группы.
    try:
        os.killpg(process.pid, signal.SIGTERM)
    except ProcessLookupError:
        pass
    try:
        process.wait(timeout=3)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        process.wait(timeout=3)


def build_client(work):
    protocols = Path(subprocess.check_output(
        ['pkg-config', '--variable=pkgdatadir', 'wayland-protocols'], text=True).strip())
    for name, path in [
        ('input-method', 'unstable/input-method/input-method-unstable-v1.xml'),
        ('data-control', 'staging/ext-data-control/ext-data-control-v1.xml'),
    ]:
        source = protocols / path
        if not source.exists():
            raise RuntimeError(f'missing system protocol: {source}')
        for mode, suffix in [('client-header', '.h'), ('private-code', '.c')]:
            subprocess.run(['wayland-scanner', mode, str(source), str(work / (name + suffix))], check=True)
    flags = shlex.split(subprocess.check_output(
        ['pkg-config', '--cflags', '--libs', 'wayland-client', 'xkbcommon'], text=True))
    client = work / 'wayland-client'
    subprocess.run([
        os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-parameter', '-I', str(work), str(HERE / 'wayland_client.c'),
        str(work / 'input-method.c'), str(work / 'data-control.c'), *flags, '-o', str(client),
    ], check=True)
    return client


class Suite:
    def __init__(self, work, client):
        self.work = work
        self.client = client
        self.runtime = work / 'runtime'
        self.runtime.mkdir(mode=0o700, exist_ok=True)
        config = work / 'compositor-config'
        config.mkdir(exist_ok=True)
        (config / 'kwinrc').write_text('[Wayland]\nVirtualKeyboardEnabled=true\n')
        (config / 'kxkbrc').write_text(
            '[Layout]\nLayoutList=us,ru\nOptions=grp:alt_shift_toggle\nResetOldOptions=true\nUse=true\n')
        self.scale = int(os.environ.get('B3ED_E2E_WAYLAND_SCALE', '1'))
        if self.scale not in (1, 2):
            raise ValueError('B3ED_E2E_WAYLAND_SCALE must be 1 or 2')
        self.env = dict(os.environ)
        for name in ['DISPLAY', 'WAYLAND_DISPLAY', 'WAYLAND_SOCKET', 'SESSION_MANAGER']:
            self.env.pop(name, None)
        self.env.update(
            XDG_RUNTIME_DIR=str(self.runtime), B3ED_E2E_WAYLAND_RUNTIME=str(self.runtime),
            WAYLAND_DISPLAY='b3ed-e2e', XDG_SESSION_TYPE='wayland',
            XDG_CONFIG_HOME=str(config), XDG_STATE_HOME=str(work / 'state'),
            XDG_DATA_HOME=str(work / 'data'), XDG_CACHE_HOME=str(work / 'cache'),
            QT_QPA_PLATFORM='offscreen', KWIN_COMPOSE='Q', LIBGL_ALWAYS_SOFTWARE='1',
            # Старые KWin фильтруют тестовый fake-input без desktop-манифеста.
            # Это окружение принадлежит только отдельному виртуальному композитору.
            KWIN_WAYLAND_NO_PERMISSION_CHECKS='1',
            SDL_VIDEO_DRIVER='wayland',
            B3ED_LOG='debug',
            XKB_DEFAULT_RULES='evdev', XKB_DEFAULT_MODEL='pc104', XKB_DEFAULT_LAYOUT='us,ru',
            XKB_DEFAULT_VARIANT='', XKB_DEFAULT_OPTIONS='grp:alt_shift_toggle',
        )
        self.ime_socket = work / 'ime.sock'
        self.editor_preload = None
        if os.environ.get('B3ED_E2E_PIN_MESA') == '1':
            # SDL выгружает EGL до финальной проверки LSan; удерживаем Mesa, чтобы
            # штатные узкие подавления libEGL_mesa/libgallium сохранили имена модулей.
            linked = subprocess.check_output(['ldd', str(BINARY)], text=True)
            asan = re.search(r'libasan\S* => (\S+)', linked)
            libraries = ([asan[1]] if asan else []) + ['libEGL_mesa.so.0']
            if self.env.get('LD_PRELOAD'):
                libraries.append(self.env['LD_PRELOAD'])
            self.editor_preload = ':'.join(libraries)
        self.processes = []
        self.logs = []

    def launch(self, args, env, log):
        with log.open('wb') as output:
            process = subprocess.Popen(args, env=env, stdout=output, stderr=subprocess.STDOUT,
                                       start_new_session=True)
        self.processes.append(process)
        self.logs.append(log)
        return process

    def start(self):
        # У системного KWin может быть cap_sys_nice: виртуальному композитору
        # привилегия не нужна, а ограниченная среда может запретить такой exec.
        # Копируем только байты, без capabilities и другой метаинформации.
        installed = shutil.which('kwin_wayland')
        if not installed:
            raise RuntimeError('kwin_wayland is not installed')
        compositor = self.work / 'kwin_wayland'
        shutil.copyfile(installed, compositor)
        compositor.chmod(0o700)
        self.compositor = self.launch([
            str(compositor), '--virtual', '--width', '1600', '--height', '1000',
            '--scale', str(self.scale),
            '--socket', 'b3ed-e2e', '--no-lockscreen', '--no-global-shortcuts', '--no-kactivities',
            '--inputmethod', shlex.join([str(self.client), 'ime', str(self.ime_socket)]),
        ], self.env, self.work / 'kwin.log')

        def ready():
            if self.compositor.poll() is not None:
                raise AssertionError('virtual KWin exited during startup')
            return (self.runtime / 'b3ed-e2e').is_socket() and self.ime_socket.is_socket()

        wait_for(ready, 'private compositor and IME startup')
        if self.scale != 1:
            # KWin может применить автоматический масштаб поверх --scale при старте.
            subprocess.run(['kscreen-doctor', f'output.Virtual-0.scale.{self.scale}'],
                           env=dict(self.env, QT_QPA_PLATFORM='wayland'), check=True,
                           stdout=subprocess.DEVNULL, timeout=10)

    def keys(self, *steps):
        subprocess.run([str(self.client), 'keys', *steps], env=self.env, check=True, timeout=15)

    def ime(self, command):
        with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as control:
            control.settimeout(3)
            control.connect(str(self.ime_socket))
            control.sendall(command.encode())
            reply = control.recv(4096).decode()
        return reply

    @contextlib.contextmanager
    def clipboard(self, text, primary=False):
        process = subprocess.Popen(
            [str(self.client), 'clipboard', 'primary' if primary else 'clipboard', text],
            env=self.env, stdout=subprocess.PIPE, start_new_session=True)
        self.processes.append(process)
        try:
            if not select.select([process.stdout], [], [], 5)[0] or process.stdout.readline() != b'ready\n':
                raise AssertionError('clipboard source did not become ready')
            yield
        finally:
            stop(process)
            process.stdout.close()

    def read_clipboard(self, primary=False):
        return subprocess.check_output(
            [str(self.client), 'clipboard', 'primary' if primary else 'clipboard'],
            env=self.env, text=True, timeout=5)

    def close(self):
        for process in reversed(self.processes):
            stop(process)


class Case:
    def __init__(self, suite, name, initial='', **settings):
        self.suite = suite
        self.directory = suite.work / name
        self.directory.mkdir()
        self.file = self.directory / 'source.txt'
        self.file.write_text(initial)
        config = self.directory / 'config' / 'b3ed'
        config.mkdir(parents=True)
        options = dict(hot_exit=False, git=False, lsp=False, auto_complete=False,
                       caret_blink=False, file_dialogs='builtin')
        options.update(settings)
        (config / 'settings.json').write_text(json.dumps(options))
        self.env = dict(suite.env, XDG_CONFIG_HOME=str(config.parent),
                        XDG_STATE_HOME=str(self.directory / 'state'),
                        XDG_DATA_HOME=str(self.directory / 'data'))
        if suite.editor_preload:
            self.env['LD_PRELOAD'] = suite.editor_preload
        self.log_index = 0
        self.editor = None

    def start(self, restore=False, folder=False):
        self.log = self.directory / f'editor-{self.log_index}.log'
        self.log_index += 1
        target = self.directory if folder else self.file
        self.editor = self.suite.launch([str(BINARY), *([] if restore else [str(target)])], self.env, self.log)

        def ready():
            if self.editor.poll() is not None:
                raise AssertionError(f'editor exited during startup: {self.log.read_text()}')
            return 'startup: first frame' in self.log.read_text()

        wait_for(ready, 'native editor startup')
        assert 'video: wayland,' in self.log.read_text(), 'editor did not use native Wayland'
        scale = re.search(r'scale ([0-9.]+); video:', self.log.read_text())
        assert scale and float(scale[1]) == self.suite.scale, 'compositor scale did not reach the editor'
        wait_for(lambda: self.suite.ime('status') == 'ok', 'native text input activation')
        time.sleep(0.1)

    def expect(self, text):
        wait_for(lambda: self.file.exists() and self.file.read_text() == text,
                 f'file contents {text!r}; actual {self.file.read_text() if self.file.exists() else None!r}', 5)

    def quit(self):
        self.suite.keys('ctrl+q')
        assert self.editor.wait(timeout=5) == 0, self.log.read_text()
        self.check_log()

    def check_log(self):
        contents = self.log.read_text()
        assert not any(word in contents for word in ['Sanitizer', 'runtime error:']), contents


def run(suite):
    def case(name, initial='', **settings):
        return Case(suite, name, initial, **settings)

    def check(name, test):
        if os.environ.get('B3ED_E2E_FILTER', '') not in name:
            return
        test()
        print('ok  ', name, flush=True)

    def typing():
        c = case('typing')
        c.start()
        suite.keys('text:Hello, Wayland!', 'Return', 'text:next', 'ctrl+z', 'ctrl+shift+z', 'ctrl+s')
        c.expect('Hello, Wayland!\nnext')
        c.quit()
    check('wayland_typing_undo', typing)

    def layout():
        c = case('layout')
        c.start()
        suite.keys('alt+Shift_L', 'text:ghbdtn', 'ctrl+s', 'ctrl+a', 'ctrl+c')
        c.expect('привет')
        assert suite.read_clipboard() == 'привет', 'shortcuts failed in the Russian layout'
        suite.keys('alt+Shift_L')
        c.quit()
    check('wayland_keyboard_layout_shortcuts', layout)

    def clipboard():
        c = case('clipboard')
        c.start()
        with suite.clipboard('Привет é🙂\nsecond'):
            suite.keys('ctrl+v', 'ctrl+s')
            c.expect('Привет é🙂\nsecond')
        suite.keys('ctrl+a', 'ctrl+c')
        assert suite.read_clipboard() == 'Привет é🙂\nsecond'
        suite.keys('End', 'ctrl+v', 'ctrl+s')
        c.expect('Привет é🙂\nsecondПривет é🙂\nsecond')
        c.quit()
    check('wayland_clipboard_external_and_copy', clipboard)

    def primary():
        c = case('primary')
        c.start()
        with suite.clipboard('primary é🙂', primary=True):
            suite.keys(f'click:{800 // suite.scale},{500 // suite.scale},2', 'ctrl+s')
            c.expect('primary é🙂')
        suite.keys('ctrl+a')
        assert suite.read_clipboard(primary=True) == 'primary é🙂'
        c.quit()
    check('wayland_primary_selection', primary)

    def ime_commit():
        c = case('ime-commit', 'before')
        c.start()
        suite.keys('End')
        assert suite.ime('preedit:仮入力') == 'ok'
        suite.keys('ctrl+s')
        c.expect('before')
        assert suite.ime('commit:漢字🙂') == 'ok'
        suite.keys('ctrl+s')
        c.expect('before漢字🙂')
        suite.keys('ctrl+z', 'ctrl+s')
        c.expect('before')
        c.quit()
    check('wayland_ime_commit_undo', ime_commit)

    def ime_autosave():
        c = case('ime-autosave', 'before', auto_save='after_delay', auto_save_delay=500)
        c.start()
        suite.keys('End', 'text:!')
        assert suite.ime('preedit:仮入力') == 'ok'
        time.sleep(0.8)
        assert c.file.read_text() == 'before', 'autosave ran during composition'
        assert suite.ime('commit:漢字') == 'ok'
        c.expect('before!漢字')
        c.quit()
    check('wayland_ime_autosave', ime_autosave)

    def focus():
        c = case('focus', 'before', auto_save='on_window_change')
        c.start()
        suite.keys('End', 'text:!')
        peer = case('focus-peer')
        peer.start()
        c.expect('before!')
        peer.quit()
        suite.keys('text:?', 'ctrl+s')
        c.expect('before!?')
        c.quit()
    check('wayland_focus_autosave', focus)

    def ime_blur():
        c = case('ime-blur', 'before', auto_save='after_delay', auto_save_delay=500)
        c.start()
        suite.keys('End', 'text:!')
        assert suite.ime('preedit:仮入力') == 'ok'
        peer = case('ime-blur-peer')
        peer.start()
        peer.quit()
        c.expect('before!')
        c.quit()
    check('wayland_ime_blur_autosave', ime_blur)

    def external():
        c = case('external', 'before')
        c.start()
        peer = case('external-peer')
        peer.start()
        c.file.write_text('external é🙂')
        peer.quit()
        suite.keys('End', 'text:!', 'ctrl+s')
        c.expect('external é🙂!')
        c.quit()
    check('wayland_external_change_focus', external)

    def external_mtime():
        c = case('external-mtime', 'original')
        c.start()
        peer = case('external-mtime-peer')
        peer.start()
        before = c.file.stat()
        replacement = c.file.with_suffix('.new')
        replacement.write_text('external')
        os.utime(replacement, ns=(before.st_atime_ns, before.st_mtime_ns))
        replacement.replace(c.file)
        peer.quit()
        suite.keys('End', 'text:!', 'ctrl+s')
        c.expect('external!')
        c.quit()
    check('wayland_external_preserved_mtime', external_mtime)

    def conflict():
        c = case('conflict', 'original', hot_exit=True,
                 auto_save='after_delay', auto_save_delay=1500)
        c.start()
        suite.keys('End', 'text: unsaved')
        c.file.write_text('external')
        time.sleep(1.8)
        assert c.file.read_text() == 'external', 'autosave overwrote an external change'
        c.quit()
        c.start(restore=True)
        suite.keys('ctrl+a', 'ctrl+c')
        assert suite.read_clipboard() == 'original unsaved'
        assert c.file.read_text() == 'external'
        c.quit()
    check('wayland_external_conflict_recovery', conflict)

    def recovery():
        c = case('recovery', 'original', hot_exit=True)
        c.start()
        suite.keys('End', 'text: unsaved')
        c.quit()
        assert c.file.read_text() == 'original'
        c.start(restore=True)
        suite.keys('ctrl+s')
        c.expect('original unsaved')
        c.quit()
    check('wayland_hot_exit', recovery)

    def deleted():
        c = case('deleted', 'saved é🙂', hot_exit=True)
        c.start()
        c.file.unlink()
        c.quit()
        assert not c.file.exists()
        c.start(restore=True)
        suite.keys('ctrl+s')
        c.expect('saved é🙂')
        c.quit()
    check('wayland_deleted_file_recovery', deleted)

    def find_results():
        c = case('find-results', 'before foo\nbar after')
        c.start(folder=True)
        suite.keys('ctrl+shift+f', 'alt+r', 'text:foo\\nbar', 'Return', 'sleep:0.5', 'F4', 'sleep:0.3',
                   'text:X', 'ctrl+s')
        c.expect('before X after')
        c.quit()
    if NATIVE_TOOLS:
        check('wayland_find_results_multiline', find_results)


    def markdown_tree_preview():
        c = case('markdown-tree-preview', '# Native\n\n**Preview**.\n', terminal_shell=['/bin/sh'])
        install_plugin(c.directory / 'config' / 'b3ed', 'markdown')
        markdown = c.file.with_suffix('.md')
        c.file.rename(markdown)
        c.file = markdown
        c.start(folder=NATIVE_TOOLS)
        if NATIVE_TOOLS:
            suite.keys('ctrl+o', 'ctrl+a', 'text:' + str(markdown), 'Return', 'sleep:0.4',
                       'ctrl+shift+e', 'shift+F10', 'Up', 'Return', 'sleep:0.5')
        else:
            suite.keys('ctrl+shift+p', 'text:Markdown: Open Preview', 'Return', 'sleep:0.5')
        suite.keys('click:1300,650,1', 'ctrl+a', 'ctrl+c')
        copied = suite.read_clipboard()
        assert copied == 'Native\n\nPreview.\n\n', (copied, c.log.read_text())
        if NATIVE_TOOLS:
            marker = c.directory / 'terminal-ready.txt'
            suite.keys('ctrl+grave', 'sleep:0.3', 'text:printf ready > ' + str(marker), 'Return')
            wait_for(lambda: marker.exists() and marker.read_text() == 'ready', 'terminal beside preview')
        with suite.clipboard('sentinel'):
            suite.keys('click:1300,300,1', 'ctrl+a', 'ctrl+c')
            assert suite.read_clipboard() == 'Native\n\nPreview.\n\n', c.log.read_text()
        assert markdown.read_text() == '# Native\n\n**Preview**.\n'
        suite.keys('ctrl+1')
        c.quit()
    check('wayland_markdown_tree_preview' if NATIVE_TOOLS else 'wayland_markdown_preview', markdown_tree_preview)


def main():
    # Отдельная шина D-Bus также изолирует KWin и его input-method от рабочего стола.
    if 'B3ED_E2E_WAYLAND_WORK' not in os.environ:
        with tempfile.TemporaryDirectory(prefix='b3ed-wl-') as temporary:
            work = Path(temporary)
            # Изоляция нужна до запуска D-Bus: службы активации наследуют его окружение.
            suite = Suite(work, work / 'wayland-client')
            # Без каталогов activation services: порталы/FUSE и службы рабочего стола
            # не нужны для встроенных диалогов и не должны переживать тестовую шину.
            bus_config = work / 'dbus.conf'
            bus_config.write_text('''<busconfig>
<type>session</type><listen>unix:tmpdir=/tmp</listen><auth>EXTERNAL</auth>
<policy context="default"><allow own="*"/><allow send_destination="*"/>
<allow receive_sender="*"/></policy></busconfig>''')
            process = subprocess.Popen([
                'dbus-run-session', '--config-file', str(bus_config), '--',
                sys.executable, str(Path(__file__).resolve()), *sys.argv[1:]],
                env=dict(suite.env, B3ED_E2E_WAYLAND_WORK=temporary), start_new_session=True)
            try:
                return process.wait()
            finally:
                stop(process)
    work = Path(os.environ['B3ED_E2E_WAYLAND_WORK'])
    suite = Suite(work, build_client(work))
    try:
        suite.start()
        run(suite)
    except BaseException:
        for log in suite.logs[-3:]:
            print(f'--- {log.name} ---\n{log.read_text(errors="replace")[-12000:]}', file=sys.stderr)
        raise
    finally:
        suite.close()
    return 0


if __name__ == '__main__':
    def terminate(signum, frame):
        raise SystemExit(128 + signum)

    signal.signal(signal.SIGTERM, terminate)
    sys.exit(main())
