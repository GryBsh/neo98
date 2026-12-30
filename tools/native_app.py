#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Andreas Horvath
"""Build and exercise the native Windows process runtime on the ARM Mac."""
from contextlib import contextmanager
import hashlib
import json
import os
import platform
import shutil
from pathlib import Path
import re
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tools'))
import neo98

sources = ['x86_vga', 'x86_state', 'x86_state_fields', 'x86_state_machine', 'x86_state_resume', 'x86_dx_driver', 'x86_dx_d3d', 'x86_dx_sound', 'arm64_cpu', 'arm64_unwind', 'x86_screen_lock', 'glide_context', 'x86_glide', 'x86_desktop', 'x86_screen_saver', 'x86_winhelp', 'x86_host_open', 'win16_config_manager', 'win16_common_controls', 'win16_property_sheet', 'x86_dinput_vxd', 'x86_dsound_vxd', 'x86_drwatson', 'x86_ndphlpr', 'x86_shrinker_vxd', 'x86_device_change', 'x86_inet16', 'x86_tsp3216s', 'x86_crypto_provider', 'x86_wsock2', 'win16_toolhelp', 'x86_mscdex', 'cd_audio', 'win16_mmthread', 'win16_mmio', 'win16_mmsystem', 'win16_gdi_entries', 'win16_driver', 'win16_capture', 'x86_thunk_hosted', 'x86_mm_driver', 'x86_print_setup', 'x86_print_draw', 'x86_print_shapes', 'x86_print_bitmaps', 'x86_print_document', 'config_manager', 'x86_kernel_lpt', 'x86_print_spool', 'win16_print', 'gdi_truetype', 'truetype_machine', 'opengl_context', 'x86_opengl', 'x86_print_driver', 'x86_win16_hosted', 'x86_user32_gates', 'x86_gdi32_gates', 'x86_comdlg32_completion', 'x86_win_event', 'x86_registry_hives', 'x86_mmio', 'x86_winmm_completion', 'x86_gdi32_completion', 'x86_user32_completion', 'dos_vm_truetype', 'x86_static_control', 'x86_pif_pages', 'x86_pif_options', 'x86_ddhal', 'x86_pifmgr', 'x86_mixer', 'dos_vm', 'dos_voodoo', 'x86_dos_vm', 'x86_census_imports', 'x86_scroll_dc', 'x86_mci', 'sound_synth', 'x86_midi_out', 'x86_dmusic16', 'win16_sound', 'win16_commdlg', 'x86_session_arena', 'x86_interrupts', 'sound_mixer', 'sound_microphone', 'pc_speaker', 'x86_wave_out', 'x86_wave_in', 'ne_loader', 'win16_dos', 'win16_user', 'win16_metafile', 'win16_shell', 'x86_module_image', 'x86_ddraw_driver', 'x86_mm_timer', 'x86_mm_devices', 'x86_advapi_registry', 'x86_advapi_crypto', 'x86_mdi', 'x86_gdi_fonts', 'x86_gdi_device', 'x86_gdi_paths', 'x86_gdi_metafile', 'x86_user_arrange', 'x86_window_exports', 'x86_window_icon', 'x86_window_info', 'x86_dlgdir', 'x86_user_draw_state', 'x86_user_session', 'x86_gdi_imports', 'x86_accelerators', 'x86_keyboard_translate', 'x86_user_regions', 'x86_dde_params', 'x86_user32_imports', 'x86_cursor', 'x86_animation', 'x86_frame_track', 'x86_kernel_ordinals_b', 'x86_kernel_pipes', 'x86_kernel_ordinals_a', 'x86_dde', 'x86_change_notification', 'x86_process_dword', 'x86_local_handles', 'x86_flat_thunk', 'x86_version16', 'x86_ddraw16', 'x86_dciman16', 'x86_dskapi16', 'x86_tooltip', 'x86_updown', 'x86_property_sheet', 'x86_tab', 'x86_message_box', 'x86_crt_output', 'x86_coordinates', 'x86_monitors', 'x86_multiwait', 'x86_font_create', 'x86_caret', 'x86_edit_menu', 'x86_font_charset', 'x86_font_width', 'x86_font_query', 'x86_shell_search', 'x86_shell_path_syntax', 'x86_keyboard_layout', 'x86_profile', 'profile_files', 'x86_menu_tracking', 'x86_common_init', 'x86_shell_registry', 'x86_shell_icons', 'x86_environment', 'x86_pointer_probe', 'x86_clipboard', 'x86_thread_control', 'x86_time', 'x86_kernel_paths', 'x86_thread_crt', 'x86_properties', 'x86_mapping', 'x86_kernel_objects', 'x86_semaphore', 'win98_crt_args', 'x86_args', 'win98_crt_locale', 'x86_locale', 'x86_hooks', 'virtual_memory', 'x86_memory', 'x86_mutex', 'x86_resources', 'x86_datafile', 'x86_critical', 'x86_activation', 'x86_atoms', 'x86_windows', 'x86_shell', 'x86_listbox', 'x86_combobox', 'x86_window_text', 'x86_user', 'win98_parameters', 'x86_gdi', 'x86_modules', 'win98_nls', 'x86_nls', 'win98_find', 'x86_find', 'x86_heap', 'win98_kernel', 'files', 'system_tree', 'volume', 'x86_files', 'win98_paths', 'win98_printf', 'x86_timers', 'win98_strings', 'x86_position', 'registry', 'registry_persist', 'x86_registry', 'x86_status', 'x86_list', 'win98_tree', 'tree_model', 'x86_tree', 'win_image', 'x86_image', 'win98_arrays', 'x86_common', 'win98_crt', 'fiber', 'win98_dialog', 'dialog_template', 'x86_dialog', 'x86_static_tls', 'x86_threads', 'x86_format', 'x86_crt', 'gdi_font_catalog', 'x86_font_catalog', 'x86_cpu_unicorn', 'x86_cpu_dual', 'x86_address_space', 'x86_app', 'crash_report', 'crash_collect', 'win98_exports', 'pe32', 'user', 'user_draw', 'gdi', 'dib_text', 'dibeng', 'win98_rect', 'text_edit', 'x86_cpu']

# A case of an API switch that does not return must say break; falling into the
# next API's handler would be silent otherwise.
FLAGS = ['-std=c++17', '-O1', '-g', '-fsanitize=address,undefined', '-Werror=implicit-fallthrough']


def export_contract_assets():
    """Public builds use the checked-in API contracts, without Windows media."""
    for name in ('export_contract', 'native_module_exports', 'kernel_unsupported'):
        if not (ROOT / 'src' / ('interface_' + name + '.h')).is_file():
            raise RuntimeError('Missing public API contract: ' + name)


_assets_locked = False


def comparison_assets():
    """Load optional fixtures for internal comparison runners."""
    import importlib
    if not (ROOT / 'tools/unicorn_assets.py').is_file():
        raise RuntimeError('Comparison fixtures are unavailable in the public release; use a runtime-content host')
    # The tests of a host suite run side by side, and the fixtures are files
    # of one folder: one writer at a time, or a tool reads a definition file
    # another test is just writing.
    global _assets_locked
    if _assets_locked:  # a generator that asks again from inside
        importlib.import_module('unicorn_assets').generate()
        return
    import host_lock as fcntl
    (ROOT / 'build').mkdir(exist_ok=True)
    with open(ROOT / 'build/comparison-assets.lock', 'w') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        _assets_locked = True
        try:
            importlib.import_module('unicorn_assets').generate()
        finally:
            _assets_locked = False


def unicorn_library():
    """The Unicorn the C++ runners link against: our own build of the pinned tree.

    The pip package's library cannot carry the patches the host needs, so
    tools/build_unicorn_host.py builds third_party/unicorn itself. It returns
    the existing file when its stamp still matches, so this costs nothing in a
    warm tree and builds itself in a fresh checkout. Python tools that
    `import unicorn` keep using the pip package.
    """
    if without_unicorn():
        return None
    from build_unicorn_host import library
    if windows_x64():
        # The link takes the import library; the DLL goes beside the program
        # (engine_runtime), where Windows looks for it first.
        return Path(str(library()) + '.a')
    return library()


def native_x64():
    return sys.platform == 'linux' and platform.machine() == 'x86_64'


def windows_x64():
    """The Windows host: x86-64, built with clang of MSYS2 UCRT64; its
    engines are those of windows_engine (docs/WINDOWS-HOST.md)."""
    return sys.platform == 'win32' and platform.machine().lower() in ('amd64', 'x86_64')


# The values of NEO98_CPU that run the guest on the processor of a Windows
# x64 host.
WINDOWS_PROCESSOR_ENGINES = ('native', 'hv', 'native+hv')


def without_unicorn():
    """Whether the runtime is built without Unicorn: always on Linux x64,
    whose native engine runs everything, and on Windows x64 with
    NEO98_WITH_UNICORN=0. The programs of the Windows package are built so
    (tools/windows_app.py): they have the two engines of the PC and say so
    where Windows lacks the hypervisor (tools/host_windows/engines.h)."""
    return native_x64() or (windows_x64() and os.environ.get('NEO98_WITH_UNICORN') == '0')


