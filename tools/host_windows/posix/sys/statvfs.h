// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef _WIN32
#ifdef __cplusplus
extern "C" {
#endif
struct statvfs
{
    unsigned long long f_bsize, f_frsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_favail, f_fsid, f_flag, f_namemax;
};
int neo98_posix_statvfs(const char *path, struct statvfs *out);
#ifdef __cplusplus
}
static inline int statvfs(const char *path, struct statvfs *out) { return neo98_posix_statvfs(path, out); }
#endif
#endif
