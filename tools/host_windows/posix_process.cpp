// SPDX-License-Identifier: GPL-2.0-or-later
// Processes, memory, libraries and the start of the POSIX layer of the
// Windows host (posix/neo98_posix.h).
#ifndef _WIN32
#error "posix_process.cpp belongs to the Windows host"
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "../../src/windows_shared_memory.h"

extern "C"
{
int neo98_posix_error(unsigned long windows_error);
void __cdecl _free_base(void *block);
void *__cdecl _malloc_base(size_t bytes);
void *__cdecl _calloc_base(size_t count, size_t bytes);
void *__cdecl _realloc_base(void *block, size_t bytes);
int open(const char *path, int flags, ...);
size_t neo98_state_allocation_bytes(const void *block);
}

namespace
{
std::wstring Wide(const char *text)
{
    if (!text || !*text) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (count <= 1) return {};
    std::wstring wide(size_t(count - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, wide.data(), count);
    return wide;
}
std::string Narrow(const wchar_t *text)
{
    if (!text || !*text) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (count <= 1) return {};
    std::string narrow(size_t(count - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, narrow.data(), count, nullptr, nullptr);
    return narrow;
}

// Every live block of malloc, calloc, realloc, posix_memalign and
// aligned_alloc of this program, by its first byte, with the bytes that were
// asked for. Two things read it. free: a block of posix_memalign comes from
// _aligned_malloc, which free of the C runtime cannot release. And a saved
// state (src/x86_state_fields.cpp): it asks of any number whether it is the
// start of a block and how long that block is, which the heap of Windows
// answers only for a number that is one (tools/host_state_alloc_linux.cpp
// is the same list for glibc).
// The list's own memory goes around malloc and free below, and is released
// outside the lock: free asks the list under the lock, and a list that
// released its entry through free from inside that question waited for the
// lock its own thread held.
constexpr size_t AlignedPage = 4096;
struct Allocation { const void *base; size_t bytes; Allocation *next; bool aligned; };
constexpr size_t AllocationBuckets = 16384;
Allocation *allocations[AllocationBuckets];
SRWLOCK allocation_lock = SRWLOCK_INIT;
size_t AllocationBucket(const void *block) { return (reinterpret_cast<uintptr_t>(block) >> 4) % AllocationBuckets; }
void Remember(void *block, size_t bytes, bool aligned = false)
{
    if (!block) return;
    auto *entry = static_cast<Allocation *>(_malloc_base(sizeof(Allocation)));
    if (!entry) return;
    entry->base = block; entry->bytes = bytes; entry->aligned = aligned;
    AcquireSRWLockExclusive(&allocation_lock);
    Allocation *&first = allocations[AllocationBucket(block)];
    entry->next = first; first = entry;
    ReleaseSRWLockExclusive(&allocation_lock);
}
enum class Kind { Unknown, Plain, Aligned };
// Takes the block off the list and says what it was; its bytes to *bytes.
Kind Forget(const void *block, size_t *bytes = nullptr)
{
    AcquireSRWLockExclusive(&allocation_lock);
    Allocation **at = &allocations[AllocationBucket(block)];
    while (*at && (*at)->base != block) at = &(*at)->next;
    Allocation *found = *at;
    if (found) *at = found->next;
    ReleaseSRWLockExclusive(&allocation_lock);
    if (!found) return Kind::Unknown;
    const Kind kind = found->aligned ? Kind::Aligned : Kind::Plain;
    if (bytes) *bytes = found->bytes;
    _free_base(found);
    return kind;
}

// The processes posix_spawn started, by their number.
std::mutex children_lock;
std::unordered_map<int, HANDLE> children;

struct SpawnActions // posix_spawn_file_actions_t of posix/spawn.h
{
    int count;
    struct { int kind, fd, other, flags, mode; char path[1024]; } actions[8];
};

// One argument of a command line, quoted as CommandLineToArgvW reads it.
void Quote(std::wstring &line, const std::wstring &argument)
{
    if (!line.empty()) line += L' ';
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos)
    {
        line += argument;
        return;
    }
    line += L'"';
    for (size_t i = 0;; ++i)
    {
        size_t slashes = 0;
        while (i < argument.size() && argument[i] == L'\\') ++i, ++slashes;
        if (i == argument.size())
        {
            line.append(slashes * 2, L'\\');
            break;
        }
        if (argument[i] == L'"') line.append(slashes * 2 + 1, L'\\');
        else line.append(slashes, L'\\');
        line += argument[i];
    }
    line += L'"';
}

__attribute__((constructor(101))) void StartLayer()
{
    // Files are bytes, as on POSIX: no translation of line ends.
    _set_fmode(_O_BINARY);
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
    _setmode(2, _O_BINARY);
    // A sleep of a millisecond takes about a millisecond, as on the other
    // systems. Windows rounds every wait up to its timer period, 15.6 ms
    // unless a program asks for less, and the hosts and the runners of the
    // tests sleep 1 ms at a time while the guest idles: a guest that counts
    // on its clock (a double click, a time limit) ran out of time.
    if (const HMODULE winmm = LoadLibraryW(L"winmm.dll"))
        if (const auto period = reinterpret_cast<unsigned (WINAPI *)(unsigned)>(
                reinterpret_cast<void *>(GetProcAddress(winmm, "timeBeginPeriod"))))
            period(1);
    // A descriptor that is not open is an error the caller reads from errno.
    _set_invalid_parameter_handler([](const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t) {});
    // The home folder, with the slashes the hosts build their paths with.
    if (!getenv("HOME"))
        if (const wchar_t *profile = _wgetenv(L"USERPROFILE"))
        {
            std::string home = Narrow(profile);
            for (auto &c : home)
                if (c == '\\') c = '/';
            _putenv_s("HOME", home.c_str());
        }
    SetConsoleOutputCP(CP_UTF8);
}
} // namespace

extern "C"
{
size_t neo98_state_allocation_bytes(const void *block)
{
    if (!block) return 0;
    AcquireSRWLockShared(&allocation_lock);
    const Allocation *entry = allocations[AllocationBucket(block)];
    while (entry && entry->base != block) entry = entry->next;
    const size_t bytes = entry ? entry->bytes : 0;
    ReleaseSRWLockShared(&allocation_lock);
    return bytes;
}
void *malloc(size_t bytes)
{
    void *block = _malloc_base(bytes);
    const int error = errno;
    Remember(block, bytes);
    errno = error;
    return block;
}
void *calloc(size_t count, size_t bytes)
{
    void *block = _calloc_base(count, bytes);
    const int error = errno;
    Remember(block, count * bytes);
    errno = error;
    return block;
}
void free(void *block)
{
    if (!block) return;
    const int error = errno;
    switch (Forget(block))
    {
    case Kind::Aligned: _aligned_free(block); break;
    case Kind::Plain: _free_base(block); break;
    default:
        // Not of this list: a section (a view starts on 64 KiB), which a
        // loaded state gives an owner that knows only free; or a block the
        // C runtime made itself.
        if ((reinterpret_cast<uintptr_t>(block) & 0xffff) || !WindowsSharedMemory::Free(block)) _free_base(block);
    }
    errno = error;
}
void *realloc(void *block, size_t bytes)
{
    if (!block) return malloc(bytes);
    // A block of posix_memalign, or a section of a loaded state: the heap
    // of Windows cannot move either. Their owner keeps the contract of
    // realloc, and the new block is an ordinary one.
    const size_t section = (reinterpret_cast<uintptr_t>(block) & 0xffff) ? 0 : size_t(WindowsSharedMemory::Bytes(block));
    size_t old_bytes = section;
    Kind kind = Kind::Unknown;
    if (!section)
    {
        AcquireSRWLockShared(&allocation_lock);
        const Allocation *entry = allocations[AllocationBucket(block)];
        while (entry && entry->base != block) entry = entry->next;
        if (entry) { old_bytes = entry->bytes; kind = entry->aligned ? Kind::Aligned : Kind::Plain; }
        ReleaseSRWLockShared(&allocation_lock);
    }
    if (section || kind == Kind::Aligned)
    {
        if (!bytes) { free(block); return nullptr; }
        void *result = malloc(bytes);
        if (!result) return nullptr;
        memcpy(result, block, bytes < old_bytes ? bytes : old_bytes);
        free(block);
        return result;
    }
    Forget(block);
    void *result = _realloc_base(block, bytes);
    const int error = errno;
    // A failure leaves the old block as it was; no bytes release it.
    if (result) Remember(result, bytes);
    else if (bytes && kind == Kind::Plain) Remember(block, old_bytes);
    errno = error;
    return result;
}
// The copies the C runtime would make with its own malloc. (_strdup and
// _wcsdup are imports by their declaration and stay the runtime's.)
char *strdup(const char *text)
{
    const size_t bytes = strlen(text) + 1;
    char *copy = static_cast<char *>(malloc(bytes));
    if (copy) memcpy(copy, text, bytes);
    return copy;
}
wchar_t *wcsdup(const wchar_t *text)
{
    const size_t bytes = (wcslen(text) + 1) * sizeof(wchar_t);
    auto *copy = static_cast<wchar_t *>(malloc(bytes));
    if (copy) memcpy(copy, text, bytes);
    return copy;
}
void *neo98_posix_aligned_alloc(size_t alignment, size_t bytes)
{
    if (alignment <= 16) return malloc(bytes);
    if (alignment & (alignment - 1)) { errno = EINVAL; return nullptr; }
    void *block = _aligned_malloc(bytes ? bytes : 1, alignment < AlignedPage ? AlignedPage : alignment);
    if (!block) { errno = ENOMEM; return nullptr; }
    Remember(block, bytes, true);
    return block;
}
int neo98_posix_memalign(void **out, size_t alignment, size_t bytes)
{
    if (!out || alignment < sizeof(void *) || (alignment & (alignment - 1))) return EINVAL;
    void *block = neo98_posix_aligned_alloc(alignment, bytes);
    if (!block) return ENOMEM;
    *out = block;
    return 0;
}
long neo98_posix_sysconf(int name)
{
    switch (name)
    {
    case 1: return 4096; // _SC_PAGESIZE
    case 2: case 4:      // _SC_PHYS_PAGES, _SC_AVPHYS_PAGES
    {
        MEMORYSTATUSEX status{};
        status.dwLength = sizeof status;
        if (!GlobalMemoryStatusEx(&status)) return -1;
        const unsigned long long pages = (name == 2 ? status.ullTotalPhys : status.ullAvailPhys) / 4096;
        return pages > 0x7fffffffull ? 0x7fffffffl : long(pages);
    }
    case 3: return long(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)); // _SC_NPROCESSORS_ONLN
    default: errno = EINVAL; return -1;
    }
}
int neo98_posix_setenv(const char *name, const char *value, int overwrite)
{
    if (!name || !*name || strchr(name, '=')) { errno = EINVAL; return -1; }
    if (!overwrite && getenv(name)) return 0;
    // The C runtime removes a variable given an empty text; Windows keeps it.
    if (!value || !*value)
    {
        _putenv_s(name, "");
        return SetEnvironmentVariableW(Wide(name).c_str(), L"") ? 0 : -1;
    }
    return _putenv_s(name, value) ? -1 : 0;
}
int neo98_posix_unsetenv(const char *name)
{
    if (!name || !*name || strchr(name, '=')) { errno = EINVAL; return -1; }
    _putenv_s(name, "");
    return 0;
}

char **neo98_posix_environ(void) { return _environ; }
int neo98_posix_getrlimit(int resource, unsigned long long *limit)
{
    if (!limit) { errno = EFAULT; return -1; }
    if (resource == 7) // RLIMIT_NOFILE
    {
        limit[0] = (unsigned long long)_getmaxstdio();
        limit[1] = 8192;
        return 0;
    }
    limit[0] = limit[1] = ~0ull;
    return 0;
}
int neo98_posix_setrlimit(int resource, const unsigned long long *limit)
{
    if (!limit) { errno = EFAULT; return -1; }
    if (resource == 7)
    {
        const unsigned long long wanted = limit[0] > 8192 ? 8192 : limit[0];
        if (wanted > (unsigned long long)_getmaxstdio() && _setmaxstdio(int(wanted)) < 0) { errno = EINVAL; return -1; }
    }
    return 0;
}
int neo98_posix_getrusage(long long *user_microseconds, long long *system_microseconds, long long *largest_kilobytes)
{
    FILETIME created, ended, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user)) { errno = EINVAL; return -1; }
    // Windows counts in steps of 100 nanoseconds.
    *user_microseconds = (long long)(((unsigned long long)user.dwHighDateTime << 32 | user.dwLowDateTime) / 10);
    *system_microseconds = (long long)(((unsigned long long)kernel.dwHighDateTime << 32 | kernel.dwLowDateTime) / 10);
    PROCESS_MEMORY_COUNTERS memory = {};
    memory.cb = sizeof memory;
    *largest_kilobytes = K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof memory) ? (long long)(memory.PeakWorkingSetSize / 1024) : 0;
    return 0;
}
unsigned neo98_posix_getpid(void) { return GetCurrentProcessId(); }