def windows_hypervisor():
    """Whether this Windows offers its hypervisor to a program: the feature
    "Windows Hypervisor Platform" is turned on. The host asks the same way
    (tools/host_windows/hv_cpu.cpp, WindowsHypervisorUsable)."""
    if not windows_x64() or os.environ.get('NEO98_HYPERVISOR') == '0':
        return False
    import ctypes
    try:
        library = ctypes.WinDLL('WinHvPlatform.dll')
        ctypes.WinDLL('WinHvEmulation.dll')
    except OSError:
        return False
    answer = (ctypes.c_ubyte * 256)()
    written = ctypes.c_uint32(0)
    # WHvCapabilityCodeHypervisorPresent is 0; the answer is a BOOL.
    return library.WHvGetCapability(0, answer, len(answer), ctypes.byref(written)) >= 0 and any(answer[:4])


def windows_engine():
    """The value of NEO98_CPU the Windows x64 host goes by: auto without
    one, which is native+hv where Windows has the hypervisor and Unicorn
    where not (docs/WINDOWS-HOST.md)."""
    return os.environ.get('NEO98_CPU') or 'auto'


def direct_cpu():
    """Whether guest code runs on the processor itself: always on Linux x64,
    on Windows x64 with NEO98_CPU=native (tools/host_windows/direct_cpu.cpp),
    hv (hv_cpu.cpp, in the hypervisor) or native+hv (both, the second for
    16-bit code), and with auto or no value where Windows has the
    hypervisor. The host then sees none of what the guest does between two
    gates."""
    if native_x64():
        return True
    wanted = windows_engine()
    return windows_x64() and (wanted in WINDOWS_PROCESSOR_ENGINES or (wanted == 'auto' and windows_hypervisor()))


def executable(name):
    """The file name of a runner: Windows starts only what ends in .exe."""
    return name + '.exe' if sys.platform == 'win32' else name


def private_name(binary):
    """The name this process links `binary` under before it moves it into
    place. On Windows that name has to end in .exe as well."""
    if sys.platform == 'win32':
        return binary.parent / f'.{os.getpid()}.{binary.name}'
    return binary.parent / f'.{binary.name}.{os.getpid()}'


def put_program(fresh, target):
    """os.replace for a program or a library beside it. Windows neither
    replaces nor deletes the file of a program that runs, as a test does
    while another builds, but it renames it: the old file moves aside, and a
    later build removes it once nothing runs from it."""
    fresh, target = Path(fresh), Path(target)
    if sys.platform != 'win32':
        os.replace(fresh, target)
        return
    for old in target.parent.glob(f'.{target.name}.*.old'):
        try:
            old.unlink()
        except OSError:
            pass
    try:
        os.replace(fresh, target)
    except PermissionError:
        os.replace(target, target.with_name(f'.{target.name}.{os.getpid()}.{time.monotonic_ns()}.old'))
        os.replace(fresh, target)


def fiber_source():
    if windows_x64():
        return ROOT / 'src/fiber_x86_64_windows.S'
    return ROOT / ('src/fiber_x86_64.S' if native_x64() else 'src/fiber_aarch64.S')


# _USE_MATH_DEFINES: M_PI and its kin, which a POSIX system has in <cmath>.
HOST_LAYER_FLAGS = ['-D_FILE_OFFSET_BITS=64', '-D_WIN32_WINNT=0x0A00', '-D_USE_MATH_DEFINES']
HOST_LAYER_LIBRARIES = ['-lws2_32', '-liphlpapi']


def host_layer_objects(cache):
    """What every runner links beside the runtime for its host system. On
    Windows that is the POSIX layer of tools/host_windows: the functions the
    runtime and the hosts call and MinGW does not have. They are compiled
    without the layer's own headers, against the real ones of Windows."""
    if not windows_x64():
        return []
    return [*host_layer_functions(cache), windows_resources()]


def host_layer_functions(cache):
    from native_build import compile_objects
    return compile_objects(ROOT, sorted((ROOT / 'tools/host_windows').glob('posix_*.cpp')),
                           ['-std=c++17', '-O2', '-g', *HOST_LAYER_FLAGS, '--no-default-config'],
                           neo98.tool_environment(), cache)


def host_layer_config():
    """Give every compile for this PC the POSIX layer, also one that names
    none of it: many tests call clang++ themselves, with the flags of a POSIX
    system. clang reads a configuration file named after its target from the
    folder that neo98.tool_environment names once the file is there. So the
    layer reaches a program for this PC and none for the guest, and
    --no-default-config keeps it from a file that wants the real headers of
    Windows. A "$" line is for links only, after the files of the command.
    The stack is that of Linux and macOS, where a test keeps the whole
    machine on it; Windows gives a program 1 MiB.
    Each build and the test runner call this first, so that the result does
    not depend on what ran before. The folder is named after the text of the
    file: the object cache knows a compile by its environment, which names
    that folder."""
    if not windows_x64():
        return
    top = neo98.HOST_LAYER
    top.mkdir(parents=True, exist_ok=True)
    objects = host_layer_functions(ROOT / 'build/native-app/object-cache-fast')
    archive, fresh = top / 'libneo98posix.a', top / f'.libneo98posix.{os.getpid()}.a'
    try:
        subprocess.run(['llvm-ar', 'rcsD', str(fresh), *map(str, objects)], check=True,
                       env=neo98.tool_environment())
        if not archive.is_file() or archive.read_bytes() != fresh.read_bytes():
            os.replace(fresh, archive)
    finally:
        fresh.unlink(missing_ok=True)
    lines = ['# Written by tools/native_app.py (host_layer_config).', *HOST_LAYER_FLAGS,
             f'"-I{(ROOT / "tools/host_windows/posix").as_posix()}"', f'"${archive.as_posix()}"',
             *('$' + library for library in HOST_LAYER_LIBRARIES), '$-Wl,--stack,8388608']
    text = '\n'.join(lines) + '\n'
    name = hashlib.sha256(text.encode()).hexdigest()[:12]
    for file, content in ((top / name / neo98.HOST_LAYER_CONFIG, text), (top / 'current', name + '\n')):
        if not file.is_file() or file.read_text(encoding='utf-8') != content:
            file.parent.mkdir(exist_ok=True)
            fresh = file.parent / f'.{file.name}.{os.getpid()}'
            fresh.write_text(content, encoding='utf-8', newline='\n')
            os.replace(fresh, file)


def windows_resources():
    """The resources of a Windows program as an object to link: the manifest
    (tools/host_windows/neo98.manifest) and the icon, made from
    docs/images/icon.png. Rebuilt when either changes."""
    import hashlib
    manifest, picture = ROOT / 'tools/host_windows/neo98.manifest', ROOT / 'docs/images/icon.png'
    out = ROOT / 'build/native-app/windows-resources'
    out.mkdir(parents=True, exist_ok=True)
    stamp = hashlib.sha256(manifest.read_bytes() + picture.read_bytes() + b'resources 1').hexdigest()
    target, mark = out / 'resources.o', out / 'resources.stamp'
    if target.is_file() and mark.is_file() and mark.read_text() == stamp:
        return target
    from PIL import Image
    icon = out / f'.{os.getpid()}.neo98.ico'
    Image.open(picture).convert('RGBA').save(icon, format='ICO', sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (256, 256)])
    os.replace(icon, out / 'neo98.ico')
    script = out / 'resources.rc'
    # 24 is RT_MANIFEST; SDL takes the first icon of the program for its window.
    script.write_text(f'1 ICON "{(out / "neo98.ico").as_posix()}"\n1 24 "{manifest.as_posix()}"\n', encoding='utf-8')
    temporary = out / f'.{os.getpid()}.resources.o'
    subprocess.run(['llvm-windres', str(script), '-O', 'coff', '-o', str(temporary)], cwd=ROOT,
                   env=neo98.tool_environment(), check=True)
    put_program(temporary, target)
    mark.write_text(stamp)
    return target


def engine_link_flags(library):
    """The link flags of a runner for its engine and its system libraries."""
    if windows_x64():
        # One program file that needs nothing of MSYS2 at run time: the C++
        # runtime and winpthreads are linked in. Unicorn stays a DLL.
        return ['-fuse-ld=lld', '-static', *HOST_LAYER_LIBRARIES]
    return ['-Wl,-rpath,' + str(library.parent)] if library else ['-ldl', '-pthread']


def engine_runtime(binary, library, linked=None):
    """Put what the runner loads when it starts beside it: on Windows the
    Unicorn DLL, which has no rpath to be found by. `linked` is the file a
    link has just written and not yet given the name `binary`, which on a
    first build is the only one there is."""
    if not windows_x64():
        return
    if library is not None:
        source, target = library.parent / 'libunicorn.dll', Path(binary).parent / 'libunicorn.dll'
        if not target.is_file() or target.read_bytes() != source.read_bytes():
            temporary = target.parent / f'.{os.getpid()}.libunicorn.dll'
            shutil.copyfile(source, temporary)
            put_program(temporary, target)
    windows_dependencies(binary, image=linked)


def windows_prefix():
    """The folder of MSYS2 the compiler is in, e.g. C:/msys64/ucrt64."""
    compiler = shutil.which('clang++', path=neo98.tool_environment()['PATH'])
    return Path(compiler).resolve().parent.parent


