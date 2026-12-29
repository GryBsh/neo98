#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The states of a DOS game machine through the Windows host, as tools/test_linux_savestates.py has them on Linux.

A game machine is made for the guest of tools/savestate_dos_fixture.asm on a
copy of the pristine drive C:. The host runs it without a screen and is told
through its menu to save a state, to go on and to load it again:

    the memory, the open file and the directory of the game are the saved ones
    the layer is the copy of the state, the normal drive is never written
    an automatic state holds what was there before the load
    a state whose machine is damaged is refused before any file is swapped
    a game on drive D: writes into its own layer
    the window of the states lists them and saves while it is open

    python tools/test_windows_savestates.py

Results in build/native-windows/savestates.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(1, str(Path(__file__).resolve().parent))
import neo98  # noqa: E402
from native_app import ROOT, build_host, executable, host_layer_config  # noqa: E402
import win98_c  # noqa: E402

OUT = ROOT / 'build/native-windows/savestates'
# Created by the helper: what the command line cannot name, a game machine
# that is not seamless and one whose program is on a folder as drive D:.
HELPER = r'''
#include "tools/host_game_machine.h"
int main(int argc, char **argv) {
    HostGameMachine::Request make; make.machine=argv[1]; make.program="C:\\SSGAME\\SSGAME.COM";
    make.name="WindowsStates"; make.source.seamless=false;
    if(argc>3) { make.program="D:\\SSGAME.COM"; make.name="WindowsDStates"; make.source.drives[3]=argv[3]; }
    HostGameMachine::Result result;
    if(!HostGameMachine::Create(make,argv[2],result)) { fprintf(stderr,"%s\n",result.error.c_str()); return 1; }
    puts(result.folder.c_str());
}
'''
# The files the guest writes anew at every start.
STARTUP_FILES = {'SSGAME/LOG.TXT', 'SSGAME/KEEP.TXT', 'SSGAME/DATA.TXT'}


def ini(path):
    values = {}
    for line in path.read_text(encoding='utf-8').splitlines():
        if ' = ' in line:
            key, value = line.split(' = ', 1)
            values.setdefault(key, []).append(value)
    return values


def fingerprint(layer):
    """The layer without what a normal start of the guest writes."""
    result = {}
    for path in layer.rglob('*'):
        if not path.is_file():
            continue
        relative = path.relative_to(layer).as_posix()
        if relative in STARTUP_FILES:
            continue
        data = path.read_bytes()
        if path.name == '.neo98-index':
            # A start renews the entries of its three files and notices the
            # file this test put beside them.
            lines = []
            for line in data.decode().splitlines():
                entry = (path.parent.relative_to(layer) / line.rsplit('\t', 1)[-1]).as_posix()
                if entry not in STARTUP_FILES and entry != 'refusal-sentinel.txt':
                    lines.append(line)
            data = '\n'.join(lines).encode()
        result[relative] = hashlib.sha256(data).hexdigest()
    return result


