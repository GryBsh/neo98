#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The seamless view of the Windows host: the windows of Windows 98 as windows of the PC's desktop.

The host runs on a desktop of Windows of its own that nobody sees
(tools/windows_desktop.py), on a copy of the pristine drive C:, and the test
reads from Windows itself what the host made there: the windows, their
styles, shapes, owners, order and pictures. The script of the host
(NEO98_HOST_INPUT) presses the mouse the way SDL reports the real one, and
waits at each point for a file the test writes when it has looked.

1. Notepad, started with --seamless:

    a window of its own for Notepad, with a taskbar button, where the guest has it
    its picture is the guest's screen there
    its menu is a second window in front of it, without a button
    its Open dialog is a window owned by Notepad's, in front of it
    each window has the shape of what the guest shows of it
    close, minimize and restore asked of the PC's window reach the guest

2. Explorer as the shell, the view switched on by the menu, a program in
   full screen (tools/host_ddraw_mode_fixture.c), the view switched off:

    the desktop of the guest becomes the work area, and the host's window goes
    the icon of the notification area opens the Start menu of Windows 98
    the taskbar of Windows 98 shows as a window when the menu asks for it
    DirectDraw's exclusive mode has the host's window, and the view comes back after it
    switched off, the host's window shows the desktop at its old size

    python tools/test_windows_seamless.py [--no-build]

Results in build/native-windows/seamless.
"""
import json
import os
from pathlib import Path
import re
import shutil
import sys
import time

if __name__ == '__main__' and sys.platform != 'win32':
    print('SKIP: the seamless view of the Windows host; the other hosts have tests of their own (tools/test_seamless_*.py)')
    sys.exit(77)

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(1, str(Path(__file__).resolve().parent))
import neo98  # noqa: E402
from native_app import ROOT, build_host  # noqa: E402
import win98_c  # noqa: E402
from test_seamless_program_mode_host import fixture  # noqa: E402
import windows_desktop as desktop  # noqa: E402

OUT = ROOT / 'build/native-windows/seamless'
TRAY_MESSAGE = 0x8001  # WM_APP + 1 (tools/host_windows/window_shell.cpp)


def wait(condition, seconds, what):
    """What `condition` returns once it is true, or None after `seconds`."""
    end = time.time() + seconds
    while True:
        value = condition()
        if value:
            return value
        if time.time() >= end:
            print(f'  timed out: {what}')
            return None
        time.sleep(0.1)


def same(first, second):
    """The share of equal pixels of two pictures of one size."""
    from PIL import ImageChops
    if first.size != second.size:
        return 0.0
    different = ImageChops.difference(first, second).convert('L').point(lambda value: 255 if value else 0)
    return different.histogram()[0] / (first.size[0] * first.size[1])


def inside(window, picture):
    """The picture of a window with everything outside its shape black."""
    from PIL import Image
    out = Image.new('RGB', picture.size)
    for left, top, right, bottom in (window.rects if window.rects is not None else [(0, 0, *picture.size)]):
        out.paste(picture.crop((left, top, right, bottom)), (left, top))
    return out


def view(path):
    """The lines the host writes about its view (NEO98_SEAMLESS_DUMP): the head and one dict for each window."""
    try:
        text = Path(path).read_text(encoding='utf-8', errors='replace')
    except OSError:
        return {}, []
    head, windows = {}, []
    for line in text.splitlines():
        fields = dict(re.findall(r'(\w+)=(\S+)', line.split(' title=')[0]))
        if line.startswith('view '):
            head = fields
        elif line.startswith('window '):
            fields['title'] = line.split(' title=', 1)[1] if ' title=' in line else ''
            windows.append(fields)
    return head, windows


class Run:
    """One host on its own desktop, with the files its script waits for."""

    def __init__(self, name, binary, drive, arguments, steps, screen, extra=()):
        self.out = OUT / name
        shutil.rmtree(self.out, ignore_errors=True)
        self.out.mkdir(parents=True)
        self.dump = self.out / 'view.txt'
        self.log_path = self.out / 'host.log'
        environment = dict(os.environ, SDL_AUDIODRIVER='dummy', NEO98_HOST_INPUT=';'.join(steps), NEO98_HOST_INPUT_ONCE='1',
                           NEO98_HOST_SCREEN='%dx%d' % screen, NEO98_HOST_DEADLINE='400', NEO98_SEAMLESS_DUMP=str(self.dump))
        for key in ('NEO98_HOST_ATTACHED', 'NEO98_HOST_MENU', 'SDL_VIDEODRIVER', 'NEO98_WIN98_ROOT'):
            environment.pop(key, None)
        self.log = self.log_path.open('wb')
        self.desk = desktop.Desktop()
        self.desk.start([binary, '--drive-c', drive, '--no-registry-file', '--crash-report-dir', self.out / 'reports', *extra,
                         *arguments], self.log, environment)

    def go(self, name):
        (self.out / name).write_text('go')

    def reached(self, name, seconds=120):
        """A picture the script took (shot=) is there: the script stands at the waitfile after it."""
        return wait(lambda: (self.out / name).exists() or not self.desk.running(), seconds, name) and (self.out / name).exists()

    def shown(self):
        return [w for w in self.desk.windows() if w.visible]

    def named(self, title, seconds=0):
        return wait(lambda: next((w for w in self.shown() if w.title == title), None), seconds, f'window {title!r}') \
            if seconds else next((w for w in self.shown() if w.title == title), None)

    def host_window(self):
        """The host's own window, shown or not."""
        return next((w for w in self.desk.windows() if w.title == 'Neo98' and not w.style & desktop.WS_POPUP), None)

    def text(self):
        self.log.flush()
        return self.log_path.read_text(encoding='utf-8', errors='replace')

    def logged(self, line, count=1, seconds=60):
        """The host said this, at least so often."""
        return bool(wait(lambda: self.text().count(line) >= count or not self.desk.running(), seconds, line)) and \
            self.text().count(line) >= count

    def end(self, seconds=30):
        code = self.desk.wait(seconds)
        self.desk.close()
        self.log.close()
        return code