def windows_dependencies(binary, loaded=(), image=None):
    """Put every DLL of MSYS2 beside `binary` that it needs to start outside
    an MSYS2 shell: what the program imports, what `loaded` (DLLs beside it
    that are opened by name while it runs) import, and what those import in
    turn. Unicorn is built with gcc and brings libgcc_s_seh-1.dll and
    libwinpthread-1.dll along. A DLL of Windows is in no folder of MSYS2 and
    stays where it is. The Unicorn beside the program is Neo98's own build,
    never the one MSYS2 has under the same name. `image` is the program's
    file while it does not have its name yet."""
    environment = neo98.tool_environment()
    folder, source = Path(binary).parent, windows_prefix() / 'bin'
    pending, seen = [Path(image or binary), *(folder / Path(name).name for name in loaded)], set()
    while pending:
        file = pending.pop()
        if file.name.lower() in seen:
            continue
        seen.add(file.name.lower())
        listing = subprocess.run(['llvm-objdump', '-p', str(file)], env=environment, capture_output=True,
                                 text=True, check=True).stdout
        for name in re.findall(r'DLL Name: (\S+)', listing):
            if name.lower() != 'libunicorn.dll' and (source / name).is_file():
                beside(binary, [source / name])
            if (folder / name).is_file():
                pending.append(folder / name)


def windows_sdl():
    """SDL2 of MSYS2 for the Windows window host: the include flags, the
    import library and the DLLs the program loads when it starts. sdl2-config
    is a shell script and names MSYS paths, so the files are taken from the
    folder of the compiler. SDL2 there is sdl2-compat, which loads SDL3, and
    SDL3 loads iconv."""
    prefix = windows_prefix()
    include, library = prefix / 'include/SDL2', prefix / 'lib/libSDL2.dll.a'
    runtime = [prefix / 'bin' / name for name in ('SDL2.dll', 'SDL3.dll', 'libiconv-2.dll')]
    runtime = [path for path in runtime if path.is_file()]
    if not (include / 'SDL.h').is_file() or not library.is_file() or not runtime:
        raise RuntimeError('Missing SDL2. In MSYS2 UCRT64: pacman -S mingw-w64-ucrt-x86_64-sdl2-compat')
    return ['-I' + include.as_posix()], library, runtime


def beside(binary, files):
    """Copies of `files` beside `binary`, renewed when they differ."""
    for source in files:
        target = Path(binary).parent / source.name
        if target.is_file() and target.stat().st_size == source.stat().st_size \
                and target.stat().st_mtime_ns == source.stat().st_mtime_ns:
            continue
        temporary = target.parent / f'.{os.getpid()}.{source.name}'
        shutil.copy2(source, temporary)
        put_program(temporary, target)


def build_windows_host(name, replaced, sanitized):
    """The window host of Windows, tools/neo98_windows.cpp: the runtime of
    build_fast with SDL2 and the Win32 part of the window
    (tools/host_windows/window_shell.cpp, the window of the saved states,
    tools/host_windows/state_window.cpp, the windows of the seamless view,
    tools/host_windows/seamless_shell.cpp, and the window of setup,
    tools/host_windows/setup_window.cpp), which is compiled without
    the POSIX layer. docs/WINDOWS-HOST.md."""
    host_layer_config()
    if sanitized:
        raise RuntimeError('The Windows host has no sanitizer build')
    from native_build import compile_objects
    # The programs of the devices service for Windows 98 (NEO98HW.EXE, the
    # Camera program and its drivers), which the host seeds into C:.
    from build_host_devices import build as build_hardware_manager
    build_hardware_manager()
    cflags, library, runtime = windows_sdl()
    # zlib packs the machine of a saved state (tools/host_savestate.h); the
    # others are what the devices of the PC are asked through
    # (tools/host_windows/devices_shell.cpp).
    libraries = [str(library), '-mwindows', '-lole32', '-luuid', '-lgdiplus', '-ldwmapi', '-lcomctl32', '-lz',
                 '-lsetupapi', '-lcfgmgr32', '-lmfuuid']
    # As on Linux: Vulkan unless NEO98_WITH_VULKAN=0 (--gpu none).
    with_vulkan = os.environ.get('NEO98_WITH_VULKAN', '1') == '1'
    if with_vulkan:
        # The loader of MSYS2 goes beside the program, so that the host also
        # starts on a PC without a Vulkan driver; shaderc is opened by name
        # when a program brings a shader (tools/vulkan_program.cpp).
        prefix = windows_prefix()
        loader, shaderc = prefix / 'lib/libvulkan-1.dll.a', prefix / 'bin/libshaderc_shared.dll'
        if not loader.is_file() or not shaderc.is_file() or not (prefix / 'include/vulkan/vulkan.h').is_file():
            raise RuntimeError('Missing Vulkan. In MSYS2 UCRT64: pacman -S mingw-w64-ucrt-x86_64-vulkan-headers '
                               'mingw-w64-ucrt-x86_64-vulkan-loader mingw-w64-ucrt-x86_64-shaderc '
                               'mingw-w64-ucrt-x86_64-glslang, or build with --gpu none')
        cflags = [*cflags, '-DNEO98_WITH_VULKAN']
        libraries.append(str(loader))
        runtime = [*runtime, shaderc]
    shell = compile_objects(ROOT, [ROOT / 'tools/host_windows/window_shell.cpp', ROOT / 'tools/host_windows/state_window.cpp',
                                   ROOT / 'tools/host_windows/seamless_shell.cpp', ROOT / 'tools/host_windows/setup_window.cpp',
                                   ROOT / 'tools/host_windows/devices_shell.cpp'],
                            ['-std=c++17', '-O2', '-g', '-D_WIN32_WINNT=0x0A00', '--no-default-config', *cflags],
                            neo98.tool_environment(), ROOT / 'build/native-app/object-cache-fast')
    # MS-DOS programs, as in the Linux host: the provider is linked in, and
    # the core it opens goes beside the program with its other libraries.
    from build_dosbox_pure import core_dylib
    dos_vm = dos_vm_objects(FAST_FLAGS, ROOT / 'build/native-app/object-cache-fast')
    # The devices service's side of the PC, in the words of the service.
    devices = compile_objects(ROOT, [ROOT / 'tools/host_devices/windows.cpp'], FAST_FLAGS, neo98.tool_environment(),
                              ROOT / 'build/native-app/object-cache-fast')
    cflags = [*cflags, '-DNEO98_WITH_DOSBOX']
    runtime = [*runtime, core_dylib()]
    # -mwindows: no console window opens with the program; started from a
    # terminal it writes there (WindowShell::Console).
    binary = build_fast('neo98_windows.cpp', name, compile_flags=cflags, link_flags=libraries,
                        extra_inputs=[*shell, *dos_vm, *devices, *(vulkan_objects() if with_vulkan else [])], replaced=replaced)
    beside(binary, runtime)
    windows_dependencies(binary, runtime)
    # The tests name the host build/native-app/neo98-host, as it is called on
    # the other systems, and read that file. It is a second name of the same
    # file; Windows starts a program whatever its name ends in.
    plain = binary.with_suffix('')
    if not plain.is_file() or not os.path.samefile(plain, binary):
        fresh = private_name(plain)
        fresh.unlink(missing_ok=True)
        try:
            os.link(binary, fresh)
        except OSError:
            shutil.copy2(binary, fresh)
        put_program(fresh, plain)
    return binary


def runtime_sources():
    return runtime_names(sources)


def dos_vm_objects(flags, cache):
    """The DOS machine: tools/host_dos_vm.cpp, the provider
    over the libretro API, which opens the DOSBox Pure core as a dynamic
    library, one image per session.
    The interactive host always links them; a headless runner asks for them
    with build_test(..., dos_vm=True). The core is built by
    tools/build_dosbox_pure.py and reused while its stamp matches."""
    from build_dosbox_pure import core_dylib, state_identity
    from native_build import compile_objects
    # The core is a dynamic library the provider opens once per session;
    # the provider knows where it lies.
    core = core_dylib()
    objects = compile_objects(ROOT, [ROOT / 'tools/host_dos_vm.cpp'], [*flags, f'-DNEO98_DOSBOX_CORE="{core.relative_to(ROOT).as_posix()}"', f'-DNEO98_DOS_CORE_ID="{state_identity()}"'],
                              neo98.tool_environment(), cache)
    return objects



def run_link(arguments, temporary, env):
    """Run clang++ with the arguments of a link. Windows limits a command line
    to 32767 characters, fewer than the objects of the runtime need, so the
    arguments go through a response file there."""
    if sys.platform != 'win32':
        subprocess.run(['clang++', *arguments], cwd=ROOT, env=env, check=True)
        return
    response = Path(str(temporary) + '.rsp')
    try:
        # Quoted as a GNU command line, which is how clang++ reads the file.
        response.write_text('\n'.join('"' + argument.replace('\\', '\\\\').replace('"', '\\"') + '"'
                                      for argument in arguments) + '\n', encoding='utf-8')
        subprocess.run(['clang++', '@' + str(response)], cwd=ROOT, env=env, check=True)
    finally:
        response.unlink(missing_ok=True)


def link_runner(flags, compile_flags, source, inputs, link_flags, temporary, env):
    """Compile tools/<source> and link it with the given inputs into temporary.

    Compiling and linking in two steps keeps the clang driver from running
    dsymutil: with -g and a source file on the link line it writes a dSYM
    bundle for every runner, costing about a gigabyte of memory and several
    cores per test, and the bundle was deleted right after the link anyway.
    """
    obj = Path(str(temporary) + '.o')
    try:
        subprocess.run(['clang++', *flags, *compile_flags, '-c', str(ROOT / 'tools' / source), '-o', str(obj)],
                       cwd=ROOT, env=env, check=True)
        run_link([*flags, str(obj), *map(str, (i for i in inputs if i is not None)), *link_flags, '-o', str(temporary)],
                 temporary, env)
        sign_for_hypervisor(temporary)
    finally:
        obj.unlink(missing_ok=True)