def main():
    if sys.platform != 'win32':
        print('The Windows host runs on Windows only.')
        return 77
    pristine = win98_c.use_pristine()
    binary = build_host()
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir(parents=True)
    source = OUT / 'source'
    shutil.copytree(pristine, source)
    (source / win98_c.PRISTINE_MANIFEST).unlink(missing_ok=True)
    game = source / 'SSGAME'
    for part in ('SUB', 'OTHER', 'FIND'):
        (game / part).mkdir(parents=True)
    for number in range(1, 6):
        (game / 'FIND' / f'F{number}.TXT').write_text(f'file {number}')
    tools = neo98.tool_environment()
    subprocess.run(['nasm', '-f', 'bin', str(ROOT / 'tools/savestate_dos_fixture.asm'), '-o', str(game / 'SSGAME.COM')],
                   env=tools, check=True)
    host_layer_config()
    (OUT / 'create.cpp').write_text(HELPER)
    helper = OUT / executable('create')
    subprocess.run(['clang++', '-std=c++17', '-O1', '-I' + str(ROOT), str(OUT / 'create.cpp'), '-o', str(helper)],
                   env=tools, check=True)

    def create(*more):
        made = subprocess.check_output([str(helper), str(source), str(binary), *more], text=True, encoding='utf-8')
        return Path(made.strip())

    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy', NEO98_HOST_INPUT_ONCE='1',
               NEO98_LOG_DIR=str(OUT / 'logs'))
    for key in ('NEO98_LOG_TO_FILE', 'NEO98_SETTINGS_FILE', 'NEO98_WIN98_ROOT'):
        env.pop(key, None)

    def host(name, script, *arguments, timeout=350):
        log = OUT / (name + '.log')
        with log.open('w') as stream:
            result = subprocess.run([str(binary), *arguments], cwd=ROOT, env=dict(env, NEO98_HOST_INPUT=script),
                                    stdout=stream, stderr=stream, stdin=subprocess.DEVNULL, timeout=timeout)
        return result.returncode, log.read_text(encoding='utf-8', errors='replace')

    # Three points and a state; a fourth point, KEEP.TXT deleted, the other
    # directory, one more name of the search and a report; then the state
    # again, a point and a report.
    folder = create()
    layer = folder / 'C-Schicht'
    code, text = host('basic', '5:key=41;5.2:key=41;5.4:key=41;6:menu=state-save,A;9:key=41;9.2:key=44;9.4:key=43;9.6:key=46;'
                      '10:key=57;11:menu=state-load;15:pause=0;16:key=57;17:key=41;18:key=57;19:menu=quit',
                      '--game-machine', str(folder), '--time-limit', '40')
    assert code == 0, text[-5000:]
    assert 'state loaded id=' in text, text[-5000:]
    reports = sorted((layer / 'SSGAME/SUB').glob('R*.TXT'))
    assert len(reports) == 2, [(str(p), p.read_text()) for p in layer.rglob('R*.TXT')]
    assert reports[0].read_text().startswith('score=03 pos=000F keep=1 data=f'), reports[0].read_text()
    assert reports[1].read_text().startswith('score=04 pos=0014 keep=1 data=f'), reports[1].read_text()
    assert not (layer / 'SSGAME/OTHER/R0.TXT').exists()
    states = [p for p in (folder / 'Zustände').iterdir() if p.is_dir() and not p.name.startswith('.')]
    manual = next(p for p in states if ini(p / 'zustand.ini')['kind'] == ['manual'])
    automatic = next(p for p in states if ini(p / 'zustand.ini')['kind'] == ['auto'])
    assert (manual / 'Bild.png').is_file()
    assert not (automatic / 'SSGAME').exists()
    assert (automatic / 'C-Schicht/SSGAME/OTHER/R0.TXT').read_text().startswith('score=04 pos=0014 keep=0 data=s')
    assert (manual / 'C-Schicht/SSGAME/KEEP.TXT').read_text() == 'keep'
    assert not (game / 'LOG.TXT').exists(), 'The normal drive was changed'

    # A damaged machine state is refused before any layer is swapped, and
    # the game starts as it is.
    machine_file = manual / 'Maschine.bin'
    original = machine_file.read_bytes()
    sentinel = layer / 'refusal-sentinel.txt'
    sentinel.write_text('keep the current layer')
    before = fingerprint(layer)
    machine_file.write_bytes(bytes([original[0] ^ 1]) + original[1:])
    try:
        code, text = host('corrupt', '0:wait=tty;1:menu=quit', '--game-machine', str(folder), '--load-state', manual.name,
                          '--time-limit', '60', timeout=150)
        assert code == 0, text[-5000:]
        assert 'damaged' in text, text[-5000:]
        after = fingerprint(layer)
        assert before == after, {key: (before.get(key), after.get(key)) for key in before.keys() | after.keys()
                                 if before.get(key) != after.get(key)}
        assert 'files restored' not in text
        assert sentinel.read_text() == 'keep the current layer'
    finally:
        machine_file.write_bytes(original)

    # DOS reads the folder that is drive D: through the layer of the game machine.
    d_folder = create(str(game))
    code, text = host('drive-d', '4:key=57;5:menu=state-save,D;8:menu=quit', '--game-machine', str(d_folder),
                      '--time-limit', '20', timeout=150)
    assert code == 0, text[-3000:]
    assert (d_folder / 'D-Schicht/R0.TXT').is_file()
    assert not (game / 'R0.TXT').exists()
    assert 'state saved id=' in text

    # The window of the states: it lists them, and a state is saved while it is open.
    picture = OUT / 'state-list.png'
    code, text = host('list', f'4:menu=states;4.5:state-window=describe;5:state-window=png={picture.as_posix()};'
                      '5.5:menu=state-save,List;9:state-window=describe;9.5:menu=quit',
                      '--game-machine', str(folder), '--time-limit', '15', timeout=150)
    assert code == 0, text[-3000:]
    rows = [line for line in text.splitlines() if line.startswith('NEO98 HOST state-window row ')]
    assert sum('name="A"' in line for line in rows) == 2, rows
    assert any('kind=auto' in line for line in rows), rows
    assert sum('name="List"' in line for line in rows) == 1, rows
    assert 'state saved id=' in text
    assert picture.stat().st_size > 1000

    assert not win98_c.pristine_problems(pristine)
    (OUT / 'results.json').write_text(json.dumps({
        'profile': str(folder), 'ram_restored': True, 'open_file_position_restored': True, 'directory_restored': True,
        'deleted_file_restored': True, 'automatic_backup': True, 'picture_saved': True, 'source_unchanged': True,
        'corrupt_machine_refused_before_restore': True, 'dos_reads_original_drive_d': True, 'state_list': True,
        'save_while_list_paused': True}, indent=2) + '\n')
    shutil.rmtree(source, ignore_errors=True)
    print('WINDOWS SAVESTATES PASS: RAM, open file, directory, disk layers, automatic backup, picture')
    return 0


if __name__ == '__main__':
    sys.exit(main())
