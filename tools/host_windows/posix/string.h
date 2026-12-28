// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include_next <string.h>
#ifdef _WIN32
// strcasestr of glibc and macOS, which MinGW does not have.
static inline char *strcasestr(const char *text, const char *wanted)
{
    const size_t length = strlen(wanted);
    if (!length) return (char *)text;
    for (; *text; ++text)
        if (!_strnicmp(text, wanted, length)) return (char *)text;
    return 0;
}
#endif