@contextmanager
def cached_runner(binary, flags, compile_flags, source, inputs, link_flags, env,
                  cache, sidecars=()):
    """Serialize links and reuse only a complete build of these exact inputs.

    The runner uses the object cache too: clang -MD tracks its transitive
    headers, compiler, build environment and revision defines, just as for src/.
    The commit record is written last, after the binary and all sidecars.
    """
    from native_build import build_environment, compile_objects, locked, _hash, _identity, _response_files
    runner, = compile_objects(ROOT, [ROOT / 'tools' / source],
                              [*flags, *compile_flags], env, cache)
    inputs = [Path(i) for i in inputs if i is not None]
    # Explicit file operands on the link line include runtime objects.
    files = [runner, *inputs, *[Path(i) for i in link_flags if Path(i).is_file()]]
    files += [Path(__file__), ROOT / 'tools/native_build.py',
              ROOT / 'tools/state_layout.py', ROOT / 'tools/state_layout_elf.py',
              ROOT / 'tools/state_layout_coff.py',
              ROOT / 'tools/state_frames.py',
              *sorted((ROOT / 'src/state_rules').glob('*')),
              *sorted(Path(env.get('NEO98_STATE_RULES') or ROOT / 'src/state_rules').glob('*'))]
    if sys.platform == 'darwin':
        files.append(ROOT / 'tools/arm64_hypervisor.entitlements')
    if windows_x64():
        files.append(neo98.HOST_LAYER / 'libneo98posix.a')    # on no link line: clang's configuration names it
    key = _identity({'flags': flags, 'compile_flags': compile_flags,
                     'link_flags': list(map(str, link_flags)), 'inputs': list(map(str, inputs)),
                     'environment': build_environment(env), 'response_files': _response_files([*flags, *map(str, link_flags)], ROOT),
                     'files': {str(p): _hash(p) for p in files if p.is_file()}})
    stamp = Path(str(binary) + '.link.json')
    with locked(Path(str(binary) + '.link.lock')):
        reuse = False
        try:
            record = json.loads(stamp.read_text())
            outputs = [binary, *[Path(str(binary) + suffix) for suffix in sidecars]]
            reuse = record['key'] == key and all(
                str(p) in record['outputs'] for p in outputs) and all(
                Path(p).is_file() and _hash(p) == digest
                for p, digest in record['outputs'].items())
        except (OSError, ValueError, KeyError, TypeError):
            pass
        if reuse:
            yield None
            return
        temporary = private_name(binary)
        try:
            run_link([*flags, str(runner), *map(str, inputs), *map(str, link_flags), '-o', str(temporary)],
                     temporary, env)
            sign_for_hypervisor(temporary)
            yield temporary
            outputs = [binary, *[Path(str(binary) + suffix) for suffix in sidecars]]
            if '.layout' in sidecars:
                layout = Path(str(binary) + '.layout')
                if layout.is_file():
                    identity = layout.read_bytes()[28:44].hex()
                    outputs.append(binary.parent / '.state-layouts' / (identity + '.layout'))
            if all(p.is_file() for p in outputs):
                pending = Path(str(temporary) + '.link.json')
                pending.write_text(json.dumps({'key': key, 'outputs': {
                    str(p): _hash(p) for p in outputs}}, sort_keys=True) + '\n')
                os.replace(pending, stamp)
        finally:
            temporary.unlink(missing_ok=True)


def retain_layout(layout):
    """Publish the validated table by image identity before publishing its image.

    Old hosts may ask for their table after another build replaces the host.
    Keep these immutable tables for the lifetime of the build tree.
    """
    identity = layout.read_bytes()[28:44].hex()
    directory = layout.parent / '.state-layouts'
    directory.mkdir(exist_ok=True)
    target = directory / (identity + '.layout')
    temporary = directory / f'.{identity}.{os.getpid()}'
    shutil.copyfile(layout, temporary)
    put_program(temporary, target)


def sign_for_hypervisor(binary):
    """Ad-hoc signature with the entitlement Hypervisor.framework asks for.
    ARM64 programs run in a machine of that framework
    (tools/host_arm64_cpu.cpp, docs/ARM64-APPS.md); without the entitlement
    hv_vm_create refuses and such a program does not start. x86 programs do
    not need it."""
    if sys.platform != 'darwin':
        return
    subprocess.run(['codesign', '--force', '--sign', '-', '--entitlements',
                    str(ROOT / 'tools/arm64_hypervisor.entitlements'), str(binary)], check=True, capture_output=True)


def arm64_objects(flags, cache):
    """The machine of ARM64 processes on macOS and its framework."""
    if sys.platform != 'darwin':
        return [], []
    from native_build import compile_objects
    objects = compile_objects(ROOT, [ROOT / 'tools/host_arm64_cpu.cpp'], flags, neo98.tool_environment(), cache)
    # The ARM64 forms of DDRAW.DLL and DSOUND.DLL travel in the runner
    # (tools/host_arm64_modules.cpp).
    import arm64_dx
    arm64_dx.system_modules()
    objects += compile_objects(ROOT, [ROOT / 'tools/host_arm64_modules.cpp'], flags, neo98.tool_environment(), cache)
    return objects, ['-framework', 'Hypervisor']


def arm64_table():
    """build/generated/arm64_api_table.inc, which src/arm64_cpu.cpp includes."""
    import arm64_sdk
    arm64_sdk.generate_table()

def stamp_flags(flags):
    """Git revision and build flags for the crash report, defined for the tool source only.

    They are appended to the final compile of tools/<runner>.cpp, never to the
    shared runtime objects, so a new commit does not invalidate the object cache.

    """
    try:
        revision = subprocess.check_output(['git', 'rev-parse', '--short', 'HEAD'], cwd=ROOT,
                                           text=True, stderr=subprocess.DEVNULL).strip()
        if subprocess.check_output(['git', 'status', '--porcelain'], cwd=ROOT, text=True,
                                   stderr=subprocess.DEVNULL).strip():
            revision += '+local changes'
    except Exception:
        revision = 'unknown'
    return [f'-DNEO98_REVISION="{revision}"', '-DNEO98_BUILD_FLAGS="' + ' '.join(flags) + '"']


def host_metal_objects(flags, cache):
    """The Metal rasterizer behind the Direct3D HAL, tools/host_metal.mm, and
    the frameworks it links against. Only the macOS host has it; the runners
    of other platforms keep the display driver without a HAL. """
    if sys.platform != 'darwin':
        return [], []
    from native_build import compile_objects
    objects = compile_objects(ROOT, [ROOT / 'tools/host_metal.mm'], [*flags, '-fobjc-arc'],
                              neo98.tool_environment(), cache)
    # The shader translation of the backend, plain C++ of the host.
    objects += compile_objects(ROOT, [ROOT / 'src/d3d_shader_msl.cpp'], flags, neo98.tool_environment(), cache)
    return objects, ['-framework', 'Metal', '-framework', 'Foundation']


def with_host_media(host_media=None):
    """Host media (Kodi on the host, Media Center 98, the add-on service.neo98)
    is a gimmick for the phone and the tablet and stays out of the usual
    build: NEO98_WITH_HOST_MEDIA=1 (or host_media=True) builds it in."""
    return host_media if host_media is not None else os.environ.get('NEO98_WITH_HOST_MEDIA') == '1'


def host_menu_objects(flags, cache, host_media=False):
    """The macOS menu bar of the host window, tools/host_menu.mm: restart,
    crash report, CD-ROM, drive D:, scale and full screen, and the setup
    assistant and settings window of the app, tools/host_setup.mm. Only the
    SDL host links them. docs/BUILDING.md."""
    if sys.platform != 'darwin':
        return [], []
    from native_build import compile_objects
    objects = compile_objects(ROOT, [ROOT / 'tools/host_menu.mm', ROOT / 'tools/host_setup.mm',
                                     ROOT / 'tools/host_seamless.mm', ROOT / 'tools/host_scroll_watch.mm',
                                     ROOT / 'tools/host_dock.mm',
                                     ROOT / 'tools/host_pasteboard.mm', ROOT / 'tools/host_game_menu.mm',
                                     ROOT / 'tools/host_state_window.mm', ROOT / 'tools/host_devices/macos.mm',
                                     ROOT / 'tools/host_microphone_mac.mm',
                                     *([ROOT / 'tools/host_media/picture_macos.mm', ROOT / 'tools/host_media/capture_macos.mm']
                                       if host_media else [])],
                              [*flags, '-fobjc-arc'], neo98.tool_environment(), cache)
    frameworks = ['-framework', 'AppKit', '-framework', 'QuartzCore', '-framework', 'UniformTypeIdentifiers', '-framework', 'CoreWLAN', '-framework', 'CoreLocation', '-framework', 'IOKit', '-framework', 'AVFoundation', '-framework', 'CoreMedia', '-framework', 'CoreVideo']
    if host_media:
        frameworks += ['-framework', 'ImageIO', '-framework', 'ScreenCaptureKit']
    return objects, frameworks


