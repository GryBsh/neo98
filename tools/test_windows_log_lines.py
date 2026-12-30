#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The log of the Windows host: a printf is one line of it, whoever else prints.

The hosts print their log without a buffer and from more than one thread, and
the tests read it line by line. The C library of Windows writes such a stream
character by character, which mixed the lines of two threads letter by
letter; tools/host_windows/posix_print.cpp hands the text of each call to the
system in one write.

    two threads, one on the standard output and one on the standard error
    in one file: every line is whole
    the formats of both kinds of printf, a text longer than the buffer, and
    a stream that is a file

    python tools/test_windows_log_lines.py
"""
import subprocess
import sys
from pathlib import Path

if __name__ == '__main__' and sys.platform != 'win32':
    print('SKIP: the log lines of the Windows host; the C library of the other hosts writes a printf in one piece')
    sys.exit(77)

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(1, str(ROOT / 'tools'))
import neo98  # noqa: E402
from native_app import host_layer_config  # noqa: E402

LINES = 4000


def main():
    host_layer_config()
    out = ROOT / 'build/windows-log-lines'
    out.mkdir(parents=True, exist_ok=True)
    binary = out / 'test-windows-log-lines.exe'
    subprocess.run(['clang++', '-std=c++17', '-O1', '-g', str(ROOT / 'tools/test_windows_log_lines.cpp'), '-o', str(binary)],
                   check=True, env=neo98.tool_environment(), cwd=ROOT)
    failed = []

    def check(name, condition):
        print(('ok  ' if condition else 'FAIL'), name, flush=True)
        if not condition:
            failed.append(name)

    log = out / 'threads.log'
    with log.open('wb') as file:
        code = subprocess.run([str(binary), str(LINES)], stdout=file, stderr=subprocess.STDOUT, timeout=120).returncode
    lines = log.read_bytes().split(b'\n')
    first = {b'NEO98 HOST first thread line %d of the log' % i for i in range(LINES)}
    second = {b'WIN16 second thread line %d with its own words' % i for i in range(LINES)}
    check('threads: the program ends normally', code == 0)
    check(f'threads: {2 * LINES} lines and nothing else', len(lines) == 2 * LINES + 1 and lines[-1] == b'')
    check('threads: every line of the standard output is whole', first <= set(lines))
    check('threads: every line of the standard error is whole', second <= set(lines))

    other = out / 'stream.txt'
    result = subprocess.run([str(binary), '0', str(other)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
    text = result.stdout.decode('ascii', 'replace').split('\n')
    large = 'x' * 5000
    check('formats: the program ends normally', result.returncode == 0)
    check('formats: long double, size_t, long long, width and text', 'formats 1.250000 7 123456789012345  3.14 text|' in text)
    check('formats: printf returns the number of characters', 'count 47' in text)
    check('formats: a text of 5000 characters arrives whole, and its count', large in text and 'large 5001' in text)
    check('formats: vprintf and vfprintf', text.count('variable 3 words') == 2)
    check('formats: an empty text', 'empty 0' in text)
    check('formats: a stream that is a file gets its text', other.read_bytes() == b'file 5 ' + large.encode() + b'\n' and 'file 5008' in text)
    print(f'{"WINDOWS LOG LINES FAIL" if failed else "WINDOWS LOG LINES PASS"}')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
