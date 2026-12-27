# SPDX-License-Identifier: GPL-2.0-or-later
"""What the Python tools need from Windows and Python does not offer there.

Only imported on Windows (sys.platform == 'win32'), by the tools that have a
POSIX call without a Windows form in the standard library: an exclusive lock
on a file (tools/host_lock.py), a UNIX domain socket (QEMU's monitor in
tools/setup_win98.py), and a sparse file with the size it really occupies.
docs/WINDOWS-HOST.md.
"""
import ctypes
from ctypes import wintypes
import msvcrt
import os
import socket
import stat

_kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
_winsock = ctypes.WinDLL('ws2_32', use_last_error=True)

LOCK_SH, LOCK_EX, LOCK_NB, LOCK_UN = 1, 2, 4, 8


class _Overlapped(ctypes.Structure):
    _fields_ = [('Internal', ctypes.c_void_p), ('InternalHigh', ctypes.c_void_p),
                ('Offset', wintypes.DWORD), ('OffsetHigh', wintypes.DWORD),
                ('hEvent', wintypes.HANDLE)]


_kernel32.LockFileEx.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD,
                                 wintypes.DWORD, ctypes.POINTER(_Overlapped)]
_kernel32.LockFileEx.restype = wintypes.BOOL
_kernel32.UnlockFileEx.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD,
                                   ctypes.POINTER(_Overlapped)]
_kernel32.UnlockFileEx.restype = wintypes.BOOL


def _lock_range():
    # One byte far behind the end of any file. A lock of Windows keeps other
    # handles from reading and writing the bytes it covers, and the files the
    # tools lock are also read; nothing is ever stored out there.
    return _Overlapped(None, None, 0xfffffffe, 0x7fffffff, None)


def flock(stream, operation):
    """fcntl.flock for a file object or descriptor: LOCK_EX or LOCK_SH, with
    LOCK_NB to fail at once (BlockingIOError), LOCK_UN to release."""
    handle = msvcrt.get_osfhandle(stream if isinstance(stream, int) else stream.fileno())
    where = _lock_range()
    if operation & LOCK_UN:
        _kernel32.UnlockFileEx(handle, 0, 1, 0, ctypes.byref(where))
        return
    flags = (2 if operation & LOCK_EX else 0) | (1 if operation & LOCK_NB else 0)
    if not _kernel32.LockFileEx(handle, flags, 0, 1, 0, ctypes.byref(where)):
        error = ctypes.get_last_error()
        if error == 33:    # ERROR_LOCK_VIOLATION
            raise BlockingIOError(11, 'The file is locked by another process')
        raise ctypes.WinError(error)


class _SocketAddress(ctypes.Structure):
    _fields_ = [('family', ctypes.c_ushort), ('path', ctypes.c_char * 108)]


_winsock.socket.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int]
_winsock.socket.restype = ctypes.c_size_t
_winsock.connect.argtypes = [ctypes.c_size_t, ctypes.POINTER(_SocketAddress), ctypes.c_int]
_winsock.closesocket.argtypes = [ctypes.c_size_t]

AF_UNIX = 1


def unix_socket(path, timeout=None):
    """A connected stream socket of the UNIX domain, as a socket.socket.

    Windows has had the address family since 2018 and QEMU listens on it, but
    Python's socket module does not know it here. Winsock creates and
    connects the socket; everything after that is family-neutral."""
    name = os.fsencode(str(path))
    if len(name) >= 108:
        raise OSError(f'Socket path too long: {path}')
    socket.socket().close()    # Python starts Winsock with its first socket.
    handle = _winsock.socket(AF_UNIX, socket.SOCK_STREAM, 0)
    if handle == ctypes.c_size_t(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    address = _SocketAddress(AF_UNIX, name)
    if _winsock.connect(handle, ctypes.byref(address), ctypes.sizeof(address)):
        error = ctypes.get_last_error()
        _winsock.closesocket(handle)
        raise ConnectionError(f'{path}: Windows socket error {error}')
    connection = socket.socket(socket.AF_INET, socket.SOCK_STREAM, 0, fileno=handle)
    connection.settimeout(timeout)
    return connection


_kernel32.DeviceIoControl.argtypes = [wintypes.HANDLE, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD,
                                      ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD),
                                      ctypes.c_void_p]
_kernel32.GetCompressedFileSizeW.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(wintypes.DWORD)]
_kernel32.GetCompressedFileSizeW.restype = wintypes.DWORD


_kernel32.SetFilePointerEx.argtypes = [wintypes.HANDLE, ctypes.c_longlong, ctypes.c_void_p, wintypes.DWORD]
_kernel32.SetEndOfFile.argtypes = [wintypes.HANDLE]


def sparse_truncate(stream, size):
    """stream.truncate(size) for an empty file that is to stay sparse, as a
    file of APFS or ext4 is without being asked. Python's truncate writes
    zeros up to the new end on Windows. Where the file system has no sparse
    files (FAT, exFAT) the file simply occupies its whole size."""
    stream.flush()
    handle = msvcrt.get_osfhandle(stream.fileno())
    done = wintypes.DWORD()
    _kernel32.DeviceIoControl(handle, 0x900c4, None, 0, None, 0, ctypes.byref(done), None)    # FSCTL_SET_SPARSE
    if not _kernel32.SetFilePointerEx(handle, size, None, 0) or not _kernel32.SetEndOfFile(handle):
        raise ctypes.WinError(ctypes.get_last_error())
    _kernel32.SetFilePointerEx(handle, 0, None, 0)


def allocated_bytes(path):
    """The bytes a file occupies on its volume, st_blocks * 512 elsewhere."""
    high = wintypes.DWORD()
    ctypes.set_last_error(0)
    low = _kernel32.GetCompressedFileSizeW(str(path), ctypes.byref(high))
    if low == 0xffffffff and ctypes.get_last_error():
        return os.stat(path).st_size
    return high.value << 32 | low


def make_writable(folder):
    """chmod -R u+w: Windows refuses to delete a file with the read-only
    attribute, which is what a read-only file of drive C: carries."""
    for directory, names, files in os.walk(folder):
        for name in (*names, *files):
            path = os.path.join(directory, name)
            try:
                if not os.stat(path).st_mode & stat.S_IWRITE:
                    os.chmod(path, stat.S_IWRITE | stat.S_IREAD)
            except OSError:
                pass
