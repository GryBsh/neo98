#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Serial devices of the Windows host: a COM port of Windows 98 that leads to a device of the PC.

The endpoint of a COM port may be a COM port of the PC (COM3) or a named pipe
another program serves (\\\\.\\pipe\\NAME), beside the TCP endpoint every host
has (tools/host_comm.h, tools/host_windows/posix_serial.cpp). A PC rarely has
a COM port, so this test is the far end itself: it serves two named pipes and
answers on them.

    the line format a program of Windows 98 asks for, as a COM port of the PC gets it
    a COM port the PC does not have is a port with no cable
    a pipe: bytes both ways, more than the far end takes at once, and a far end that goes away
    the same behind COM2 of the machine, as a program of Windows 98 reaches it

No COM port of the PC is opened: with a real one, its line format, its modem
lines and its break go through calls of Windows this test cannot make.

    python tools/test_windows_serial.py
"""
import os
import subprocess
import sys
import threading
import time
from pathlib import Path

if __name__ == '__main__' and sys.platform != 'win32':
    print('SKIP: serial devices of the Windows host; the other hosts open theirs through the system (tools/host_comm.h)')
    sys.exit(77)

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(1, str(ROOT / 'tools'))
import _winapi  # noqa: E402
import neo98  # noqa: E402
from native_app import host_layer_config  # noqa: E402

BLOCKS = (300000, 200000)


def serve(pipe, block, errors):
    """The far end of one pipe: it answers the greeting, takes the block
    after a moment (so that the sender has to wait) and sends it back."""
    def take(count):
        data = b''
        while len(data) < count:
            data += _winapi.ReadFile(pipe, count - len(data))[0]
        return data

    try:
        _winapi.ConnectNamedPipe(pipe)
        if take(6) != b'ready\n':
            errors.append('the greeting did not arrive')
        _winapi.WriteFile(pipe, b'hello\n')
        time.sleep(0.5)
        data = take(block)
        for at in range(0, len(data), 8192):
            _winapi.WriteFile(pipe, data[at:at + 8192])
        if take(4) != b'bye\n':
            errors.append('the last line did not arrive')
    except OSError as error:
        errors.append(str(error))
    finally:
        _winapi.CloseHandle(pipe)


def main():
    host_layer_config()
    out = ROOT / 'build/windows-serial'
    out.mkdir(parents=True, exist_ok=True)
    binary = out / 'test-windows-serial.exe'
    subprocess.run(['clang++', '-std=c++17', '-O1', '-g', '-I', str(ROOT / 'tools'), str(ROOT / 'tools/test_windows_serial.cpp'),
                    '-o', str(binary)], check=True, env=neo98.tool_environment(), cwd=ROOT)
    names, threads, errors = [], [], []
    for index, block in enumerate(BLOCKS):
        name = r'\\.\pipe\neo98-serial-%d-%d' % (os.getpid(), index)
        # One client, bytes, 64 KiB each way: less than the block, so a write waits.
        pipe = _winapi.CreateNamedPipe(name, _winapi.PIPE_ACCESS_DUPLEX, 0, 1, 65536, 65536, 0, 0)
        thread = threading.Thread(target=serve, args=(pipe, block, errors), daemon=True)
        thread.start()
        names.append(name)
        threads.append(thread)
    result = subprocess.run([str(binary), *names], cwd=ROOT, timeout=120)
    for thread in threads:
        thread.join(10)
    for error in errors:
        print('FAIL far end:', error)
    return 1 if result.returncode or errors else 0


if __name__ == '__main__':
    sys.exit(main())