def fex_objects(flags, cache):
    """FEXCore behind X86::Cpu, the engine of 32-bit processes on the macOS
    host (tools/host_fex_cpu.cpp). Always linked on
    macOS; tools/build_fex_host.py builds the patched libraries the first time.
    NEO98_CPU=unicorn goes back to Unicorn at run time, and NEO98_WITH_FEX=0
    leaves FEXCore out of the link altogether."""
    if native_x64():
        from native_build import compile_objects
        return compile_objects(ROOT, [ROOT / 'tools/host_native_cpu.cpp', ROOT / 'tools/direct_bridge.S'], flags, neo98.tool_environment(), cache)
    if windows_x64():
        # Flat 32-bit code on the processor itself, chosen at run time with
        # NEO98_CPU=native (tools/host_windows/direct_cpu.cpp), and every
        # kind of code in a virtual machine of Windows with NEO98_CPU=hv
        # (tools/host_windows/hv_cpu.cpp). Compiled like the POSIX layer,
        # against the real headers of Windows.
        from native_build import compile_objects
        return compile_objects(ROOT, [ROOT / 'tools/host_windows/direct_cpu.cpp', ROOT / 'tools/host_windows/direct_bridge.S',
                                      ROOT / 'tools/host_windows/hv_cpu.cpp'],
                               ['-O2', '-g', *HOST_LAYER_FLAGS, '--no-default-config', '-mfsgsbase', '-mfxsr'],
                               neo98.tool_environment(), cache)
    if sys.platform != 'darwin' or os.environ.get('NEO98_WITH_FEX') == '0':
        return []
    import build_fex_host
    from native_build import compile_objects
    libraries = build_fex_host.libraries()
    objects = compile_objects(ROOT, [ROOT / 'tools/host_fex_cpu.cpp'], [*flags, *build_fex_host.compile_flags()],
                              neo98.tool_environment(), cache)
    return [*objects, *libraries]


def test_engines():
    """The x86 engines a test runs its checks on, one after the other: FEX
    and Unicorn on macOS, the native CPU on Linux x64 and where NEO98_CPU
    asks for it on Windows x64, Unicorn elsewhere. The names are values of
    NEO98_CPU (src/x86_cpu.cpp, ProcessCpuBackend)."""
    if direct_cpu():
        return (windows_engine(),) if windows_x64() else ('native',)
    if sys.platform == 'darwin':
        return ('fex', 'unicorn')
    return ('unicorn',)


# Every engine name a test accepts on its command line (--cpu, --engine).
ENGINE_NAMES = ('fex', 'unicorn', 'native', 'hv', 'native+hv', 'auto')


def process_engine():
    """The engine a runner built by this module gives a 32-bit process:
    'fex' on macOS unless NEO98_CPU=unicorn or NEO98_WITH_FEX=0 say
    otherwise, 'native' on Linux x64 and 'unicorn' on other platforms
    (src/x86_cpu.h, ProcessCpuBackend)."""
    if native_x64():
        return os.environ.get('NEO98_CPU', 'native')
    if os.environ.get('NEO98_CPU') == 'fex':
        return 'fex'
    if sys.platform != 'darwin' or os.environ.get('NEO98_CPU') == 'unicorn' or os.environ.get('NEO98_WITH_FEX') == '0':
        return 'unicorn'
    return 'fex'


def engine_link_extra():
    """What a test that links its own runner against the sanitized runtime
    objects adds to its link line for the second engine: the FEXCore
    provider and its libraries when fex_objects builds them, else nothing."""
    return fex_objects(FLAGS, ROOT / 'build/native-app/object-cache')


def runtime_names(names):
    """The runtime sources of names a test links on this platform: all of
    them, but on Linux x64, where the runtime runs x86 code on the native CPU,
    and in a Windows build without Unicorn (without_unicorn), without the
    Unicorn provider."""
    return [name for name in names if not (without_unicorn() and name == 'x86_cpu_unicorn')]


def engine_flags():
    """The compile flags a test adds when it compiles runtime sources of its
    own: on Linux x64 the runtime has no Unicorn."""
    return ['-DNEO98_NO_UNICORN'] if without_unicorn() else []


def unicorn_link(library):
    """Unicorn on the link line of a test runner: the library and its rpath.
    The runtime on Linux x64 has no Unicorn; its runner links the system
    libraries of the native engine instead, which engine_link_extra adds."""
    if native_x64():
        return ['-ldl', '-pthread']
    if windows_x64():
        # The tests name the library of the Python package of the other
        # systems; here it is the one the hosts link.
        library = unicorn_library()
        return [*([str(library)] if library else []), *engine_link_flags(library)]
    return [str(library), '-Wl,-rpath,' + str(Path(library).parent)]


def runtime_objects(content=False):
    """Compile the shared runtime once; objects follow `sources`, fiber first.

    content: compiled as the hosts are (tools/runner_windows.py FLAGS), so
    the tables come from setup's drive C: when the runner starts
    (tools/runner_windows_data.h) instead of the headers of build/generated
    that only the import tools of the private repository make. A runner
    linked against these objects loads them before it starts a guest."""
    from native_build import compile_objects
    arm64_table()
    out = ROOT / 'build/native-app'
    out.mkdir(exist_ok=True)
    if content:
        import runner_windows
    return compile_objects(ROOT,
        [fiber_source(), *[ROOT / 'src' / f'{s}.cpp' for s in runtime_sources()]],
        [*FLAGS, *runner_windows.FLAGS] if content else FLAGS, neo98.tool_environment(),
        out / ('object-cache-content' if content else 'object-cache'))


def object_directory(content=False):
    """The runtime objects under the <source>.cpp.o names the guests link
    against; content as runtime_objects."""
    objects = runtime_objects(content)
    directory = ROOT / ('build/native-app/objects-content' if content else 'build/native-app/objects')
    directory.mkdir(parents=True, exist_ok=True)
    for name, artifact in zip([fiber_source().name + '.o'] + [f'{s}.cpp.o' for s in runtime_sources()], objects):
        link = directory / name
        if sys.platform == 'win32':
            # A hard link: Windows keeps symbolic links for administrators.
            if link.is_file() and os.path.samefile(link, artifact):
                continue
            temporary = directory / f'.{name}.{os.getpid()}'
            temporary.unlink(missing_ok=True)
            os.link(artifact, temporary)
            os.replace(temporary, link)
            continue
        if link.is_symlink() and os.readlink(link) == str(artifact):
            continue
        # Several tests at once ask for the directory: each link is replaced
        # in one step, so none of them sees a name missing.
        temporary = directory / f'.{name}.{os.getpid()}'
        temporary.unlink(missing_ok=True)
        temporary.symlink_to(artifact)
        os.replace(temporary, link)
    return directory


def build_test(source, name, *, prepare_assets=True, dos_vm=False, vulkan=None):
    host_layer_config()
    # Sources include generated headers. Materialise the cheap ones even when
    # the caller asked to skip the generators, otherwise the compile fails and
    # the caller silently keeps whatever runner was built last.
    from serialui_assets import generate as serialui_assets
    serialui_assets()
    export_contract_assets()
    neo98.marlett_assets()
    neo98.user_resource_assets()
    if prepare_assets:
        neo98.win98_assets();neo98.text_assets();neo98.user_assets();neo98.frame_control_assets()
        neo98.dialog_assets();neo98.registry_assets()
        comparison_assets()
        neo98.message_table_assets()
    out = ROOT / 'build/native-app'
    out.mkdir(exist_ok=True)
    binary = out / executable(name)
    library = unicorn_library()
    env = neo98.tool_environment()
    objects = runtime_objects()
    metal, frameworks = host_metal_objects(FLAGS, out / 'object-cache')
    extra = dos_vm_objects(FLAGS, out / 'object-cache') if dos_vm else []
    # DOS probes use the same GPU selection as the desktop host. Without
    # this, NEO98_PROBE_GPU silently installs no backend on Linux.
    with_vulkan = native_x64() and (vulkan if vulkan is not None else
                                  dos_vm and os.environ.get('NEO98_WITH_VULKAN', '1') == '1')
    gpu_flags = ['-DNEO98_WITH_VULKAN'] if with_vulkan else []
    if with_vulkan:
        extra += vulkan_objects()
        frameworks += ['-lvulkan']
    extra += fex_objects(FLAGS, out / 'object-cache')
    extra += host_layer_objects(out / 'object-cache')
    machine, machine_frameworks = arm64_objects(FLAGS, out / 'object-cache')
    extra += machine
    frameworks = [*frameworks, *machine_frameworks]
    # Two tests may want the same runner at the same time: link to a private
    # name and move it into place, so neither reads a half-written binary.
    temporary = private_name(binary)
    link_runner(FLAGS, [*stamp_flags(FLAGS), *gpu_flags], source, [*objects, *metal, *extra, library],
                [*engine_link_flags(library), *frameworks], temporary, env)
    put_program(temporary, binary)
    engine_runtime(binary, library)
    return binary


FAST_FLAGS = ['-std=c++17', '-O2', '-g', '-Werror=implicit-fallthrough']
if windows_x64():
    # The headers of tools/host_windows/posix come before those of MinGW and
    # add what POSIX has and Windows lacks (docs/WINDOWS-HOST.md). The
    # sanitizers stay out: the layer replaces free(), which the address
    # sanitizer of Windows has to replace itself.
    WINDOWS_FLAGS = [*HOST_LAYER_FLAGS, '-Itools/host_windows/posix']
    FLAGS = [flag for flag in FLAGS if not flag.startswith('-fsanitize')] + WINDOWS_FLAGS
    FAST_FLAGS += WINDOWS_FLAGS
    # As on Linux x86-64 below: the chain of a waiting thread follows the
    # frame pointers of its host stack, which x86-64 drops at -O2.
    FAST_FLAGS += ['-fno-omit-frame-pointer', '-mno-omit-leaf-frame-pointer']
if without_unicorn():
    FLAGS += ['-DNEO98_NO_UNICORN']
    FAST_FLAGS += ['-DNEO98_NO_UNICORN']
