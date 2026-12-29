// SPDX-License-Identifier: GPL-2.0-or-later
// stat with what the hosts read from it: the file's number (st_ino), which
// MinGW leaves 0, and the times to the nanosecond (st_mtim).
#pragma once
#include_next <sys/stat.h>
#ifdef _WIN32
#include <time.h>
#include "../neo98_posix.h"
#undef stat
#undef fstat
#undef lstat
struct neo98_stat
{
    unsigned long long st_dev;
    unsigned long long st_ino;
    unsigned st_mode;
    unsigned st_nlink;
    unsigned st_uid, st_gid;
    unsigned long long st_rdev;
    long long st_size;
    struct timespec st_atim, st_mtim, st_ctim;
    long long st_blocks;
    unsigned st_blksize;
};
// A file's number has 64 bits on NTFS; MinGW's ino_t has 16, and a host
// that remembers a folder by its number (tools/host_volume.h) would take
// every folder for another one.
typedef unsigned long long neo98_ino_t;
#define ino_t neo98_ino_t
#undef st_atime
#undef st_mtime
#undef st_ctime
#define st_atime st_atim.tv_sec
#define st_mtime st_mtim.tv_sec
#define st_ctime st_ctim.tv_sec
#ifdef __cplusplus
extern "C" {
#endif
int neo98_stat(const char *path, struct neo98_stat *out);
int neo98_lstat(const char *path, struct neo98_stat *out);
int neo98_fstat(int fd, struct neo98_stat *out);
int neo98_posix_chmod(const char *path, int mode);
int neo98_posix_utimens(const char *path, const struct timespec times[2]);
int neo98_posix_futimens(int fd, const struct timespec times[2]);
#ifdef __cplusplus
}
#endif
#define stat neo98_stat
#define fstat neo98_fstat
#define lstat neo98_lstat
#ifndef S_IFLNK
#define S_IFLNK 0xA000
#endif
#ifndef S_IFSOCK
#define S_IFSOCK 0xC000
#endif
#ifndef S_ISLNK
#define S_ISLNK(mode) (((mode) & S_IFMT) == S_IFLNK)
#endif
#ifndef S_ISSOCK
#define S_ISSOCK(mode) (((mode) & S_IFMT) == S_IFSOCK)
#endif
#ifndef S_IRGRP
#define S_IRGRP 0040
#define S_IWGRP 0020
#define S_IXGRP 0010
#define S_IROTH 0004
#define S_IWOTH 0002
#define S_IXOTH 0001
#endif
#define UTIME_NOW (-1l)
#define UTIME_OMIT (-2l)
#ifdef __cplusplus
static inline int futimens(int fd, const struct timespec times[2]) { return neo98_posix_futimens(fd, times); }
// utimensat of a path as it stands: no folder to start from, and a link is
// not followed, which Windows does not do for the times either.
#ifndef AT_FDCWD
#define AT_FDCWD (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#endif
static inline int utimensat(int, const char *path, const struct timespec times[2], int) { return neo98_posix_utimens(path, times); }
#endif
#endif