def notepad(binary, drive, checks):
    out = OUT / 'notepad'
    at = lambda name: (out / name).as_posix()  # noqa: E731
    steps = ['0:wait=Notepad|', '0:idle=800', '1:windows=1', f'1:shot={at("screen-notepad.png")}', f'1:waitfile={at("go-menu")}',
             '2:press=22,30', '2:release=22,30', '2:wait=#32768', '2:idle=1500', f'3:shot={at("screen-menu.png")}',
             f'3:waitfile={at("go-dialog")}',
             '4:press=40,68', '4:release=40,68', '4:wait=#32770|Open', '4:idle=1000', f'5:shot={at("screen-dialog.png")}']
    run = Run('notepad', binary, drive, ['--seamless', '--scale', '1', '--exe', 'C:\\WINDOWS\\NOTEPAD.EXE'], steps, (1024, 768))
    try:
        from PIL import Image
        title = 'Untitled - Notepad'
        # 1. The window of Notepad.
        ready = run.reached('screen-notepad.png')
        pad = run.named(title, 10) if ready else None
        checks['Notepad has a window of its own on the desktop of the PC'] = pad is not None
        if not pad:
            return
        time.sleep(0.5)
        head, lines = view(run.dump)
        line = next((entry for entry in lines if entry['title'] == title), {})
        area = [int(v) for v in head.get('area', '0,0,0,0').split(',')]
        checks['the desktop of the guest is the work area'] = head.get('desktop') == '1024x768' and area[2:] == [1024, 768]
        guest = re.search(r'^NEO98 HOST menu window id=([0-9a-f]+) title=' + re.escape(title), run.text(), re.M)
        checks['the view lists it under the handle of the guest window'] = bool(guest) and line.get('hwnd') == guest.group(1)
        frame = (pad.x - area[0], pad.y - area[1], pad.width, pad.height)
        checks['it stands where the host says the guest has it'] = \
            (pad.x, pad.y, pad.width, pad.height) == tuple(int(line.get(k, -1)) for k in ('x', 'y', 'width', 'height'))
        checks['it has a taskbar button and can be minimized there'] = \
            bool(pad.extended & desktop.WS_EX_APPWINDOW) and not pad.extended & desktop.WS_EX_TOOLWINDOW and \
            pad.style & (desktop.WS_MINIMIZEBOX | desktop.WS_SYSMENU) == desktop.WS_MINIMIZEBOX | desktop.WS_SYSMENU
        checks['its shape is the whole window while nothing covers it'] = pad.rects == [(0, 0, pad.width, pad.height)]
        host = run.host_window()
        checks["the host's own window is hidden"] = host is not None and not host.visible
        screen = Image.open(out / 'screen-notepad.png').convert('RGB')
        shown = run.desk.picture(pad)
        shown.save(out / 'window-notepad.png')
        share = same(shown, screen.crop((frame[0], frame[1], frame[0] + frame[2], frame[1] + frame[3])))
        checks["its picture is the guest's screen there"] = share > 0.995
        program = line.get('program', '')
        checks['it is filed under its program'] = program.upper().endswith('NOTEPAD.EXE')
        # A file dropped on it is opened in Windows 98, as on the host's own window.
        checks['files can be dropped on it'] = pad.drops

        # 2. The menu.
        run.go('go-menu')
        menu = None
        if run.reached('screen-menu.png'):
            menu = wait(lambda: next((w for w in run.shown() if w.handle != pad.handle and w.style & desktop.WS_POPUP), None), 5, 'menu')
        checks['the menu is a window of its own'] = menu is not None
        if menu:
            pad = run.named(title)
            checks['the menu has no taskbar button'] = bool(menu.extended & desktop.WS_EX_TOOLWINDOW) and \
                not menu.extended & desktop.WS_EX_APPWINDOW and not menu.style & desktop.WS_MINIMIZEBOX
            checks['the menu stands in front of Notepad'] = menu.depth < pad.depth
            checks["Notepad's shape leaves the menu out"] = \
                not pad.holds(menu.x - pad.x + 5, menu.y - pad.y + 5) and pad.holds(pad.width - 5, pad.height - 5) and \
                pad.area == pad.width * pad.height - menu.area
            screen = Image.open(out / 'screen-menu.png').convert('RGB')
            shown = run.desk.picture(menu)
            shown.save(out / 'window-menu.png')
            left, top = menu.x - area[0], menu.y - area[1]
            checks["the menu's picture is the guest's screen there"] = \
                same(shown, screen.crop((left, top, left + menu.width, top + menu.height))) > 0.995

        # 3. The dialog.
        run.go('go-dialog')
        dialog = run.named('Open', 10) if run.reached('screen-dialog.png') else None
        checks['the Open dialog is a window of its own'] = dialog is not None
        if dialog:
            pad = run.named(title)
            checks["the dialog is owned by Notepad's window"] = dialog.owner == pad.handle
            checks['the dialog stands in front of Notepad'] = dialog.depth < pad.depth
            checks['the dialog has no taskbar button'] = bool(dialog.extended & desktop.WS_EX_TOOLWINDOW)
            checks['the menu is gone'] = menu is None or all(w.handle != menu.handle for w in run.desk.windows())
            inner = (dialog.x - pad.x + dialog.width // 2, dialog.y - pad.y + dialog.height // 2)
            checks["Notepad's shape leaves the dialog out"] = not pad.holds(*inner) and pad.holds(pad.width - 5, pad.height - 5)
            screen = Image.open(out / 'screen-dialog.png').convert('RGB')
            shown = run.desk.picture(dialog)
            shown.save(out / 'window-dialog.png')
            left, top = dialog.x - area[0], dialog.y - area[1]
            checks["the dialog's picture is the guest's screen there"] = \
                same(shown, screen.crop((left, top, left + dialog.width, top + dialog.height))) > 0.995
            behind = run.desk.picture(pad)
            behind.save(out / 'window-notepad-behind.png')
            left, top = pad.x - area[0], pad.y - area[1]
            checks["Notepad's picture around the dialog is the guest's screen"] = \
                same(inside(pad, behind), inside(pad, screen.crop((left, top, left + pad.width, top + pad.height)))) > 0.995
            # 4. What the taskbar would ask.
            run.desk.post(dialog, desktop.WM_SYSCOMMAND, desktop.SC_CLOSE)
            gone = wait(lambda: all(w.handle != dialog.handle for w in run.desk.windows()), 10, 'dialog closed')
            checks['a close asked of the dialog closes it in the guest'] = bool(gone)
            pad = wait(lambda: next((w for w in run.shown() if w.title == title and w.rects == [(0, 0, w.width, w.height)]), None),
                       10, 'Notepad whole again')
            checks["Notepad's shape is whole again"] = pad is not None
            pad = pad or run.named(title)
        whole = (pad.x, pad.y, pad.width, pad.height)
        run.desk.post(pad, desktop.WM_SYSCOMMAND, desktop.SC_MINIMIZE)
        small = wait(lambda: next((w for w in run.shown() if w.handle == pad.handle and w.iconic), None), 10, 'minimized')
        listed = lambda value: wait(lambda: any(e['title'] == title and e.get('minimized') == value  # noqa: E731
                                                for e in view(run.dump)[1]), 10, f'minimized={value} in the view')
        checks['minimize asked of the window minimizes it in the guest'] = small is not None and bool(listed('1'))
        run.desk.post(pad, desktop.WM_SYSCOMMAND, desktop.SC_RESTORE)
        back = wait(lambda: next((w for w in run.shown() if w.handle == pad.handle and not w.iconic), None), 10, 'restored')
        checks['restore asked of the window restores it in the guest'] = back is not None and bool(listed('0'))
        checks['restored, it stands where it stood'] = back is not None and (back.x, back.y, back.width, back.height) == whole
        checks['restored, it still has its taskbar styles'] = back is not None and bool(back.extended & desktop.WS_EX_APPWINDOW) and \
            back.style & (desktop.WS_MINIMIZEBOX | desktop.WS_SYSMENU) == desktop.WS_MINIMIZEBOX | desktop.WS_SYSMENU
        run.desk.post(pad, desktop.WM_CLOSE)
        checks['a close asked of Notepad ends it, and the host with it'] = run.desk.wait(30) == 0
    finally:
        run.end(5)


def shell(binary, drive, checks, programs):
    out = OUT / 'shell'
    exe = programs / 'HDDMODE.EXE'
    at = lambda name: (out / name).as_posix()  # noqa: E731
    steps = ['0:wait=Shell_TrayWnd', '0:idle=3000', f'1:shot={at("screen-window.png")}', f'1:waitfile={at("go-seamless")}',
             '2:menu=seamless', f'2:waitfile={at("go-view")}', '2:idle=2000', '3:windows=1', f'3:shot={at("screen-seamless.png")}', f'3:waitfile={at("go-start")}',
             # The Start menu is open (the test asked for it through the icon); Escape closes it.
             '4:key=1b', '5:menu=seamless-taskbar', '5:idle=2500', f'6:shot={at("screen-taskbar.png")}',
             f'6:waitfile={at("go-icons")}',
             '7:menu=seamless-icons', '7:idle=2000', f'8:shot={at("screen-icons.png")}', f'8:waitfile={at("go-no-icons")}',
             '9:menu=seamless-icons', '9:idle=1500', f'10:shot={at("screen-no-icons.png")}', f'10:waitfile={at("go-program")}',
             f'11:open={exe.as_posix()}', '11:wait=|ready', '12:key=45', '12:wait=|exclusive', '13:idle=1500',
             f'14:shot={at("screen-exclusive.png")}', f'14:waitfile={at("go-restore")}',
             '15:key=52', '15:wait=|restored', '16:key=4e', '16:wait=|normal', '17:key=53', '17:wait=|small',
             f'17:waitfile={at("go-small")}', '17:idle=2000',
             f'18:shot={at("screen-small.png")}', f'18:waitfile={at("go-end")}',
             # Fixed times from here on: after the end of a DirectDraw program
             # the guest does not always come to rest, so idle= may not return.
             '19:key=58', '22:menu=seamless', f'22:waitfile={at("go-after")}', f'25:shot={at("screen-after.png")}',
             f'25:waitfile={at("go-quit")}', '26:menu=quit']
    run = Run('shell', binary, drive, ['--scale', '1', '--exe', 'C:\\WINDOWS\\EXPLORER.EXE', '--quiet',
                                       '--drive-readonly', f'P={programs.as_posix()}'], steps, (1100, 700))
    try:
        from PIL import Image
        # 1. The host's window, then the view.
        ready = run.reached('screen-window.png', 240)
        host = run.host_window()
        checks["without the view the host's window shows the desktop"] = bool(ready) and host is not None and host.visible and \
            len(run.shown()) == 1
        before = Image.open(out / 'screen-window.png').size if ready else None
        run.go('go-seamless')
        # The guest takes the size of the work area first; the view begins with it.
        checks['the menu switches the view on'] = run.logged('NEO98 HOST seamless presentation=1 program=0')
        run.go('go-view')
        seamless = run.reached('screen-seamless.png')
        host = run.host_window()
        checks["the host's window goes with it"] = host is not None and not host.visible
        checks['the desktop of the guest becomes the work area'] = \
            bool(seamless) and Image.open(out / 'screen-seamless.png').size == (1100, 700) and before != (1100, 700)
        checks['the taskbar of Windows 98 is not shown at first'] = \
            not any(w.width >= 1000 and w.height < 100 for w in run.shown())
        # 2. The icon of the notification area: its click opens the Start menu.
        already = {w.handle for w in run.shown()}
        if host:
            run.desk.post(host, TRAY_MESSAGE, 1, desktop.WM_LBUTTONUP)
        start = wait(lambda: next((w for w in run.shown() if w.handle not in already and w.height > 150), None), 15, 'Start menu')
        checks['a click on the icon of the notification area opens the Start menu'] = start is not None
        if start:
            run.desk.picture(start).save(out / 'window-start.png')
            checks['the Start menu stands at the bottom left of the work area'] = \
                start.x < 20 and 700 - 60 < start.y + start.height <= 700 + 1
            checks['the Start menu has no taskbar button'] = bool(start.extended & desktop.WS_EX_TOOLWINDOW)
        # 3. The taskbar of Windows 98.
        run.go('go-start')
        bar = None
        if run.reached('screen-taskbar.png'):
            bar = wait(lambda: next((w for w in run.shown() if w.width == 1100 and w.height < 100), None), 10, 'taskbar')
        checks['the menu shows the taskbar of Windows 98 as a window'] = bar is not None
        if bar:
            run.desk.picture(bar).save(out / 'window-taskbar.png')
            checks['it lies at the bottom of the work area'] = bar.y + bar.height == 700 and bar.x == 0
            checks['the Start menu is closed again'] = start is None or all(w.handle != start.handle for w in run.shown())
        # 4. The icons of the desktop of Windows 98: one window behind all others, cut to the icons.
        before_icons = {w.handle for w in run.shown()}
        run.go('go-icons')
        icons = None
        if run.reached('screen-icons.png'):
            icons = wait(lambda: next((w for w in run.shown() if w.handle not in before_icons), None), 10, 'desktop icons')
        checks['the menu shows the icons of the desktop of Windows 98'] = icons is not None
        if icons:
            print(f'  icons {icons!r}')
            run.desk.picture(icons).save(out / 'window-icons.png')
            others = [w for w in run.shown() if w.handle != icons.handle]
            checks['only the icons are part of that window'] = icons.rects is not None and len(icons.rects) > 3 and \
                icons.area < icons.width * icons.height // 4
            checks['it lies behind the other windows'] = bool(others) and all(icons.depth > w.depth for w in others)
            checks['the icons have no taskbar button'] = bool(icons.extended & desktop.WS_EX_TOOLWINDOW)
        run.go('go-no-icons')
        if run.reached('screen-no-icons.png'):
            gone = wait(lambda: icons is None or all(w.handle != icons.handle for w in run.shown()), 10, 'icons gone')
            checks['the menu takes the icons away again'] = icons is not None and bool(gone)
        # 5. A program in full screen.
        run.go('go-program')
        exclusive = run.reached('screen-exclusive.png', 180)
        text = run.text()
        host = run.host_window()
        checks["DirectDraw's exclusive mode ends the view for its time"] = \
            bool(exclusive) and 'NEO98 HOST seamless presentation=0 program=1' in text
        checks["the host's window shows the program"] = host is not None and host.visible and len(run.shown()) == 1
        # The mode of the program, as the display driver of the guest got it.
        checks['the program has its display mode of 640 by 480'] = bool(exclusive) and 'DDRAWDRIVER display mode 0x028001e0' in text
        run.go('go-restore')
        back = run.logged('NEO98 HOST seamless presentation=1 program=0', 2, 120)
        run.go('go-small')
        small = run.reached('screen-small.png', 180)
        checks['the view comes back after it'] = back and bool(small) and Image.open(out / 'screen-small.png').size == (1100, 700)
        host = run.host_window()
        window = run.named('small', 10) if small else None
        area = [int(v) for v in view(run.dump)[0].get('area', '0,0,0,0').split(',')]
        checks["the program's small window is a window of the view"] = \
            window is not None and (window.x - area[0], window.y - area[1], window.width, window.height) == (100, 100, 300, 200)
        checks["the host's window is hidden again"] = host is not None and not host.visible
        checks['the small window has a taskbar button'] = window is not None and bool(window.extended & desktop.WS_EX_APPWINDOW)
        # 6. The view off.
        run.go('go-end')
        checks['the menu switches the view off'] = run.logged('NEO98 HOST seamless=0') and \
            run.logged('NEO98 HOST screen %dx%d' % (before or (0, 0)), 2)
        run.go('go-after')
        after = run.reached('screen-after.png', 120)
        host = run.host_window()
        checks["the host's window shows the desktop again"] = host is not None and host.visible and len(run.shown()) == 1
        checks['at the size it had before'] = bool(after) and Image.open(out / 'screen-after.png').size == before
        run.go('go-quit')
        checks['the host ends'] = run.desk.wait(30) == 0
    finally:
        run.end(5)


def layer(binary, drive, checks):
    """--seamless-layer: one window for all of Windows 98, cut to the shapes of its windows."""
    out = OUT / 'layer'
    at = lambda name: (out / name).as_posix()  # noqa: E731
    steps = ['0:wait=Notepad|', '0:idle=800', '1:windows=1', f'1:shot={at("screen-layer.png")}']
    run = Run('layer', binary, drive, ['--seamless', '--seamless-layer', '--scale', '1', '--exe', 'C:\\WINDOWS\\NOTEPAD.EXE'],
              steps, (1024, 768))
    try:
        from PIL import Image
        ready = run.reached('screen-layer.png')
        shown = wait(lambda: [w for w in run.shown() if w.rects is not None], 10, 'the layer') if ready else None
        checks['the layer is one window for all of Windows 98'] = bool(shown) and len(run.shown()) == 1
        if not shown:
            return
        time.sleep(0.5)
        sheet = run.shown()[0]
        print(f'  layer {sheet!r}')
        text = run.text()
        match = re.search(r'NEO98 HOST menu window id=\w+ title=Untitled - Notepad', text)
        checks['it covers the work area'] = (sheet.x, sheet.y, sheet.width, sheet.height) == (0, 0, 1024, 768)
        checks['its shape is the window of Notepad'] = sheet.rects is not None and len(sheet.rects) == 1 and \
            0 < sheet.area < 1024 * 768 * 3 // 4 and match is not None
        if sheet.rects:
            left, top, right, bottom = sheet.rects[0]
            screen = Image.open(out / 'screen-layer.png').convert('RGB')
            shown_picture = run.desk.picture(sheet)
            shown_picture.save(out / 'window-layer.png')
            checks["there its picture is the guest's screen"] = \
                same(shown_picture.crop((left, top, right, bottom)), screen.crop((left, top, right, bottom))) > 0.995
        run.desk.post(sheet, desktop.WM_CLOSE)
        checks['a close asked of the layer ends Neo98'] = run.desk.wait(30) == 0
    finally:
        run.end(5)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    pristine = win98_c.use_pristine()
    binary = ROOT / 'build/native-app/neo98-host.exe'
    if '--no-build' not in sys.argv:
        binary = build_host()
    programs = OUT / 'programs'
    programs.mkdir(exist_ok=True)
    fixture(programs)
    checks = {}
    only = [v.split('=', 1)[1] for v in sys.argv[1:] if v.startswith('--only=')]
    for part in (notepad, shell, layer):
        if only and part.__name__ not in only:
            continue
        drive = OUT / 'drive-c'
        shutil.rmtree(drive, ignore_errors=True)
        shutil.copytree(pristine, drive)
        (drive / win98_c.PRISTINE_MANIFEST).unlink(missing_ok=True)
        try:
            if part is shell:
                part(binary, drive, checks, programs)
            else:
                part(binary, drive, checks)
        finally:
            shutil.rmtree(drive, ignore_errors=True)
            for leftover in OUT.glob('drive-c.*'):
                shutil.rmtree(leftover, ignore_errors=True) if leftover.is_dir() else leftover.unlink(missing_ok=True)
    (OUT / 'results.json').write_text(json.dumps(checks, indent=1))
    for name, okay in checks.items():
        print(f"{'ok  ' if okay else 'FAIL'} {name}")
    if not checks or not all(checks.values()):
        print(f'WINDOWS SEAMLESS FAIL; see {OUT}')
        return 1
    print('WINDOWS SEAMLESS PASS')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
