// SPDX-License-Identifier: GPL-2.0-or-later
// posix_spawn over CreateProcess: the file actions the hosts use, which
// give the child its standard streams.
#pragma once
#ifdef _WIN32
#include "neo98_posix.h"
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { int count; struct { int kind, fd, other, flags, mode; char path[1024]; } actions[8]; } posix_spawn_file_actions_t;
typedef struct { int flags; } posix_spawnattr_t;
int neo98_posix_spawn(int *pid, const char *file, const posix_spawn_file_actions_t *actions, const posix_spawnattr_t *attributes,
                      char *const arguments[], char *const environment[], int search);
int neo98_posix_spawn_addopen(posix_spawn_file_actions_t *actions, int fd, const char *path, int flags, int mode);
int neo98_posix_spawn_adddup2(posix_spawn_file_actions_t *actions, int fd, int other);
int neo98_posix_spawn_addclose(posix_spawn_file_actions_t *actions, int fd);
#ifdef __cplusplus
}
static inline int posix_spawn_file_actions_init(posix_spawn_file_actions_t *actions) { actions->count = 0; return 0; }
static inline int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *) { return 0; }
static inline int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *actions, int fd, const char *path, int flags, int mode) { return neo98_posix_spawn_addopen(actions, fd, path, flags, mode); }
static inline int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *actions, int fd, int other) { return neo98_posix_spawn_adddup2(actions, fd, other); }
static inline int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *actions, int fd) { return neo98_posix_spawn_addclose(actions, fd); }
static inline int posix_spawnattr_init(posix_spawnattr_t *attributes) { attributes->flags = 0; return 0; }
static inline int posix_spawnattr_destroy(posix_spawnattr_t *) { return 0; }
static inline int posix_spawn(pid_t *pid, const char *file, const posix_spawn_file_actions_t *actions, const posix_spawnattr_t *attributes, char *const arguments[], char *const environment[])
{ int id = 0; const int error = neo98_posix_spawn(&id, file, actions, attributes, arguments, environment, 0); if (pid) *pid = id; return error; }
static inline int posix_spawnp(pid_t *pid, const char *file, const posix_spawn_file_actions_t *actions, const posix_spawnattr_t *attributes, char *const arguments[], char *const environment[])
{ int id = 0; const int error = neo98_posix_spawn(&id, file, actions, attributes, arguments, environment, 1); if (pid) *pid = id; return error; }
#endif
#endif
