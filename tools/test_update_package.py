#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Update a real package from its version to the next one (docs/UPDATES.md).

    python3 tools/test_update_package.py build/release-assets/Neo98.dmg
    python3 tools/test_update_package.py build/release-assets/Neo98-x86_64.AppImage
    python tools/test_update_package.py build/release-assets/Neo98-windows-x64.zip

The release workflow runs it on the packages it has just built. They need a
version (NEO98_RELEASE_VERSION), and the Mac app a Developer ID signature:
NEO98_SIGN_IDENTITY then signs the next version, which is the same package
with another number. A server on this machine stands in for GitHub.

The package's own Python and tools/update_app.py prepare the next version,
the next start of the package installs it, and the program that start ends in
must be the new one. No Windows is needed: the start names a game machine that
does not exist, and stops there. On the Mac an app of another signer must be
refused. On Windows a file a person put into the folder of the package must
still be there.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import update_app  # noqa: E402
from test_update_app import MACOS, PLATFORM, WINDOWS, Packages, Server  # noqa: E402

NOTHING = 'No such game machine'


def update_app_work():
    work = Path(__file__).resolve().parents[1] / 'build/update-package-test'
    work.mkdir(parents=True, exist_ok=True)
    return work


def expect(condition, what):
    print(('ok    ' if condition else 'FAIL  ') + what, flush=True)
    if not condition:
        raise SystemExit(1)


def output(*command, env=None):
    result = subprocess.run([str(word) for word in command], env=env, capture_output=True, text=True, errors='replace', timeout=300)
    return result.stdout + result.stderr


class Mac:
    resources = 'Contents/Resources'

    def __init__(self, package, folder):
        (folder / 'open').mkdir()
        self.installed = folder / 'installed/Neo98.app'
        self.installed.parent.mkdir()
        self.unpacked = update_app.unpack_image(package, folder / 'open')
        subprocess.run(['ditto', str(self.unpacked), str(self.installed)], check=True)
        self.program = self.installed / 'Contents/MacOS/Neo98'
        self.python = self.installed / self.resources / 'toolkit/python/bin/python3'
        self.folder = folder

    def next(self, version):
        plist = self.unpacked / 'Contents/Info.plist'
        with plist.open('rb') as stream:
            info = plistlib.load(stream)
        info['CFBundleShortVersionString'] = version
        with plist.open('wb') as stream:
            plistlib.dump(info, stream)

    def pack(self):
        from mac_app import seal
        seal(self.unpacked)
        made = self.folder / 'published.dmg'
        Packages.image(self.unpacked, made)
        return made


class Linux:
    resources = 'usr/share/neo98'

    def __init__(self, package, folder):
        self.installed = self.program = folder / 'installed' / package.name
        self.installed.parent.mkdir()
        shutil.copy2(package, self.installed)
        subprocess.run([str(self.installed), '--appimage-extract'], cwd=folder, check=True, stdout=subprocess.DEVNULL)
        self.unpacked = folder / 'squashfs-root'
        self.python = self.unpacked / 'usr/lib/neo98/toolkit/python/bin/python3'
        self.folder = folder

    def next(self, version):
        pass

    def pack(self):
        from linux_app import appimage
        return appimage(self.unpacked, self.folder / 'published.AppImage')


