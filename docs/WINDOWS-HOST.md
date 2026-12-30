# Neo98 on Windows

Neo98 builds and runs on 64-bit Windows 10 and 11 with the compilers of
MSYS2. This host is experimental and newer than the Linux one: the Windows
98 desktop, its programs, MS-DOS programs, sound, networking, Direct3D on
the graphics card, game machines with their saved states, the seamless
view, the devices of the PC and the command-line host work
([What is missing](#what-is-missing) lists the rest). [The package](#the-package) is a folder that runs on a PC
without MSYS2, installs Windows 98 in a window and keeps itself up to date.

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
    mingw-w64-ucrt-x86_64-unicorn mingw-w64-ucrt-x86_64-python-unicorn \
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
compiled with clang and linked with lld. That includes the machine of the
MS-DOS programs, `dosbox-pure.dll`, which the build of the host makes from
the pinned DOSBox Pure with Neo98's patches (`tools/build_dosbox_pure.py`)
and puts beside `neo98-host.exe`. The build puts every DLL of MSYS2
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

## The package

```sh
python neo98.py app     # build/Neo98-windows-x64/Neo98 and build/Neo98-windows-x64.zip
```

builds the two hosts and puts them into one folder with everything they
need: `Neo98.exe` (the window host, without its debug information),
`neo98-cli.exe`, the DLLs of MSYS2 they load, the setup toolkit in
`toolkit`, the scripts of setup and of updates in `setup\tools`, the
programs the host puts into Windows 98 for the devices of the PC in
`host-devices`, and the license texts. The folder is 237 MB and its zip 84 MB. It starts from any
place on a PC that has no MSYS2, and it holds no file of Windows 98.

The two programs of the package are a build of their own, without Unicorn
(`build\native-app\neo98-host-package.exe` and `neo98-cli-package.exe`,
built with `NEO98_WITH_UNICORN=0`; [Licenses](#licenses-in-a-windows-build)
says why). They have the two engines of the PC and nothing else, so they
need the Windows feature "Windows Hypervisor Platform", which runs the
16-bit code of Windows 98. Where Windows does not offer it, both programs
say so when they start, before the setup window opens, and name the feature
to turn on (`tools/host_windows/engines.h`); `NEO98_HYPERVISOR=0` makes a
host behave as on such a PC. `neo98-host.exe` of a build from source keeps
Unicorn and runs there.

There is no installer: the zip is unpacked where the person wants the
program, and nothing is written to the registry of the PC. What the program
keeps is in the user folder, not beside it:

| Folder | What is in it |
| --- | --- |
| `%APPDATA%\Neo98` | the settings, and `machine-path`, which names the Windows 98 folder |
| `%LOCALAPPDATA%\Neo98\Machines\Windows98` | Windows 98 as setup installs it |
| `%LOCALAPPDATA%\Neo98\Logs` | `host-session.log` of the last start and the one before |
| `%LOCALAPPDATA%\Neo98\Updates` | a downloaded update until it is installed |
| `%LOCALAPPDATA%\Neo98\Crash Reports`, `Print Output` | what a machine leaves outside drive C: |

`NEO98_SETTINGS_DIR`, `NEO98_DATA_DIR` and `NEO98_LOG_DIR` name other
folders. The host takes itself for a package when `setup\tools` lies beside
it; a host in `build\native-app` keeps to `build\win98-c` and the folders
of the checkout.

### The first start

The first start of `Neo98.exe` has no Windows 98 yet and opens the setup
window. It takes one of three things:

- a Windows 98 folder that setup made, on this PC or another: it is used
  where it is
- any other Windows 98 folder, or a ZIP archive of one: setup copies it to
  the destination folder and completes the copy
- a CD image of Windows 98 Second Edition (an ISO, also inside a ZIP or 7z
  archive) with the product key: setup installs Windows 98 from it, which
  takes about half an hour. The window shows the screen of Windows Setup
  and the lines setup prints.

The product key is typed into a field that does not show it. It goes to
setup as the first line of its standard input and nowhere else: not into a
command line, a log or a file other than the answer file setup deletes.
Windows Setup refusing the key leaves the window open for another try.
**Cancel** during a run asks setup to stop, which takes away what it began,
and then closes the window; the program ends without a machine.

When setup is done the host writes the folder into `machine-path` and goes
on with the Windows 98 desktop. Every later start reads that file and asks
nothing. `Neo98.exe --setup` opens the window again, for another machine or
after the folder moved; `--drive-c` and `NEO98_WIN98_ROOT` name a folder for
one start. `neo98-cli.exe` of the package uses the remembered folder too.
`build\native-app\neo98-host.exe --setup` opens the same window from a
checkout, with the Python of `build\setup-toolkit` or the one on the `PATH`.

The window is `tools/host_windows/setup_window.cpp`; it starts
`tools/linux_setup.py`, the script the Linux package uses, with the Python
of the toolkit. `NEO98_SETUP_PYTHON` names another Python.

### Updates

A package the release workflow built knows its version (`release.json`)
and keeps itself up to date as the Mac and Linux packages do
([UPDATES.md](UPDATES.md)): it asks GitHub for the newest release, downloads
and checks the zip in the background, and the next start exchanges the
files of the package before Windows 98 boots. **Help → Check for updates …**
asks now, and **Help → Install updates automatically** turns the daily look
off. The folder of the package has to be one the person may write to. A
package built with `python neo98.py app` has no version and never looks.

The programs are not signed. Windows shows its SmartScreen warning the
first time a downloaded `Neo98.exe` is started.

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
CD-ROM drive instead. A program opened this way is asked about first,
normally or as a game machine
([Game machines](#game-machines-and-saved-states)).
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
and exits. A start with a `--command` of its own cannot be handed over and
names the process that holds the drive.

### The window

| Menu | Items |
| --- | --- |
| File | Open program…, Open as game machine…, Game machines, Ask about game machines when opening, Quit |
| Edit | Cut, Copy, Paste (Ctrl+X, C, V for the program in front) |
| Machine | Pause, Restart, Save state, Load latest state, States…, Send Ctrl+Alt+Delete, Start menu, Serial ports, Write crash report |
| View | Scale 1x to 4x, Full screen (F11), Seamless view (Ctrl+Shift+S), Show Windows 98 taskbar in seamless view, Show Windows 98 desktop icons in seamless view |
| Drives | Folder as drive D:…, Insert CD-ROM image…, Insert folder as CD-ROM…, Eject CD-ROM |
| Network | Internet connected, Wireless networks of the PC in Windows 98 |

Ctrl+Alt lets go of a mouse that a game holds. Alt and F10 go to Windows
98, not to the menu bar of the window. Without `--scale`, the window is as
large as the monitor's scaling makes everything else. Text and pictures on
the clipboard go both ways.

### Devices of the PC

Windows 98 gets the devices of the PC through the same service as on the
other hosts (`tools/host_devices/service.h`). Its program in Windows 98,
"Unplug or Eject Hardware" in the tray of the taskbar, starts with the
desktop; a game machine has no tray and no such program.

- **Drives.** A stick, a memory card, a floppy disk, a disc or a mounted
  disc image of the PC becomes a drive of Windows 98 when it is put in: a
  floppy disk A:, a disc the first free CD-ROM letter from E:, anything
  else the next letter from F:. Windows 98 can eject it, which ejects it
  on the PC. A fixed disk on USB is not taken, since Windows calls it a
  fixed disk and Windows 98 would write on it unasked; `--drive` gives it
  to Windows 98. A drive the host already serves (a disc of the PC named
  with `--cdrom` or in the **Drives** menu) gets no second letter.
- **Game controllers** are the joysticks of Windows 98, with force
  feedback where the controller has it, and **the battery** of a notebook
  is the one Windows 98 shows.
- **A camera** of the PC is the capture device of Windows 98 and the
  picture of its Camera program (Programs → Accessories → Multimedia). It
  is opened when a program of Windows 98 starts to capture and closed when
  it stops. Where Windows refuses the camera to desktop apps (Settings →
  Privacy & security → Camera), the Camera program says so.
- **Devices on USB** are listed with the names they give themselves.
- **Wireless networks.** `--wifi`, or **Network → Wireless networks of the
  PC in Windows 98**, shows the wireless adapter of the PC in Windows 98:
  the networks it sees, and connecting to one, with the key Windows has
  saved or one typed in Windows 98. It is off unless asked for. Since
  Windows 11 24H2 a program sees the networks only with Location services
  on for desktop apps (Settings → Privacy & security → Location); without
  them Windows 98 shows the adapter and says why its list is empty.
- **Serial ports.** COM1 to COM4 of Windows 98 lead nowhere until they are
  given an endpoint, in **Machine → Serial ports** or in `NEO98_COM1` to
  `NEO98_COM4` before the start: a COM port of the PC (`COM3`), a named
  pipe another program serves (`\\.\pipe\NAME`, as a virtual machine
  offers for its serial port) or a program on the network
  (`tcp:HOST:PORT`). The menu lists the COM ports the PC has at that
  moment; **Other…** takes any of the three. A COM port of the PC gets the
  speed, the data, parity and stop bits, DTR, RTS and the break that the
  program of Windows 98 sets, and shows its CTS, DSR, ring and carrier; a
  pipe and a TCP connection are a cable with CTS, DSR and carrier on. The
  port can be given another endpoint while no program of Windows 98 has it
  open. A game machine keeps its endpoints and whether it has the wireless
  adapter.

`NEO98_TEST_CAMERA` (`on`, `wide`, `dark`, `denied`, `ask`, `none`) puts a
test camera in the place of the cameras of the PC and `NEO98_TEST_BATTERY`
a battery, as on the other hosts.

### The seamless view

View > Seamless view (Ctrl+Shift+S, or `--seamless` at the start) takes the
window of Neo98 away and gives every window of Windows 98 a window of its
own on the desktop of the PC, cut to the part of it that Windows 98 shows:
a window behind another has the shape of what is left of it, and a menu or
a tooltip is a small window that does not take the keyboard from its
program.

- The desktop of Windows 98 is as large as the work area of the monitor
  the Neo98 window was on, divided by the scale, so its windows can be
  moved over all of that monitor.
- A program has a button on the taskbar of the PC, with its title; the
  windows of one program are filed together. Close, Minimize and Restore
  of that button are asked of Windows 98, and the window of the PC follows
  what Windows 98 does with its own.
- The window in front on the PC is the window in front in Windows 98, both
  ways.
- The taskbar of Windows 98 and the icons of its desktop are left out. The
  two items of the View menu show them, the taskbar as a window at the
  bottom of the work area, the icons behind all other windows
  (`--seamless-taskbar`, `--seamless-icons`).
- The menu bar is gone with the window, so Neo98 has an icon in the
  notification area for this time: a click on it opens the Start menu of
  Windows 98, a right click the menus of Neo98. Ctrl+Shift+S ends the view
  as well.
- A program that takes the whole screen (a display mode of its own,
  DirectDraw's exclusive mode, an MS-DOS screen) gets the window of Neo98
  for its time, and the view comes back after it. F11 leaves the view for
  full screen and returns to it.
- A file dropped on one of the windows is opened in Windows 98, as on the
  window of Neo98.
- `--seamless-layer` shows one window for all of Windows 98 instead, cut
  to the shapes of its windows; `--seamless-no-dock` keeps the programs
  off the taskbar of the PC.

A game machine keeps the choice of this view with its other settings.

### Game machines and saved states

A game machine is a second machine for one program: it reads the drive of
the normal machine and writes into a folder of its own, so a game cannot
change Windows 98, and it alone can save states. **File → Open as game
machine…** asks for a program of drive C: or D: and makes one; **File →
Game machines** lists them and starts one in a window of its own. From a
terminal:

```sh
build/native-app/neo98-host.exe --game-machine-create 'C:\GAMES\GAME.EXE' --game-machine-name Game
build/native-app/neo98-host.exe --game-machine-list
build/native-app/neo98-host.exe --game-machine Game
build/native-app/neo98-host.exe --game-machine-delete Game
```

The folder of a game machine lies in `Spielmaschinen` beside drive C:
(`build\win98-c.Spielmaschinen\Game`). It holds the write layers, the
settings, the states, a log and `Game.cmd`, which starts the game machine
from Explorer or a shortcut (`tools/host_game_machine.h` names the files).

A program of the PC (`.exe` or `.com`) that is opened in the normal
machine, by **File → Open program…**, dropped on the window or handed over
by a second start, is asked about first: **Open normally** or **Open as
game machine**, which makes one and starts it. "Open normally" is kept for
that program, and "Do not ask again" ends the question for all of them;
**File → Ask about game machines when opening** turns it on again. Both
are lines of `%APPDATA%\Neo98\settings.ini` with the names of the other
hosts (`open.ask`, `open.normal`). A program that has a game machine starts
that one without a question, and one that has several asks which. Nothing
is asked about a setup program (by its name: SETUP, INSTALL, UNINSTALL,
AUTORUN), a document, a program named as Windows 98 sees it (`--exe`), or
where no window can ask.

A game machine runs beside the normal machine and beside other game
machines, each with the lock of its own drive C: (`C-Schicht.host-lock` in
its folder). A second start of one that runs hands over to it and exits.
One that runs is not deleted. While the normal machine runs, a game
machine is made from its menu and not from the command line, which says
so: the registry of a running machine is in its memory. A game machine
ends with its game, also when the game logs Windows off (a 16-bit program
that ends the session does); only a restart the game asks for starts it
again.

A saved state is the whole machine, memory and processors, with the files
the game has written and a picture. In a game machine **Machine → Save
state** writes one, **Load latest state** goes back to the newest, and
**States…** opens the list: the pictures, names and times, with Load,
Rename and Delete. Before a state is loaded the host saves an automatic
one ("Before loading"), of which the newest five stay. Loading starts the
host over with the state; the machine then stands still until the first
key or click. For a game machine that does not run, `--game-machine-states
NAME` lists its states, and `--game-machine-state-save`, `-load`, `-delete`
and `-rename` (with `--state ID` and `--state-name TEXT`) keep and bring
back its files (`tools/host_game_machine_command_linux.h`).

A state names the layout of the machine that wrote it; one of another
layout is listed as "does not fit" and is not loaded. That of a Windows
program (`windows-N-windows-native`) is this host's own: the states of
the Mac and Linux hosts do not fit here, nor these there. That of a DOS
game depends on the DOS machine alone.

## How the port works

The runtime in `src` is the same as on the other hosts; the conditions
that chose the hosted Linux path now choose it on Windows too.

- **x86 code** runs on the processor of the PC where Windows has the
  feature "Windows Hypervisor Platform" turned on: 32-bit code in the host
  process ([Direct execution](#direct-execution)) and 16-bit code in a
  virtual machine of Windows
  ([Execution in the hypervisor](#execution-in-the-hypervisor)). The host
  asks Windows when it starts. Where the feature is off, and with
  `NEO98_CPU=unicorn` anywhere, all of it runs in Unicorn
  (`src/x86_cpu_unicorn.cpp`), as on the Mac, with the i386 code generator
  of Unicorn's TCG; the first start of the desktop then takes three times
  as long. The Linux host runs guest code directly with Syscall User
  Dispatch, which Windows has no counterpart of.
  One of Neo98's patches to Unicorn is for Windows alone
  (`tools/build_unicorn_host.py`, group `commit`): Unicorn commits its
  translation buffer piece by piece here and got the size of the last piece
  wrong, so the host ended with an access violation once a guest had filled
  the 64 MiB.
- **`NEO98_CPU`** chooses the engines by hand: `unicorn`, `native` (the
  direct engine with Unicorn for 16-bit code), `hv` (everything in the
  virtual machine), `native+hv` (the two together) and `auto`, which is
  `native+hv` where Windows has the feature and `unicorn` where not, and
  what no value means.
- **MS-DOS programs** run in DOSBox Pure, as on the other hosts
  (`tools/host_dos_vm.cpp`): the MS-DOS Prompt, a DOS program started from
  Windows and "Restart in MS-DOS mode". The core is a program of Windows of
  its own, built without the POSIX layer below, as upstream builds it for
  Windows. It keeps its machine in globals, so every DOS session opens a
  copy of the DLL (`neo98-dos-core-PID-N.dll` beside it, in the temporary
  folder when the program folder takes no file). Windows keeps the file of
  a DLL that is open, so the copies stay until the host has ended, and the
  next host that starts a DOS program removes those of hosts that are gone.
  On x64 the core's code generator is the one for x86 hosts
  (`core_dyn_x86`), whose helpers answer a fault by their return value: no
  exception passes through generated code, and the unwind information of
  the ARM64 generator (`tools/dosbox_pure_dynrec_unwind.h`) has no
  counterpart here, as on Linux x64.
  What the build changes for Windows alone is in
  `tools/build_dosbox_pure.py` and `tools/dosbox_pure_windows.h`; the files
  the other systems build from keep their text, because a saved state of a
  DOS machine there depends on it. One correction is made that way: the
  folder of a drive is handed to the core with backslashes, since its list
  of a folder splits a path at those alone, and a file a DOS program made
  in the root of a drive stayed empty, because COMMAND.COM did not find the
  file it had just made for a redirection. A second one was found here and
  is in the file all systems build from (`tools/dosbox_pure_files.inc`): a
  long-name call that fails records its error with DOS, so that
  COMMAND.COM, which asks for it, goes on; without that `copy` copied
  nothing and `dir` of one file listed nothing. It is code and no field of
  a state, so the states saved before it load on every system
  (`STATE_NEUTRAL` in `tools/build_dosbox_pure.py`,
  `tools/test_dos_state_schema.py`).
  The command-line host has no DOS machine, as on Linux.
- **Threads of the guest** are fibers with an assembly switch of their own,
  `src/fiber_x86_64_windows.S`. It follows the Windows x64 calling
  convention and switches the stack bounds in the TIB, so that C++
  exceptions and stack probes work on a fiber's stack.
- **POSIX** is a compatibility layer in `tools/host_windows`. The folder
  `posix` holds the headers that MinGW lacks or has differently
  (`sys/mman.h`, `sys/socket.h`, `poll.h`, `dirent.h`, `spawn.h`, …); it is
  first on the include path of the host layer. `posix_files.cpp`,
  `posix_net.cpp`, `posix_process.cpp` and the other `posix_*.cpp` files
  implement them over Win32 and Winsock and are compiled without those
  headers. `posix_print.cpp` hands the text of a `printf` or `fprintf` for
  the log to Windows in one write: the C library of Windows has no line
  buffering and writes such a stream character by character, which mixed
  the lines of two threads letter by letter and cost a call of the system
  for each character. File names are UTF-8
  (the manifest sets the code page), paths may be long, and a file's
  number has 64 bits: MinGW's `ino_t` has 16, which made every folder look
  changed on each look.
- **The window** is `tools/neo98_windows.cpp`: an SDL 2 window around the
  same session the Linux hosts use (`tools/linux_session.h`).
  `tools/host_windows/window_shell.cpp` adds what is Win32: the menu bar,
  the file dialogs, the clipboard and the console of a host started from a
  terminal.
- **The devices of the PC** come in two files, split as the window is.
  `tools/host_devices/windows.cpp` is the back end of the devices service
  (`tools/host_devices/platform.h`), in the words of the service;
  `tools/host_windows/devices_shell.cpp` asks Windows: the drive letters
  and their media, SetupAPI for the devices on USB and the cameras, Media
  Foundation for the pictures of a camera, and the wireless service
  (`wlanapi`). Media Foundation and the wireless service are opened by
  name when they are first needed, so the host also starts on an N edition
  of Windows, which has no Media Foundation. The programs for Windows 98
  (`NEO98HW.EXE`, `CAMERA.EXE` and two drivers, `tools/build_host_devices.py`)
  are built with every host and lie in `build\host-devices`.
- **Serial devices** are part of the POSIX layer
  (`tools/host_windows/posix_serial.cpp`): `tools/host_comm.h` opens the
  endpoint of a COM port with `open`, sets its line with `tcsetattr` and
  `ioctl` and reads and writes without waiting, and the layer does that
  with a COM port of the PC or a named pipe. Windows has no handle that
  never waits, so each such descriptor keeps one read and one write under
  way and answers `EAGAIN` while they are.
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
- **Saved states** are the ones of the other hosts (`src/x86_state*.cpp`,
  `tools/host_savestate.h`), with what a Windows program needs answered
  here. The table that says where every variable of the runtime lies comes
  from the debug information of the built program, read by
  `tools/state_layout_coff.py`: a PE program has no file symbols, so the
  map of the linker (`neo98-host.exe.map`) says which object a static
  belongs to, and the objects are compiled with DWARF 5, whose address
  table names a variable that has no linkage name. The addresses are
  relative to the start of the program, which Windows loads somewhere else
  on every start, and the build is known by the GUID of its debug
  directory. The state wants every block of memory back at its address:
  `malloc` and its kin of the POSIX layer keep a list of the live blocks
  with their sizes (`posix_process.cpp`), and `posix_state.cpp` tells
  where the program lies and which pages can be written. Both engines
  hand over their mappings and registers, and a state saved on one is
  loaded on the other. The window of the states is `tools/host_windows/state_window.cpp`, Win32
  with GDI+ for the pictures. The host has no `exec`: a load starts a
  second process and waits for it.
- **The seamless view** (`tools/host_windows/seamless.h`) follows the X11
  host: the windows, their shapes and their order come from
  `tools/host_seamless.h`, which the hosts share, and every item of it is
  one borderless SDL window, so keys and the mouse arrive as in the
  host's own window. `tools/host_windows/seamless_shell.cpp` is the Win32
  part behind a header without `<windows.h>`: the shape as a window
  region, the picture with GDI from the pixels of the guest (read back
  from the graphics card while the view is on; the direct way to the
  screen is for the host's own window), the styles that give a window a
  taskbar button or keep a menu from taking the keyboard, the owner of a
  dialog, the order of the windows after each change, and the wishes of
  the taskbar, which go to Windows 98 as `WM_CLOSE` and `WM_SYSCOMMAND`.
  A new window is cloaked until its first picture is there. The icon of
  the notification area is in `tools/host_windows/window_shell.cpp`.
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

## Direct execution

`NEO98_CPU=native` runs the 32-bit code of the guest on the processor of the
PC itself instead of in Unicorn (`tools/host_windows/direct_cpu.cpp`, behind
`X86::Cpu` like the direct engine of the Linux host), with Unicorn for
16-bit code; without a value the host uses this engine together with the
one of the next section where it can. Of the 452 tests that need Windows 98, 367 pass on it in a pass
with three at a time, against 366 on Unicorn; the tests that differ pass on
both when they run alone. `neo98-cli.exe` has to be built again for it
(`python neo98.py build-cli`): the tests use the one that is there.

- **How.** 64-bit Windows keeps a 32-bit code segment for its own 32-bit
  programs (selector 23h). The host enters guest code there with `IRETQ`,
  and a gate of the runtime is a far call back into 64-bit code. Whatever
  else ends a run arrives at a vectored exception handler: page faults,
  `INT n`, privileged instructions, the single step.
- **Addresses.** The guest's 4 GiB lie at the same addresses in the host.
  The host reserves everything free between 64 KiB and 4 GiB as soon as it
  starts, before a driver of the PC can put a DLL there. Each process of
  the guest has its memory in a section of its own, shown at the guest's
  addresses while that process has the processor; a change of process
  changes the views.
- **FS.** The guest's thread block is reached through FS with the base set
  by `WRFSBASE`. Windows puts its own base back when it switches threads;
  the next access of the guest then faults, and the handler restores it.
- **Time slices and stops** come from a second thread that suspends the
  guest's every 2 ms and sends it back into the host. Windows suspends a
  thread inside its kernel too, in the middle of its work on a fault of
  the guest; it then reports the fault with the registers the second
  thread set, and the handler takes it for the guest's by that.
- **16-bit code** cannot run this way: 64-bit Windows gives a program no
  way to make segments. It stays in Unicorn, which shares the memory
  (`src/x86_cpu_dual.cpp`, the pair the Mac uses with FEXCore), so the
  Windows build keeps `libunicorn.dll`.
- **Device memory**, the VGA window at A0000, cannot be served in place
  either. The engine stops before such an instruction, and the pair runs
  that one instruction on its second engine.

What it brings on the PC of the port (Windows 11), each number the
time until the taskbar exists or the guest's own clock:

| | Unicorn | Direct |
| --- | --- | --- |
| First logon (135 programs) | 31.5 to 33.5 s | 24.3 to 25.1 s |
| A later start of the desktop | 0.4 s | 0.2 s |
| Sieve of Eratosthenes, 40 rounds over 1 MiB | 992 ms | 64 ms |
| Mandelbrot set in x87 arithmetic | 5743 ms | 160 ms |
| A chain of 240 million multiplications | 592 ms | 368 ms |
| 320,000 calls into the runtime | 144 ms | 144 ms |

A program that computes gains most, floating point above all. The first
logon gains a quarter: of what is left, half is 16-bit code of setup in
Unicorn and the rest the host's work with files.

Limits:

- A fault of the guest needs about 4 KiB of free stack below its stack
  pointer, because Windows writes the exception there. A program that
  faults with less ends the host.
- Windows cannot hide the processor from the guest: `CPUID` and `RDTSC`
  answer for the PC, not for a processor of the time.
- Windows keeps pages of its own at 7FFE0000 in every process. The guest
  sees those instead of its own; `OLE32.DLL` of Windows 98 ends on the
  first of them.
- No 3DNow!.

`NEO98_NATIVE_STATS=1` prints for each process how often the guest was
entered, how many gates and faults it took, how often FS was restored and
how many faults arrived after a time slice had taken the thread away.
`python tools/test_cpu_windows_direct.py` tests the engine by itself,
without Windows 98.

## Execution in the hypervisor

`NEO98_CPU=hv` runs all code of the guest in a virtual machine of the
Windows Hypervisor Platform (`tools/host_windows/hv_cpu.cpp`, behind
`X86::Cpu` as well). `NEO98_CPU=native+hv` runs 32-bit code on the direct
engine above and only what that one cannot run in the virtual machine:
16-bit code, the x86 module of the DOS process and the TrueType machine.
Neither creates a Unicorn engine. Both need the Windows feature "Windows
Hypervisor Platform" turned on; without it the host says so and does not
start a guest.

`NEO98_CPU=auto` is `native+hv` where Windows has that feature turned on
and Unicorn where it has not: the host asks Windows when it starts. It is
what the host does without a value.

- **One virtual machine.** Windows lets one partition of a program map
  memory, and the runtime needs an address space for every process of the
  guest. So the host has one partition with one virtual processor, and
  each processor of the runtime is a slot of 4 GiB in the partition's
  guest physical addresses. The virtual processor runs with paging, each
  slot has page tables that never change and put the whole linear address
  space onto its 4 GiB, and what a page may be used for is the partition's
  mapping alone.
- **Segments** are the guest's own. Its descriptor tables lie in its
  memory and the virtual processor loads from them, so 16-bit code,
  FS and the privilege levels need nothing from Windows.
- **Leaving the guest.** The virtual processor has no interrupt table.
  A gate is the `HLT` at its entry, an exception is an exit, `INT n` is
  the fault of the empty table, and memory the partition does not map
  for the access is a memory exit. Gates that hold code the hook has to
  see first (the `RET` stubs of the TrueType machine) lie on pages the
  guest may not execute.
- **Time slices and stops** are a second thread that cancels the run of
  the virtual processor every 2 ms.
- **Device memory** works here: Windows emulates the instruction
  (`WinHvEmulation.dll`) against the device of the host.

One exit by `HLT` or exception and the way back cost about 3.7
microseconds on the PC of the port, eight times a gate of the direct
engine, and a memory exit about 15. The first logon needs 1.76 million
exits, of which 80,000 come from 16-bit code. First logon until the
taskbar exists, each engine three times in one sitting:

| | Time |
| --- | --- |
| Unicorn | 37 s (26 to 37) |
| Direct, with Unicorn for 16-bit code | 23 s (22.9 to 23.7) |
| Hypervisor | 16 s (13.9 to 16.3) |
| Direct, with the hypervisor for 16-bit code | 10.5 s (9.4 to 10.6) |

A program that calls the runtime very often is slower in the hypervisor
than on the direct engine, by up to the factor of eight; the pair has the
fast gates for 32-bit code and the processor for 16-bit code.

What has run on it: the engine test (`python
tools/test_cpu_windows_direct.py` runs it for the direct engine, for this
one and for the pair of both, and skips the last two where Windows has no
hypervisor), the first logon, and the 452 tests that need Windows 98, two
at a time:

| | Pass | Time of all tests |
| --- | --- | --- |
| Unicorn (three at a time) | 366 | 453 min |
| `NEO98_CPU=native` (three at a time) | 367 | 403 min |
| `NEO98_CPU=hv` | 369 | 298 min |
| `NEO98_CPU=native+hv` | 370 | 297 min |

No test fails on `hv` or `native+hv` that passes on Unicorn. A program
that does nothing but call the runtime shows what the exits cost: 320,000
calls take 144 ms on Unicorn and on the direct engine and 1168 ms with
`hv`; the pair has the 144 ms. `NEO98_NATIVE_STATS=1` prints entries,
gates, faults, cancelled runs and mapping calls for each processor.

Limits: `CPUID` and `RDTSC` answer for the PC; the partition takes guest
physical addresses up to 128 TiB, and the host uses at most 4096 slots at
a time.

## Diagnostics

| Variable | Effect |
| --- | --- |
| `NEO98_HOST_MENU="30:open=D:\x.txt;5:quit"` | Runs menu items by themselves: each waits its seconds after the one before. Items: `open`, `quit`, `cut`, `copy`, `paste`, `pause`, `reboot`, `ctrl-alt-delete`, `start-menu`, `report`, `scale1` to `scale4`, `fullscreen`, `drive-d`, `cdrom`, `eject`, `network` |
| `NEO98_HOST_INPUT_TRACE=1` | Prints the keys, buttons and focus changes the window gets |
| `NEO98_HOST_DUMP=1` | `neo98-cli`: at the time limit, every process and thread of the guest with what it waits for |
| `NEO98_AUDIO_TAP=FILE` | Writes the mixed sound to a file; with `SDL_AUDIODRIVER=dummy` on a PC without a sound device |

`python neo98.py run` writes the host's output to `build/host-session.log`.

## Tests

```sh
pacman -S --needed mingw-w64-i686-gcc   # i686-w64-mingw32-gcc builds the test programs
export PATH=$PATH:/mingw32/bin
python tools/test_public.py
```

runs the tests that need no Windows 98, as CI does on the other systems
([BUILDING.md](BUILDING.md#tests)). That runner hides drive C:, so a
test that needs Windows 98 counts as such; started by itself
(`build/analysis-venv/bin/python tools/test_NAME.py`) such a test takes
`build/win98-c`. `tools/public_tests.json` lists under
`windows-x64` the tests of what this host does not have (ARM64 programs,
Media Center).

The tests are written for macOS and Linux. What they take for granted there
is given to them in one place each instead of in every test. What concerns
Python itself is in `tools/windows_python.py`, which `neo98.py`,
`tools/win98_c.py` and `tools/test_support.py` import on Windows, so every
test has it:

- **Sanitizers.** The tests name `-fsanitize=address,undefined`; clang of
  UCRT64 has no runtime for it, so `neo98.tool_environment` takes the flag
  off clang's command line (`CCC_OVERRIDE_OPTIONS`). Only the CLANG64
  environment of MSYS2 has those runtimes.
- **The POSIX layer.** Many tests call `clang++` themselves on sources of
  the hosts. `native_app.host_layer_config` writes a clang configuration
  file, which `tool_environment` names to clang: every program compiled for
  this PC gets the headers of `tools/host_windows/posix`, links the layer
  (`libneo98posix.a`) and has the 8 MiB stack of the other systems, where a
  test keeps the whole machine on it. A program for the guest
  (`--target=...`) gets none of that, and `--no-default-config` keeps it
  from a file that wants the real headers of Windows.
- **Program names.** clang names a program `NAME.exe` when it is asked for
  `NAME`, and the tests read, hash and remove `NAME`. After a link by clang,
  `windows_python` gives the program that second name (a hard link). Windows
  starts a program whatever its name ends in, as long as the path is
  absolute.
- **Read-only files.** Windows deletes no file with the read-only
  attribute, which the read-only files of a copy of drive C: carry;
  `shutil.rmtree` clears it first.
- **Unicorn.** A program a test links finds Neo98's `libunicorn.dll`
  through the search path of the tool environment
  (`build/unicorn-host/lib`): Windows has no rpath.
- **Text files.** Python ends the lines of a text file with CR LF here,
  and what reads the files of the tests expects the bytes that were written
  (the click script of the probe, a batch file for the guest, a size that
  is compared). `open` writes a text
  file with the line ends it was given unless the caller names others.
- **Long command lines.** Windows takes 32767 characters, and the link of a
  test's runner names some hundreds of objects by their full paths.
  clang gets such a line in a response file.
- **`os.sync`** does not exist in Python on Windows; it is given as
  a call that does nothing.
- **Short sleeps.** Windows rounds a wait up to its timer period, 15.6 ms
  unless a program asks for less, and the hosts and the runners of the
  tests sleep one millisecond at a time while the guest idles. The POSIX
  layer asks for a period of 1 ms when a program starts
  (`tools/host_windows/posix_process.cpp`).
- **Limits that assumed another speed.** A round of the engine with
  nothing to run comes back at once, and the runner here is built without
  the sanitizers: the 40000 rounds `tools/test_process_end_screen_native.cpp`
  waited for a child that lives 200 ms were over after 150 ms, and it waits
  by the machine's clock now. The other way round,
  `tools/test_module_table_host.py` allowed 60 seconds for 600 loads of a
  DLL, which ran out at 575 with other tests beside it; it allows 180.
- **The programs of the tests.** gcc 16 of MSYS2 works out the arguments
  of a call from the right, and a line such as
  `addf("%d/%d", set(list), count(list))` then reports the count from
  before the change: the fixtures give each such answer a call of its own.
  `nasm` 3 wants the size of an operand at the memory operand
  (`mov word [x], label`).
- `build/analysis-venv`, which the tests start Python from, is a virtual
  environment over the packages of MSYS2; `neo98.py` makes it.
- A test and everything it starts run in a job object
  (`tools/windows_host.py`), which stands in for the process group of the
  other systems: it ends with the test, whatever the test left running.
  The tests' temporary files are in `build/public-tests`, not in the
  user's temporary folder.
- A build may replace a host that still runs (a test builds while another
  runs the host): the old file is renamed aside and removed by a later
  build (`native_app.put_program`).
- An antivirus program may take the small test programs the tests build
  for infected and remove them; the folder of the checkout needs an
  exception then.

### The seamless view

`tools/test_windows_seamless.py` starts the host on a desktop of its own
that nobody sees (`CreateDesktop`; `tools/windows_desktop.py`), which is to
this host what Xvfb is to the X11 one: the windows of the view are real
there, with their regions, owners, order and pictures (`PrintWindow`), and
nothing appears on the desktop of the person at the PC. It checks Notepad
with its menu and its Open dialog, the wishes of the taskbar, Explorer as
the shell with the Start menu, the taskbar and the icons of Windows 98, a
DirectDraw program in full screen and the one-window layer. Such a desktop
has no window in front and no real mouse: which window has the keyboard,
clicks with the mouse of the PC, the buttons of the taskbar and the menu
of the notification icon are not part of the test. The host writes what
its view holds to the file `NEO98_SEAMLESS_DUMP` names.

### Game machines

`tools/test_windows_game_machine.py` is to this host what
`tools/test_game_machine_host.py` is to the Mac host, with the same guest
(`tools/game_machine_fixture.c`) in a clone of the pristine drive C:. Its
five parts (`--only PART` runs one after the first): the command line
makes, lists and deletes game machines; the write layer over the file
layer of the port, where the game reads, writes, deletes, renames, lists,
maps, locks and watches files of the normal drive, two of them deleted
there while it holds them open, and the normal drive is the same
afterwards, file for file; games without a shell, one whose first process
starts a second and leaves, one that faults, a DOS program and a 16-bit
one; the normal machine with game machines beside it, with the locks, the
second starts and what is refused while one runs; and, on a desktop nobody
sees, the question when a program is opened, whose buttons, check box and
menu item the test works as a person does.
`tools/test_windows_savestates.py` has the saved states.

### The package

`tools/test_windows_setup.py` starts the host as the package has it, on
such a desktop, with the settings and Windows 98 in the folder of the test.
It works the setup window as a person does: it reads the controls, writes
into the fields and presses the buttons. A folder without Windows 98 is
refused, Cancel during an import leaves nothing behind, an import to the
end leaves a machine the host starts, and the second start asks nothing. It
installs nothing from a CD image, which takes half an hour and a product
key. Its first check starts the program of the package, the one without
Unicorn, with `NEO98_HYPERVISOR=0`: it names the Windows feature it needs
and opens no setup window.

`tools/test_update_app.py` runs the updater on Windows as on the other
systems, with small stand-in packages; a stand-in for `python.exe` starts
the Python of the test, because the helper is found beside the program.
`tools/test_update_package.py build/Neo98-windows-x64.zip` updates the real
package from its version to the next one, with a server on the PC in
GitHub's place, and looks whether a file of the person in the folder is
still there. It needs a package with a version:
`NEO98_RELEASE_VERSION=0.0.1 python tools/windows_app.py --release`.

### Devices of the PC

`tools/test_windows_serial.py` checks the serial devices of the layer
without a COM port: how a line format becomes the one of Windows (speed,
data, parity and stop bits, flow control), that a port the PC lacks is
refused, and bytes both ways through a named pipe the test serves, also
with the far end slow to read, with the far end gone and through the
ports of `tools/host_comm.h` as a program of Windows 98 uses them.
`tools/test_host_devices_claims.py` and, with Windows 98,
`tools/test_camera_host.py` (the test camera through the capture driver)
run as on the other hosts. `tools/test_windows_log_lines.py` prints from
two threads into one file and finds every line whole.

### Timed input

The host tests drive the host with `NEO98_HOST_INPUT="seconds:action=value;..."`,
the input script of the other hosts (`tools/host_input_linux.h`); the
Windows host runs the same script. `NEO98_HOST_DEADLINE` and
`NEO98_HOST_STATS` work as there, and without a screen
(`SDL_VIDEODRIVER=dummy`) the host ends when its first program has and
leaves the clipboard of the PC alone: nothing of it reaches the guest, and
nothing the guest copies reaches it. `NEO98_HOST_SCREEN=WxH` stands in for
the room the window has on the screen, and the host says the size of its
window as the others do (`NEO98 HOST canvas`, `NEO98 HOST view`).
`motion=x,y[,dx,dy]` is the hand on the mouse at a point of the window,
and `windows=1` lists the guest windows that have a button on the taskbar
and, in the seamless view, the windows of the view. `press=x,y` and
`release=x,y` are the left mouse button at a point of the window, in the
seamless view at a point of the work area (SDL takes the place of a
posted mouse message from the real pointer, so a test cannot post one),
and `mask=FILE` writes the shapes of the view as a picture.
Steps this host does not take yet, each named on the terminal when a script
uses it: the clipboard of the PC (`pbtext`, `pbfiles`, `pbimage`, `pbdump`:
a test must not write to the clipboard of the person at the PC, and the
host has no private one yet), `hostshot`, `hand`, `touch`,
`menu=describe` and the `native-` steps of the seamless view.
`state-window=open`, `describe`, `select=NAME`, `load`, `save=NAME`,
`rename=NAME`, `keep`, `delete`, `close` and `png=FILE` drive the window
of the states and print what it shows.

`--exe` takes a path of Windows 98 (`C:\WINDOWS\NOTEPAD.EXE`) or a file of
the PC. A drive letter starts both here: with forward slashes, as the tools
of MSYS2 write a path, it is the file of the PC when there is one.

## What is missing

- **DirectX of the stock installation is 6.1.** A game for DirectX 7 or
  later needs its runtime installed in Windows 98, as on a real PC.
- **Of the seamless view:** the pointer trails of Windows 98 are not
  drawn (the X11 and the Wayland host draw them). Nothing can be dragged
  from a window of Windows 98 to the PC, as on the other hosts. The
  picture of a 3D program in a window comes back from the graphics card
  for its window, which costs speed a game in full screen does not lose.
- **Of saved states:** a 32-bit Windows program is saved and loaded on
  the engines of the PC alone. Where the "Windows Hypervisor Platform" is
  off, or with `NEO98_CPU=unicorn`, the host says so instead of saving,
  and a state that is loaded there starts the game over with the files of
  the state; a DOS game is saved everywhere. The menu items have no keys
  yet.
- **Of game machines:** the menu makes and starts them; deleting one is
  for the command line (`--game-machine-delete`), as in the Linux host.
  What the Mac host has beyond that is not here: an item that makes one
  from the program in front, one that shows its folder, and the icon of
  the game on its launcher (`Game.cmd` has none).
- **Of the devices of the PC:** what the PC this port was written on does
  not have was built and not tried: a COM port (the tests reach the same
  code through a named pipe, and check how the line format is read), a
  camera (the test camera runs), a stick, a memory card and a floppy disk
  (a disc image mounted in Windows became a drive of Windows 98, could be
  read, went away with the image and was ejected), a game controller with
  its force feedback, and a notebook's battery. Of the wireless adapter,
  the adapter and its radio were read; the list of networks, connecting,
  disconnecting and forgetting a network were not tried. An external disk on USB is no medium for the service
  (`--drive` gives it to Windows 98), and a disc image mounted in Windows
  that is also given to Neo98 as an image shows twice.
- **Of the package:** it is a zip, not an installer: there is no entry in
  the Start menu, no program to remove it, and `.exe` files and CD images
  are not opened with it from Explorer. The programs are not signed, so
  Windows asks before it starts a downloaded copy. The package has no
  Unicorn and runs only where the Windows feature "Windows Hypervisor
  Platform" is on. The Windows job of the release workflow
  (`.github/workflows/release.yml`) is written like the two others and has
  not built a release yet.
- **Speed without the hypervisor.** Where the Windows feature "Windows
  Hypervisor Platform" is off, everything runs in Unicorn in a build from
  source, and the first start of the desktop takes about half a minute on
  a current PC instead of ten seconds.
- **Some of the tests.** Of the 465 tests that need Windows 98, 407 pass
  on the engines the host chooses by itself (`native+hv`, two at a time)
  and 39 need tools that are not in this tree. The two that came to the
  463 of before are the test of the camera and the one of game machines,
  each run by itself. Of those 463, 403 passed in one pass over all of them
  with the package in the tree, whose test of the setup window is the one
  that came to the 462 of before. A second pass on a build without Unicorn
  (`NEO98_WITH_UNICORN=0`), as the package has it, gives the same;
  `test_desktop_icon_mask_host.py` passes since the host writes the mask
  of the view, and `test_process_legacy_native.py`
  passes in one run of three (its program gives the guest a fixed number
  of turns). Of those 461, 401 passed
  with game machines and saved states in the host, whose two tests are the
  ones that came to the 459 of before. Of those 459, 399 passed. That was
  the pass over the
  452 tests of before the DOS machine, where 370 passed, and after it a
  pass over the DOS tests alone: 22 more of the 452 pass with it, and so
  do the 7 that count as needing Windows 98 since. One of those,
  `test_dos_dpmi_api_host.py`, passes where the clock of the PC is an hour
  east of UTC, as on the machine its reference comes from: it compares the
  time of a file in local time (203 of 205 checks elsewhere). The numbers
  from here on are those of Unicorn before the DOS machine, where 368 of
  the 452 passed. A pass over all of
  them with three at a time gave 366 and one with four at a time 359:
  scripts with fixed times come late where Unicorn runs the guest and
  other tests have the processor. `test_wheel_host.py` passes alone (four
  runs of four) and lost one to three of its twenty checks, other ones
  each time, in three passes with others beside it; the rest of those
  tests passed two at a time. Of
  the other 45, 41 tested what this list named as missing then, 23 of them
  MS-DOS programs; 22 of those pass now, and the 23rd,
  `test_linux_dos_settings.py`, builds the game machine of the Linux host.
  Four are open, none by a host that stops or never ends:
  `test_device_manager_host.py` takes half an hour and misses the page of
  two devices of fourteen, whose script allows a fixed time for each page;
  `test_host_desktop_size.py` (19 of 21) loses the title of a click to the
  move of the pointer that follows it; `test_desktop_menu_close_host.py`
  (11 of 13) finds the area it compares covered by the dialog; and in
  `test_strings_win16_host.py` a string function of KERNEL given a null
  pointer ends with a page fault at address 0, where the port expects the
  general protection fault it answers.
  `python tools/test_public.py` itself hides drive C: and runs
  without unexpected failures ([Tests](#tests)). There are no sanitizer
  builds: clang of UCRT64 comes without those runtimes.
- **Small parts of the window host**: the note in the title when a program
  stopped answering, the microphone item of the menu.

## Licenses in a Windows build

Building and running the host touches no license question. One comes up
only for somebody who hands the built programs to others, and it is the
one [BUILDING.md](BUILDING.md) describes for the other hosts:

- Neo98 itself is GPL-2.0-or-later.
- Unicorn (`libunicorn.dll`) is under the GPL version 2 only. The Windows
  host of a build from source contains it, like the Mac app and unlike the
  Linux package.
- shaderc (`libshaderc_shared.dll`) is under Apache 2.0, which the Free
  Software Foundation counts as compatible with version 3 of the GPL and
  not with version 2. The Linux package ships it and is distributed under
  version 3, which it can be because it has no Unicorn.

[The package](#the-package) goes the way of the Linux package: it ships
shaderc and has no Unicorn. `tools/windows_app.py` builds its two programs
with `NEO98_WITH_UNICORN=0`, which leaves `src/x86_cpu_unicorn.cpp` out
and defines `NEO98_NO_UNICORN` as the Linux build does, takes no
`libunicorn.dll`, and refuses a program in which it finds Unicorn. What
that costs is the PC without the hypervisor, where the package does not
run.

[The package](#the-package) also carries programs and DLLs as MSYS2 built
them: SDL and the Vulkan loader beside the hosts, and in the toolkit QEMU,
mtools, cabextract, Tesseract and Python with what they load, about a
hundred MSYS2 packages in all, most of them libraries of QEMU. Several are
under the GPL or the LGPL. `LICENSES\msys2\PACKAGES.txt` in the package
lists each with its version, the licence it names, its files and the source
package MSYS2 built it from, by its address on the server of MSYS2
(`https://repo.msys2.org/mingw/sources/`). A release has the same list
beside the zip, `Neo98-windows-x64-sources.txt`, and its notes link to it;
the source packages themselves, 1.3 GB together, stay on that server and
are not copied into the release, so an address ends when MSYS2 removes that
version. DOSBox Pure and the FreeDOS boot sector are built by Neo98 itself,
from the sources the releases of the other systems publish.
