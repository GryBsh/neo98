#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Game machines in the Windows host, as tools/test_game_machine_host.py has them on the Mac.

The guest is the one of that test (tools/game_machine_fixture.c), installed in
a clone of the pristine drive C: as C:\\SPIELE\\GMGAME.EXE. Everything but
the last part runs without a screen.

    command   the command line makes, lists and deletes game machines of a
              machine that does not run
    layer     the write layer over the file layer of this host: the game
              reads, writes, deletes, renames, lists, maps, locks and watches
              files of the normal drive, two of them deleted there while it
              holds them open; the normal drive is the same afterwards, file
              for file, and the second start finds what the first left
    game      a game runs without a shell and writes into its own machine;
              one whose first process starts a second and leaves; one that
              faults; a DOS program and a 16-bit program
    beside    the normal machine with game machines beside it: the menu makes
              and starts one, each process holds its own lock, a second start
              of either hands over and ends, a running game machine is not
              deleted, and the normal machine never sees the game's files
    question  on a desktop nobody sees (tools/windows_desktop.py): a program
              of the PC opened in the normal machine is asked about once,
              "normally" and "as a game machine" do what they say, the answer
              is kept, a program with a game machine starts that, and the
              item of the menu turns the question off

    python tools/test_windows_game_machine.py [--no-build] [--only PART]

