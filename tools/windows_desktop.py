#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""A desktop of Windows of its own for a test of the Windows host: what Xvfb
is for the X11 host. A program started on it makes real windows, with their
styles, shapes, owners and stacking order, and none of them shows on the
screen of the person at the PC or takes their keyboard.

The desktop has no input of its own: a test posts the messages of the mouse
to a window (click), and Windows keeps no foreground window there. What only
the desktop with the keyboard can show (which window is the active one) is
outside of what this checks.
"""
import ctypes
import ctypes.wintypes as wt
import os
import subprocess
import time

user32 = ctypes.WinDLL('user32', use_last_error=True)
gdi32 = ctypes.WinDLL('gdi32', use_last_error=True)
kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)

ENUM = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
user32.CreateDesktopW.restype = wt.HANDLE
user32.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPCWSTR, ctypes.c_void_p, wt.DWORD, wt.DWORD, ctypes.c_void_p]
user32.SetThreadDesktop.argtypes = [wt.HANDLE]
user32.GetThreadDesktop.restype = wt.HANDLE
user32.GetThreadDesktop.argtypes = [wt.DWORD]
user32.CloseDesktop.argtypes = [wt.HANDLE]
user32.EnumDesktopWindows.argtypes = [wt.HANDLE, ENUM, wt.LPARAM]
user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
user32.GetWindowLongPtrW.restype = ctypes.c_ssize_t
user32.GetWindowLongPtrW.argtypes = [wt.HWND, ctypes.c_int]
user32.GetWindow.restype = wt.HWND
user32.GetWindow.argtypes = [wt.HWND, wt.UINT]
user32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
user32.GetWindowTextW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
user32.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
user32.IsWindowVisible.argtypes = [wt.HWND]
user32.IsIconic.argtypes = [wt.HWND]
user32.GetWindowRgn.argtypes = [wt.HWND, wt.HANDLE]
user32.GetPropW.restype = wt.HANDLE
user32.GetPropW.argtypes = [wt.HWND, wt.LPCWSTR]
user32.GetWindowDC.restype = wt.HANDLE
user32.GetWindowDC.argtypes = [wt.HWND]
user32.ReleaseDC.argtypes = [wt.HWND, wt.HANDLE]
user32.PrintWindow.argtypes = [wt.HWND, wt.HANDLE, wt.UINT]
user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
gdi32.CreateRectRgn.restype = wt.HANDLE
gdi32.GetRegionData.argtypes = [wt.HANDLE, wt.DWORD, ctypes.c_void_p]
gdi32.PtInRegion.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_int]
gdi32.DeleteObject.argtypes = [wt.HANDLE]
gdi32.CreateCompatibleDC.restype = wt.HANDLE
gdi32.CreateCompatibleDC.argtypes = [wt.HANDLE]
gdi32.CreateCompatibleBitmap.restype = wt.HANDLE
gdi32.CreateCompatibleBitmap.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_int]
gdi32.SelectObject.restype = wt.HANDLE
gdi32.SelectObject.argtypes = [wt.HANDLE, wt.HANDLE]
gdi32.DeleteDC.argtypes = [wt.HANDLE]
gdi32.GetDIBits.argtypes = [wt.HANDLE, wt.HANDLE, wt.UINT, wt.UINT, ctypes.c_void_p, ctypes.c_void_p, wt.UINT]
kernel32.GetCurrentThreadId.restype = wt.DWORD
kernel32.CreateProcessW.argtypes = [wt.LPCWSTR, wt.LPWSTR, ctypes.c_void_p, ctypes.c_void_p, wt.BOOL, wt.DWORD, ctypes.c_void_p,
                                    wt.LPCWSTR, ctypes.c_void_p, ctypes.c_void_p]
kernel32.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
kernel32.TerminateProcess.argtypes = [wt.HANDLE, wt.UINT]
kernel32.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
kernel32.CloseHandle.argtypes = [wt.HANDLE]

WS_VISIBLE, WS_POPUP, WS_MINIMIZEBOX, WS_SYSMENU = 0x10000000, 0x80000000, 0x20000, 0x80000
WS_EX_TOOLWINDOW, WS_EX_APPWINDOW, WS_EX_NOACTIVATE = 0x80, 0x40000, 0x08000000
WM_CLOSE, WM_SYSCOMMAND, WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP = 0x10, 0x112, 0x200, 0x201, 0x202
SC_MINIMIZE, SC_RESTORE, SC_CLOSE = 0xf020, 0xf120, 0xf060


class STARTUPINFO(ctypes.Structure):
    _fields_ = [('cb', wt.DWORD), ('lpReserved', wt.LPWSTR), ('lpDesktop', wt.LPWSTR), ('lpTitle', wt.LPWSTR),
                ('dwX', wt.DWORD), ('dwY', wt.DWORD), ('dwXSize', wt.DWORD), ('dwYSize', wt.DWORD),
                ('dwXCountChars', wt.DWORD), ('dwYCountChars', wt.DWORD), ('dwFillAttribute', wt.DWORD),
                ('dwFlags', wt.DWORD), ('wShowWindow', wt.WORD), ('cbReserved2', wt.WORD), ('lpReserved2', ctypes.c_void_p),
                ('hStdInput', wt.HANDLE), ('hStdOutput', wt.HANDLE), ('hStdError', wt.HANDLE)]


class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [('hProcess', wt.HANDLE), ('hThread', wt.HANDLE), ('dwProcessId', wt.DWORD), ('dwThreadId', wt.DWORD)]


class Window:
    """One top-level window as Windows itself describes it."""

    def __init__(self, handle, depth):
        self.handle, self.depth = handle, depth
        rect = wt.RECT()
        user32.GetWindowRect(handle, ctypes.byref(rect))
        self.x, self.y, self.width, self.height = rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top
        text = ctypes.create_unicode_buffer(256)
        user32.GetWindowTextW(handle, text, 256)
        self.title = text.value
        user32.GetClassNameW(handle, text, 256)
        self.kind = text.value
        self.visible, self.iconic = bool(user32.IsWindowVisible(handle)), bool(user32.IsIconic(handle))
        self.style = user32.GetWindowLongPtrW(handle, -16) & 0xffffffff
        self.extended = user32.GetWindowLongPtrW(handle, -20) & 0xffffffff
        self.owner = user32.GetWindow(handle, 4) or 0
        # Files can be dropped on it: the old way (WM_DROPFILES) or OLE's, which
        # keeps its drop target in this property of the window.
        self.drops = bool(self.extended & 0x10) or bool(user32.GetPropW(handle, 'OleDropTargetInterface'))
        # The shape: its rectangles in the window's own pixels; None for a
        # window without one (all of its rectangle).
        self.rects = None
        region = gdi32.CreateRectRgn(0, 0, 0, 0)
        if user32.GetWindowRgn(handle, region) not in (0,):
            size = gdi32.GetRegionData(region, 0, None)
            data = ctypes.create_string_buffer(max(size, 32))
            gdi32.GetRegionData(region, size, data)
            count = int.from_bytes(data.raw[8:12], 'little')
            words = [int.from_bytes(data.raw[32 + i * 4:36 + i * 4], 'little', signed=True) for i in range(count * 4)]
            self.rects = [tuple(words[i * 4:i * 4 + 4]) for i in range(count)]
        gdi32.DeleteObject(region)

    @property
    def area(self):
        if self.rects is None:
            return self.width * self.height
        return sum((r - l) * (b - t) for l, t, r, b in self.rects)

    def holds(self, x, y):
        """A point of the window's own pixels is part of its shape."""
        if self.rects is None:
            return 0 <= x < self.width and 0 <= y < self.height
        return any(l <= x < r and t <= y < b for l, t, r, b in self.rects)

    def __repr__(self):
        return (f'<{self.handle:x} z={self.depth} {self.x},{self.y} {self.width}x{self.height} visible={int(self.visible)} '
                f'iconic={int(self.iconic)} style={self.style:08x} ex={self.extended:08x} owner={self.owner:x} '
                f'rects={None if self.rects is None else len(self.rects)} area={self.area} {self.kind} {self.title!r}>')