if native_x64():
    # The chain of a waiting thread (MachineState::Chains, the step
    # wstate=chains) follows the frame pointers of its host stack, which
    # ARM64 always keeps and x86-64 drops at -O2.
    FAST_FLAGS += ['-fno-omit-frame-pointer', '-mno-omit-leaf-frame-pointer']
# The sources of src/ in the optimised builds keep every variable with static
# storage whole and at one address: the layout table of a saved state reads
# them out of the debug information (tools/state_layout.py), and the pass
# that splits a static structure into its members, or shrinks a static to a
# flag, leaves pieces the debug information no longer describes. The table's
# check takes the table away should the compiler stop honouring this.
# Measured 2026-10-15 (tools/bench_dispatch.py, two rounds each): with the
# pass the fixtures moved by -5 to +1 % and Pinball by about -4 % CPU per API
# call, within the noise of a loaded machine; the flag stays.
STATE_FLAGS = ['-mllvm', '-opt-disable=globalopt', '-mllvm', '-opt-bisect-verbose=0']
if native_x64():
    # LLVM 18 runs O2 through an explicit pipeline without globalopt.
    # The globals then retain the objects described by their DWARF types.
    STATE_FLAGS = ['-fstandalone-debug', '--neo98-state-layout']
if windows_x64():
    # As on Linux, with the clang of MSYS2, which takes the pass out by name.
    # DWARF 5: a variable without a linkage name is found through its entry
    # in .debug_addr (tools/state_layout_coff.py).
    STATE_FLAGS = ['-gdwarf-5', '-fstandalone-debug', *STATE_FLAGS]
    # What the table reads besides the objects: the identity of the link and
    # the linker's map, which lld writes beside the program by default.
    STATE_LINK_FLAGS = ['-Wl,--build-id', '-Wl,-Xlink=-map']


def state_layout(binary, cache_name='object-cache-fast'):
    """The table of the fields of a saved state beside the host
    (tools/state_layout.py). It belongs to this
    very link of the program.

    Saved states are an extra, so their guards never stop a build. A pointer
    the table can neither follow nor find a rule for, or a function that
    runs the guest without its line in src/state_rules/frames.calls, leaves
    the host without a table: it runs as ever and refuses to save Windows
    programs, with the reason. What is missing goes to
    <binary>.layout-problems; the state tests ask for the table and fail."""
    env = dict(os.environ, NEO98_STATE_OBJECT_CACHE=str(ROOT / 'build/native-app' / cache_name))
    # Of the optimised build only for the frames: who is inlined into whom
    # is the compiler's decision, and the list is that of the build people run.
    found = state_guards(binary, env, frames=cache_name == 'object-cache-fast')
    state_problems(binary, found)


def state_guards(binary, env, frames=True, output=None):
    """Run the two guards of saved states; what they miss, as lines.

    The table (tools/state_layout.py) is written beside the binary or to
    output. The second guard: every function that runs the guest, calls into
    it or suspends a thread has its line in src/state_rules/frames.calls,
    which says what a saved state does with a thread inside it
    (tools/state_frames.py)."""
    found = []
    # readelf, nm and objdump in English: a German locale writes "Build-ID".
    env = dict(env, LC_ALL='C')
    if sys.platform == 'win32':
        env['PYTHONUTF8'] = '1'     # the sources and rules, whatever the code page of this PC
    command = [sys.executable, str(ROOT / 'tools/state_layout.py'), '--binary', str(binary)]
    result = subprocess.run([*command, *(['--output', str(output)] if output else [])],
                            env=env, capture_output=True, text=True)
    if result.returncode:
        found.append('state layout: add a rule in src/state_rules/ or type the pointer')
        found += (result.stdout + result.stderr).splitlines()
    if frames:
        result = subprocess.run([sys.executable, str(ROOT / 'tools/state_frames.py'), '--binary', str(binary)],
                                env=env, capture_output=True, text=True)
        if result.returncode:
            found.append('state frames: give the function its line in src/state_rules/frames.calls '
                         '')
            found += (result.stdout + result.stderr).splitlines()
    return found


def state_problems(binary, found):
    """Without a complete table the host keeps no Windows states and says why."""
    problems = Path(str(binary) + '.layout-problems')
    problems.unlink(missing_ok=True)
    if not found:
        return
    Path(str(binary) + '.layout').unlink(missing_ok=True)
    problems.write_text('\n'.join(found) + '\n')
    print(f'warning: {Path(binary).name} cannot save Windows programs; see {problems}', file=sys.stderr)
    for line in found[:12]:
        print('  ' + line, file=sys.stderr)


def release_dependencies(objects, cache, binary):
    """Reject Windows fixture headers in the objects selected for this link."""
    from check_release_embedded import check_dependencies
    from native_build import SELECTED_ENTRIES
    dependencies = set()
    selected = {Path(obj).stem for obj in objects}
    matched = set()
    # Objects compiled in this process: exactly the entries of this build.
    unknown = set()
    for obj in objects:
        entries = SELECTED_ENTRIES.get(str(obj))
        if not entries:
            unknown.add(Path(obj).stem)
            continue
        for entry in entries:
            record = json.loads(Path(entry).read_text())
            matched.add(record['object_sha256'])
            dependencies.update(record['dependencies'])
    # Other objects: every cache entry that produced those bytes.
    if unknown:
        for entry in (cache / 'entries').glob('*.json'):
            record = json.loads(entry.read_text())
            if record['object_sha256'] in unknown:
                matched.add(record['object_sha256'])
                dependencies.update(record['dependencies'])
    if matched != selected:
        raise RuntimeError('Missing compiler dependency records for release objects')
    problems = check_dependencies(dependencies)
    if problems:
        raise RuntimeError('\n'.join(problems))
    Path(str(binary) + '.dependencies.json').write_text(json.dumps(sorted(dependencies), indent=2) + '\n')


def build_fast(source, name, *, compile_flags=(), link_flags=(), extra_inputs=(), replaced=None):
    """Link a headless runner against the optimised, non-sanitized runtime.

    Benchmarks (tools/bench_dispatch.py) use it; tests keep the sanitizer build.
    The objects are shared with build_host through object-cache-fast.
    replaced: {name of a source of src/: a changed copy of it}, as in build_host.
    """
    host_layer_config()
    replaced = replaced or {}
    hives_only = source in ('neo98_linux.cpp', 'neo98_cli.cpp', 'neo98_kms.cpp', 'neo98_windows.cpp')
    # The headless probe of the tests and the runner of the Linux session's
    # cursor bounds are built as the hosts are too: they read the tables of
    # drive C: when they start (tools/probe_application.cpp,
    # tools/linux_session.h), so a public checkout builds them without the
    # headers of build/generated.
    content = hives_only or source in ('probe_application.cpp', 'test_cursor_bounds.cpp')
    fast_flags = [*FAST_FLAGS, *(['-DNEO98_RUNTIME_CONTENT'] if content else [])]
    if native_x64():
        os.environ['PATH'] = neo98.tool_environment()['PATH']
    if not content:
        if native_x64():
            neo98.win98_assets(); neo98.text_assets(); neo98.user_assets(); neo98.frame_control_assets()
            neo98.dialog_assets(); neo98.registry_assets(); neo98.message_table_assets()
            comparison_assets()
        from serialui_assets import generate as serialui_assets
        serialui_assets()
        neo98.marlett_assets(); neo98.user_resource_assets()
    from native_build import compile_objects
    export_contract_assets()
    out = ROOT / 'build/native-app'
    out.mkdir(exist_ok=True)
    env = neo98.tool_environment()
    arm64_table()
    objects = compile_objects(ROOT,
        [fiber_source(), *[ROOT / 'src' / f'{s}.cpp' for s in runtime_sources()
                           if not (content and s == 'registry') and f'{s}.cpp' not in replaced]],
        [*fast_flags, *STATE_FLAGS], env, out / 'object-cache-fast')
    if replaced:
        objects += compile_objects(ROOT, list(replaced.values()), [*fast_flags, *STATE_FLAGS, '-I', str(ROOT / 'src')],
                                   env, out / 'object-cache-fast')
    if content:
        objects += compile_objects(ROOT, [ROOT / 'src/registry.cpp'], [*fast_flags, *STATE_FLAGS, '-DNEO98_NO_REGISTRY_IMAGE'], env, out / 'object-cache-fast')
    library = unicorn_library()
    metal, frameworks = host_metal_objects(fast_flags, out / 'object-cache-fast')
    metal = [*metal, *fex_objects(fast_flags, out / 'object-cache-fast')]
    metal += host_layer_objects(out / 'object-cache-fast')
    if native_x64():
        metal += compile_objects(ROOT, [ROOT / 'tools/host_state_alloc_linux.cpp'], fast_flags, env, out / 'object-cache-fast')
    machine, machine_frameworks = arm64_objects(fast_flags, out / 'object-cache-fast')
    metal += machine
    frameworks = [*frameworks, *machine_frameworks]
    binary = out / executable(name)
    if windows_x64() and source == 'neo98_cli.cpp':
        # The console's code pages: glibc has iconv itself, MinGW a library.
        link_flags = [*link_flags, '-liconv']
    if hives_only:
        release_dependencies(objects, out / 'object-cache-fast', binary)
    sidecars = ('.objects.json', '.layout') if source == 'neo98_linux.cpp' else (
        ('.objects.json',) if native_x64() else ())
    # The Windows host keeps states as the Linux one does; its table also
    # reads the map of the link.
    windows_states = windows_x64() and source == 'neo98_windows.cpp'
    if windows_states:
        sidecars = ('.objects.json', '.map', '.layout')
        link_flags = [*link_flags, *STATE_LINK_FLAGS]
    with cached_runner(binary, fast_flags, [*stamp_flags(fast_flags), *compile_flags],
                       source, [*metal, library, *extra_inputs],
                       [*map(str, objects), *link_flags, *engine_link_flags(library), *frameworks]
                       if windows_x64() else
                       [*engine_link_flags(library), *frameworks, *map(str, objects), *link_flags], env,
                       out / 'object-cache-fast', sidecars) as temporary:
        engine_runtime(binary, library, temporary)
        if temporary is None:
            return binary
        if native_x64() or windows_states:
            records = []
            linked = {str(obj) for obj in objects}
            for entry in (out / 'object-cache-fast/entries').glob('*.json'):
                record = json.loads(entry.read_text())
                obj = out / 'object-cache-fast/objects' / (record['object_sha256'] + '.o')
                if str(obj) in linked: records.append({'source': record['source'], 'object': str(obj)})
            manifest = Path(str(temporary) + '.objects.json')
            manifest.write_text(json.dumps(records))
            layout = Path(str(temporary) + '.layout')
            listing = temporary.with_suffix('.map')
            try:
                found = state_guards(temporary, env, output=layout) if source == 'neo98_linux.cpp' or windows_states else []
                if layout.exists() and not found: retain_layout(layout)
                put_program(temporary, binary)
                os.replace(manifest, Path(str(binary) + '.objects.json'))
                if windows_states: os.replace(listing, Path(str(binary) + '.map'))
                if layout.exists() and not found: os.replace(layout, Path(str(binary) + '.layout'))
                if source == 'neo98_linux.cpp' or windows_states: state_problems(binary, found)
            finally:
                temporary.unlink(missing_ok=True); manifest.unlink(missing_ok=True); layout.unlink(missing_ok=True)
                if windows_states: listing.unlink(missing_ok=True)
        else:
            put_program(temporary, binary)
    return binary


