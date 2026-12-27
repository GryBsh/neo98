// SPDX-License-Identifier: GPL-2.0-or-later
// Anonymous memory as the hosts ask for it: a reservation without pages
// (PROT_NONE), pages by mprotect, and pages handed back by madvise.
#pragma once
#ifdef _WIN32
#include "../neo98_posix.h"
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 0x01
#define MAP_PRIVATE 0x02
#define MAP_FIXED 0x10
#define MAP_ANON 0x20
#define MAP_ANONYMOUS MAP_ANON
#define MAP_NORESERVE 0x4000
#define MAP_FAILED ((void *)-1)
#define MADV_NORMAL 0
#define MADV_DONTNEED 4
#define MADV_FREE 8
#ifdef __cplusplus
extern "C" {
#endif
void *neo98_posix_mmap(void *address, size_t bytes, int protection, int flags, int fd, long long offset);
int neo98_posix_munmap(void *address, size_t bytes);
int neo98_posix_mprotect(void *address, size_t bytes, int protection);
int neo98_posix_madvise(void *address, size_t bytes, int advice);
#ifdef __cplusplus
}
static inline void *mmap(void *address, size_t bytes, int protection, int flags, int fd, long long offset) { return neo98_posix_mmap(address, bytes, protection, flags, fd, offset); }
static inline int munmap(void *address, size_t bytes) { return neo98_posix_munmap(address, bytes); }
static inline int mprotect(void *address, size_t bytes, int protection) { return neo98_posix_mprotect(address, bytes, protection); }
static inline int madvise(void *address, size_t bytes, int advice) { return neo98_posix_madvise(address, bytes, advice); }
#endif
#endif
