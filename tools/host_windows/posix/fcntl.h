// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include_next <fcntl.h>
#ifdef _WIN32
#include "neo98_posix.h"
#ifndef O_CLOEXEC
#define O_CLOEXEC _O_NOINHERIT
#endif
// Bits the C runtime does not use; open of posix_files.cpp takes them off.
#define O_NONBLOCK 0x4000000
#define O_NOFOLLOW 0
#define O_NOCTTY 0
#define O_DIRECTORY 0
#define O_SYNC 0
#define O_DSYNC 0
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4
#define F_DUPFD_CLOEXEC 1030
#define FD_CLOEXEC 1
#ifdef __cplusplus
static inline int fcntl(int fd, int command, long long argument = 0) { return neo98_posix_fcntl(fd, command, argument); }
#endif
#endif
