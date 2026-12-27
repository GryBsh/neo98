# SPDX-License-Identifier: GPL-2.0-or-later
"""flock for the build tools on every host.

    import host_lock as fcntl
    fcntl.flock(stream, fcntl.LOCK_EX)

Python has fcntl on macOS and Linux only. On Windows the same four names come
from tools/windows_host.py, which locks through LockFileEx.
"""
import sys

if sys.platform == 'win32':
    from windows_host import flock, LOCK_SH, LOCK_EX, LOCK_NB, LOCK_UN
else:
    from fcntl import flock, LOCK_SH, LOCK_EX, LOCK_NB, LOCK_UN

__all__ = ['flock', 'LOCK_SH', 'LOCK_EX', 'LOCK_NB', 'LOCK_UN']