def windows_of(process, kind='SDL_app', desktop=None):
    """The top-level windows of a process, front to back: on `desktop`, or on
    the desktop of the calling thread."""
    found = []

    def each(window, _):
        pid = wt.DWORD()
        user32.GetWindowThreadProcessId(window, ctypes.byref(pid))
        if pid.value == process:
            found.append(window)
        return True
    if desktop:
        user32.EnumDesktopWindows(desktop, ENUM(each), 0)
    else:
        user32.EnumWindows(ENUM(each), 0)
    every = [Window(handle, depth) for depth, handle in enumerate(found)]
    return [w for w in every if kind is None or w.kind == kind]


def picture(window):
    """What a window shows, as a PIL image (RGB): asked of the window
    itself, so nothing else of the screen is in it."""
    from PIL import Image
    w, h = window.width, window.height
    screen = user32.GetWindowDC(window.handle)
    memory = gdi32.CreateCompatibleDC(screen)
    bitmap = gdi32.CreateCompatibleBitmap(screen, w, h)
    old = gdi32.SelectObject(memory, bitmap)
    user32.PrintWindow(window.handle, memory, 2)  # PW_RENDERFULLCONTENT
    gdi32.SelectObject(memory, old)
    header = ctypes.create_string_buffer(40)
    header.raw = ((40).to_bytes(4, 'little') + w.to_bytes(4, 'little') + (-h).to_bytes(4, 'little', signed=True) +
                  (1).to_bytes(2, 'little') + (32).to_bytes(2, 'little') + bytes(24))
    bits = ctypes.create_string_buffer(w * h * 4)
    gdi32.GetDIBits(memory, bitmap, 0, h, bits, header, 0)
    gdi32.DeleteObject(bitmap)
    gdi32.DeleteDC(memory)
    user32.ReleaseDC(window.handle, screen)
    return Image.frombuffer('RGBA', (w, h), bits.raw, 'raw', 'BGRA', 0, 1).convert('RGB')


