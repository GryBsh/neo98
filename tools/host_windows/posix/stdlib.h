// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include_next <stdlib.h>
#ifdef _WIN32
#include "neo98_posix.h"
#ifdef __cplusplus
// Memory of posix_memalign and aligned_alloc is freed with free, as on
// POSIX: tools/host_windows/posix_memory.cpp.
static inline int posix_memalign(void **out, size_t alignment, size_t bytes) { return neo98_posix_memalign(out, alignment, bytes); }
#ifndef aligned_alloc
static inline void *aligned_alloc(size_t alignment, size_t bytes) { return neo98_posix_aligned_alloc(alignment, bytes); }
#endif
static inline char *realpath(const char *path, char *resolved) { return neo98_posix_realpath(path, resolved); }
static inline int setenv(const char *name, const char *value, int overwrite) { return neo98_posix_setenv(name, value, overwrite); }
static inline int unsetenv(const char *name) { return neo98_posix_unsetenv(name); }
#endif
// `extern char **environ;` of a POSIX program. MinGW's macro for it names an
// imported function, which that declaration would declare again; with this
// one it declares the layer's own function, and every use calls it.
#undef environ
#define environ neo98_posix_environ()
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#endif
