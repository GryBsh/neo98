#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the Vulkan renderer offscreen, including screen-space sky depth."""
import os
from pathlib import Path
import platform
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / 'tools')]


def main():
    windows = sys.platform == 'win32' and platform.machine().lower() in ('amd64', 'x86_64')
    if not windows and (sys.platform != 'linux' or platform.machine() != 'x86_64'):
        print('SKIP: Vulkan host requires Linux x64 or Windows x64')
        return 77
    import neo98
    import native_app
    from native_app import vulkan_objects
    out = ROOT / 'build/vulkan-test'
    out.mkdir(parents=True, exist_ok=True)
    objects = vulkan_objects()
    if windows:
        # The renderer is compiled against the POSIX layer of the Windows
        # host; the DLLs it loads go beside the test (docs/WINDOWS-HOST.md).
        binary, prefix = out / 'test.exe', native_app.windows_prefix()
        objects += native_app.host_layer_objects(ROOT / 'build/native-app/object-cache-fast')
        libraries = [str(prefix / 'lib/libvulkan-1.dll.a'), '-fuse-ld=lld', '-static', '-lws2_32', '-liphlpapi']
    else:
        binary, libraries = out / 'test', ['-lvulkan', '-ldl']
    subprocess.run(['clang++', '-std=c++17', '-O2', str(ROOT / 'tools/test_vulkan.cpp'),
                    *map(str, objects), *libraries, '-o', str(binary)],
                   env=neo98.tool_environment(), cwd=ROOT, check=True)
    if windows:
        shaderc = prefix / 'bin/libshaderc_shared.dll'
        native_app.beside(binary, [shaderc])
        native_app.windows_dependencies(binary, [shaderc])
    return subprocess.run([str(binary)], env=dict(os.environ, NEO98_GPU='vulkan')).returncode


if __name__ == '__main__':
    sys.exit(main())
