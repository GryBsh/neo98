#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The first start of the Windows package: the setup window, and the Windows 98 folder it leaves.

The host is started as the package has it, beside setup/tools, on a desktop
of Windows of its own that nobody sees (tools/windows_desktop.py). Settings
and Windows 98 go below the folder of this test, never into the user folder
of the person. The test works the window as a person does: it reads the
controls, writes into the fields and presses the buttons.

    the programs of the package, which have no Unicorn, say what is missing
    where Windows has no hypervisor for them, and open no setup window
    the first start opens the setup window, with the folder for Windows 98 filled in
    a folder that is no Windows 98 is refused, and the window stays
    Cancel ends the program and leaves nothing
    Cancel during an import takes away what the import began, then ends the program
    an import to the end leaves a complete folder, and Windows 98 starts from it
    the second start asks nothing and starts the same Windows 98
    --setup opens the window again; a folder setup has made is taken where it is

    python tools/test_windows_setup.py [--no-build]

An installation from a CD image takes half an hour and a product key, and no
test does it. Results in build/native-windows/setup.
"""
import ctypes
import json
import os
from pathlib import Path
import shutil
import sys
import time

if __name__ == '__main__' and sys.platform != 'win32':
    print('SKIP: the setup window of the Windows host; the other hosts have tests of their own (tools/test_linux_setup_ui.py)')
    sys.exit(77)

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(1, str(Path(__file__).resolve().parent))
import neo98  # noqa: E402
from native_app import ROOT, build_host  # noqa: E402
import win98_c  # noqa: E402
import windows_desktop as desktop  # noqa: E402

OUT = ROOT / 'build/native-windows/setup'
TITLE = 'Set up Neo98'
# tools/host_windows/setup_window.cpp
START, CANCEL, FOLDER, IMAGE, SOURCE, TARGET, KEY, PREVIEW, LOG, PROGRESS = 1, 2, 100, 101, 102, 103, 104, 105, 106, 107
WM_SETTEXT, WM_GETTEXT, WM_GETTEXTLENGTH, WM_COMMAND, ES_PASSWORD = 0x000c, 0x000d, 0x000e, 0x0111, 0x0020
user32 = desktop.user32
user32.SendMessageTimeoutW.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_uint,
                                       ctypes.c_uint, ctypes.POINTER(ctypes.c_size_t)]
user32.GetDlgItem.argtypes, user32.GetDlgItem.restype = [ctypes.c_void_p, ctypes.c_int], ctypes.c_void_p
user32.IsWindowEnabled.argtypes = [ctypes.c_void_p]


def wait(condition, seconds, what):
    """What `condition` returns once it is true, or None after `seconds`."""
    end = time.time() + seconds
    while True:
        value = condition()
        if value:
            return value
        if time.time() >= end:
            print(f'  timed out: {what}')
            return None
        time.sleep(0.1)


def send(window, message, wparam=0, lparam=None):
    result = ctypes.c_size_t()
    # SMTO_ABORTIFHUNG: a window that does not answer fails the check, not the test run.
    if not user32.SendMessageTimeoutW(window, message, wparam, lparam, 2, 5000, ctypes.byref(result)):
        return None
    return result.value


class Setup:
    """The setup window of a host that runs on the desktop."""

    def __init__(self, desk):
        self.desk = desk
        self.window = wait(lambda: next((w for w in desk.windows(None) if w.title == TITLE and w.visible), None), 30, 'the setup window')

    def open(self):
        return any(w.title == TITLE for w in self.desk.windows(None))

    def control(self, number):
        return user32.GetDlgItem(self.window.handle, number)

    def text(self, number):
        control = self.control(number)
        length = send(control, WM_GETTEXTLENGTH) or 0
        buffer = ctypes.create_unicode_buffer(length + 1)
        send(control, WM_GETTEXT, length + 1, ctypes.cast(buffer, ctypes.c_void_p))
        return buffer.value

    def write(self, number, text):
        buffer = ctypes.create_unicode_buffer(str(text))
        return send(self.control(number), WM_SETTEXT, 0, ctypes.cast(buffer, ctypes.c_void_p))

    def enabled(self, number):
        return bool(user32.IsWindowEnabled(self.control(number)))

    def press(self, number):
        self.desk.post(self.window, WM_COMMAND, number)

    def said(self, text, seconds):
        return wait(lambda: text in self.text(LOG), seconds, f'"{text}" in the window')

    def picture(self, name):
        self.desk.picture(self.window).save(OUT / (name + '.png'))


def link(source, target):
    """The same file under a second name, or a copy where the disk has no such thing."""
    target.unlink(missing_ok=True)
    try:
        os.link(source, target)
    except OSError:
        shutil.copy2(source, target)


def package(binary, name='package'):
    """The host as the package has it: with its DLLs and the scripts of setup
    beside it, by which it knows that it is one (tools/windows_app.py)."""
    from windows_app import setup_scripts
    folder = OUT / name
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    link(binary, folder / 'Neo98.exe')
    if Path(str(binary) + '.layout').is_file():
        link(Path(str(binary) + '.layout'), folder / 'Neo98.exe.layout')
    for library in binary.parent.glob('*.dll'):
        if not library.name.startswith('neo98-dos-core-'):
            link(library, folder / library.name)
    setup_scripts(folder / 'setup/tools')
    return folder / 'Neo98.exe'


class Run:
    """One start of the packaged host on a desktop of its own."""

    def __init__(self, program, name, *arguments, deadline=25, **environment):
        self.log = OUT / (name + '.log')
        toolkit = ROOT / 'build/setup-toolkit/python/bin/python.exe'
        # The window is a real one on the desktop of the test: a test runner
        # that hides the windows of the other tests does not hide this one.
        self.environment = {name: value for name, value in neo98.tool_environment().items()
                            if not name.startswith('NEO98_') and name != 'SDL_VIDEODRIVER'}
        self.environment |= {'SDL_AUDIODRIVER': 'dummy', 'NEO98_SETTINGS_DIR': str(OUT / 'settings'), 'NEO98_DATA_DIR': str(OUT / 'data'),
                             'NEO98_LOG_DIR': str(OUT / 'logs'), 'NEO98_HOST_DEADLINE': str(deadline), 'PYTHONUTF8': '1',
                             'NEO98_SETUP_PYTHON': str(toolkit if toolkit.is_file() else sys.executable)}
        self.environment |= environment
        self.command = [str(program), *arguments]

    def __enter__(self):
        self.desk = desktop.Desktop()
        self.file = self.log.open('wb')
        self.desk.start(self.command, self.file, self.environment)
        return self

    def __exit__(self, *_):
        self.desk.close()
        self.file.close()

    def text(self):
        return self.log.read_text(encoding='utf-8', errors='replace')

    def ended(self, seconds):
        return self.desk.wait(seconds)


def remembered():
    file = OUT / 'settings/machine-path'
    return Path(file.read_text(encoding='utf-8').strip()) if file.is_file() else None


def leftovers(target):
    """What an import that did not end leaves beside its folder."""
    return sorted(path.name for path in target.parent.glob(target.name + '*')) if target.parent.is_dir() else []


def without_hypervisor(program, target, checks):
    """The host of the package has no Unicorn (tools/windows_app.py), so on a
    PC whose Windows offers no hypervisor it runs no Windows 98. It says so
    at once, before a person has waited half an hour for an installation."""
    with Run(program, 'no-hypervisor', NEO98_HYPERVISOR='0') as run:
        code = run.ended(30)
        opened = any(w.title == TITLE for w in run.desk.windows(None))
    checks['without the hypervisor the package says which Windows feature it needs'] = (
        code == 1 and '"Windows Hypervisor Platform"' in run.text() and 'Turn Windows features on or off' in run.text())
    checks['and opens no setup window'] = not opened and not target.exists() and remembered() is None


def first_start(program, source, target, checks):
    with Run(program, 'first') as run:
        setup = Setup(run.desk)
        checks['the first start opens the setup window'] = bool(setup.window)
        if not setup.window:
            return
        setup.picture('first')
        checks['with the folder for Windows 98 filled in'] = Path(setup.text(TARGET)) == target
        kinds = {number: desktop.Window(setup.control(number), 0).kind for number in (START, CANCEL, FOLDER, IMAGE, SOURCE, KEY, LOG)}
        checks['with its buttons and fields'] = (
            [kinds[n] for n in (START, CANCEL, FOLDER, IMAGE)] == ['Button'] * 4 and [kinds[n] for n in (SOURCE, KEY, LOG)] == ['Edit'] * 3
            and all(setup.enabled(n) for n in (START, CANCEL, FOLDER, IMAGE, SOURCE, TARGET, KEY)))
        checks['the product key is not shown as it is typed'] = bool(desktop.Window(setup.control(KEY), 0).style & ES_PASSWORD)
        # No Windows 98: the window says so and stays for another choice.
        empty = OUT / 'no-windows'
        empty.mkdir(exist_ok=True)
        setup.write(SOURCE, empty)
        setup.press(START)
        refused = wait(lambda: setup.enabled(START) and setup.text(LOG).strip(), 60, 'the answer to a folder without Windows 98')
        time.sleep(0.5)
        setup.picture('refused')
        checks['a folder that is no Windows 98 is refused, and the window stays'] = (
            bool(refused) and setup.open() and not target.exists() and all(setup.enabled(n) for n in (FOLDER, IMAGE, SOURCE, TARGET, KEY)))
        setup.press(CANCEL)
        code = run.ended(20)
        checks['Cancel ends the program and leaves nothing'] = code == 1 and remembered() is None and not leftovers(target)
        if code != 1:
            print(f'  exit code {code}')


def cancelled_import(program, source, target, checks):
    """Cancel while setup copies: setup takes its work away, then the window goes."""
    with Run(program, 'cancel') as run:
        setup = Setup(run.desk)
        if not setup.window:
            checks['Cancel during an import takes away what it began'] = False
            return
        setup.write(SOURCE, source)
        setup.press(START)
        copying = setup.said('copying Windows 98', 60)
        checks['an import says what it does, and only Cancel is left to press'] = bool(copying) and not setup.enabled(START) and setup.enabled(CANCEL)
        time.sleep(1.0)
        setup.picture('import')
        setup.press(CANCEL)
        code = run.ended(60)
        checks['Cancel during an import takes away what it began'] = (
            code == 1 and 'setup: cancelled' in run.text() and remembered() is None and not leftovers(target))
        if code != 1:
            print(f'  exit code {code}')


def import_folder(program, source, target, checks):
    with Run(program, 'import') as run:
        setup = Setup(run.desk)
        if not setup.window:
            checks['an import to the end leaves a complete folder'] = False
            return
        setup.write(SOURCE, source)
        setup.press(START)
        # The window goes when setup is done, and the host goes on with Windows 98.
        done = wait(lambda: 'NEO98 HOST setup machine:' in run.text() or not run.desk.running(), 600, 'the end of the import')
        checks['an import to the end leaves a complete folder'] = (
            bool(done) and (target / 'WINDOWS/EXPLORER.EXE').is_file() and (target / win98_c.MARKER).is_file() and leftovers(target)[:1] == [target.name])
        checks['which the program remembers'] = remembered() == target
        started = wait(lambda: 'NEO98 HOST screen ' in run.text() or not run.desk.running(), 60, 'Windows 98')
        code = run.ended(120)
        checks['and Windows 98 starts from it'] = bool(started) and 'NEO98 HOST screen ' in run.text() and code == 0 and not setup.open()
        if code != 0:
            print(f'  exit code {code}')


def second_start(program, target, checks):
    with Run(program, 'second') as run:
        started = wait(lambda: 'NEO98 HOST screen ' in run.text() or not run.desk.running(), 60, 'Windows 98')
        asked = any(w.title == TITLE for w in run.desk.windows(None))
        code = run.ended(120)
        text = run.text()
        checks['the second start asks nothing and starts the same Windows 98'] = (
            bool(started) and not asked and 'setup machine' not in text and 'NEO98 HOST screen ' in text and code == 0 and remembered() == target)


def again(program, target, checks):
    """--setup with a folder that setup made: it is taken where it is."""
    elsewhere = OUT / 'kept/Windows98'
    shutil.rmtree(elsewhere.parent, ignore_errors=True)
    elsewhere.parent.mkdir(parents=True)
    target.rename(elsewhere)
    with Run(program, 'again', '--setup', deadline=15) as run:
        setup = Setup(run.desk)
        checks['--setup opens the window again'] = bool(setup.window)
        if not setup.window:
            return
        setup.write(SOURCE, elsewhere)
        setup.press(START)
        wait(lambda: 'NEO98 HOST setup machine:' in run.text() or not run.desk.running(), 60, 'the folder taken')
        code = run.ended(120)
        checks['a folder setup has made is taken where it is'] = remembered() == elsewhere and not target.exists() and code == 0


def main():
    pristine = win98_c.use_pristine()
    import windows_app
    binary = ROOT / 'build/native-app/neo98-host.exe'
    if '--no-build' not in sys.argv:
        binary = build_host()
    plain = (windows_app.programs() if '--no-build' in sys.argv else windows_app.build_programs())['Neo98.exe']
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir(parents=True)
    program = package(binary)
    # A Windows 98 folder as a person has it from elsewhere: without the
    # record setup keeps of its work.
    source = OUT / 'source'
    shutil.copytree(pristine, source)
    (source / win98_c.PRISTINE_MANIFEST).unlink(missing_ok=True)
    (source / win98_c.MARKER).unlink(missing_ok=True)
    target = OUT / 'data/Machines/Windows98'
    checks = {}
    try:
        without_hypervisor(package(plain, 'package-plain'), target, checks)
        first_start(program, source, target, checks)
        cancelled_import(program, source, target, checks)
        import_folder(program, source, target, checks)
        if remembered() == target:
            second_start(program, target, checks)
            again(program, target, checks)
    finally:
        for folder in (source, OUT / 'data', OUT / 'kept', OUT / 'package', OUT / 'package-plain'):
            shutil.rmtree(folder, ignore_errors=True)
    (OUT / 'results.json').write_text(json.dumps(checks, indent=1))
    for name, okay in checks.items():
        print(f"{'ok  ' if okay else 'FAIL'} {name}")
    if len(checks) < 16 or not all(checks.values()):
        print(f'WINDOWS SETUP FAIL; see {OUT}')
        return 1
    print('WINDOWS SETUP PASS')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
