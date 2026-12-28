# SPDX-License-Identifier: GPL-2.0-or-later
"""What the Python tools need from Windows and Python does not offer there.

Only imported on Windows (sys.platform == 'win32'), by the tools that have a
POSIX call without a Windows form in the standard library: an exclusive lock
on a file (tools/host_lock.py), a UNIX domain socket (QEMU's monitor in
tools/setup_win98.py), a sparse file with the size it really occupies, and
a process that ends with everything it started (the process group of the
tests, tools/host_test_process.py).
docs/WINDOWS-HOST.md.
"""
import ctypes
from ctypes import wintypes
import msvcrt
import os
import socket
import stat
import subprocess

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
_winsock.bind.argtypes = [ctypes.c_size_t, ctypes.POINTER(_SocketAddress), ctypes.c_int]
_winsock.closesocket.argtypes = [ctypes.c_size_t]

AF_UNIX = 1


def _unix(path, call, problem):
    """A stream socket of the UNIX domain that `call` (connect or bind) has
    tied to `path`, as a socket.socket.

    Windows has had the address family since 2018 and QEMU listens on it, but
    Python's socket module does not know it here. Winsock creates and ties
    the socket; everything after that is family-neutral."""
    name = os.fsencode(str(path))
    if len(name) >= 108:
        raise OSError(f'Socket path too long: {path}')
    socket.socket().close()    # Python starts Winsock with its first socket.
    handle = _winsock.socket(AF_UNIX, socket.SOCK_STREAM, 0)
    if handle == ctypes.c_size_t(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    address = _SocketAddress(AF_UNIX, name)
    if call(handle, ctypes.byref(address), ctypes.sizeof(address)):
        error = ctypes.get_last_error()
        _winsock.closesocket(handle)
        raise problem(f'{path}: Windows socket error {error}')
    return socket.socket(socket.AF_INET, socket.SOCK_STREAM, 0, fileno=handle)


def unix_socket(path, timeout=None):
    """A stream socket connected to the UNIX-domain socket at `path`."""
    connection = _unix(path, _winsock.connect, ConnectionError)
    connection.settimeout(timeout)
    return connection


def unix_listener(path):
    """A stream socket bound to `path`; the caller listens and accepts."""
    return _unix(path, _winsock.bind, OSError)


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


class _JobBasicLimits(ctypes.Structure):
    _fields_ = [('PerProcessUserTimeLimit', ctypes.c_int64), ('PerJobUserTimeLimit', ctypes.c_int64),
                ('LimitFlags', wintypes.DWORD), ('MinimumWorkingSetSize', ctypes.c_size_t),
                ('MaximumWorkingSetSize', ctypes.c_size_t), ('ActiveProcessLimit', wintypes.DWORD),
                ('Affinity', ctypes.c_size_t), ('PriorityClass', wintypes.DWORD),
                ('SchedulingClass', wintypes.DWORD)]


class _JobLimits(ctypes.Structure):     # JOBOBJECT_EXTENDED_LIMIT_INFORMATION
    _fields_ = [('BasicLimitInformation', _JobBasicLimits), ('IoInfo', ctypes.c_uint64 * 6),
                ('ProcessMemoryLimit', ctypes.c_size_t), ('JobMemoryLimit', ctypes.c_size_t),
                ('PeakProcessMemoryUsed', ctypes.c_size_t), ('PeakJobMemoryUsed', ctypes.c_size_t)]


_kernel32.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
_kernel32.CreateJobObjectW.restype = wintypes.HANDLE
_kernel32.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
_kernel32.SetInformationJobObject.restype = wintypes.BOOL
_kernel32.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
_kernel32.AssignProcessToJobObject.restype = wintypes.BOOL
_kernel32.TerminateJobObject.argtypes = [wintypes.HANDLE, wintypes.UINT]
_kernel32.TerminateJobObject.restype = wintypes.BOOL
_kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
_kernel32.OpenProcess.restype = wintypes.HANDLE
_kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
_kernel32.WaitForSingleObject.restype = wintypes.DWORD
_kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
_ntdll = ctypes.WinDLL('ntdll')
_ntdll.NtResumeProcess.argtypes = [wintypes.HANDLE]


class Job:
    """A process with everything it starts, as one thing that can be ended:
    what a process group and killpg are elsewhere. Windows has no signal a
    program must obey and no group to send one to; a job object holds every
    descendant, also one whose parent has gone, and ends them together. They
    end as well when the job's handle closes, so nothing is left behind by a
    test whose runner failed."""

    def __init__(self):
        self.handle = _kernel32.CreateJobObjectW(None, None)
        if not self.handle:
            raise ctypes.WinError(ctypes.get_last_error())
        limits = _JobLimits()
        limits.BasicLimitInformation.LimitFlags = 0x2000    # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        if not _kernel32.SetInformationJobObject(self.handle, 9, ctypes.byref(limits), ctypes.sizeof(limits)):
            raise ctypes.WinError(ctypes.get_last_error())

    def start(self, command, **options):
        """subprocess.Popen in the job. The process is made suspended and
        goes on once it is in the job, so no child of it escapes."""
        flags = options.pop('creationflags', 0) | subprocess.CREATE_NEW_PROCESS_GROUP | 0x4    # CREATE_SUSPENDED
        process = subprocess.Popen(command, creationflags=flags, **options)
        handle = wintypes.HANDLE(int(process._handle))
        if not _kernel32.AssignProcessToJobObject(self.handle, handle):
            error = ctypes.get_last_error()
            process.kill()
            raise ctypes.WinError(error)
        _ntdll.NtResumeProcess(handle)
        return process

    def end(self):
        if self.handle:
            _kernel32.TerminateJobObject(self.handle, 1)
            _kernel32.CloseHandle(self.handle)
            self.handle = None

    __del__ = end


def alive(pid):
    """Whether a process with this number still runs."""
    handle = _kernel32.OpenProcess(0x100000, False, pid)    # SYNCHRONIZE
    if not handle:
        return False
    try:
        return _kernel32.WaitForSingleObject(handle, 0) == 258    # WAIT_TIMEOUT
    finally:
        _kernel32.CloseHandle(handle)