Results in build/windows-game-machine/results.json.
"""
import argparse
import ctypes
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

if __name__ == '__main__' and sys.platform != 'win32':
    print('SKIP: game machines of the Windows host; tools/test_game_machine_host.py and tools/test_linux_game_machine.py '
          'have those of the other hosts')
    sys.exit(77)

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import neo98  # noqa: E402
import win98_c  # noqa: E402
from native_app import ROOT, build_host  # noqa: E402
from test_game_machine_host import DOS_PROGRAM, GAME, _wait_file, build_guest, checksums, sidecar, values  # noqa: E402

PARTS = ('command', 'layer', 'game', 'beside', 'question')


def locked(path):
    """Whether a host holds the lock of this file (tools/host_single.h): the
    byte the layer locks for flock (tools/host_windows/posix_files.cpp)."""
    from ctypes import wintypes

    class Overlapped(ctypes.Structure):
        _fields_ = [('Internal', ctypes.c_void_p), ('InternalHigh', ctypes.c_void_p), ('Offset', wintypes.DWORD),
                    ('OffsetHigh', wintypes.DWORD), ('hEvent', wintypes.HANDLE)]

    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD,
                                   wintypes.DWORD, wintypes.HANDLE]
    kernel.LockFileEx.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD,
                                  ctypes.POINTER(Overlapped)]
    kernel.UnlockFileEx.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.POINTER(Overlapped)]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateFileW(str(path), 0xC0000000, 7, None, 3, 0, None)  # read and write, shared, existing
    if handle == wintypes.HANDLE(-1).value:
        return False
    at = Overlapped(None, None, 0xfffffffe, 0x7fffffff, None)
    free = bool(kernel.LockFileEx(handle, 3, 0, 1, 0, ctypes.byref(at)))  # exclusive, fail at once
    if free:
        kernel.UnlockFileEx(handle, 0, 1, 0, ctypes.byref(at))
    kernel.CloseHandle(handle)
    return not free


def end(process):
    """Ends a host with everything it started: a machine that restarts is a
    child of the one before (StartAgain in tools/neo98_windows.cpp)."""
    if process.poll() is None:
        subprocess.run(['taskkill', '/T', '/F', '/PID', str(process.pid)], capture_output=True)
        try:
            process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            pass


def wait_for(path, pattern, timeout=300):
    return _wait_file(Path(path), pattern, timeout)


class Run:
    """The machine folder of one test run and the ways to start the host on it."""

    def __init__(self, binary, out):
        self.binary, self.out = binary, out
        # As a machine of this host lies: the folder is drive C:, and what
        # belongs to it lies beside it under its name.
        self.machine = self.drive_c = out / 'c'
        self.games = out / 'c.Spielmaschinen'
        self.journal, self.lock = out / 'c.registry', out / 'c.host-lock'
        self.settings, self.logs = out / 'settings', out / 'logs'
        self.checks = {}
        self.environment = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                                NEO98_SETTINGS_DIR=str(self.settings), NEO98_DATA_DIR=str(out / 'data'),
                                NEO98_LOG_DIR=str(self.logs), NEO98_HOST_SCREEN='1100x700', NEO98_HOST_DEADLINE='600',
                                NEO98_UPDATE_FEED='http://127.0.0.1:9/none', NEO98_TEST_CAMERA='none',
                                NEO98_WIN98_ROOT=str(self.machine))
        for name in ('NEO98_LOG_TO_FILE', 'NEO98_SETTINGS_FILE', 'NEO98_HOST_INPUT', 'NEO98_HOST_MENU'):
            self.environment.pop(name, None)
        self.command_log = out / 'commands.log'

    def check(self, name, condition):
        self.checks[name] = bool(condition)
        print(('ok  ' if condition else 'FAIL'), name, flush=True)

    def host(self, arguments, environment=None, timeout=300):
        """One start of the host that ends by itself: exit code and output."""
        line = [str(self.binary), *arguments]
        process = subprocess.Popen(line, cwd=self.out, env=dict(self.environment, **(environment or {})),
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding='utf-8',
                                   errors='replace', stdin=subprocess.DEVNULL)
        try:
            text = process.communicate(timeout=timeout)[0]
            code = process.returncode
        except subprocess.TimeoutExpired:
            end(process)
            text = process.communicate()[0]
            code = 'timeout'
        with self.command_log.open('a', encoding='utf-8') as log:
            log.write(f'$ {" ".join(arguments)}\n{text}exit {code}\n\n')
        return code, text

    def game(self, name, environment=None, timeout=300):
        return self.host(['--game-machine', name], environment, timeout)

    def start(self, arguments, log, environment=None):
        """A host that runs on, its output in `log`."""
        line = [str(self.binary), *arguments]
        with open(log, 'w', encoding='utf-8') as stream:
            return subprocess.Popen(line, cwd=self.out, env=dict(self.environment, **(environment or {})), stdout=stream,
                                    stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)


def prepare(run, fixture):
    """The machine folder: a clone of the pristine drive C: with the game in it."""
    pristine = win98_c.use_pristine()
    for name in ('settings', 'logs', 'data', 'c', 'c.Spielmaschinen', 'outside'):
        shutil.rmtree(run.out / name, ignore_errors=True)
    for file in (run.journal, run.lock, run.out / 'c.host-open'):
        file.unlink(missing_ok=True)
    shutil.copytree(pristine, run.drive_c)
    (run.drive_c / win98_c.PRISTINE_MANIFEST).unlink(missing_ok=True)
    if win98_c.journal(pristine).is_file():
        shutil.copyfile(win98_c.journal(pristine), run.journal)
    (run.drive_c / 'SPIELE').mkdir()
    shutil.copyfile(fixture, run.drive_c / 'SPIELE' / 'GMGAME.EXE')
    run.settings.mkdir()
    run.command_log.write_text('')
    # The normal machine makes the files the layer test works on, so they
    # have their records in the sidecars like anything a program installed.
    code, text = run.host(['--exe', GAME, '--command', f'"{GAME}" prepare'])
    (run.out / 'prepare.log').write_text(text, encoding='utf-8')
    base = run.drive_c / 'GMBASE'
    run.prepared = values(run.drive_c / 'GMTEST' / 'PREPARE.TXT')
    run.check('the normal machine prepared C:\\GMBASE', code == 0 and (base / 'BIG.BIN').is_file()
              and (base / 'BIG.BIN').stat().st_size == 5 * 1024 * 1024 and sidecar(base).get('Long Name One.txt') == 0)
    (run.drive_c / 'SPIELE' / 'DOSW.COM').write_bytes(DOS_PROGRAM)


def command(run):
    check, host, games, drive_c, machine = run.check, run.host, run.games, run.drive_c, run.machine
    started = time.time()
    code, text = host(['--game-machine-create', GAME, '--game-machine-name', 'Testspiel'])
    took = time.time() - started
    game = games / 'Testspiel'
    layer = game / 'C-Schicht'
    check('create ends with 0 and names the folder',
          code == 0 and f'NEO98 GAME MACHINE created name=Testspiel program={GAME} folder=' in text and game.is_dir())
    check('creating took less than five seconds', took < 5)
    check('the layer holds the two hives and nothing else of the drive',
          sorted(f.relative_to(layer).as_posix() for f in layer.rglob('*') if f.is_file())
          == ['.neo98-volume', 'WINDOWS/.neo98-index', 'WINDOWS/SYSTEM.DAT', 'WINDOWS/USER.DAT'])
    check('the hives are those of the normal machine, with their records of the sidecar',
          (layer / 'WINDOWS/SYSTEM.DAT').read_bytes() == (drive_c / 'WINDOWS/SYSTEM.DAT').read_bytes()
          and (layer / 'WINDOWS/USER.DAT').read_bytes() == (drive_c / 'WINDOWS/USER.DAT').read_bytes()
          and set(sidecar(layer / 'WINDOWS')) == {'SYSTEM.DAT', 'USER.DAT'})
    check('and the registry journal, when the machine has one',
          (game / 'C-Schicht.registry').is_file() == run.journal.is_file()
          and (not run.journal.is_file() or (game / 'C-Schicht.registry').read_bytes() == run.journal.read_bytes()))
    check('the game machines lie beside drive C:, not in it', games.parent == machine.parent and drive_c not in games.parents)
    stored = dict(line.split(' = ', 1) for line in (game / 'settings.ini').read_text(encoding='utf-8').splitlines() if ' = ' in line)
    check('settings.ini of the game machine names the program and the source',
          stored.get('game.program') == GAME and stored.get('game.name') == 'Testspiel'
          and Path(stored.get('game.source', '.')).resolve() == machine.resolve()
          and Path(stored.get('machine', '.')).resolve() == game.resolve() and stored.get('drives.readonly') == '1')
    launcher = game / 'Testspiel.cmd'
    check('the launcher starts this host with the game machine',
          launcher.is_file() and '--game-machine' in launcher.read_text(encoding='utf-8', errors='replace')
          and run.binary.name.lower() in launcher.read_text(encoding='utf-8', errors='replace').lower())
    code, text = host(['--game-machine-create', GAME, '--game-machine-name', 'Testspiel'])
    check('a second one of the same name is refused', code == 15 and 'already exists' in text)
    code, text = host(['--game-machine-create', 'C:\\SPIELE\\FEHLT.EXE'])
    check('a program that is not there is refused', code == 15 and 'on any of the machine' in text)
    for name, arguments in (('Starter', 'launcher'), ('Shellstarter', 'shell'), ('Absturz', 'crash'),
                            ('Dauerlauf', 'stay'), ('Schicht', 'layer1')):
        code, text = host(['--game-machine-create', str(drive_c / 'SPIELE' / 'GMGAME.EXE'), '--game-machine-name', name,
                           '--game-machine-arguments', arguments])
        check(f'game machine {name} made from the file of the PC', code == 0 and f'program={GAME} ' in text)
    code, text = host(['--game-machine-create', 'C:\\SPIELE\\DOSW.COM', '--game-machine-name', 'Dosspiel'])
    check('game machine for a DOS program', code == 0)
    code, text = host(['--game-machine-create', 'C:\\WINDOWS\\WINFILE.EXE', '--game-machine-name', 'Dateimanager'])
    check('game machine for a 16-bit program', code == 0)
    code, text = host(['--game-machine-list'])
    listed = re.findall(r'^NEO98 GAME MACHINE name=(\S+) running=0 program=', text, re.M)
    check('the list names all eight', listed == ['Absturz', 'Dateimanager', 'Dauerlauf', 'Dosspiel', 'Schicht', 'Shellstarter',
                                                 'Starter', 'Testspiel'])
    # Files that come to the normal drive after the game machines were made.
    (drive_c / 'GMTEST' / 'SOURCE.TXT').write_text('from the regular machine\r\n', newline='')
    (drive_c / 'GMBASE' / 'ADDED.TXT').write_text('added later')
    (drive_c / 'GMBASE' / 'CHANGE.TXT').write_text('new content')


def layer(run):
    check, out, drive_c = run.check, run.out, run.drive_c
    base = drive_c / 'GMBASE'
    folder = run.games / 'Schicht'
    upper = folder / 'C-Schicht'
    before = checksums(drive_c)
    process = run.start(['--game-machine', 'Schicht'], out / 'Schicht-1.log')
    # The game holds two files of the normal drive open; they go away there.
    held = _wait_file(upper / 'GMTEST' / 'HOLD.TXT', r'hold', 240)
    removed = True
    if held:
        for name in ('OPEN.TXT', 'BIG2.BIN'):
            try:
                (base / name).unlink()
            except OSError as error:
                removed = False
                print(f'     {name}: {error}')
    try:
        code = process.wait(timeout=300)
    except subprocess.TimeoutExpired:
        end(process)
        code = 'timeout'
    text = (out / 'Schicht-1.log').read_text(encoding='utf-8', errors='replace')
    after = checksums(drive_c)
    for name in (os.path.join('GMBASE', 'OPEN.TXT'), os.path.join('GMBASE', 'BIG2.BIN')):
        before.pop(name, None)
    one = values(upper / 'GMTEST' / 'LAYER1.TXT')
    (out / 'LAYER1.TXT').write_text(json.dumps(one, indent=1))
    check('the layer run ended by itself', code == 0 and held and 'NEO98 HOST game machine ends (the game has ended)' in text)
    check('drive C: is the layer of the game machine',
          re.search(r'^NEO98 HOST drive C: .*Schicht[/\\]C-Schicht$', text, re.M))
    check('the normal drive is unchanged, file for file (SHA-256, sidecars included)', before == after and len(after) > 3000)
    check('a file of the normal drive is read through the layer', one.get('read') == 'base read')
    check('a file added to the normal drive after creation is visible', one.get('added') == 'added later')
    check('a file changed in the normal drive after creation shows the new content', one.get('changed') == 'new content')
    check('a file of 5 MiB of the normal drive reads right at its start, middle and end', one.get('big_read') == '1')
    check('a mapping of a file of the normal drive', one.get('map_read') == '1')
    check('writing to a file of the normal drive', one.get('write_open') == '1' and one.get('write') == 'GAME write 0123456789 and more')
    check('a writable mapping of the file in the layer', one.get('map_write') == 'GAME Write 0123456789 and more')
    check('a range lock keeps another handle from reading', one.get('lock') == '1' and one.get('lock_read') == '33'
          and one.get('unlock') == '1')
    check('writing into the 5 MiB file changes five bytes of it', one.get('big_write') == '1'
          and (upper / 'GMBASE' / 'BIG.BIN').is_file() and (upper / 'GMBASE' / 'BIG.BIN').stat().st_size == 5 * 1024 * 1024)
    check('the written files lie in the layer', (upper / 'GMBASE' / 'WRITE.TXT').is_file()
          and (upper / 'GMBASE' / 'WRITE.TXT').read_text() == 'GAME Write 0123456789 and more'
          and (base / 'WRITE.TXT').read_text() == 'base write 0123456789')
    check('deleting a file of the normal drive', one.get('delete') == '1' and one.get('delete_gone') == '1'
          and (base / 'DELETE.TXT').is_file())
    check('renaming a file of the normal drive', one.get('rename') == '1' and one.get('renamed') == 'base rename'
          and one.get('rename_gone') == '1' and (base / 'RENAME.TXT').is_file())
    check('a directory of the normal drive with a file in it is not removed', one.get('deldir_full') == '145')
    check('emptied, it goes, and made again it is empty', one.get('deldir') == '1' and one.get('deldir_gone') == '1'
          and one.get('deldir_again') == '1')
    check('renaming a directory of the normal drive takes its files along',
          one.get('movedir') == '1' and one.get('movedir_a') == 'moved a' and one.get('movedir_b') == 'moved b'
          and one.get('movedir_gone') == '1' and (base / 'MOVEDIR' / 'SUB' / 'B.TXT').is_file())
    check('attributes of a file of the normal drive', one.get('attributes') == '1')
    check('a new long name gets an alias the normal drive does not have',
          one.get('alias_one') == 'C:\\GMBASE\\LONGNA~1.TXT' and one.get('alias_two') == 'C:\\GMBASE\\LONGNA~2.TXT'
          and one.get('alias_one_reads') == 'one')
    check('change notification on a directory of the normal drive', one.get('notify') == '1')
    check('profile file of the normal drive: old key read, new key written',
          one.get('ini_write') == '1' and one.get('ini_old') == 'v' and one.get('ini_new') == 'yes'
          and 'game' not in (base / 'BASE.INI').read_text())
    check('WIN.INI is written in the layer', one.get('winini') == '1'
          and (upper / 'WINDOWS' / 'WIN.INI').is_file()
          and 'NEO98GameMachine' in (upper / 'WINDOWS' / 'WIN.INI').read_text(errors='replace')
          and 'NEO98GameMachine' not in (drive_c / 'WINDOWS' / 'WIN.INI').read_text(errors='replace'))
    listed_names = sorted(entry.split('/')[0] for entry in one.get('names', '').split(';') if entry)
    check('the listing merges both sides: sixteen entries, none twice',
          one.get('twice') == '0' and one.get('count') == '16'
          and listed_names == sorted(['READ.TXT', 'WRITE.TXT', 'RENAMED.TXT', 'ATTR.TXT', 'Long Name One.txt',
                                      'Long Name Two.txt', 'OPEN.TXT', 'CHANGE.TXT', 'SHADOW.TXT', 'BASE.INI', 'DELDIR',
                                      'MOVED', 'BIG.BIN', 'BIG2.BIN', 'ADDED.TXT', 'NOTIFY.TXT']))
    check('serial number and free space as for the normal drive',
          one.get('serial') == run.prepared.get('serial') and one.get('serial') not in (None, '0') and one.get('space') == '1')
    check('files of the normal drive that the game holds open can be deleted there', removed)
    check('and stay readable for the game', one.get('held_before') == '1'
          and one.get('held_after') == ' open, read while it goes away' and one.get('held_big_after') == '1')
    records = sidecar(upper / 'GMBASE')
    check('the tombstones are records of the layer\'s sidecar',
          records.get('DELETE.TXT') == 1 and records.get('RENAME.TXT') == 1 and records.get('MOVEDIR') == 1
          and records.get('DELDIR') == 10 and records.get('RENAMED.TXT') == 0)
    # The second start. Meanwhile the normal drive gets one more file, and
    # a file the game wrote changes there.
    settings_file = folder / 'settings.ini'
    settings_file.write_text(settings_file.read_text(encoding='utf-8').replace('game.arguments = layer1', 'game.arguments = layer2'),
                             encoding='utf-8', newline='')
    (base / 'ADDED2.TXT').write_text('added between the runs')
    (base / 'SHADOW.TXT').write_text('base changed later')
    before = checksums(drive_c)
    code, text = run.game('Schicht')
    (out / 'Schicht-2.log').write_text(text, encoding='utf-8')
    two = values(upper / 'GMTEST' / 'LAYER2.TXT')
    (out / 'LAYER2.TXT').write_text(json.dumps(two, indent=1))
    check('second start: the normal drive is unchanged again', code == 0 and checksums(drive_c) == before)
    check('second start: what was written is still there',
          two.get('write') == 'GAME Write 0123456789 and more' and two.get('big') == '1' and two.get('ini_new') == 'yes'
          and two.get('read') == 'base read')
    check('second start: deleted and renamed files stay so',
          two.get('delete_gone') == '1' and two.get('rename_gone') == '1' and two.get('renamed') == 'base rename')
    check('second start: the directory made again holds only the new file',
          two.get('deldir') == '1' and two.get('deldir_new') == 'new')
    check('second start: the renamed directory is where it went',
          two.get('movedir_gone') == '1' and two.get('movedir_a') == 'moved a' and two.get('movedir_b') == 'moved b')
    check('second start: attributes and aliases are the same',
          two.get('attributes') == '3' and two.get('alias_one') == one.get('alias_one') and two.get('alias_two') == one.get('alias_two'))
    check('second start: a file added meanwhile is visible, files deleted there are gone',
          two.get('added2') == 'added between the runs' and two.get('held_gone') == ('1' if removed else two.get('held_gone')))
    check('second start: a file the game wrote hides the later change in the normal drive', two.get('shadow') == 'game shadow')
    check('second start: fifteen entries, none twice, same serial number',
          two.get('twice') == '0' and two.get('count') == '15' and two.get('serial') == one.get('serial'))


def game(run):
    check, out, drive_c, games, machine = run.check, run.out, run.drive_c, run.games, run.machine
    folder = games / 'Testspiel'
    layer_folder = folder / 'C-Schicht'
    started = time.time()
    code, text = run.game('Testspiel')
    took = time.time() - started
    (out / 'game-1.log').write_text(text, encoding='utf-8')
    save = values(layer_folder / 'GMTEST' / 'SAVE.TXT')
    check('the layer is the game machine\'s', re.search(r'^NEO98 HOST drive C: .*Testspiel[/\\]C-Schicht$', text, re.M))
    check('the game ran: exit code 7, the machine ended by itself',
          code == 0 and 'NEO98 HOST exited code=7' in text and 'NEO98 HOST game machine ends (the game has ended)' in text)
    check('and without the deadline', 'deadline' not in text and took < 120)
    check('the game wrote its file in the game machine', save.get('mode') == 'game' and save.get('self', '').upper() == GAME)
    check('the game started in its own folder', save.get('directory', '').upper() == 'C:\\SPIELE')
    check('the game wrote its registry values', save.get('registry') == '0,0' and save.get('score') == '1')
    check('no shell runs in the game machine', save.get('tray') == '0')
    check('the file is not in the normal machine', not (drive_c / 'GMTEST' / 'SAVE.TXT').exists())
    check('a later file of the normal machine is visible in the game machine', save.get('source_marker') == '1')
    check('the lock of the game machine is free again',
          (folder / 'C-Schicht.host-lock').exists() and not locked(folder / 'C-Schicht.host-lock'))
    check('the normal machine was not locked', not locked(run.lock))
    code, text = run.host(['--game-machine', str(folder)])
    (out / 'game-2.log').write_text(text, encoding='utf-8')
    save = values(layer_folder / 'GMTEST' / 'SAVE.TXT')
    check('second run, by folder: the registry value of the first is still there', code == 0 and save.get('score') == '2')

    for name, record, way in (('Starter', 'LAUNCH.TXT', 'CreateProcess'), ('Shellstarter', 'SHELL.TXT', 'ShellExecute')):
        folder = games / name
        code, text = run.game(name)
        (out / f'{name}.log').write_text(text, encoding='utf-8')
        first, child = values(folder / 'C-Schicht' / 'GMTEST' / record), values(folder / 'C-Schicht' / 'GMTEST' / 'CHILD.TXT')
        check(f'{way}: the first process started the second',
              first.get('result') not in (None, '0') and (way == 'CreateProcess' or int(first.get('result', '0')) > 32))
        check(f'{way}: the machine went on after the first process left',
              re.search(r'^NEO98 HOST game machine: first process exited code=3, 1 more running$', text, re.M))
        check(f'{way}: the second process ran to its end, three seconds later',
              child.get('mode') == 'child' and int(child.get('tick', '0')) - int(first.get('tick', '0')) >= 2900)
        check(f'{way}: then the machine ended by itself',
              code == 0 and 'NEO98 HOST game machine ends (the game has ended)' in text and 'deadline' not in text)

    folder = games / 'Absturz'
    code, text = run.game('Absturz', {'NEO98_HOST_INPUT': '0:wait=#32770|Gmgame;1:idle=500;1:key=0d'})
    (out / 'Absturz.log').write_text(text, encoding='utf-8')
    reports = sorted(folder.glob('crash-reports/*/report.json'))
    check('the fault shows the error box of Win98', 'NEO98 HOST input wait=#32770|Gmgame reached' in text)
    check('after the box the machine ends by itself',
          code == 0 and 'NEO98 HOST game machine ends' in text and 'deadline' not in text
          and values(folder / 'C-Schicht' / 'GMTEST' / 'CRASH.TXT').get('mode') == 'crash')
    check('the crash report lies in the folder of the game machine', len(reports) == 1)

    upper = games / 'Dosspiel' / 'C-Schicht'
    before = checksums(drive_c)
    code, text = run.game('Dosspiel', timeout=240)
    (out / 'Dosspiel.log').write_text(text, encoding='utf-8')
    check('the DOS program ran and the machine ended by itself, without a window to close',
          code == 0 and 'NEO98 HOST game machine ends' in text and 'deadline' not in text)
    check('the DOS program wrote its file into the layer',
          (upper / 'GMBASE' / 'DOS.TXT').is_file() and (upper / 'GMBASE' / 'DOS.TXT').read_bytes() == b'DOS'
          and not (drive_c / 'GMBASE' / 'DOS.TXT').exists())
    upper = games / 'Dateimanager' / 'C-Schicht'
    code, text = run.game('Dateimanager', {'NEO98_HOST_INPUT': '0:wait=|File Manager;2:idle=500;1:close=File Manager;'
                                                               '0:wait=|Exit Windows;1:key=0d'}, timeout=400)
    (out / 'Dateimanager.log').write_text(text, encoding='utf-8')
    check('the 16-bit File Manager ran and the machine ended when it was closed',
          code == 0 and 'wait=|File Manager reached' in text and 'wait=|Exit Windows reached' in text
          and text.count('NEO98 HOST exitwindows') == 1 and 'NEO98 HOST reboot' not in text and 'deadline' not in text)
    check('the 16-bit program wrote WINFILE.INI into the layer',
          (upper / 'WINDOWS' / 'WINFILE.INI').is_file() and not (drive_c / 'WINDOWS' / 'WINFILE.INI').exists())
    check('neither changed the normal drive', checksums(drive_c) == before)


def game_log(run, name):
    """The log of a game machine that a host started (SpawnEnvironment in tools/host_game_machine.h)."""
    return run.games / name / 'logs' / 'host-session.log'


def stop_left(run):
    """Ends the game machines of this run that still run, and says how many
    there were: by the folder of the run in their command line, so no other
    Neo98 of this PC is among them."""
    script = ("$n = 0; Get-CimInstance Win32_Process -Filter \"Name='neo98-host.exe'\" | "
              "Where-Object { $_.CommandLine -and $_.CommandLine.Replace('/', '\\').ToLower().Contains($env:NEO98_TEST_GAMES) } | "
              "ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue; $n++ }; $n")
    done = subprocess.run(['powershell', '-NoProfile', '-Command', script], capture_output=True, text=True,
                          env=dict(os.environ, NEO98_TEST_GAMES=str(run.games).lower()))
    return int(done.stdout.strip() or 0) if done.stdout.strip().isdigit() else 0


def beside(run):
    check, host, out, drive_c, games = run.check, run.host, run.out, run.drive_c, run.games
    go = out / 'beside-go'
    go.unlink(missing_ok=True)
    steps = ['0:wait=Shell_TrayWnd', '1:idle=1500', f'1:menu=game-machine-create={GAME}|Menu game',
             '1:menu=game-machine-start=Dauerlauf', f'0:waitfile={go.as_posix()}', '1:menu=quit']
    normal_log = out / 'normal.log'
    stay, stay_log = games / 'Dauerlauf', game_log(run, 'Dauerlauf')
    stay_lock = stay / 'C-Schicht.host-lock'
    record = stay / 'C-Schicht' / 'GMTEST'
    normal = run.start([], normal_log, {'NEO98_HOST_INPUT': ';'.join(steps)})
    try:
        check('the menu makes a game machine while the machine runs',
              wait_for(normal_log, r'^NEO98 HOST game machine created name=Menu game program=C:\\SPIELE\\GMGAME\.EXE ', 300)
              and (games / 'Menu game' / 'settings.ini').is_file())
        check('the menu starts a game machine', wait_for(normal_log, r'^NEO98 HOST game machine start name=Dauerlauf ok$', 60))
        # The game stays for twenty seconds: what follows needs it running.
        check('the game runs in a host of its own, which writes its own log',
              _wait_file(record / 'STAY.TXT', r'mode=stay', 240) and stay_log.is_file())
        owner = run.lock.read_text(errors='replace').strip() if run.lock.is_file() else ''
        other = stay_lock.read_text(errors='replace').strip() if stay_lock.is_file() else ''
        check('each of the two holds the lock of its own drive C:',
              locked(run.lock) and locked(stay_lock) and owner == str(normal.pid) and other not in ('', owner))
        started = time.time()
        code, text = host(['--game-machine', 'Dauerlauf'], timeout=60)
        check('a second start of the running game machine hands over and ends',
              code == 0 and time.time() - started < 15 and wait_for(stay_log, r'^NEO98 HOST second start: front$', 20))
        code, text = host(['--game-machine-list'])
        check('the list says which one runs', re.search(r'^NEO98 GAME MACHINE name=Dauerlauf running=1 ', text, re.M)
              and re.search(r'^NEO98 GAME MACHINE name=Testspiel running=0 ', text, re.M))
        code, text = host(['--game-machine-delete', 'Dauerlauf'])
        check('a game machine that runs is not deleted', code == 15 and 'still running' in text and stay.is_dir())
        check('all of that while the game ran', not (record / 'END.TXT').exists() and locked(stay_lock))
        code, text = host(['--game-machine-create', GAME, '--game-machine-name', 'Daneben'])
        check('the command line does not clone a machine that runs',
              code == 14 and 'the machine is running' in text and not (games / 'Daneben').exists())
        started = time.time()
        code, text = host([], timeout=60)
        check('a second start of the normal machine hands over and ends',
              code == 0 and time.time() - started < 15 and wait_for(normal_log, r'^NEO98 HOST second start: front$', 20))
        code, text = host(['--exe', GAME, '--command', f'"{GAME}" prepare'], timeout=60)
        check('a start that has a command of its own is told who holds the drive',
              code == 1 and f'Drive C: is already in use by process {normal.pid}.' in text)
        check('the game ended by itself and its game machine with it',
              _wait_file(stay_log, r'^NEO98 HOST game machine ends \(the game has ended\)$', 120)
              and re.fullmatch(r'\d+', values(record / 'END.TXT').get('tick', ''))
              and _wait_file(normal_log, r'.', 1) and normal.poll() is None)
        for _ in range(40):
            if not locked(stay_lock):
                break
            time.sleep(0.5)
        code, text = host(['--game-machine-delete', 'Dauerlauf'])
        check('then it is deleted, beside the machine that still runs', code == 0 and not stay.exists() and locked(run.lock))
        code, text = host(['--game-machine-delete', 'Menu game'])
        check('and the one the menu made', code == 0 and not (games / 'Menu game').exists())
        check('the normal drive has none of the game\'s files', not (drive_c / 'GMTEST' / 'STAY.TXT').exists()
              and not (drive_c / 'GMTEST' / 'END.TXT').exists())
        go.write_text('go')
        try:
            code = normal.wait(timeout=120)
        except subprocess.TimeoutExpired:
            code = 'timeout'
        text = normal_log.read_text(encoding='utf-8', errors='replace')
        check('the normal machine ended from its menu and gave its lock back',
              code == 0 and not locked(run.lock) and 'deadline' not in text and 'NEO98 HOST failed' not in text)
    finally:
        end(normal)
    # The normal machine never saw the game.
    layer_folder = games / 'Testspiel' / 'C-Schicht'
    code, text = run.game('Testspiel')
    kept = values(layer_folder / 'GMTEST' / 'SAVE.TXT').get('score')
    code, text = host(['--exe', GAME])
    (out / 'normal-game.log').write_text(text, encoding='utf-8')
    save = values(drive_c / 'GMTEST' / 'SAVE.TXT')
    check('the game in the normal machine starts its count at one', code == 0 and save.get('score') == '1'
          and save.get('source_marker') == '1')
    check('and the game machine keeps its own', kept in ('1', '2', '3')
          and values(layer_folder / 'GMTEST' / 'SAVE.TXT').get('score') == kept)
    code, text = host(['--game-machine-delete', 'Testspiel'])
    check('the command line deletes a game machine', code == 0 and not (games / 'Testspiel').exists())
    code, text = host(['--game-machine-delete', 'Testspiel'])
    check('and says when there is none', code == 15 and 'No game machine named' in text)


def menu_item(window, label):
    """Id and state of an item of a window's menu bar, found by its text."""
    user = ctypes.WinDLL('user32')
    user.GetMenu.restype = user.GetSubMenu.restype = ctypes.c_void_p
    user.GetMenu.argtypes = [ctypes.c_void_p]
    user.GetSubMenu.argtypes = [ctypes.c_void_p, ctypes.c_int]
    user.GetMenuItemCount.argtypes = [ctypes.c_void_p]
    user.GetMenuStringW.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_wchar_p, ctypes.c_int, ctypes.c_uint]
    user.GetMenuItemID.argtypes = [ctypes.c_void_p, ctypes.c_int]
    user.GetMenuItemID.restype = ctypes.c_uint
    user.GetMenuState.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint]
    user.GetMenuState.restype = ctypes.c_uint

    def walk(menu):
        for index in range(max(user.GetMenuItemCount(menu), 0)):
            text = ctypes.create_unicode_buffer(256)
            user.GetMenuStringW(menu, index, text, 256, 0x400)  # by position
            if text.value.replace('&', '').split('\t')[0] == label:
                return user.GetMenuItemID(menu, index), user.GetMenuState(menu, index, 0x400)
            below = user.GetSubMenu(menu, index)
            found = walk(below) if below else None
            if found:
                return found
        return None
    bar = user.GetMenu(window.handle)
    return walk(bar) if bar else None


