// Lines of the log in one piece.
//
// The hosts and the runtime print their log with printf and fprintf, from
// more than one thread, and a test reads it line by line. The C library of
// Windows knows no line buffering: a stream without a buffer writes each
// character of a printf by itself, so the lines of two threads mixed letter
// by letter ("WIN1NEO6 OpenDriver..."), and a log in a file cost one call of
// the system for every character. Here each call for the standard output or
// the standard error formats its text first and hands it to the system in
// one write, as glibc does for a stream without a buffer. The other streams
// keep the buffer they have.
//
// The linker finds these before the ones of MinGW, because the archive of
// the layer stands before its libraries. A C++ file of this project calls
// the __mingw_ ones (long double of 80 bits, C99 formats), a C file and a
// file built with __USE_MINGW_ANSI_STDIO=0 the plain ones (the formats of
// the C library of Windows): each kind keeps its own formatter.
#define __USE_MINGW_ANSI_STDIO 0
#include <io.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace
{
typedef int __cdecl Formatter(char *, size_t, const char *, va_list);

int __cdecl Plain(char *out, size_t size, const char *format, va_list arguments)
{
    return vsnprintf(out, size, format, arguments);
}

int Text(FILE *stream, const char *text, size_t bytes)
{
    if (stream != stdout && stream != stderr)
        return fwrite(text, 1, bytes, stream) == bytes ? int(bytes) : -1;
    // A program without a console and without a redirection has no standard
    // output: its text goes nowhere, as with the C library.
    const int file = _fileno(stream);
    if (file < 0)
        return int(bytes);
    _lock_file(stream);
    fflush(stream);
    int result = int(bytes);
    for (size_t done = 0; done < bytes;)
    {
        const int now = _write(file, text + done, unsigned(bytes - done));
        if (now <= 0) { result = -1; break; }
        done += size_t(now);
    }
    _unlock_file(stream);
    return result;
}

int Print(Formatter *formatter, FILE *stream, const char *format, va_list arguments)
{
    char small[2048];
    va_list again;
    va_copy(again, arguments);
    const int length = formatter(small, sizeof small, format, again);
    va_end(again);
    if (length < 0)
        return length;
    if (size_t(length) < sizeof small)
        return Text(stream, small, size_t(length));
    char *large = static_cast<char *>(malloc(size_t(length) + 1));
    if (!large)
        return -1;
    va_copy(again, arguments);
    formatter(large, size_t(length) + 1, format, again);
    va_end(again);
    const int result = Text(stream, large, size_t(length));
    free(large);
    return result;
}
}

extern "C"
{
int __cdecl __mingw_vsnprintf(char *, size_t, const char *, va_list);

int __cdecl vfprintf(FILE *stream, const char *format, va_list arguments) { return Print(Plain, stream, format, arguments); }
int __cdecl vprintf(const char *format, va_list arguments) { return Print(Plain, stdout, format, arguments); }
int __cdecl fprintf(FILE *stream, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int result = Print(Plain, stream, format, arguments);
    va_end(arguments);
    return result;
}
int __cdecl printf(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int result = Print(Plain, stdout, format, arguments);
    va_end(arguments);
    return result;
}

int __cdecl __mingw_vfprintf(FILE *stream, const char *format, va_list arguments) { return Print(__mingw_vsnprintf, stream, format, arguments); }
int __cdecl __mingw_vprintf(const char *format, va_list arguments) { return Print(__mingw_vsnprintf, stdout, format, arguments); }
int __cdecl __mingw_fprintf(FILE *stream, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int result = Print(__mingw_vsnprintf, stream, format, arguments);
    va_end(arguments);
    return result;
}
int __cdecl __mingw_printf(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int result = Print(__mingw_vsnprintf, stdout, format, arguments);
    va_end(arguments);
    return result;
}
}