def build_host(source='neo98_host.cpp', name='neo98-host', replaced=None, sanitized=False, *, vulkan=None, host_media=None, runtime_content=None):
    """Link the interactive SDL2 runner against a non-sanitized, optimised runtime.

    The sanitizer build stays the one every test uses; this variant exists so a
    person can drive the same code at full speed in a window on the Mac.

    sanitized: the same host with the address and undefined behaviour
    sanitizers, with objects of its own (`neo98-host-asan`). The tests of the
    saved states run it to find what a load leaves dangling
    (tools/test_state_host.py --asan).

    host_media: build host media in (with_host_media); by default
    NEO98_WITH_HOST_MEDIA=1 decides.
    runtime_content: load DLL/font resources from C:, always enabled for the
    Mac host; tests can also select it to exercise the release resource path.
    """
    if windows_x64() and source == 'neo98_host.cpp':
        return build_windows_host(name, replaced, sanitized)
    from build_host_devices import build as build_hardware_manager
    build_hardware_manager()
    host_media = with_host_media(host_media)
    media_flags = ['-DNEO98_WITH_HOST_MEDIA'] if host_media else []
    if host_media:
        from build_host_media import build as build_media_center
        build_media_center()
    fast = FLAGS if sanitized else FAST_FLAGS
    cache_name = 'object-cache-state-asan' if sanitized else 'object-cache-fast'
    if sanitized and name == 'neo98-host':
        name = 'neo98-host-asan'
    if native_x64() and source == 'neo98_host.cpp':
        if host_media:
            from unicorn_dependencies import ensure
            ensure('stb')
        if sanitized: raise RuntimeError('The Linux GUI sanitizer build is not yet connected')
        cflags = subprocess.check_output(['sdl2-config', '--cflags'], text=True).split()
        libs = subprocess.check_output(['sdl2-config', '--libs'], text=True).split()
        gtk_flags, gtk_libs = linux_gtk_flags()
        cflags += gtk_flags
        libs += gtk_libs
        extra = []
        # As the release package (tools/linux_app.py): Vulkan unless
        # NEO98_WITH_VULKAN=0, so every test that builds the host gets the
        # same one and none replaces it with a host without a rasterizer.
        with_vulkan = vulkan if vulkan is not None else os.environ.get('NEO98_WITH_VULKAN', '1') == '1'
        if with_vulkan:
            extra = vulkan_objects()
            cflags += ['-DNEO98_WITH_VULKAN']
            libs += ['-lvulkan']
        from native_build import compile_objects
        extra += compile_objects(ROOT, [ROOT / 'tools/host_devices/linux.cpp',
                                        *([ROOT / 'tools/host_media/picture_linux.cpp'] if host_media else [])], [*FAST_FLAGS, *gtk_flags],
                                 neo98.tool_environment(), ROOT / 'build/native-app/object-cache-fast')
        cflags += media_flags
        if host_media:
            # Kodi draws into a Wayland compositor of the host, and the GPU
            # copies its picture (tools/host_wayland).
            drm_flags = subprocess.check_output(['pkg-config', '--cflags', 'libdrm'], text=True).split()
            protocols, protocol_objects, _ = wayland_protocols()
            extra += compile_objects(ROOT, [ROOT / 'tools/host_wayland/compositor.cpp', ROOT / 'tools/host_wayland/video.cpp'],
                                     [*FAST_FLAGS, *drm_flags, '-I' + str(protocols)], neo98.tool_environment(),
                                     ROOT / 'build/native-app/object-cache-fast')
            extra += [str(o) for o in protocol_objects]
            cflags += drm_flags
            libs += ['-lwayland-server', '-lEGL', '-lGLESv2', '-lgbm', '-ldrm']
        extra += dos_vm_objects(FAST_FLAGS, ROOT / 'build/native-app/object-cache-fast')
        cflags += ['-DNEO98_WITH_DOSBOX']
        return build_fast('neo98_linux.cpp', name, compile_flags=cflags, link_flags=['-lz', *libs], extra_inputs=extra,
                          replaced=replaced)
    export_contract_assets()
    if source != "neo98_host.cpp" and not runtime_content:
        from serialui_assets import generate as serialui_assets
        serialui_assets()
        neo98.marlett_assets(); neo98.user_resource_assets()
        neo98.win98_assets(); neo98.text_assets(); neo98.user_assets(); neo98.frame_control_assets()
        neo98.dialog_assets(); neo98.registry_assets()
        comparison_assets()
        neo98.message_table_assets()
    if not without_unicorn():
        # src/x86_cpu_unicorn.cpp includes the pinned Unicorn headers; a
        # fresh checkout has to import them before the first compile.
        from unicorn_dependencies import ensure
        ensure('unicorn')
    from native_build import compile_objects
    out = ROOT / 'build/native-app'
    out.mkdir(exist_ok=True)
    env = neo98.tool_environment()
    # The host reads the registry from the hives of its drive C: at start
    # (tools/host_registry.h) and is built without the image of
    # tools/import_registry.py, so the program holds no installation's
    # registry. A runner with a main of its own keeps the image.
    hives_only = source == 'neo98_host.cpp'
    # Release hosts load COMDLG32 and fonts from the user's installed C:.
    # Standalone comparison runners retain their generated fixtures.
    runtime_content = hives_only or runtime_content
    if runtime_content:
        fast = [*fast, '-DNEO98_RUNTIME_CONTENT']
    arm64_table()
    # replaced: {name of a source of src/: a changed copy of it}, for a host
    # that differs from the usual one the way a later NEO98 would
    # (tools/test_state_host.py, the update test).
    replaced = replaced or {}
    objects = compile_objects(ROOT,
        [fiber_source(),
         *[ROOT / 'src' / f'{s}.cpp' for s in runtime_sources() if not (hives_only and s == 'registry') and f'{s}.cpp' not in replaced]],
        [*fast, *STATE_FLAGS], env, out / cache_name)
    if replaced:
        objects += compile_objects(ROOT, list(replaced.values()), [*fast, *STATE_FLAGS, '-I', str(ROOT / 'src')],
                                   env, out / cache_name)
    if hives_only:
        objects += compile_objects(ROOT, [ROOT / 'src/registry.cpp'], [*fast, *STATE_FLAGS, '-DNEO98_NO_REGISTRY_IMAGE'],
                                   env, out / cache_name)
    cflags = subprocess.check_output(['sdl2-config', '--cflags'], text=True).split()
    libs = subprocess.check_output(['sdl2-config', '--libs'], text=True).split()
    library = unicorn_library()
    metal, frameworks = host_metal_objects(fast, out / cache_name)
    menu, menu_frameworks = host_menu_objects([*fast, *cflags], out / cache_name, host_media)
    cflags += media_flags
    metal += menu
    frameworks += menu_frameworks
    dos_vm = dos_vm_objects(fast, out / cache_name)
    dos_vm += fex_objects(fast, out / cache_name)
    machine, machine_frameworks = arm64_objects(fast, out / cache_name)
    dos_vm += machine
    frameworks += machine_frameworks
    binary = out / name
    with cached_runner(binary, fast, [*stamp_flags(fast), *cflags], source,
                       [*metal, *dos_vm, library],
                       [*(['-Wl,-rpath,' + str(library.parent)] if library else ['-ldl', '-pthread']),
                        '-lz', *libs, *frameworks, *map(str, objects)], env, out / cache_name,
                       ('.layout',) if name.startswith('neo98-host') else ()) as temporary:
        if temporary is not None:
            if runtime_content:
                release_dependencies(objects, out / cache_name, binary)
            if name.startswith('neo98-host'):
                state_layout(temporary, cache_name)
                layout = Path(str(temporary) + '.layout')
                if layout.exists():
                    retain_layout(layout)
                    os.replace(layout, Path(str(binary) + '.layout'))
                problems = Path(str(temporary) + '.layout-problems')
                if problems.exists():
                    os.replace(problems, Path(str(binary) + '.layout-problems'))
                    Path(str(binary) + '.layout').unlink(missing_ok=True)
            put_program(temporary, binary)
    if name == 'neo98-host':
        build_dock_helper(out, env)
    return binary


