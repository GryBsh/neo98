// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef _WIN32
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_GLOBAL 0x100
#define RTLD_LOCAL 0
// Every module of the process, the program first.
#define RTLD_DEFAULT ((void *)0)
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { const char *dli_fname; void *dli_fbase; const char *dli_sname; void *dli_saddr; } Dl_info;
void *neo98_posix_dlopen(const char *path, int mode);
void *neo98_posix_dlsym(void *library, const char *name);
int neo98_posix_dlclose(void *library);
const char *neo98_posix_dlerror(void);
int neo98_posix_dladdr(const void *address, Dl_info *info);
#ifdef __cplusplus
}
static inline void *dlopen(const char *path, int mode) { return neo98_posix_dlopen(path, mode); }
static inline void *dlsym(void *library, const char *name) { return neo98_posix_dlsym(library, name); }
static inline int dlclose(void *library) { return neo98_posix_dlclose(library); }
static inline const char *dlerror() { return neo98_posix_dlerror(); }
static inline int dladdr(const void *address, Dl_info *info) { return neo98_posix_dladdr(address, info); }
#endif
#endif