int neo98_posix_spawn_addopen(SpawnActions *actions, int fd, const char *path, int flags, int mode)
{
    if (!actions || !path || actions->count >= 8 || strlen(path) >= sizeof actions->actions[0].path) return ENOMEM;
    auto &action = actions->actions[actions->count++];
    action.kind = 1, action.fd = fd, action.other = -1, action.flags = flags, action.mode = mode;
    strcpy(action.path, path);
    return 0;
}
int neo98_posix_spawn_adddup2(SpawnActions *actions, int fd, int other)
{
    if (!actions || actions->count >= 8) return ENOMEM;
    auto &action = actions->actions[actions->count++];
    action.kind = 2, action.fd = other, action.other = fd, action.flags = 0, action.mode = 0, action.path[0] = 0;
    return 0;
}
int neo98_posix_spawn_addclose(SpawnActions *actions, int fd)
{
    if (!actions || actions->count >= 8) return ENOMEM;
    auto &action = actions->actions[actions->count++];
    action.kind = 3, action.fd = fd, action.other = -1, action.flags = 0, action.mode = 0, action.path[0] = 0;
    return 0;
}
// The child gets the three standard streams the actions name and those of
// this process otherwise; no other handle reaches it.
int neo98_posix_spawn(int *pid, const char *file, const SpawnActions *actions, const void *, char *const arguments[],
                      char *const environment[], int search)
{
    if (!file || !arguments || !arguments[0]) return EINVAL;
    // An environment of the caller's own making goes to the new process as
    // it is (a host that starts another one, tools/host_game_machine.h); the
    // one of this process, or none, is inherited.
    std::vector<wchar_t> variables;
    if (environment && environment != _environ)
    {
        for (int i = 0; environment[i]; ++i)
        {
            const std::wstring variable = Wide(environment[i]);
            variables.insert(variables.end(), variable.begin(), variable.end());
            variables.push_back(0);
        }
        if (variables.empty()) variables.push_back(0);
        variables.push_back(0);
    }
    std::wstring line;
    for (int i = 0; arguments[i]; ++i) Quote(line, Wide(arguments[i]));
    std::wstring program = Wide(file);
    for (auto &c : program)
        if (c == L'/') c = L'\\';
    if (search && program.find_first_of(L"\\:") == std::wstring::npos)
    {
        wchar_t found[32768];
        if (!SearchPathW(nullptr, program.c_str(), L".exe", 32767, found, nullptr)) return ENOENT;
        program = found;
    }
    HANDLE streams[3] = {GetStdHandle(STD_INPUT_HANDLE), GetStdHandle(STD_OUTPUT_HANDLE), GetStdHandle(STD_ERROR_HANDLE)};
    std::vector<HANDLE> opened;
    int error = 0;
    for (int i = 0; actions && i < actions->count && !error; ++i)
    {
        const auto &action = actions->actions[i];
        if (action.fd < 0 || action.fd > 2) continue;
        if (action.kind == 1)
        {
            const int fd = open(action.path, action.flags, action.mode);
            if (fd < 0) { error = errno; break; }
            HANDLE copy = nullptr;
            if (!DuplicateHandle(GetCurrentProcess(), reinterpret_cast<HANDLE>(_get_osfhandle(fd)), GetCurrentProcess(), &copy, 0, TRUE,
                                 DUPLICATE_SAME_ACCESS))
                error = neo98_posix_error(GetLastError());
            _close(fd);
            if (!error) streams[action.fd] = copy, opened.push_back(copy);
        }
        else if (action.kind == 2)
        {
            const HANDLE source = action.other >= 0 && action.other <= 2 ? streams[action.other]
                                                                         : reinterpret_cast<HANDLE>(_get_osfhandle(action.other));
            HANDLE copy = nullptr;
            if (source == INVALID_HANDLE_VALUE || !source ||
                !DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS))
                error = EBADF;
            else streams[action.fd] = copy, opened.push_back(copy);
        }
        else if (action.kind == 3)
            streams[action.fd] = nullptr;
    }
    PROCESS_INFORMATION process{};
    if (!error)
    {
        // Only the three streams are inherited, also from a parent whose own
        // are not inheritable.
        HANDLE inherit[3];
        DWORD count = 0;
        for (auto &stream : streams)
        {
            if (!stream || stream == INVALID_HANDLE_VALUE) continue;
            HANDLE copy = nullptr;
            if (DuplicateHandle(GetCurrentProcess(), stream, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS))
            {
                opened.push_back(copy);
                stream = copy;
                bool listed = false;
                for (DWORD k = 0; k < count; ++k) listed |= inherit[k] == copy;
                if (!listed) inherit[count++] = copy;
            }
        }
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof startup;
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = streams[0];
        startup.StartupInfo.hStdOutput = streams[1];
        startup.StartupInfo.hStdError = streams[2];
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<unsigned char> list(bytes);
        auto *attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list.data());
        const bool limited = count && InitializeProcThreadAttributeList(attributes, 1, 0, &bytes) &&
                             UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, count * sizeof(HANDLE),
                                                       nullptr, nullptr);
        if (limited) startup.lpAttributeList = attributes;
        std::vector<wchar_t> command(line.begin(), line.end());
        command.push_back(0);
        if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE,
                            CREATE_NO_WINDOW | (limited ? EXTENDED_STARTUPINFO_PRESENT : 0) |
                                (variables.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT),
                            variables.empty() ? nullptr : variables.data(), nullptr, &startup.StartupInfo, &process))
            error = neo98_posix_error(GetLastError());
        if (limited) DeleteProcThreadAttributeList(attributes);
    }
    for (const HANDLE handle : opened) CloseHandle(handle);
    if (error) return error;
    CloseHandle(process.hThread);
    {
        std::lock_guard<std::mutex> hold(children_lock);
        children[int(process.dwProcessId)] = process.hProcess;
    }
    if (pid) *pid = int(process.dwProcessId);
    return 0;
}
int neo98_posix_waitpid(int pid, int *status, int options)
{
    for (;;)
    {
        HANDLE process = nullptr;
        int found = 0;
        {
            std::lock_guard<std::mutex> hold(children_lock);
            if (children.empty()) { errno = ECHILD; return -1; }
            if (pid > 0)
            {
                const auto at = children.find(pid);
                if (at == children.end()) { errno = ECHILD; return -1; }
                process = at->second, found = pid;
            }
            else
                for (const auto &child : children)
                    if (WaitForSingleObject(child.second, 0) == WAIT_OBJECT_0) { process = child.second, found = child.first; break; }
        }
        if (process && WaitForSingleObject(process, pid > 0 && !(options & 1) ? INFINITE : 0) == WAIT_OBJECT_0)
        {
            DWORD code = 0;
            GetExitCodeProcess(process, &code);
            {
                std::lock_guard<std::mutex> hold(children_lock);
                children.erase(found);
            }
            CloseHandle(process);
            // A process that ended on an exception counts as killed.
            if (status) *status = code >= 0xC0000000u ? (11 << 24) : int(code & 0xff);
            return found;
        }
        if (options & 1) return 0; // WNOHANG
        Sleep(10);
    }
}
int neo98_posix_kill(int pid, int signal)
{
    HANDLE process = nullptr;
    bool child = false;
    {
        std::lock_guard<std::mutex> hold(children_lock);
        const auto at = children.find(pid);
        if (at != children.end()) process = at->second, child = true;
    }
    if (!process) process = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!process) { errno = GetLastError() == ERROR_ACCESS_DENIED ? EPERM : ESRCH; return -1; }
    int result = 0;
    DWORD code = 0;
    if (!GetExitCodeProcess(process, &code) || code != STILL_ACTIVE) errno = ESRCH, result = -1;
    else if (signal && !TerminateProcess(process, 128 + unsigned(signal))) errno = EPERM, result = -1;
    if (!child) CloseHandle(process);
    return result;
}