class Windows:
    resources = '.'

    def __init__(self, package, folder):
        for place in ('installed', 'open'):
            with zipfile.ZipFile(package) as archive:
                archive.extractall(folder / place)
        self.installed, self.unpacked = folder / 'installed' / update_app.FOLDER, folder / 'open' / update_app.FOLDER
        self.program = self.installed / update_app.PROGRAM
        self.python = self.unpacked / 'toolkit/python/bin/python.exe'
        self.folder = folder
        # What a person keeps beside the program is theirs.
        self.own = self.installed / 'My machine/WINDOWS/WIN.INI'
        self.own.parent.mkdir(parents=True)
        self.own.write_text('mine')

    def next(self, version):
        pass

    def pack(self):
        from windows_app import archive
        return archive(self.unpacked, self.folder / 'published.zip')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('package', type=Path, nargs='?')
    package = parser.parse_args().package
    if not package:
        print('SKIP: needs a package of the release workflow')
        return 77
    # On Windows beside the build: a scanner that guards the folder of
    # temporary files may hold on to programs it has not seen before.
    with tempfile.TemporaryDirectory(prefix='neo98-update-', dir=update_app_work() if WINDOWS else None) as temporary:
        folder = Path(temporary).resolve()
        (folder / 'www').mkdir()
        server = Server(folder / 'www')
        copy = (Mac if MACOS else Windows if WINDOWS else Linux)(package.resolve(), folder)
        env = {name: value for name, value in os.environ.items() if not name.startswith('NEO98_')}
        env |= {'NEO98_SETTINGS_DIR': str(folder / 'settings'), 'NEO98_LOG_DIR': str(folder / 'logs'),
                'NEO98_LOG_TO_FILE': '0', 'NEO98_UPDATE_FEED': server.address}
        if not MACOS and not WINDOWS and not (shutil.which('fusermount3') or shutil.which('fusermount')):
            env['APPIMAGE_EXTRACT_AND_RUN'] = os.environ['APPIMAGE_EXTRACT_AND_RUN'] = '1'
        running = folder / 'running.json'
        shutil.copy2(copy.unpacked / copy.resources / 'release.json', running)
        described = json.loads(running.read_text())
        version = described['version']
        script = folder / 'update_app.py'
        shutil.copy2(copy.unpacked / copy.resources / 'setup/tools/update_app.py', script)
        work = folder / 'settings/Updates'

        def is_now():
            return output(copy.program, '--version', env=env).strip()

        def look():
            print(output(copy.python, '-I', '-B', script, 'check', '--force', '--app', copy.installed, '--release', running,
                         '--work', work, '--feed', server.address, env=env).strip())
            return update_app.read_status(work)

        def publish(number, package=None):
            copy.next(number)
            (copy.unpacked / copy.resources / 'release.json').write_text(json.dumps(described | {'version': number, 'platform': PLATFORM}))
            server.publish(package or copy.pack(), number, states)

        expect(is_now() == f'Neo98 {version}', f'the package says its version, {version}')
        states = dict(line.split(' = ', 1) for line in output(copy.program, '--state-engines', env=env).splitlines())
        expect({'dos', 'windows'} <= set(states), 'and the engines of its saved states')
        *first, last = version.split('.')
        following, later = '.'.join([*first, str(int(last) + 1)]), '.'.join([*first, str(int(last) + 2)])
        publish(following)
        status = look()
        expect(status.get('state') == 'ready' and status.get('version') == following, f'the package prepares {following}')
        said = output(copy.program, '--game-machine', NOTHING, env=env)
        print(said.strip())
        expect(f'NEO98 HOST updated from={version} to={following}' in said and NOTHING in said, 'the next start installs it and goes on in it')
        expect(is_now() == f'Neo98 {following}', f'the package is {following} now')
        expect(Path(update_app.read_status(work).get('previous', '')).exists(), 'the old version is still there')
        said = output(copy.program, '--game-machine', NOTHING, env=env)
        expect('updated from' not in said and NOTHING in said, 'the start after that is an ordinary one')
        if WINDOWS:
            expect(copy.own.read_text() == 'mine', 'a file of the person in the folder is still there')
            # The host takes the version before away once its window runs
            # (HostUpdate::Watch); here the helper of the new version does.
            print(output(copy.installed / 'toolkit/python/bin/python.exe', '-I', '-B', copy.installed / 'setup/tools/update_app.py',
                         'clean', '--app', copy.installed, '--release', copy.installed / 'release.json', '--work', work,
                         '--feed', server.address, env=env).strip())
            left = sorted(path.name for path in copy.installed.iterdir() if path.name.startswith('.'))
            expect(not left, 'and nothing of the exchange: ' + (', '.join(left) or 'no file'))
            listed = set((copy.installed / update_app.MANIFEST).read_text(encoding='utf-8').split('\n')) - {''}
            there = {path.relative_to(copy.installed).as_posix() for path in copy.installed.rglob('*')
                     if path.is_file() and copy.own.parent.parent not in path.parents}
            expect(listed == there, f'the folder holds what the package lists, {len(listed)} files')
        if MACOS:
            expect(not subprocess.run(['codesign', '--verify', '--deep', '--strict', str(copy.installed)]).returncode, 'its signature is valid')
            os.environ.pop('NEO98_SIGN_IDENTITY')
            running.write_text((copy.installed / copy.resources / 'release.json').read_text())
            publish(later)
            status = look()
            expect((status.get('state'), status.get('reason')) == ('available', 'The signature of the new version is not valid.'),
                   'an app without the signature of the team is refused')
            expect(is_now() == f'Neo98 {following}', f'the package is still {following}')
        server.shutdown()
    print('test_update_package: all checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