def question(run):
    import windows_desktop as desktop
    check, host, out, drive_c, games = run.check, run.host, run.out, run.drive_c, run.games
    click_button, click_box, command = 0x400 + 102, 0x400 + 113, 0x111  # TDM_CLICK_BUTTON, TDM_CLICK_VERIFICATION, WM_COMMAND
    normally, as_game, cancel, second = 101, 102, 2, 201  # the buttons, tools/host_windows/window_shell.cpp
    item = 'Ask about game machines when opening'
    files = {}
    for name in ('ASKED', 'NORMAL', 'NEVER', 'FOURTH', 'CHOICE', 'SETUP'):
        files[name] = drive_c / 'SPIELE' / f'{name}.EXE'
        shutil.copyfile(drive_c / 'SPIELE' / 'GMGAME.EXE', files[name])
    files['README'] = drive_c / 'SPIELE' / 'README.TXT'
    files['README'].write_text('read me\r\n', newline='')
    (drive_c / 'GMTEST' / 'SAVE.TXT').unlink(missing_ok=True)
    made = [host(['--game-machine-create', 'C:\\SPIELE\\CHOICE.EXE', '--game-machine-name', name])[0]
            for name in ('Choice one', 'Choice two')]
    check('two game machines for one program', made == [0, 0])
    before = {folder.name for folder in games.iterdir()}
    settings = run.settings / 'settings.ini'
    go, last = out / 'question-go', out / 'question-end'
    for file in (go, last):
        file.unlink(missing_ok=True)
    steps = ['0:wait=Shell_TrayWnd', '1:idle=1500', f'0:waitfile={go.as_posix()}', f'0:menu=open-normal={files["FOURTH"]}',
             f'0:waitfile={last.as_posix()}', '1:menu=quit']
    environment = dict(run.environment, NEO98_HOST_INPUT=';'.join(steps))
    environment.pop('SDL_VIDEODRIVER')
    log_path = out / 'question.log'
    log = log_path.open('wb')
    desk = desktop.Desktop()

    def said(pattern, count=1, seconds=60):
        end_at = time.time() + seconds
        while True:
            log.flush()
            if len(re.findall(pattern, log_path.read_text(encoding='utf-8', errors='replace'), re.M)) >= count:
                return True
            if time.time() >= end_at or not desk.running():
                return False
            time.sleep(0.2)

    def asked():
        return len(re.findall(r': asked, answer=', log_path.read_text(encoding='utf-8', errors='replace')))

    def box(title, seconds=30):
        end_at = time.time() + seconds
        while True:
            found = next((w for w in desk.windows(None) if w.kind == '#32770' and w.title == title and w.visible), None)
            if found or time.time() >= end_at or not desk.running():
                return found
            time.sleep(0.2)

    def shown(state, seconds=10):
        """The item of the menu is checked, or not."""
        end_at = time.time() + seconds
        while True:
            window = next((w for w in desk.windows() if w.title == 'Neo98' and not w.style & desktop.WS_POPUP), None)
            found = menu_item(window, item) if window else None
            if found and bool(found[1] & 8) == state and not found[1] & 3:  # MF_CHECKED; not grayed or disabled
                return found[0]
            if time.time() >= end_at:
                return None
            time.sleep(0.2)

    def stored(name):
        if not settings.is_file():
            return []
        return [line.split(' = ', 1)[1] for line in settings.read_text(encoding='utf-8', errors='replace').splitlines()
                if line.startswith(name + ' = ')]

    def open_file(name):
        return host(['--open-host', str(files[name])], timeout=60)[0] == 0

    def free(folder, seconds=120):
        end_at = time.time() + seconds
        while locked(folder / 'C-Schicht.host-lock') and time.time() < end_at:
            time.sleep(0.5)
        return not locked(folder / 'C-Schicht.host-lock')

    try:
        desk.start([run.binary], log, environment)
        check('the normal machine runs in its window, the item of the menu checked',
              said(r'^NEO98 HOST input wait=Shell_TrayWnd reached', 1, 300) and shown(True) is not None)

        # A program without a game machine: asked, and opened as one.
        handed = open_file('ASKED')
        dialog = box('Open program')
        if dialog:
            desk.picture(dialog).save(out / 'question.png')
            desk.post(dialog, click_button, as_game)
        check('a program of the PC is asked about', handed and dialog is not None)
        check('"Open as game machine" makes one and starts it',
              said(r'^NEO98 HOST open .*ASKED\.EXE: asked, answer=game machine never=0$'))
        new = []
        for _ in range(120):
            new = sorted(folder.name for folder in games.iterdir() if folder.name not in before)
            if new and _wait_file(games / new[0] / 'C-Schicht' / 'GMTEST' / 'SAVE.TXT', r'score=', 1):
                break
            time.sleep(0.5)
        name = new[0] if new else 'none'
        folder = games / name
        save = values(folder / 'C-Schicht' / 'GMTEST' / 'SAVE.TXT')
        print('     game machine:', new)
        # The count is a value of the registry, which the game machine took
        # from the normal machine as it was: an earlier part may have counted.
        count = int(save.get('score', '0')) if save.get('score', '').isdigit() else 0
        check('the game ran in the new game machine and not in the normal drive',
              len(new) == 1 and save.get('mode') == 'game' and save.get('self', '').upper() == 'C:\\SPIELE\\ASKED.EXE'
              and count >= 1 and not (drive_c / 'GMTEST' / 'SAVE.TXT').exists())
        check('nothing was kept about that answer', stored('open.normal') == [] and box('Open program', 0) is None)

        # The same program again: its game machine, without a question.
        ended = free(folder)
        handed = open_file('ASKED')
        check('opened again, the program starts its game machine',
              ended and handed and said(r'^NEO98 HOST open .*ASKED\.EXE: its game machine ' + re.escape(name) + '$')
              and said(r'^NEO98 HOST game machine start name=' + re.escape(name) + ' ok$')
              and _wait_file(folder / 'C-Schicht' / 'GMTEST' / 'SAVE.TXT', rf'^score={count + 1}\b', 120))
        check('without a question', asked() == 1 and box('Open program', 0) is None)

        # "Open normally" is kept for that program.
        handed = open_file('NORMAL')
        dialog = box('Open program')
        if dialog:
            desk.post(dialog, click_button, normally)
        check('"Open normally" opens the program in the normal machine',
              handed and dialog is not None and said(r'^NEO98 HOST open .*NORMAL\.EXE: asked, answer=normally never=0$')
              and said(r'^NEO98 HOST open C:\\SPIELE\\NORMAL\.EXE$')
              and _wait_file(drive_c / 'GMTEST' / 'SAVE.TXT', r'(?i)^self=C:\\SPIELE\\NORMAL\.EXE', 120))
        kept = stored('open.normal')
        check('the answer is kept in the settings of the normal machine',
              len(kept) == 1 and Path(kept[0]).resolve() == files['NORMAL'].resolve() and stored('open.ask') == ['1'])
        handed = open_file('NORMAL')
        check('and the program is not asked about again',
              handed and said(r'^NEO98 HOST open C:\\SPIELE\\NORMAL\.EXE$', 2) and asked() == 2
              and box('Open program', 0) is None)

        # A program with two game machines: which one.
        handed = open_file('CHOICE')
        dialog = box('Choose a game machine')
        if dialog:
            desk.picture(dialog).save(out / 'choose.png')
            desk.post(dialog, click_button, cancel)
        check('a program with two game machines asks which one, and Cancel starts none',
              handed and dialog is not None and said(r'^NEO98 HOST open .*CHOICE\.EXE: 2 game machines, chosen none$'))
        handed = open_file('CHOICE')
        dialog = box('Choose a game machine')
        if dialog:
            desk.post(dialog, click_button, second)
        check('the chosen one starts',
              handed and dialog is not None and said(r'^NEO98 HOST open .*CHOICE\.EXE: 2 game machines, chosen Choice two$')
              and said(r'^NEO98 HOST game machine start name=Choice two ok$')
              and _wait_file(games / 'Choice two' / 'C-Schicht' / 'GMTEST' / 'SAVE.TXT', r'^score=\d', 120)
              and not (games / 'Choice one' / 'C-Schicht' / 'GMTEST' / 'SAVE.TXT').exists())

        # Cancel opens nothing and keeps nothing; "Do not ask again" ends the question.
        handed = open_file('NEVER')
        dialog = box('Open program')
        if dialog:
            desk.post(dialog, click_button, cancel)
        check('Cancel opens nothing', handed and dialog is not None
              and said(r'^NEO98 HOST open .*NEVER\.EXE: asked, answer=none never=0$')
              and not said(r'^NEO98 HOST open C:\\SPIELE\\NEVER\.EXE$', 1, 2) and len(stored('open.normal')) == 1)
        handed = open_file('NEVER')
        dialog = box('Open program')
        if dialog:
            desk.post(dialog, click_box, 1)
            time.sleep(0.3)
            desk.post(dialog, click_button, normally)
        check('"Do not ask again" with "Open normally"', handed and dialog is not None
              and said(r'^NEO98 HOST open .*NEVER\.EXE: asked, answer=normally never=1$')
              and said(r'^NEO98 HOST open C:\\SPIELE\\NEVER\.EXE$'))
        number = shown(False)
        check('the question is off: in the settings and in the menu', stored('open.ask') == ['0'] and number is not None)
        handed = open_file('FOURTH')
        check('another program opens without a question',
              handed and said(r'^NEO98 HOST open C:\\SPIELE\\FOURTH\.EXE$') and asked() == 4 and box('Open program', 0) is None)

        # The item of the menu turns it on again.
        window = next((w for w in desk.windows() if w.title == 'Neo98' and not w.style & desktop.WS_POPUP), None)
        if window and number is not None:
            desk.post(window, command, number)
        check('the item of the menu turns the question on again',
              said(r'^NEO98 HOST open question on$') and shown(True) is not None and stored('open.ask') == ['1'])
        handed = open_file('FOURTH')
        dialog = box('Open program')
        if dialog:
            desk.post(dialog, click_button, cancel)
        check('and the program is asked about', handed and dialog is not None
              and said(r'^NEO98 HOST open .*FOURTH\.EXE: asked, answer=none never=0$'))

        # What is never asked about.
        handed = open_file('SETUP')
        check('a setup program opens without a question', handed and said(r'^NEO98 HOST open C:\\SPIELE\\SETUP\.EXE$'))
        handed = open_file('README')
        check('a document opens without a question', handed and said(r'^NEO98 HOST open C:\\SPIELE\\README\.TXT$'))
        go.write_text('go')
        check('a script opens a program without a question (open-normal)',
              said(r'^NEO98 HOST open C:\\SPIELE\\FOURTH\.EXE$', 2) and asked() == 5 and box('Open program', 2) is None)
        last.write_text('go')
        code = desk.wait(120)
        log.flush()
        text = log_path.read_text(encoding='utf-8', errors='replace')
        check('the machine ended from its menu', code == 0 and 'deadline' not in text and 'NEO98 HOST failed' not in text)
    finally:
        desk.close()
        log.close()
    for folder in ('Choice two', name):
        free(games / folder, 60)
    code, text = host(['--game-machine-list'])
    listed = re.findall(r'^NEO98 GAME MACHINE name=(.*) running=0 program=C:\\SPIELE\\(?:ASKED|CHOICE)\.EXE', text, re.M)
    check('the settings the answers were kept in still name the machine: the list has the three',
          code == 0 and listed == sorted([name, 'Choice one', 'Choice two']))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--only', action='append', default=[], choices=PARTS)
    arguments = parser.parse_args()
    binary = ROOT / 'build/native-app/neo98-host.exe' if arguments.no_build else build_host()
    out = neo98.output_directory('windows-game-machine')
    out.mkdir(parents=True, exist_ok=True)
    run = Run(binary, out)
    fixture = build_guest(out, neo98.tool_environment())
    prepare(run, fixture)
    wanted = arguments.only or list(PARTS)
    # Every part works on the game machines the command line made.
    parts = {'command': command, 'layer': layer, 'game': game, 'beside': beside, 'question': question}
    try:
        for name in PARTS:
            if name in wanted or name == 'command':
                parts[name](run)
    finally:
        left = stop_left(run)
    run.check('no game machine of the test was left running', left == 0)
    failed = [name for name, okay in run.checks.items() if not okay]
    (out / 'results.json').write_text(json.dumps({'checks': run.checks, 'logs': str(out)}, indent=2) + '\n')
    if failed:
        print(f'{len(failed)} of {len(run.checks)} checks failed; logs in {out}')
        return 1
    for name in ('c', 'c.Spielmaschinen', 'outside'):
        shutil.rmtree(out / name, ignore_errors=True)
    print(f'WINDOWS GAME MACHINE PASS: {len(run.checks)} checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