static thread_local char library_error[256];
void *neo98_posix_dlopen(const char *path, int)
{
    if (!path) return GetModuleHandleW(nullptr);
    std::wstring wide = Wide(path);
    for (auto &c : wide)
        if (c == L'/') c = L'\\';
    const HMODULE module = LoadLibraryExW(wide.c_str(), nullptr, wide.find(L'\\') == std::wstring::npos ? 0 : LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!module) snprintf(library_error, sizeof library_error, "%s: Windows error %lu", path, GetLastError());
    return module;
}
void *neo98_posix_dlsym(void *library, const char *name)
{
    if (!name) return nullptr;
    if (library)
    {
        void *found = reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(library), name));
        if (!found) snprintf(library_error, sizeof library_error, "%s: symbol not found", name);
        return found;
    }
    // RTLD_DEFAULT: the program, then every library it has loaded.
    HMODULE modules[1024];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof modules, &bytes)) return nullptr;
    const DWORD count = bytes / sizeof(HMODULE) < 1024 ? bytes / sizeof(HMODULE) : 1024;
    for (DWORD i = 0; i < count; ++i)
        if (void *found = reinterpret_cast<void *>(GetProcAddress(modules[i], name))) return found;
    snprintf(library_error, sizeof library_error, "%s: symbol not found", name);
    return nullptr;
}
int neo98_posix_dlclose(void *library)
{
    if (library && library != GetModuleHandleW(nullptr)) FreeLibrary(static_cast<HMODULE>(library));
    return 0;
}
const char *neo98_posix_dlerror(void) { return *library_error ? library_error : nullptr; }
// The module, and the name when the address is the start of something the
// module exports (a saved state names a function of a library that way,
// src/x86_state_fields.cpp); a module of Windows has no other symbols.
int neo98_posix_dladdr(const void *address, void *out)
{
    struct Info { const char *dli_fname; void *dli_fbase; const char *dli_sname; void *dli_saddr; };
    HMODULE module = nullptr;
    if (!out || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                    static_cast<LPCWSTR>(address), &module))
        return 0;
    static thread_local char name[1024];
    wchar_t wide[1024];
    GetModuleFileNameW(module, wide, 1024);
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, name, sizeof name, nullptr, nullptr);
    auto *info = static_cast<Info *>(out);
    info->dli_fname = name;
    info->dli_fbase = module;
    info->dli_sname = nullptr;
    info->dli_saddr = nullptr;
    const auto *base = reinterpret_cast<const unsigned char *>(module);
    const auto *headers = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const auto &directory = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!directory.VirtualAddress || directory.Size < sizeof(IMAGE_EXPORT_DIRECTORY)) return 1;
    const auto *exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY *>(base + directory.VirtualAddress);
    const auto *functions = reinterpret_cast<const DWORD *>(base + exports->AddressOfFunctions);
    const auto *names = reinterpret_cast<const DWORD *>(base + exports->AddressOfNames);
    const auto *ordinals = reinterpret_cast<const WORD *>(base + exports->AddressOfNameOrdinals);
    const uintptr_t wanted = reinterpret_cast<uintptr_t>(address) - reinterpret_cast<uintptr_t>(base);
    for (DWORD i = 0; i < exports->NumberOfNames; ++i)
        if (ordinals[i] < exports->NumberOfFunctions && functions[ordinals[i]] == wanted)
        {
            info->dli_sname = reinterpret_cast<const char *>(base + names[i]);
            info->dli_saddr = const_cast<void *>(address);
            break;
        }
    return 1;
}
// Memory of posix/sys/mman.h. A mapping is a reservation of Windows; its
// pages come when mprotect first gives them a protection other than none.
static DWORD Protection(int protection)
{
    if (protection & 4) return protection & 2 ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    return protection & 2 ? PAGE_READWRITE : protection & 1 ? PAGE_READONLY : PAGE_NOACCESS;
}
void *neo98_posix_mmap(void *address, size_t bytes, int protection, int flags, int fd, long long offset)
{
    if (!bytes) { errno = EINVAL; return reinterpret_cast<void *>(-1); }
    if (!(flags & 0x20)) // a file
    {
        const HANDLE file = reinterpret_cast<HANDLE>(_get_osfhandle(fd));
        if (file == INVALID_HANDLE_VALUE) { errno = EBADF; return reinterpret_cast<void *>(-1); }
        const bool shared = flags & 0x01, writes = protection & 2;
        const HANDLE mapping = CreateFileMappingW(file, nullptr, writes && shared ? PAGE_READWRITE : PAGE_READONLY, 0, 0, nullptr);
        if (!mapping) { errno = neo98_posix_error(GetLastError()); return reinterpret_cast<void *>(-1); }
        void *view = MapViewOfFileEx(mapping, writes ? (shared ? FILE_MAP_WRITE : FILE_MAP_COPY) : FILE_MAP_READ,
                                     DWORD((unsigned long long)offset >> 32), DWORD(offset), bytes, flags & 0x10 ? address : nullptr);
        const DWORD error = GetLastError();
        CloseHandle(mapping);
        if (!view) { errno = neo98_posix_error(error); return reinterpret_cast<void *>(-1); }
        return view;
    }
    void *made = nullptr;
    if (flags & 0x10) // MAP_FIXED: pages inside a reservation made before
        made = VirtualAlloc(address, bytes, MEM_COMMIT, Protection(protection ? protection : 3));
    if (!made)
        made = VirtualAlloc(flags & 0x10 ? address : nullptr, bytes, protection ? MEM_RESERVE | MEM_COMMIT : MEM_RESERVE, Protection(protection));
    if (!made) { errno = ENOMEM; return reinterpret_cast<void *>(-1); }
    if ((flags & 0x10) && !protection)
    {
        DWORD before;
        VirtualProtect(address, bytes, PAGE_NOACCESS, &before);
    }
    return made;
}
int neo98_posix_munmap(void *address, size_t bytes)
{
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(address, &info, sizeof info)) { errno = EINVAL; return -1; }
    if (info.Type == MEM_MAPPED) return UnmapViewOfFile(address) ? 0 : -1;
    // The whole reservation goes when its first byte does; a part of one
    // only loses its pages.
    if (info.AllocationBase == address)
    {
        size_t whole = 0;
        for (auto *at = static_cast<unsigned char *>(address);
             VirtualQuery(at, &info, sizeof info) && info.AllocationBase == address; at += info.RegionSize)
            whole += info.RegionSize;
        if (bytes >= whole) return VirtualFree(address, 0, MEM_RELEASE) ? 0 : -1;
    }
    return VirtualFree(address, bytes, MEM_DECOMMIT) ? 0 : -1;
}
int neo98_posix_mprotect(void *address, size_t bytes, int protection)
{
    DWORD before;
    if (!protection)
    {
        // Pages that were never given are without access already.
        VirtualProtect(address, bytes, PAGE_NOACCESS, &before);
        return 0;
    }
    if (!VirtualAlloc(address, bytes, MEM_COMMIT, Protection(protection))) { errno = ENOMEM; return -1; }
    return VirtualProtect(address, bytes, Protection(protection), &before) ? 0 : -1;
}
int neo98_posix_madvise(void *address, size_t bytes, int advice)
{
    if (advice != 4 && advice != 8) return 0;
    // The pages go back to the system and read as zeros when touched again.
    auto *at = static_cast<unsigned char *>(address);
    auto *const end = at + bytes;
    while (at < end)
    {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery(at, &info, sizeof info)) break;
        auto *stop = static_cast<unsigned char *>(info.BaseAddress) + info.RegionSize;
        if (stop > end) stop = end;
        if (info.State == MEM_COMMIT && info.Type == MEM_PRIVATE && (info.Protect & 0xff) != PAGE_NOACCESS)
        {
            if (VirtualFree(at, size_t(stop - at), MEM_DECOMMIT))
                VirtualAlloc(at, size_t(stop - at), MEM_COMMIT, info.Protect & 0xff);
        }
        at = stop;
    }
    return 0;
}
// Serial devices: posix/termios.h.
int neo98_posix_tcgetattr(int, void *) { errno = ENOTTY; return -1; }
int neo98_posix_tcsetattr(int, int, const void *) { errno = ENOTTY; return -1; }
} // extern "C"
