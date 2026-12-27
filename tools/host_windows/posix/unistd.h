// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include_next <unistd.h>
#ifdef _WIN32
#include "neo98_posix.h"
#define _SC_PAGESIZE 1
#define _SC_PAGE_SIZE 1
#define _SC_PHYS_PAGES 2
#define _SC_NPROCESSORS_ONLN 3
#define _SC_AVPHYS_PAGES 4
#ifdef __cplusplus
static inline long sysconf(int name) { return neo98_posix_sysconf(name); }
static inline ssize_t pread(int fd, void *buffer, size_t bytes, off_t offset) { return (ssize_t)neo98_posix_pread(fd, buffer, bytes, offset); }
static inline ssize_t pwrite(int fd, const void *buffer, size_t bytes, off_t offset) { return (ssize_t)neo98_posix_pwrite(fd, buffer, bytes, offset); }
static inline ssize_t readlink(const char *path, char *buffer, size_t bytes) { return (ssize_t)neo98_posix_readlink(path, buffer, bytes); }
static inline int symlink(const char *target, const char *path) { return neo98_posix_symlink(target, path); }
static inline int link(const char *from, const char *to) { return neo98_posix_link(from, to); }
static inline int fsync(int fd) { return neo98_posix_fsync(fd); }
static inline int fdatasync(int fd) { return neo98_posix_fsync(fd); }
static inline int fchmod(int fd, int mode) { return neo98_posix_fchmod(fd, mode); }
static inline int pipe(int fds[2]) { return neo98_posix_pipe(fds); }
static inline int gethostname(char *name, size_t bytes) { return neo98_posix_gethostname(name, bytes); }
static inline int getuid() { return 0; }
static inline int geteuid() { return 0; }
static inline int getppid() { return 0; }
// A file of more than 2 GiB: MinGW's truncate takes a 32-bit length.
static inline int neo98_truncate(const char *path, long long size) { return neo98_posix_truncate(path, size); }
static inline int neo98_ftruncate(int fd, long long size) { return neo98_posix_ftruncate(fd, size); }
#undef truncate
#undef ftruncate
#define truncate neo98_truncate
#define ftruncate neo98_ftruncate
#endif
#endif