def wayland_protocols():
    """The server side of xdg-shell and linux-dmabuf for the compositor of
    the KMS host (tools/host_wayland), and the client side for the test
    client: (include folder, server objects, client objects)."""
    from native_build import compile_objects
    out = ROOT / 'build/generated/wayland'
    out.mkdir(parents=True, exist_ok=True)
    env = neo98.tool_environment()
    codes = []
    for xml in sorted((ROOT / 'tools/host_wayland/protocols').glob('*.xml')):
        stem = xml.stem
        for kind, header in (('server', f'{stem}-server-protocol.h'), ('client', f'{stem}-client-protocol.h')):
            target = out / header
            if not target.exists() or target.stat().st_mtime < xml.stat().st_mtime:
                subprocess.run(['wayland-scanner', f'{kind}-header', str(xml), str(target)], check=True)
        code = out / f'{stem}-protocol.c'
        if not code.exists() or code.stat().st_mtime < xml.stat().st_mtime:
            subprocess.run(['wayland-scanner', 'private-code', str(xml), str(code)], check=True)
        codes.append(code)
    # Compiled as C by the clang of every other object of the host, in its
    # cache: an object of another compiler (one left from before the
    # compiler changed) would name a second clang in the program, and the
    # guard of the saved states could no longer tell which of the reviewed
    # counts of tools/state_frames.py apply.
    objects = [Path(o) for o in compile_objects(ROOT, codes, ['-x', 'c', '-O2', '-fPIC'], env,
                                                ROOT / 'build/native-app/object-cache-fast')]
    return out, objects, list(objects)


def build_kms_host(*, vulkan=None, host_media=None):
    """neo98-kms, the Linux host without X11 or GTK: DRM/KMS, libinput and
    SDL for sound only (tools/neo98_kms.cpp).

    host_media: build host media in (with_host_media), as build_host does.
    vulkan: as build_host, Vulkan unless NEO98_WITH_VULKAN=0."""
    if not native_x64():
        raise RuntimeError('neo98-kms is built for Linux x64')
    if vulkan is None:
        vulkan = os.environ.get('NEO98_WITH_VULKAN', '1') == '1'
    from build_host_devices import build as build_hardware_manager
    from native_build import compile_objects
    build_hardware_manager()
    host_media = with_host_media(host_media)
    if host_media:
        from build_host_media import build as build_media_center
        build_media_center()
    if host_media:
        from unicorn_dependencies import ensure
        ensure('stb')
    sdl_flags = subprocess.check_output(['sdl2-config', '--cflags'], text=True).split()
    sdl_libs = subprocess.check_output(['sdl2-config', '--libs'], text=True).split()
    gtk_flags, _ = linux_gtk_flags()
    drm_flags = subprocess.check_output(['pkg-config', '--cflags', 'libdrm', 'libinput', 'libudev'], text=True).split()
    protocols, protocol_objects, _ = wayland_protocols()
    cflags = [*sdl_flags, *drm_flags]
    libs = [*sdl_libs, '-ldrm', '-linput', '-ludev', '-lwayland-server', '-lEGL', '-lGLESv2', '-lgbm', '-l:libgdk_pixbuf-2.0.so.0', '-lgio-2.0', '-lgobject-2.0', '-lglib-2.0']
    cache = ROOT / 'build/native-app/object-cache-fast'
    if host_media:
        cflags += ['-DNEO98_WITH_HOST_MEDIA']
    extra = compile_objects(ROOT, [ROOT / 'tools/host_devices/linux.cpp', *([ROOT / 'tools/host_media/picture_linux.cpp'] if host_media else [])],
                            [*FAST_FLAGS, *gtk_flags], neo98.tool_environment(), cache)
    extra += compile_objects(ROOT, [ROOT / 'tools/host_wayland/compositor.cpp', ROOT / 'tools/host_wayland/video.cpp'],
                             [*FAST_FLAGS, *drm_flags, '-I' + str(protocols)],
                             neo98.tool_environment(), cache)
    extra += [str(o) for o in protocol_objects]
    if vulkan:
        extra += vulkan_objects()
        cflags += ['-DNEO98_WITH_VULKAN']
        libs += ['-lvulkan']
    extra += dos_vm_objects(FAST_FLAGS, cache)
    cflags += ['-DNEO98_WITH_DOSBOX']
    return build_fast('neo98_kms.cpp', 'neo98-kms', compile_flags=cflags, link_flags=['-lz', *libs], extra_inputs=extra)


def linux_gtk_flags():
    """GTK is part of the GUI host; the CLI never links these libraries."""
    if subprocess.run(['pkg-config', '--exists', 'gtk+-3.0']).returncode == 0:
        return (subprocess.check_output(['pkg-config', '--cflags', 'gtk+-3.0'], text=True).split(),
                subprocess.check_output(['pkg-config', '--libs', 'gtk+-3.0'], text=True).split() + ['-lX11', '-lXext'])
    local = ROOT / 'build/toolchain/usr/include'
    if not (local / 'gtk-3.0/gtk/gtk.h').is_file():
        raise RuntimeError('GTK headers are missing. Install libgtk-3-dev to build the Linux GUI.')
    flags = ['-I' + str(local / name) for name in ('gtk-3.0', 'pango-1.0', 'atk-1.0', 'cairo',
             'gdk-pixbuf-2.0', 'harfbuzz', 'fribidi', 'freetype2', 'pixman-1')]
    flags += subprocess.check_output(['pkg-config', '--cflags', 'glib-2.0', 'gobject-2.0', 'gio-2.0'], text=True).split()
    return flags, ['-l:libgtk-3.so.0', '-l:libgdk-3.so.0', '-l:libgdk_pixbuf-2.0.so.0',
                   '-l:libcairo.so.2', '-lgio-2.0', '-lgobject-2.0', '-lglib-2.0', '-lX11', '-lXext']


def vulkan_objects():
    """Compile the Linux renderer and runtime shader translator."""
    from build_vulkan_shaders import generate
    from native_build import compile_objects
    generate()
    return compile_objects(ROOT, [ROOT / 'tools/host_vulkan.cpp', ROOT / 'tools/vulkan_program.cpp',
                                 ROOT / 'src/d3d_shader_msl.cpp'], FAST_FLAGS,
                           neo98.tool_environment(), ROOT / 'build/native-app/object-cache-fast')


def build_probe(*, vulkan=False):
    """Build the headless native runner used for Linux graphics and app tests."""
    if vulkan:
        if not native_x64():
            raise RuntimeError('The Vulkan probe requires Linux x86_64')
        return build_fast('probe_application.cpp', 'neo98-probe-vulkan',
                          compile_flags=['-DNEO98_WITH_VULKAN'], link_flags=['-lvulkan'],
                          extra_inputs=vulkan_objects())
    return build_fast('probe_application.cpp', 'neo98-probe')


def build_dock_helper(out, env):
    """The Dock icon of a guest program, tools/host_dock_helper.mm: a program
    of its own beside the host, copied into a bundle per guest program at run
    time (tools/host_dock.h)."""
    if sys.platform != 'darwin':
        return None
    source, binary = ROOT / 'tools/host_dock_helper.mm', out / 'neo98-dock-helper'
    if binary.exists() and binary.stat().st_mtime >= source.stat().st_mtime:
        return binary
    temporary = out / f'.neo98-dock-helper.{os.getpid()}'
    subprocess.run(['clang++', '-std=c++17', '-O2', '-fobjc-arc', str(source), '-framework', 'AppKit',
                    '-o', str(temporary)], cwd=ROOT, env=env, check=True)
    put_program(temporary, binary)
    return binary


def test():
    out=ROOT/'build/native-app';report_path=out/'host-results.json'
    report_path.unlink(missing_ok=True)
    binary=build_test('test_native_app.cpp','test-native-app')
    exe = ROOT / 'build/programs/NOTEPAD.EXE'
    original = hashlib.sha256(exe.read_bytes()).hexdigest()
    # The FNT comes from the same local source as the guest's embedded copy.
    result = subprocess.run([str(binary), str(exe), str(ROOT / 'build/generated/notepad-fixedsys.fnt'),
                             str(out / 'notepad.ppm')], capture_output=True, text=True)
    print(result.stdout, end='')
    print(result.stderr, end='', file=sys.stderr)
    result.check_returncode()
    assert hashlib.sha256(exe.read_bytes()).hexdigest() == original
    counters = re.search(r'NATIVE APP PASS.* calls=(\d+) callbacks=(\d+)', result.stdout)
    assert counters
    report = {'exe_sha256': original, 'source_file_unchanged': True, 'sanitizers': ['address', 'undefined'],
              'api_calls': int(counters[1]), 'callbacks': int(counters[2]),
              'word_wrap_toggles': 10, 'original_unsaved_message_box': 'cancelled with Escape and document preserved', 'exit_code': 0, 'remaining_windows': 0, 'remaining_gdi_objects': 0}
    report_path.write_text(json.dumps(report, indent=2) + '\n')
    return report


if __name__ == '__main__':
    test()
    # Guest runners using --objects must see the same class layouts as this build.
    object_directory()
