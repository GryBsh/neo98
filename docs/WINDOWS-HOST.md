# Neo98 on Windows

Neo98 builds and runs on 64-bit Windows 10 and 11 with the compilers of
MSYS2. This host is experimental and newer than the Linux one: the Windows
98 desktop, its programs, sound, networking, Direct3D on the graphics card
and the command-line host work; MS-DOS programs, saved states, game
machines and the seamless view do not yet (see
[What is missing](#what-is-missing)).

There are two programs, both in `build/native-app`:

- `neo98-host.exe` shows Windows 98 in a window with a menu bar.
- `neo98-cli.exe` runs one program without a window. A console program
  reads the terminal and writes to it, so `ROUTE PRINT`, `PING` or `FTP`
  can be used in a script.

## Building

Install [MSYS2](https://www.msys2.org) and open its **UCRT64** shell. The
other environments of MSYS2 are not supported.

```sh
pacman -S --needed git make patch \
    mingw-w64-ucrt-x86_64-clang mingw-w64-ucrt-x86_64-lld \
    mingw-w64-ucrt-x86_64-llvm mingw-w64-ucrt-x86_64-llvm-tools \
    mingw-w64-ucrt-x86_64-compiler-rt mingw-w64-ucrt-x86_64-gcc \
    mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja \
    mingw-w64-ucrt-x86_64-nasm mingw-w64-ucrt-x86_64-sdl2-compat \
    mingw-w64-ucrt-x86_64-python mingw-w64-ucrt-x86_64-python-pefile \
    mingw-w64-ucrt-x86_64-python-pillow mingw-w64-ucrt-x86_64-python-capstone \
    mingw-w64-ucrt-x86_64-unicorn \
    mingw-w64-ucrt-x86_64-vulkan-headers mingw-w64-ucrt-x86_64-vulkan-loader \
    mingw-w64-ucrt-x86_64-shaderc mingw-w64-ucrt-x86_64-glslang
git clone https://github.com/horvath456/neo98.git
cd neo98
python neo98.py build       # build/native-app/neo98-host.exe
python neo98.py build-cli   # build/native-app/neo98-cli.exe
```

`python` has to be the one of UCRT64 (`/ucrt64/bin/python`), not the
`python` of the MSYS environment: the build tools import `pefile`,
`capstone`, `PIL` and `unicorn`, which pacman installs for that Python. No
virtual environment is made on Windows.

The first build fetches the pinned Unicorn 2.1.4, applies Neo98's patches
and builds `libunicorn.dll` with gcc, CMake and Ninja; everything else is
compiled with clang and linked with lld. The build puts every DLL of MSYS2
that the two programs load beside them: `libunicorn.dll`, `SDL2.dll`,
`SDL3.dll`, `libiconv-2.dll`, and the `libgcc_s_seh-1.dll` and
`libwinpthread-1.dll` of the gcc that built Unicorn. It follows the imports
of each file to find them (`windows_dependencies` in `tools/native_app.py`),
so the programs start from Explorer or a plain command prompt, without
MSYS2 on the `PATH`.

`mingw-w64-ucrt-x86_64-gdb` is optional. `gdb -batch -p PID -ex bt` on a
running host is the quickest way to see where its time goes.

## Installing Windows 98

Setup runs Windows 98 Setup once in QEMU, without a window, and copies the
finished installation into the folder `build/win98-c`. Its tools come from
MSYS2 like everything else:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-qemu mingw-w64-ucrt-x86_64-mtools \
    mingw-w64-ucrt-x86_64-cabextract mingw-w64-ucrt-x86_64-tesseract-ocr \
    mingw-w64-ucrt-x86_64-tesseract-data-eng
python neo98.py setup --iso 'D:\ISOs\Windows 98 Second Edition.iso'
```

Setup asks for the product key with hidden input. It takes about 40
minutes, most of it Windows Setup itself; the lines it prints say how far
it is. The CD image may be on a network drive.

The QEMU package of MSYS2 is large: it brings every machine QEMU emulates
and about 90 packages, 1.8 GB installed. Setup uses one program of it. A
QEMU from the [installer for Windows](https://www.qemu.org/download/#windows)
in `C:\Program Files\qemu` is used when MSYS2 has none.

### The setup toolkit

`python tools/setup_toolkit.py` collects what setup needs into the folder
`build/setup-toolkit`, 180 MB: `qemu-system-i386.exe` with the five firmware
files it reads, mtools, cabextract, Tesseract with its English data and
Python, each with every DLL it loads, and the license texts of MSYS2. The
Mac and Linux releases carry the same folder, built from sources
([BUILDING.md](BUILDING.md)); on Windows it is copied from MSYS2. Its last
step starts every program with nothing but the folder and Windows on the
`PATH`.

Setup started with the Python of the toolkit uses the toolkit, so the
folder and the source tree install Windows 98 on a PC without MSYS2 and
without QEMU:

```bat
build\setup-toolkit\python\bin\python.exe tools\setup_win98.py --user ^
    --iso "D:\ISOs\Windows 98 Second Edition.iso" --key-stdin
```

`--key-stdin` reads the product key from the first line of standard input.
`NEO98_TOOLKIT` names a toolkit folder for any other Python.

## Running

```sh
python neo98.py run                     # the Windows 98 desktop
python neo98.py run --exe 'C:\WINDOWS\NOTEPAD.EXE'
python neo98.py cli --exe 'C:\WINDOWS\ROUTE.EXE' --command-line 'ROUTE PRINT'
```

or the programs themselves, from any folder or from Explorer:

```sh
build/native-app/neo98-host.exe --exe 'C:\WINDOWS\EXPLORER.EXE'
build/native-app/neo98-host.exe --open-host 'D:\Games\SETUP.EXE'
build/native-app/neo98-cli.exe --exe 'C:\WINDOWS\PING.EXE' --command 'PING 127.0.0.1'
build/native-app/neo98-host.exe --help
```

`--exe` names a program as Windows 98 sees it, on a drive of the guest.
`--open-host` names a file of the PC; so do **File → Open program…** and a
file dropped on the window. Such a file is opened where it lies when it is
inside a mounted folder; otherwise its folder becomes the next free drive
from F: on. Windows 98 is not told that this drive arrived: Explorer
answers a new drive with a folder window of it, which would lie over the
opened program and take the screen from one in full screen. A drive of
the **Drives** menu is announced. An `.iso` or `.cue` is put into the
CD-ROM drive instead.
`C:\WINDOWS\NOTEPAD.EXE` exists on both sides, which is why the two
options are separate.

Drive C: is the folder `build\win98-c` unless `--drive-c` or
`NEO98_WIN98_ROOT` names another one. The programs look for it in the
current folder first and then beside their own folder
(`build\native-app\..\win98-c`), so they also start from Explorer, a
shortcut or `build\native-app` itself. Without a Windows 98 folder the
host says so, in a message box when it has no terminal. Without a program
named, both start the Windows 98 desktop. A second start on the same drive C:
does not open a second machine: it hands its program to the running one
and exits.

### The window

| Menu | Items |
| --- | --- |
| File | Open program…, Quit |
| Edit | Cut, Copy, Paste (Ctrl+X, C, V for the program in front) |
| Machine | Pause, Restart, Send Ctrl+Alt+Delete, Start menu, Write crash report |
| View | Scale 1x to 4x, Full screen (F11) |
| Drives | Folder as drive D:…, Insert CD-ROM image…, Insert folder as CD-ROM…, Eject CD-ROM |
| Network | Internet connected |

Ctrl+Alt lets go of a mouse that a game holds. Alt and F10 go to Windows
98, not to the menu bar of the window. Without `--scale`, the window is as
large as the monitor's scaling makes everything else. Text and pictures on
the clipboard go both ways.

## How the port works

The runtime in `src` is the same as on the other hosts; the conditions
that chose the hosted Linux path now choose it on Windows too.

- **x86 code** runs in Unicorn (`src/x86_cpu_unicorn.cpp`), as on the Mac,
  with the i386 code generator of Unicorn's TCG. The Linux host runs guest
  code directly on the processor with Syscall User Dispatch, which Windows
  has no counterpart of, so this host is slower than the Linux one.
- **Threads of the guest** are fibers with an assembly switch of their own,
  `src/fiber_x86_64_windows.S`. It follows the Windows x64 calling
  convention and switches the stack bounds in the TIB, so that C++
  exceptions and stack probes work on a fiber's stack.
- **POSIX** is a compatibility layer in `tools/host_windows`. The folder
  `posix` holds the headers that MinGW lacks or has differently
  (`sys/mman.h`, `sys/socket.h`, `poll.h`, `dirent.h`, `spawn.h`, …); it is
  first on the include path of the host layer. `posix_files.cpp`,
  `posix_net.cpp` and `posix_process.cpp` implement them over Win32 and
  Winsock and are compiled without those headers. File names are UTF-8
  (the manifest sets the code page), paths may be long, and a file's
  number has 64 bits: MinGW's `ino_t` has 16, which made every folder look
  changed on each look.
- **The window** is `tools/neo98_windows.cpp`: an SDL 2 window around the
  same session the Linux hosts use (`tools/linux_session.h`).
  `tools/host_windows/window_shell.cpp` adds what is Win32: the menu bar,
  the file dialogs, the clipboard and the console of a host started from a
  terminal.
- **3D graphics** are the Vulkan renderer of the Linux host
  (`tools/host_vulkan.cpp`), unchanged but for the surface it shows on.
  Direct3D of the guest draws on the graphics card of the PC; `--gpu none`
  builds a host without it, and `NEO98_GPU=none` in the environment turns
  it off for one start. A picture that lies on the GPU, such as the frames
  of a full-screen game, goes from there to the screen: into a child
  window over SDL's, because two swap chains cannot share one window
  (`WindowShell::GpuSurface`). The child is disabled, so the mouse still
  reaches the window below; it is hidden again when the desktop comes
  back. `NEO98_VULKAN_PRESENT=copy` reads every picture back instead. The
  shaders of a Direct3D 8 or 9 program are compiled while it runs by
  `libshaderc_shared.dll`, which the build puts beside the program with
  `vulkan-1.dll`, the Vulkan loader. A PC without a Vulkan driver gets no
  3D device and everything else as before.
- **Ping** has no socket on Windows that a user without administrator
  rights may open. `socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)` of the layer
  is a loopback datagram socket, and an echo request sent on it goes out
  through `IcmpSendEcho` on its own thread; the answer, or the ICMP error
  of a router (`PING -i`, `TRACERT`), comes back as a datagram with its IP
  header.
- **The build** (`tools/native_app.py`, `tools/native_build.py`) passes a
  response file to the linker, links statically except for the DLLs
  above, and compiles the icon and the manifest
  (`tools/host_windows/neo98.manifest`) into both programs with
  `llvm-windres`. `tools/windows_host.py` gives the Python tools what
  Python lacks on Windows: `flock`, a UNIX domain socket for QEMU's
  monitor, and sparse files.

## Diagnostics

| Variable | Effect |
| --- | --- |
| `NEO98_HOST_MENU="30:open=D:\x.txt;5:quit"` | Runs menu items by themselves: each waits its seconds after the one before. Items: `open`, `quit`, `cut`, `copy`, `paste`, `pause`, `reboot`, `ctrl-alt-delete`, `start-menu`, `report`, `scale1` to `scale4`, `fullscreen`, `drive-d`, `cdrom`, `eject`, `network` |
| `NEO98_HOST_INPUT_TRACE=1` | Prints the keys, buttons and focus changes the window gets |
| `NEO98_HOST_DUMP=1` | `neo98-cli`: at the time limit, every process and thread of the guest with what it waits for |
| `NEO98_AUDIO_TAP=FILE` | Writes the mixed sound to a file; with `SDL_AUDIODRIVER=dummy` on a PC without a sound device |

`python neo98.py run` writes the host's output to `build/host-session.log`.

## What is missing

- **DirectX of the stock installation is 6.1.** A game for DirectX 7 or
  later needs its runtime installed in Windows 98, as on a real PC.
- **MS-DOS programs** and DOS boxes: the DOSBox core is not built here.
- **Saved states and game machines**, and the **seamless view**.
- **Serial ports**, the hardware manager and the host devices service.
- **An installer and updates.** There is no package; the host runs from
  its build folder, and setup runs from the command line. The setup
  toolkit is what a package would carry, but the host has no window yet
  that asks for the CD image and the key and starts setup with it.
- **Speed.** Everything runs in Unicorn. The first start of the desktop
  takes about half a minute on a current PC.
- The test suites (`python neo98.py test`) and the sanitizer builds have
  not been run on Windows.

## Licenses in a Windows build

Building and running the host touches no license question. One comes up
only for somebody who hands the built programs to others, and it is the
one [BUILDING.md](BUILDING.md) describes for the other hosts:

- Neo98 itself is GPL-2.0-or-later.
- Unicorn (`libunicorn.dll`) is under the GPL version 2 only. The Windows
  host contains it, like the Mac app and unlike the Linux package.
- shaderc (`libshaderc_shared.dll`) is under Apache 2.0, which the Free
  Software Foundation counts as compatible with version 3 of the GPL and
  not with version 2. The Linux package ships it and is distributed under
  version 3, which it can be because it has no Unicorn.

The host works without shaderc: it is opened by name only when a program
brings a Direct3D 8 or 9 shader, and without the file those programs alone
do not draw. So a distributed Windows build can leave the file out or
ship it; which of the two a distributor needs is a question for them and
not something this page settles.
