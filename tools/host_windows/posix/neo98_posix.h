// SPDX-License-Identifier: GPL-2.0-or-later
// The POSIX the hosts are written against, on Windows (MinGW-w64, UCRT).
//
// tools/ and src/ call POSIX: files, sockets, processes. On Windows the
// headers of this folder stand before the system's on the include path and
// add what MinGW lacks, and tools/host_windows/posix_*.cpp implement it over
// Win32. None of these headers includes <windows.h>: the runtime declares
// the names of Windows 98 itself, and the macros of the SDK would rewrite
// them. docs/WINDOWS-HOST.md.
#pragma once
#ifdef _WIN32
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
// A descriptor at or above this number is a socket of posix_net.cpp; below
// it, one of the C runtime.
#define NEO98_POSIX_SOCKET_BASE 0x10000

int neo98_posix_error(unsigned long windows_error); // the errno for GetLastError
char *neo98_posix_realpath(const char *path, char *resolved);
int neo98_posix_setenv(const char *name, const char *value, int overwrite);
int neo98_posix_unsetenv(const char *name);
char **neo98_posix_environ(void);
int neo98_posix_memalign(void **out, size_t alignment, size_t bytes);
void *neo98_posix_aligned_alloc(size_t alignment, size_t bytes);
long neo98_posix_sysconf(int name);
long long neo98_posix_pread(int fd, void *buffer, size_t bytes, long long offset);
long long neo98_posix_pwrite(int fd, const void *buffer, size_t bytes, long long offset);
long long neo98_posix_readlink(const char *path, char *buffer, size_t bytes);
int neo98_posix_symlink(const char *target, const char *path);
int neo98_posix_link(const char *from, const char *to);
int neo98_posix_fsync(int fd);
int neo98_posix_fchmod(int fd, int mode);
int neo98_posix_truncate(const char *path, long long size);
int neo98_posix_ftruncate(int fd, long long size);
int neo98_posix_mkdir(const char *path, int mode);
int neo98_posix_fcntl(int fd, int command, long long argument);
int neo98_posix_flock(int fd, int operation);
int neo98_posix_pipe(int fds[2]);
int neo98_posix_gethostname(char *name, size_t bytes);
int neo98_posix_kill(int pid, int signal);
unsigned neo98_posix_getpid(void);
#ifdef __cplusplus
}
// MinGW's mkdir takes the path alone.
static inline int mkdir(const char *path, int mode) { return neo98_posix_mkdir(path, mode); }
#endif
#endif