class Desktop:
    """A desktop nobody sees, and one program on it. The thread that makes
    it is put on it and must have no window of its own."""

    def __init__(self):
        self.name = f'Neo98Test{os.getpid()}'
        self.handle = user32.CreateDesktopW(self.name, None, None, 0, 0x10000000, None)  # GENERIC_ALL
        if not self.handle:
            raise ctypes.WinError(ctypes.get_last_error())
        self.before = user32.GetThreadDesktop(kernel32.GetCurrentThreadId())
        if not user32.SetThreadDesktop(self.handle):
            raise ctypes.WinError(ctypes.get_last_error())
        self.process = self.pid = None
        self.code = None

    def start(self, command, log, environment=None, input=None):
        """Starts `command` on the desktop; its output goes to the open file
        `log`, and the open file `input` is its standard input."""
        import msvcrt
        handle = msvcrt.get_osfhandle(log.fileno())
        os.set_handle_inheritable(handle, True)
        info = STARTUPINFO()
        info.cb = ctypes.sizeof(info)
        info.lpDesktop = 'WinSta0\\' + self.name
        info.dwFlags = 0x100  # STARTF_USESTDHANDLES
        info.hStdOutput = info.hStdError = handle
        if input is not None:
            info.hStdInput = msvcrt.get_osfhandle(input.fileno())
            os.set_handle_inheritable(info.hStdInput, True)
        made = PROCESS_INFORMATION()
        line = ctypes.create_unicode_buffer(subprocess.list2cmdline([os.path.abspath(command[0]), *map(str, command[1:])]))
        block = None
        if environment is not None:
            block = ctypes.create_unicode_buffer(''.join(f'{k}={v}\0' for k, v in environment.items()) + '\0')
        # CREATE_UNICODE_ENVIRONMENT
        if not kernel32.CreateProcessW(None, line, None, None, True, 0x400, block, None, ctypes.byref(info), ctypes.byref(made)):
            raise ctypes.WinError(ctypes.get_last_error())
        kernel32.CloseHandle(made.hThread)
        self.process, self.pid = made.hProcess, made.dwProcessId

    def running(self):
        if self.process is None:
            return False
        code = wt.DWORD()
        kernel32.GetExitCodeProcess(self.process, ctypes.byref(code))
        if code.value == 259:
            return True
        self.code = code.value
        return False

    def wait(self, seconds):
        """The exit code, or None when the program still runs after `seconds`."""
        kernel32.WaitForSingleObject(self.process, int(seconds * 1000))
        return None if self.running() else self.code

    def windows(self, kind='SDL_app'):
        """The windows of the program, front to back."""
        return windows_of(self.pid, kind, self.handle)

    def find(self, title, seconds=0, visible=True):
        """The window with this title, waited for up to `seconds`."""
        end = time.time() + seconds
        while True:
            for window in self.windows():
                if window.title == title and (not visible or window.visible):
                    return window
            if time.time() >= end or not self.running():
                return None
            time.sleep(0.1)

    def picture(self, window):
        """What the window shows, as a PIL image (RGB)."""
        return picture(window)

    @staticmethod
    def post(window, message, wparam=0, lparam=0):
        handle = window.handle if isinstance(window, Window) else window
        return bool(user32.PostMessageW(handle, message, wparam, lparam))

    def click(self, window, x, y):
        """A click of the left button at a point of the window's own pixels."""
        at = (y << 16) | (x & 0xffff)
        self.post(window, WM_MOUSEMOVE, 0, at)
        time.sleep(0.05)
        self.post(window, WM_LBUTTONDOWN, 1, at)
        time.sleep(0.05)
        self.post(window, WM_LBUTTONUP, 0, at)

    def close(self):
        if self.process is not None:
            if self.running():
                kernel32.TerminateProcess(self.process, 1)
                kernel32.WaitForSingleObject(self.process, 10000)
            kernel32.CloseHandle(self.process)
            self.process = None
        if self.handle:
            user32.SetThreadDesktop(self.before)
            user32.CloseDesktop(self.handle)
            self.handle = None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()
