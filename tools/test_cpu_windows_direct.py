#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The x86 engines of the Windows x64 host that run the guest on the processor.

    python tools/test_cpu_windows_direct.py

Builds tools/test_cpu_windows_direct.cpp against the CPU layer, the engines
(tools/host_windows/direct_cpu.cpp, hv_cpu.cpp) and Unicorn, which runs the
16-bit half of the pair, and runs it with NEO98_CPU=native and then with
NEO98_CPU=hv, which is skipped on a Windows without the feature "Windows
Hypervisor Platform". Needs no Windows 98 files.
"""
if __name__ == '__main__':
    import platform as _platform
    import sys as _sys
    if _sys.platform != 'win32' or _platform.machine().lower() not in ('amd64', 'x86_64'):
        print('SKIP: the direct engine of the Windows host runs on Windows x64 only')
        _sys.exit(77)
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tools'))
import neo98  # noqa: E402

OUT = ROOT / 'build/cpu-windows-direct'


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    env = neo98.tool_environment()
    import native_app
    library = native_app.unicorn_library()
    cache = OUT / 'object-cache'
    engine = [str(path) for path in native_app.fex_objects(native_app.FLAGS, cache)]
    layer = [str(path) for path in native_app.host_layer_functions(cache)]
    binary = OUT / 'test-cpu-windows-direct.exe'
    sources = ['tools/test_cpu_windows_direct.cpp', 'src/x86_cpu.cpp', 'src/x86_cpu_unicorn.cpp',
               'src/x86_address_space.cpp', 'src/x86_cpu_dual.cpp']
    subprocess.run(['clang++', '-std=c++20', '-O1', '-g', '-Isrc', *sources, *engine, *layer,
                    *native_app.unicorn_link(library), '-o', str(binary)], cwd=ROOT, env=env, check=True)
    path = str(library.parent) + os.pathsep + env.get('PATH', '')
    result = subprocess.run([str(binary)], cwd=ROOT, env=dict(env, NEO98_CPU='native', PATH=path),
                            capture_output=True, text=True, timeout=300)
    lines = (result.stdout + result.stderr).splitlines()
    print('\n'.join(lines))
    if result.returncode or not any('CPU WINDOWS DIRECT PASS' in line for line in lines):
        sys.exit('CPU WINDOWS DIRECT FAILED')
    # The engine in the hypervisor, where Windows has the feature turned on.
    result = subprocess.run([str(binary)], cwd=ROOT, env=dict(env, NEO98_CPU='hv', PATH=path),
                            capture_output=True, text=True, timeout=300)
    lines = (result.stdout + result.stderr).splitlines()
    print('\n'.join(lines))
    if result.returncode == 77:
        print('CPU WINDOWS HYPERVISOR SKIP: this Windows offers no hypervisor')
        return
    if result.returncode or not any('CPU WINDOWS HYPERVISOR PASS' in line for line in lines):
        sys.exit('CPU WINDOWS HYPERVISOR FAILED')
    # And the two together: the direct engine with the one in the hypervisor
    # as the second engine of the pair.
    result = subprocess.run([str(binary)], cwd=ROOT, env=dict(env, NEO98_CPU='native+hv', PATH=path),
                            capture_output=True, text=True, timeout=300)
    lines = (result.stdout + result.stderr).splitlines()
    print('\n'.join(lines))
    if result.returncode or not any('CPU WINDOWS PAIR PASS' in line for line in lines):
        sys.exit('CPU WINDOWS PAIR FAILED')

if __name__ == '__main__':
    main()
