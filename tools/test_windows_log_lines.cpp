// SPDX-License-Identifier: GPL-2.0-or-later
// The printing side of tools/test_windows_log_lines.py.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

static void Variable(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    va_start(arguments, format);
    vprintf(format, arguments);
    va_end(arguments);
}

int main(int argc, char **argv)
{
    // As the hosts have it: no buffer, so that a line is in the log at once.
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 2)
    {
        const long double wide = 1.25L;
        const size_t size = 7;
        const int count = printf("formats %Lf %zu %lld %5.2f %s|\n", wide, size, 123456789012345LL, 3.14159, "text");
        printf("count %d\n", count);
        const std::string large(5000, 'x');
        printf("large %d\n", fprintf(stderr, "%s\n", large.c_str()));
        Variable("variable %d %s\n", 3, "words");
        printf("empty %d\n", printf("%s", ""));
        FILE *file = fopen(argv[2], "wb");
        if (!file) return 1;
        const int written = fprintf(file, "file %d %s\n", 5, large.c_str());
        fclose(file);
        printf("file %d\n", written);
        return 0;
    }
    const int lines = argc > 1 ? atoi(argv[1]) : 1000;
    std::thread first([lines] { for (int i = 0; i < lines; ++i) printf("NEO98 HOST first thread line %d of the log\n", i); });
    std::thread second([lines] { for (int i = 0; i < lines; ++i) fprintf(stderr, "WIN16 second thread line %d with %s\n", i, "its own words"); });
    first.join();
    second.join();
    return 0;
}
