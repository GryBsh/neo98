#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the Windows package: the folder build/Neo98-windows-x64/Neo98, which
runs from any place on a PC without MSYS2, and build/Neo98-windows-x64.zip.

    python tools/windows_app.py [--no-build] [--release]

    Neo98.exe            the window host (tools/neo98_windows.cpp)
    neo98-cli.exe        the command-line host
    *.dll                what the two load: SDL, the DOS machine, the Vulkan
                         loader and shaderc, and what those import
    toolkit/             QEMU, mtools, cabextract, Tesseract and Python for
                         installing Windows 98 (tools/setup_toolkit.py)
    setup/tools/         the scripts of setup and of updates
    release.json         only in a build of the release workflow: the version,
                         and that this copy may replace itself (docs/UPDATES.md)

The package contains no file of Windows 98, and no Unicorn: its two programs
are a build of their own without it (PROGRAMS). docs/WINDOWS-HOST.md.
"""
import argparse
import filecmp
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

from native_app import ROOT, windows_dependencies, windows_prefix, windows_x64
from linux_app import SETUP_FILES
from mac_app import published_version
import neo98

NAME = 'Neo98-windows-x64'
PLATFORM = 'windows-x64'
# What the setup scripts need on Windows beside those of the other packages
# (tools/linux_app.py): the layer for Python and for the file system.
WINDOWS_SETUP_FILES = ('windows_python.py', 'windows_host.py', 'host_lock.py')
# Where MSYS2 keeps the source package of each of its packages.
MSYS2_SOURCES = 'https://repo.msys2.org/mingw/sources/'
# The list of the MSYS2 packages in the package, and its name beside the zip
# of a release: the release notes link to it for the source code.
PACKAGES_LIST, SOURCES_ASSET = 'LICENSES/msys2/PACKAGES.txt', NAME + '-sources.txt'
# What the host opens by name while it runs; no import table names them.
OPENED = ('SDL3.dll', 'libiconv-2.dll', 'dosbox-pure.dll', 'libshaderc_shared.dll')
# The programs of the package, by their names in build/native-app. They are
# built without Unicorn (tools/native_app.py, without_unicorn): the package
# carries shaderc, whose Apache 2.0 licence goes with the GPL of Neo98 from
# version 3 on, and Unicorn allows version 2 alone. tools/linux_app.py holds
# the Linux package to the same. The host of a build from source,
# neo98-host.exe, keeps Unicorn and its name.
PROGRAMS = {'Neo98.exe': 'neo98-host-package', 'neo98-cli.exe': 'neo98-cli-package'}
README = '''Neo98 for Windows (64-bit Windows 10 and 11)

Start Neo98.exe. The first start asks for your Windows 98 Second Edition CD
image (ISO) and its product key and installs Windows 98 from it, or takes a
Windows 98 folder you already have. Neo98.exe --setup opens that window again.
neo98-cli.exe runs one program of Windows 98 in a terminal; Neo98.exe --help
and neo98-cli.exe --help list the options.

Neo98 needs the Windows feature "Windows Hypervisor Platform". Where it is
off, Neo98 says so: open "Turn Windows features on or off" from the Start
menu, tick "Windows Hypervisor Platform" and restart the PC.

Windows 98 and your settings are kept in your user folder
(%LOCALAPPDATA%\\Neo98 and %APPDATA%\\Neo98), not in this folder.

This package contains no Windows files.
{updates}
Neo98 itself is licensed under the GNU GPL version 2 or later (COPYING).
THIRD_PARTY.md lists all components, and LICENSES has their licence texts.
This package includes shaderc (Apache 2.0) for the shaders of Direct3D 8 and 9
(LICENSES\\shaderc-LICENSE.txt), and for that reason no Unicorn.
Everything Neo98 needs is in this folder: SDL, and for installing Windows from
your ISO QEMU, mtools, cabextract, Tesseract and Python (toolkit), which are
the builds of MSYS2 (https://packages.msys2.org); toolkit\\manifest.json names
their packages and toolkit\\licenses has their licence texts.
LICENSES\\msys2\\PACKAGES.txt lists every MSYS2 package in this folder with its
licence and the source package it was built from.
'''


def release_file(folder, repository=None):
    """release.json as tools/mac_app.py writes it, with the repository whose
    releases this package asks for its updates."""
    if not published_version():
        return
    release = {'version': published_version(), 'platform': PLATFORM}
    repository = repository or os.environ.get('GITHUB_REPOSITORY', '')
    if repository:
        release['repository'] = repository
    (folder / 'release.json').write_text(json.dumps(release) + '\n', encoding='utf-8')


def msys2_packages(folder):
    """The MSYS2 packages whose programs and DLLs are in the folder, from
    pacman's own records: name -> version, licence, source package, files.
    The source package is what MSYS2 built the files from, with its recipe
    and patches (https://repo.msys2.org/mingw/sources/)."""
    prefix = windows_prefix()
    place = prefix.name + '/bin/'
    # By content, not by name: libunicorn.dll is Neo98's own build of the
    # pinned Unicorn, and MSYS2 has a package with a file of that name.
    carried = {path.name for path in folder.rglob('*') if path.suffix.lower() in ('.exe', '.dll')
               and (prefix / 'bin' / path.name).is_file() and filecmp.cmp(path, prefix / 'bin' / path.name, shallow=False)}
    named = set()
    manifest = folder / 'toolkit/manifest.json'
    if manifest.is_file():
        named = set(json.loads(manifest.read_text(encoding='utf-8'))['packages'])
    packages = {}
    for record in sorted((prefix.parent / 'var/lib/pacman/local').iterdir()):
        if not (record / 'desc').is_file():
            continue
        fields, field = {}, None
        for line in (record / 'desc').read_text(encoding='utf-8', errors='replace').splitlines():
            if line.startswith('%') and line.endswith('%'):
                field = fields.setdefault(line.strip('%'), [])
            elif line and field is not None:
                field.append(line)
        name = fields['NAME'][0]
        files = sorted(line[len(place):] for line in (record / 'files').read_text(encoding='utf-8', errors='replace').splitlines()
                       if line.startswith(place) and line[len(place):] in carried)
        if not files and name not in named:
            continue
        version = fields['VERSION'][0]
        packages[name] = {'version': version, 'licence': ' '.join(fields.get('LICENSE', ['not named'])),
                          'source': f'{fields.get("BASE", [name])[0]}-{version}.src.tar.zst', 'files': files}
    return packages


def packages_text(packages):
    lines = ['The programs and DLLs in the Windows package of Neo98 that are builds of MSYS2',
             '(https://www.msys2.org), by the MSYS2 package they come from: its version, the licence',
             'it names, the files, and the source package MSYS2 built it from, with the recipe and',
             'the patches. MSYS2 keeps the source packages on its server, at the addresses below.', '']
    for name, package in packages.items():
        lines += [f'{name} {package["version"]}', f'    licence: {package["licence"]}', f'    source:  {MSYS2_SOURCES}{package["source"]}',
                  *([f'    files:   {", ".join(package["files"])}'] if package['files'] else []), '']
    return '\n'.join(lines)


def setup_scripts(scripts):
    """The scripts of setup and of updates, as the package has them in
    setup/tools: the host takes itself for a package by them."""
    scripts.mkdir(parents=True, exist_ok=True)
    for name in (*SETUP_FILES, *WINDOWS_SETUP_FILES):
        shutil.copy2(ROOT / 'tools' / name, scripts / name)
    shutil.copytree(ROOT / 'tools/freedos_boot', scripts / 'freedos_boot', dirs_exist_ok=True)


def strip(binary):
    """Without the debug information, which is nine tenths of the file. The
    table of saved states was made from it and names the program by the
    identity of its link, which stays."""
    subprocess.run(['llvm-strip', '--strip-debug', str(binary)], env=neo98.tool_environment(), check=True)


def archive(folder, target):
    """The folder as a zip, the same bytes for the same files."""
    temporary = target.with_name(target.name + f'.{os.getpid()}')
    with zipfile.ZipFile(temporary, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as out:
        for path in sorted(folder.rglob('*')):
            if not path.is_file():
                continue
            entry = zipfile.ZipInfo((Path(folder.name) / path.relative_to(folder)).as_posix(), (1980, 1, 1, 0, 0, 0))
            entry.compress_type = zipfile.ZIP_DEFLATED
            entry.external_attr = 0o644 << 16
            with path.open('rb') as source, out.open(entry, 'w') as stream:
                shutil.copyfileobj(source, stream, 1 << 20)
    temporary.replace(target)
    return target


def build_programs():
    """The two programs of the package, {name in the package: file}. A process
    of its own builds them: tools/native_app.py fixes its flags when it is
    loaded, and the caller may have loaded it for programs with Unicorn."""
    host, cli = PROGRAMS.values()
    subprocess.run([sys.executable, '-c', 'import sys; sys.path.insert(0, "tools")\n'
                    'from native_app import build_fast, build_host\n'
                    f'build_host(name={host!r}); build_fast("neo98_cli.cpp", {cli!r})'],
                   cwd=ROOT, env=dict(os.environ, NEO98_WITH_UNICORN='0'), check=True)
    return programs()


def programs():
    found = {name: ROOT / 'build/native-app' / (built + '.exe') for name, built in PROGRAMS.items()}
    missing = [str(path) for path in found.values() if not path.is_file()]
    if missing:
        raise RuntimeError('Not built: ' + ', '.join(missing) + '; run python tools/windows_app.py without --no-build')
    for path in found.values():
        if b'uc_open' in path.read_bytes():
            raise RuntimeError(f'{path.name} contains Unicorn; the Windows package must not')
    return found


def package(no_build=False, *, release=False):
    if not windows_x64():
        raise RuntimeError('The Windows package requires 64-bit Windows with MSYS2 UCRT64.')
    if release:
        os.environ['NEO98_WITH_HOST_MEDIA'] = '0'
    built = programs() if no_build else build_programs()
    out = ROOT / 'build' / NAME / 'Neo98'
    staging = ROOT / f'build/.{NAME}-{os.getpid()}'
    shutil.rmtree(staging, ignore_errors=True)
    try:
        return assemble(staging, out, built, release)
    finally:
        shutil.rmtree(staging, ignore_errors=True)


def assemble(staging, out, programs, release):
    scripts = staging / 'setup/tools'
    scripts.mkdir(parents=True)
    host, cli = staging / 'Neo98.exe', staging / 'neo98-cli.exe'
    for binary in (host, cli):
        shutil.copy2(programs[binary.name], binary)
        strip(binary)
    built = programs[host.name].parent
    # Without the table of saved states the host keeps no states of Windows
    # programs (tools/native_app.py, state_problems).
    layout = Path(str(programs[host.name]) + '.layout')
    if layout.is_file():
        shutil.copy2(layout, staging / 'Neo98.exe.layout')
    elif release:
        raise RuntimeError('The release host has no state layout and would save no Windows programs; '
                           f'see {layout}-problems')
    else:
        print(f'warning: {layout} is missing; this package saves no states of Windows programs', file=sys.stderr)
    missing = [name for name in OPENED if not (built / name).is_file()]
    if missing:
        raise RuntimeError('Missing beside the host in build/native-app: ' + ', '.join(missing))
    for name in OPENED:
        shutil.copy2(built / name, staging / name)
    for binary in (host, cli):
        windows_dependencies(binary, OPENED)
    toolkit = ROOT / 'build/setup-toolkit'
    if (toolkit / 'manifest.json').is_file():
        shutil.copytree(toolkit, staging / 'toolkit')
    elif release:
        raise RuntimeError('build/setup-toolkit is missing; run python tools/setup_toolkit.py')
    else:
        print('warning: no setup toolkit (tools/setup_toolkit.py); this package cannot install Windows 98', file=sys.stderr)
    setup_scripts(scripts)
    # The programs of the devices service for Windows 98, which the host
    # seeds into C: (tools/host_devices/service.h, SeedFiles).
    from build_host_devices import FILES as device_files
    (staging / 'host-devices').mkdir()
    for name in device_files:
        shutil.copy2(ROOT / 'build/host-devices' / name, staging / 'host-devices' / name)
    release_file(staging)
    updates = ('\nNeo98 looks for new versions on GitHub and installs them when it next starts;\n'
               'Help > Install updates automatically turns that off.\n' if published_version() else '')
    (staging / 'README.txt').write_text(README.format(updates=updates), encoding='utf-8', newline='\r\n')
    shutil.copy2(ROOT / 'COPYING', staging / 'COPYING')
    shutil.copy2(ROOT / 'THIRD_PARTY.md', staging / 'THIRD_PARTY.md')
    shutil.copytree(ROOT / 'LICENSES', staging / 'LICENSES')
    shutil.copy2(ROOT / 'docs/FREEDOS-BOOT.md', staging / 'FREEDOS-BOOT.md')
    # What the MSYS2 packages of the DLLs beside the programs say of themselves.
    prefix = windows_prefix()
    for name in ('sdl2-compat', 'SDL3', 'libiconv', 'vulkan-loader', 'libgcc', 'libwinpthread', 'shaderc'):
        if (prefix / 'share/licenses' / name).is_dir():
            shutil.copytree(prefix / 'share/licenses' / name, staging / 'LICENSES/msys2' / name)
    (staging / PACKAGES_LIST).write_text(packages_text(msys2_packages(staging)), encoding='utf-8', newline='\r\n')
    # The package's own files by name: an update exchanges these and leaves
    # alone what else a person keeps in the folder (tools/update_app.py).
    from update_app import MANIFEST
    names = sorted(path.relative_to(staging).as_posix() for path in staging.rglob('*') if path.is_file())
    (staging / MANIFEST).write_text('\n'.join([*names, MANIFEST]) + '\n', encoding='utf-8', newline='\n')
    if release:
        from check_release_bundle import check as check_bundle, smoke_qemu
        problems = check_bundle(staging)
        if problems:
            raise RuntimeError('Release bundle check failed: ' + ', '.join(problems))
        smoke_qemu(staging / 'toolkit')
    if out.exists():
        shutil.rmtree(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    staging.rename(out)
    packed = archive(out, ROOT / 'build' / (NAME + '.zip'))
    size = sum(p.stat().st_size for p in out.rglob('*') if p.is_file()) / 2**20
    print(f'Windows package: {out} ({size:.0f} MB)\nPackage: {packed} ({packed.stat().st_size / 2**20:.0f} MB)')
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--release', action='store_true', help='check the package as a release is checked')
    args = parser.parse_args()
    package(args.no_build, release=args.release)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
