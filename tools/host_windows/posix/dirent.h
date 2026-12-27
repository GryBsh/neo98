// SPDX-License-Identifier: GPL-2.0-or-later
// Directories with names in UTF-8 and the kind of each entry.
#pragma once
#ifdef _WIN32
#include "neo98_posix.h"
#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
#define DT_LNK 10
#ifdef __cplusplus
extern "C" {
#endif
struct dirent
{
    unsigned long long d_ino;
    unsigned char d_type;
    char d_name[1024];
};
typedef struct neo98_posix_dir DIR;
DIR *neo98_posix_opendir(const char *path);
struct dirent *neo98_posix_readdir(DIR *directory);
int neo98_posix_closedir(DIR *directory);
void neo98_posix_rewinddir(DIR *directory);
#ifdef __cplusplus
}
static inline DIR *opendir(const char *path) { return neo98_posix_opendir(path); }
static inline struct dirent *readdir(DIR *directory) { return neo98_posix_readdir(directory); }
static inline int closedir(DIR *directory) { return neo98_posix_closedir(directory); }
static inline void rewinddir(DIR *directory) { neo98_posix_rewinddir(directory); }
#endif
#else
#include_next <dirent.h>
#endif
