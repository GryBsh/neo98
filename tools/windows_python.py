#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""What the tools and the tests take for granted of Python on macOS and Linux.

They are written for POSIX. Each thing below is one they count on there and
Windows does differently; importing this module gives it to the program that
imports it, once, in the place of a change in every tool and test. neo98.py,
tools/win98_c.py and tools/test_support.py import it on Windows, so every
tool and test has it. On another system the module must not be imported.
"""
from __future__ import annotations

import builtins
import io
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile
import time

assert sys.platform == "win32", "tools/windows_python.py is for Windows alone"

# Windows deletes no file that carries the read-only attribute, which is
# what a read-only file of drive C: carries. On POSIX such a file goes
# with a folder one may write to, and the tools and the tests count on it
# wherever they clear a private copy of a drive: shutil.rmtree does the
# same here for every program that imports this module.
def _rmtree(path, ignore_errors=False, onerror=None, *, _rmtree=shutil.rmtree, **options):
    if onerror is not None or any(name != 'dir_fd' for name in options):
        return _rmtree(path, ignore_errors, onerror, **options)    # the caller's own handling

    def writable_first(function, entry, error):
        try:
            if function not in (os.unlink, os.rmdir) or not isinstance(error, PermissionError):
                raise error
            os.chmod(entry, stat.S_IWRITE)
            function(entry)
        except OSError:
            if not ignore_errors:
                raise
    if sys.version_info < (3, 12):    # before onexc: the same call with the exception's description
        return _rmtree(path, onerror=lambda function, entry, described: writable_first(function, entry, described[1]),
                       **options)
    return _rmtree(path, onexc=writable_first, **options)

shutil.rmtree = _rmtree

# clang gives a program whose name has no extension the name NAME.exe
# here, and the tests read, hash, copy and remove the file they asked
# for. So a link by clang that succeeded leaves the program under the
# name it was given as well: a second name of the same file, which
# Windows starts like the first.
def _linked_program(command, folder):
    if not isinstance(command, (list, tuple)) or not command:
        return None
    words = [os.fspath(word) for word in command if isinstance(word, (str, os.PathLike))]
    if len(words) != len(command) or not all(isinstance(word, str) for word in words):
        return None
    name = Path(words[0]).name.lower()
    if (name[:-4] if name.endswith(".exe") else name) not in ("clang", "clang++"):
        return None
    if any(word in ("-c", "-E", "-S", "-fsyntax-only", "-shared") or word.startswith(("--target", "-target"))
           for word in words):
        return None    # no link, or a program for the guest
    try:
        output = Path(words[words.index("-o") + 1])
    except (ValueError, IndexError):
        return None
    return None if output.suffix else Path(folder or os.getcwd()) / output

def _second_name(plain):
    program = plain.with_name(plain.name + ".exe")
    try:
        if not program.is_file() or (plain.exists() and os.path.samefile(plain, program)):
            return
        fresh = plain.with_name(f".{plain.name}.{os.getpid()}")
        fresh.unlink(missing_ok=True)
        try:
            os.link(program, fresh)
        except OSError:
            shutil.copy2(program, fresh)
        try:
            os.replace(fresh, plain)
        except PermissionError:
            # The old one runs: Windows lets it be renamed, not replaced.
            os.replace(plain, plain.with_name(f".{plain.name}.{os.getpid()}.{time.monotonic_ns()}.old"))
            os.replace(fresh, plain)
    except OSError:
        pass

# Windows takes no command line of more than 32767 characters, and the
# link of a test's runner names some hundreds of objects by their full
# paths. clang reads its arguments from a file just as well: the same
# words, quoted the POSIX way, which keeps a backslash only when doubled.
def _short_command(command):
    if not isinstance(command, (list, tuple)) or not all(isinstance(word, (str, os.PathLike)) for word in command):
        return command, None
    words = [os.fspath(word) for word in command]
    name = Path(words[0]).name.lower() if words and isinstance(words[0], str) else ""
    if ((name[:-4] if name.endswith(".exe") else name) not in ("clang", "clang++")
            or not all(isinstance(word, str) for word in words) or len(subprocess.list2cmdline(words)) < 30000):
        return command, None
    handle, response = tempfile.mkstemp(prefix="neo98-", suffix=".rsp")
    with os.fdopen(handle, "w", encoding="utf-8", newline="\n") as stream:
        for word in words[1:]:
            stream.write('"' + word.replace("\\", "\\\\").replace('"', '\\"') + '"\n')
    return [words[0], "--rsp-quoting=posix", "@" + response], response

class _Popen(subprocess.Popen):
    def __init__(self, args, *rest, **options):
        self._neo98_program = _linked_program(args, options.get("cwd"))
        args, self._neo98_response = _short_command(args)
        super().__init__(args, *rest, **options)

    def _neo98_ended(self, code):
        if code is not None and self._neo98_response is not None:
            response, self._neo98_response = self._neo98_response, None
            try:
                os.unlink(response)
            except OSError:
                pass
        if code is not None and self._neo98_program is not None:
            program, self._neo98_program = self._neo98_program, None
            if code == 0:
                _second_name(program)
        return code

    def wait(self, timeout=None):
        return self._neo98_ended(super().wait(timeout))

    def poll(self):
        return self._neo98_ended(super().poll())

subprocess.Popen = _Popen

# A text file written here ends its lines CR LF unless the writer says
# otherwise, and none of the tests does. What reads their files expects
# the bytes that were written: the probe its click script, the guest a
# batch file, a test a size or a hash it took on a Mac. So a text file
# written without a word on line ends keeps them, as on POSIX.
def _open(file, mode="r", buffering=-1, encoding=None, errors=None, newline=None, *rest, _open=io.open, **options):
    if newline is None and "b" not in mode and "+" not in mode and any(letter in mode for letter in "wax"):
        newline = "\n"
    return _open(file, mode, buffering, encoding, errors, newline, *rest, **options)

io.open = builtins.open = _open

# Windows has no call that writes out every file. The tests make it
# before they read what a host wrote that has ended, which reads the
# same here without it.
if not hasattr(os, "sync"):
    os.sync = lambda: None
