// SPDX-License-Identifier: GPL-2.0-or-later
// Files of the POSIX layer of the Windows host (posix/neo98_posix.h).
//
// A path is UTF-8 with either slash. Every file is opened so that another
// handle may read, write, rename and remove it, as POSIX files are; a name
// that is removed or replaced while it is open goes at once where the file
// system can do that (NTFS), and when the last handle closes elsewhere.
// open, close, read, write, unlink, remove, rmdir, rename, chmod, access and
// fopen stand here under their own names: the linker takes them before the
// ones of the C runtime, for every object of the program.
#ifndef _WIN32
#error "posix_files.cpp belongs to the Windows host"
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/types.h>
#include <time.h>
#include <pthread_time.h>

extern "C"
{
int neo98_posix_error(unsigned long windows_error);
// posix_net.cpp
int neo98_net_close(int fd);
long long neo98_net_read(int fd, void *data, size_t bytes);
long long neo98_net_write(int fd, const void *data, size_t bytes);
int neo98_net_fcntl(int fd, int command, long long argument);
// posix_serial.cpp: a COM port of the PC or a named pipe as a serial device
int neo98_serial_path(const char *path);
int neo98_serial_open(const char *path);
int neo98_serial_close(int fd);
int neo98_serial_read(int fd, void *buffer, unsigned bytes);
int neo98_serial_write(int fd, const void *buffer, unsigned bytes);
}

namespace
{
constexpr int SocketBase = 0x10000;
// From here to the sockets: the serial devices of posix_serial.cpp.
constexpr int SerialBase = 0x8000;
constexpr unsigned long long EpochTicks = 116444736000000000ull;

struct Stat // struct neo98_stat of posix/sys/stat.h
{
    unsigned long long st_dev, st_ino;
    unsigned st_mode, st_nlink, st_uid, st_gid;
    unsigned long long st_rdev;
    long long st_size;
    timespec st_atim, st_mtim, st_ctim;
    long long st_blocks;
    unsigned st_blksize;
};
struct Entry // struct dirent of posix/dirent.h
{
    unsigned long long d_ino;
    unsigned char d_type;
    char d_name[1024];
};
struct StatVfs // struct statvfs of posix/sys/statvfs.h
{
    unsigned long long f_bsize, f_frsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_favail, f_fsid, f_flag, f_namemax;
};

std::wstring WideText(const char *text)
{
    if (!text || !*text) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (count <= 1) return {};
    std::wstring wide(size_t(count - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, wide.data(), count);
    return wide;
}
std::string NarrowText(const wchar_t *text, bool slashes = true)
{
    if (!text || !*text) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (count <= 1) return {};
    std::string narrow(size_t(count - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, narrow.data(), count, nullptr, nullptr);
    if (slashes)
        for (auto &c : narrow)
            if (c == '\\') c = '/';
    return narrow;
}
// The Windows path of a POSIX one. /dev/null is the NUL device and /tmp the
// folder of temporary files; a path too long for the plain form gets the
// prefix that lifts the limit.
std::wstring WidePath(const char *path)
{
    if (!path) return {};
    if (!strcmp(path, "/dev/null")) return L"NUL";
    std::wstring wide;
    if (!strncmp(path, "/tmp", 4) && (!path[4] || path[4] == '/'))
    {
        wchar_t folder[MAX_PATH + 2];
        const DWORD length = GetTempPathW(MAX_PATH + 1, folder);
        wide.assign(folder, length);
        while (!wide.empty() && wide.back() == L'\\') wide.pop_back();
        wide += WideText(path + 4);
    }
    else
        wide = WideText(path);
    for (auto &c : wide)
        if (c == L'/') c = L'\\';
    if (wide.size() >= 240 && wide.compare(0, 4, L"\\\\?\\"))
    {
        const DWORD need = GetFullPathNameW(wide.c_str(), 0, nullptr, nullptr);
        std::wstring full(need, L'\0');
        const DWORD got = need ? GetFullPathNameW(wide.c_str(), need, full.data(), nullptr) : 0;
        if (got && got < need)
        {
            full.resize(got);
            if (full.size() > 2 && full[1] == L':') wide = L"\\\\?\\" + full;
            else if (!full.compare(0, 2, L"\\\\")) wide = L"\\\\?\\UNC\\" + full.substr(2);
        }
    }
    return wide;
}
timespec Time(const FILETIME &time)
{
    unsigned long long ticks = (unsigned long long)time.dwHighDateTime << 32 | time.dwLowDateTime;
    timespec out{};
    if (ticks < EpochTicks) return out;
    ticks -= EpochTicks;
    out.tv_sec = time_t(ticks / 10000000);
    out.tv_nsec = long(ticks % 10000000) * 100;
    return out;
}
FILETIME FileTime(const timespec &time)
{
    const unsigned long long ticks = (unsigned long long)time.tv_sec * 10000000ull + (unsigned long long)time.tv_nsec / 100 + EpochTicks;
    return {DWORD(ticks), DWORD(ticks >> 32)};
}
HANDLE Handle(int fd)
{
    if (fd < 0 || fd >= SerialBase) return INVALID_HANDLE_VALUE;
    return reinterpret_cast<HANDLE>(_get_osfhandle(fd));
}
int Fail(DWORD error)
{
    errno = neo98_posix_error(error);
    return -1;
}
int Fail() { return Fail(GetLastError()); }

bool Fill(HANDLE file, Stat &out)
{
    memset(&out, 0, sizeof out);
    const DWORD type = GetFileType(file);
    out.st_nlink = 1;
    out.st_blksize = 4096;
    if (type == FILE_TYPE_CHAR) { out.st_mode = _S_IFCHR | 0666; return true; }
    if (type == FILE_TYPE_PIPE) { out.st_mode = _S_IFIFO | 0666; return true; }
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file, &info)) return false;
    out.st_dev = info.dwVolumeSerialNumber;
    out.st_ino = (unsigned long long)info.nFileIndexHigh << 32 | info.nFileIndexLow;
    out.st_nlink = info.nNumberOfLinks;
    out.st_size = (long long)((unsigned long long)info.nFileSizeHigh << 32 | info.nFileSizeLow);
    out.st_atim = Time(info.ftLastAccessTime);
    out.st_mtim = Time(info.ftLastWriteTime);
    out.st_ctim = Time(info.ftCreationTime);
    out.st_blocks = (out.st_size + 511) / 512;
    if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        out.st_mode = _S_IFDIR | 0755, out.st_size = 0;
    else
        out.st_mode = _S_IFREG | (info.dwFileAttributes & FILE_ATTRIBUTE_READONLY ? 0444 : 0644);
    return true;
}
int StatPath(const char *path, Stat *out, bool follow)
{
    if (!path || !out) { errno = EFAULT; return -1; }
    if (!*path) { errno = ENOENT; return -1; }
    const std::wstring wide = WidePath(path);
    const HANDLE file = CreateFileW(wide.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | (follow ? 0 : FILE_FLAG_OPEN_REPARSE_POINT), nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        // A file another program holds without sharing (the page file, a
        // locked database) still has its directory entry.
        const DWORD error = GetLastError();
        WIN32_FILE_ATTRIBUTE_DATA data;
        if ((error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED) &&
            GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &data))
        {
            memset(out, 0, sizeof *out);
            out->st_nlink = 1;
            out->st_blksize = 4096;
            out->st_size = (long long)((unsigned long long)data.nFileSizeHigh << 32 | data.nFileSizeLow);
            out->st_atim = Time(data.ftLastAccessTime);
            out->st_mtim = Time(data.ftLastWriteTime);
            out->st_ctim = Time(data.ftCreationTime);
            out->st_mode = data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? _S_IFDIR | 0755
                           : _S_IFREG | (data.dwFileAttributes & FILE_ATTRIBUTE_READONLY ? 0444 : 0644);
            return 0;
        }
        return Fail(error);
    }
    const bool okay = Fill(file, *out);
    const DWORD error = GetLastError();
    if (okay && !follow)
    {
        FILE_ATTRIBUTE_TAG_INFO tag{};
        if (GetFileInformationByHandleEx(file, FileAttributeTagInfo, &tag, sizeof tag) &&
            (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && tag.ReparseTag == IO_REPARSE_TAG_SYMLINK)
            out->st_mode = 0xA000 | 0777;
    }
    CloseHandle(file);
    return okay ? 0 : Fail(error);
}
// Removes the name at once, also of a read-only file and of one that is
// open elsewhere, where the file system has POSIX semantics for it.
bool RemoveNow(const std::wstring &wide, bool directory)
{
    const HANDLE file = CreateFileW(wide.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info;
    bool done = false;
    DWORD error = ERROR_ACCESS_DENIED;
    if (GetFileInformationByHandle(file, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == !directory)
    {
        struct { ULONG Flags; } disposition{0x1 | 0x2 | 0x10}; // delete, POSIX semantics, ignore read-only
        done = SetFileInformationByHandle(file, static_cast<FILE_INFO_BY_HANDLE_CLASS>(21), &disposition, sizeof disposition);
        error = GetLastError();
    }
    CloseHandle(file);
    SetLastError(error);
    return done;
}
} // namespace

extern "C"
{
int neo98_posix_error(unsigned long error)
{
    switch (error)
    {
    case ERROR_SUCCESS: return 0;
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_DRIVE: case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME: case ERROR_INVALID_NAME: case ERROR_BAD_PATHNAME: case ERROR_MOD_NOT_FOUND:
    case ERROR_PROC_NOT_FOUND: case ERROR_NO_MORE_FILES: return ENOENT;
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: case ERROR_WRITE_PROTECT:
    case ERROR_CURRENT_DIRECTORY: case ERROR_CANNOT_MAKE: case ERROR_NETWORK_ACCESS_DENIED: case ERROR_PRIVILEGE_NOT_HELD:
    case ERROR_DELETE_PENDING: return EACCES;
    case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: return EEXIST;
    case ERROR_DIR_NOT_EMPTY: return ENOTEMPTY;
    case ERROR_DIRECTORY: return ENOTDIR;
    case ERROR_NOT_SAME_DEVICE: return EXDEV;
    case ERROR_TOO_MANY_OPEN_FILES: return EMFILE;
    case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: case ERROR_COMMITMENT_LIMIT: return ENOMEM;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return ENOSPC;
    case ERROR_INVALID_HANDLE: return EBADF;
    case ERROR_FILENAME_EXCED_RANGE: return ENAMETOOLONG;
    case ERROR_BROKEN_PIPE: case ERROR_NO_DATA: case ERROR_PIPE_NOT_CONNECTED: return EPIPE;
    case ERROR_BUSY: case ERROR_PIPE_BUSY: return EBUSY;
    case ERROR_NOT_READY: case ERROR_DEV_NOT_EXIST: return ENXIO;
    case ERROR_NOT_SUPPORTED: case ERROR_INVALID_FUNCTION: case ERROR_CALL_NOT_IMPLEMENTED: return ENOSYS;
    case ERROR_NEGATIVE_SEEK: case ERROR_SEEK_ON_DEVICE: return ESPIPE;
    case ERROR_OPERATION_ABORTED: return EINTR;
    case ERROR_WAIT_NO_CHILDREN: case ERROR_CHILD_NOT_COMPLETE: return ECHILD;
    case ERROR_BAD_EXE_FORMAT: return ENOEXEC;
    case ERROR_IO_DEVICE: case ERROR_CRC: case ERROR_READ_FAULT: case ERROR_WRITE_FAULT: case ERROR_GEN_FAILURE: return EIO;
    default: return EINVAL;
    }
}

int open(const char *path, int flags, ...)
{
    int mode = 0666;
    if (flags & _O_CREAT)
    {
        va_list arguments;
        va_start(arguments, flags);
        mode = va_arg(arguments, int);
        va_end(arguments);
    }
    if (!path || !*path) { errno = ENOENT; return -1; }
    // COM3 is no file in any folder: Windows keeps the name for the port.
    if ((flags & _O_RDWR) && neo98_serial_path(path)) return neo98_serial_open(path);
    const std::wstring wide = WidePath(path);
    const bool writes = flags & (_O_WRONLY | _O_RDWR | _O_APPEND);
    const DWORD access = flags & _O_RDWR ? GENERIC_READ | GENERIC_WRITE : flags & _O_WRONLY ? GENERIC_WRITE | FILE_READ_ATTRIBUTES : GENERIC_READ;
    const DWORD creation = flags & _O_CREAT ? (flags & _O_EXCL ? CREATE_NEW : OPEN_ALWAYS) : OPEN_EXISTING;
    const DWORD attributes = (flags & _O_CREAT) && !(mode & 0200) ? FILE_ATTRIBUTE_READONLY : FILE_ATTRIBUTE_NORMAL;
    HANDLE file = CreateFileW(wide.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, creation,
                              attributes | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        const DWORD error = GetLastError();
        if (error == ERROR_ACCESS_DENIED && writes)
        {
            const DWORD found = GetFileAttributesW(wide.c_str());
            if (found != INVALID_FILE_ATTRIBUTES && (found & FILE_ATTRIBUTE_DIRECTORY)) { errno = EISDIR; return -1; }
        }
        return Fail(error);
    }
    if ((flags & _O_TRUNC) && writes && GetFileType(file) == FILE_TYPE_DISK)
    {
        FILE_END_OF_FILE_INFO end{};
        if (!SetFileInformationByHandle(file, FileEndOfFileInfo, &end, sizeof end))
        {
            const DWORD error = GetLastError();
            CloseHandle(file);
            return Fail(error);
        }
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(file), (flags & (_O_APPEND | _O_RDONLY)) | _O_BINARY | _O_NOINHERIT);
    if (fd < 0)
    {
        CloseHandle(file);
        errno = EMFILE;
    }
    return fd;
}
int close(int fd)
{
    if (fd >= SocketBase) return neo98_net_close(fd);
    if (fd >= SerialBase) return neo98_serial_close(fd);
    if (fd < 0) { errno = EBADF; return -1; }
    return _close(fd);
}
int read(int fd, void *buffer, unsigned bytes)
{
    if (fd >= SocketBase) return (int)neo98_net_read(fd, buffer, bytes);
    if (fd >= SerialBase) return neo98_serial_read(fd, buffer, bytes);
    if (fd < 0) { errno = EBADF; return -1; }
    return _read(fd, buffer, bytes);
}
int write(int fd, const void *buffer, unsigned bytes)
{
    if (fd >= SocketBase) return (int)neo98_net_write(fd, buffer, bytes);
    if (fd >= SerialBase) return neo98_serial_write(fd, buffer, bytes);
    if (fd < 0) { errno = EBADF; return -1; }
    return _write(fd, buffer, bytes);
}
int unlink(const char *path)
{
    if (!path || !*path) { errno = ENOENT; return -1; }
    const std::wstring wide = WidePath(path);
    if (RemoveNow(wide, false)) return 0;
    const DWORD attributes = GetFileAttributesW(wide.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return Fail();
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) { errno = EPERM; return -1; }
    if (DeleteFileW(wide.c_str())) return 0;
    if (GetLastError() == ERROR_ACCESS_DENIED && (attributes & FILE_ATTRIBUTE_READONLY))
    {
        SetFileAttributesW(wide.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
        if (DeleteFileW(wide.c_str())) return 0;
        const DWORD error = GetLastError();
        SetFileAttributesW(wide.c_str(), attributes);
        return Fail(error);
    }
    return Fail();
}
int rmdir(const char *path)
{
    if (!path || !*path) { errno = ENOENT; return -1; }
    const std::wstring wide = WidePath(path);
    if (RemoveDirectoryW(wide.c_str())) return 0;
    const DWORD error = GetLastError();
    if (error == ERROR_DIRECTORY) { errno = ENOTDIR; return -1; }
    if (error == ERROR_ACCESS_DENIED)
    {
        const DWORD attributes = GetFileAttributesW(wide.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY))
        {
            SetFileAttributesW(wide.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
            if (RemoveDirectoryW(wide.c_str())) return 0;
            const DWORD again = GetLastError();
            SetFileAttributesW(wide.c_str(), attributes);
            return Fail(again);
        }
    }
    return Fail(error);
}
int remove(const char *path)
{
    if (!path || !*path) { errno = ENOENT; return -1; }
    const DWORD attributes = GetFileAttributesW(WidePath(path).c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return Fail();
    return attributes & FILE_ATTRIBUTE_DIRECTORY ? rmdir(path) : unlink(path);
}
int rename(const char *from, const char *to)
{
    if (!from || !to || !*from || !*to) { errno = ENOENT; return -1; }
    const std::wstring source = WidePath(from), target = WidePath(to);
    if (MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) return 0;
    DWORD error = GetLastError();
    if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION && error != ERROR_ALREADY_EXISTS) return Fail(error);
    // The target is read-only, open elsewhere or an empty directory: the
    // rename by handle replaces all three.
    const HANDLE file = CreateFileW(source.c_str(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return Fail(error);
    DWORD need = GetFullPathNameW(target.c_str(), 0, nullptr, nullptr);
    std::wstring full(need, L'\0');
    need = GetFullPathNameW(target.c_str(), need, full.data(), nullptr);
    full.resize(need);
    if (full.compare(0, 4, L"\\\\?\\"))
        full = (full.compare(0, 2, L"\\\\") ? L"\\\\?\\" + full : L"\\\\?\\UNC\\" + full.substr(2));
    const size_t bytes = offsetof(FILE_RENAME_INFO, FileName) + (full.size() + 1) * sizeof(wchar_t);
    auto *info = static_cast<FILE_RENAME_INFO *>(calloc(1, bytes));
    bool done = false;
    if (info)
    {
        *reinterpret_cast<DWORD *>(info) = 0x1 | 0x2 | 0x40; // replace, POSIX semantics, ignore read-only
        info->FileNameLength = DWORD(full.size() * sizeof(wchar_t));
        memcpy(info->FileName, full.c_str(), (full.size() + 1) * sizeof(wchar_t));
        done = SetFileInformationByHandle(file, static_cast<FILE_INFO_BY_HANDLE_CLASS>(22), info, DWORD(bytes));
        if (!done) error = GetLastError();
        free(info);
    }
    CloseHandle(file);
    return done ? 0 : Fail(error);
}
int chmod(const char *path, int mode)
{
    if (!path || !*path) { errno = ENOENT; return -1; }
    const std::wstring wide = WidePath(path);
    const DWORD attributes = GetFileAttributesW(wide.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return Fail();
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) return 0;
    const DWORD wanted = mode & 0200 ? attributes & ~FILE_ATTRIBUTE_READONLY : attributes | FILE_ATTRIBUTE_READONLY;
    if (wanted != attributes && !SetFileAttributesW(wide.c_str(), wanted ? wanted : FILE_ATTRIBUTE_NORMAL)) return Fail();
    return 0;
}
int neo98_posix_chmod(const char *path, int mode) { return chmod(path, mode); }
int neo98_posix_fchmod(int fd, int mode)
{
    const HANDLE file = Handle(fd);
    FILE_BASIC_INFO info;
    if (file == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    if (!GetFileInformationByHandleEx(file, FileBasicInfo, &info, sizeof info)) return Fail();
    if (info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) return 0;
    const DWORD wanted = mode & 0200 ? info.FileAttributes & ~FILE_ATTRIBUTE_READONLY : info.FileAttributes | FILE_ATTRIBUTE_READONLY;
    if (wanted == info.FileAttributes) return 0;
    FILE_BASIC_INFO change{};
    change.FileAttributes = wanted ? wanted : FILE_ATTRIBUTE_NORMAL;
    // A handle opened for reading only may not write attributes: by name then.
    if (SetFileInformationByHandle(file, FileBasicInfo, &change, sizeof change)) return 0;
    wchar_t name[32768];
    const DWORD length = GetFinalPathNameByHandleW(file, name, 32767, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (length && length < 32767 && SetFileAttributesW(name, change.FileAttributes)) return 0;
    return Fail();
}
int access(const char *path, int mode)
{
    if (!path || !*path) { errno = ENOENT; return -1; }
    const DWORD attributes = GetFileAttributesW(WidePath(path).c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return Fail();
    if ((mode & 2) && (attributes & FILE_ATTRIBUTE_READONLY) && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) { errno = EACCES; return -1; }
    return 0;
}
FILE *fopen(const char *path, const char *mode)
{
    if (!path || !mode) { errno = EINVAL; return nullptr; }
    int flags = 0;
    char plain[8];
    unsigned used = 0;
    const bool plus = strchr(mode, '+') != nullptr;
    switch (*mode)
    {
    case 'r': flags = plus ? _O_RDWR : _O_RDONLY; break;
    case 'w': flags = (plus ? _O_RDWR : _O_WRONLY) | _O_CREAT | _O_TRUNC; break;
    case 'a': flags = (plus ? _O_RDWR : _O_WRONLY) | _O_CREAT | _O_APPEND; break;
    default: errno = EINVAL; return nullptr;
    }
    if (strchr(mode, 'x')) flags |= _O_EXCL;
    plain[used++] = *mode;
    if (plus) plain[used++] = '+';
    plain[used++] = 'b';
    plain[used] = 0;
    const int fd = open(path, flags, 0666);
    if (fd < 0) return nullptr;
    FILE *stream = _fdopen(fd, plain);
    if (!stream)
    {
        const int error = errno;
        _close(fd);
        errno = error;
    }
    return stream;
}

int neo98_stat(const char *path, Stat *out) { return StatPath(path, out, true); }
int neo98_lstat(const char *path, Stat *out) { return StatPath(path, out, false); }
int neo98_fstat(int fd, Stat *out)
{
    if (!out) { errno = EFAULT; return -1; }
    if (fd >= SocketBase)
    {
        memset(out, 0, sizeof *out);
        out->st_mode = 0xC000 | 0666;
        out->st_nlink = 1;
        return 0;
    }
    const HANDLE file = Handle(fd);
    if (file == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    return Fill(file, *out) ? 0 : Fail();
}
int neo98_posix_mkdir(const char *path, int)
{
    if (!path || !*path) { errno = ENOENT; return -1; }
    const std::wstring wide = WidePath(path);
    if (CreateDirectoryW(wide.c_str(), nullptr)) return 0;
    // The root of a drive answers "access denied"; POSIX says of every
    // directory that is there that it exists (mkdir -p goes on then).
    const DWORD error = GetLastError(), found = GetFileAttributesW(wide.c_str());
    if (error == ERROR_ACCESS_DENIED && found != INVALID_FILE_ATTRIBUTES && (found & FILE_ATTRIBUTE_DIRECTORY)) { errno = EEXIST; return -1; }
    SetLastError(error);
    return Fail();
}
long long neo98_posix_pread(int fd, void *buffer, size_t bytes, long long offset)
{
    const HANDLE file = Handle(fd);
    if (file == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    if (offset < 0) { errno = EINVAL; return -1; }
    LARGE_INTEGER zero{}, before{};
    const bool seekable = SetFilePointerEx(file, zero, &before, FILE_CURRENT);
    long long total = 0;
    while (bytes)
    {
        OVERLAPPED at{};
        at.Offset = DWORD(offset + total);
        at.OffsetHigh = DWORD((unsigned long long)(offset + total) >> 32);
        const DWORD part = bytes > 0x40000000 ? 0x40000000 : DWORD(bytes);
        DWORD got = 0;
        if (!ReadFile(file, static_cast<char *>(buffer) + total, part, &got, &at))
        {
            const DWORD error = GetLastError();
            if (error == ERROR_HANDLE_EOF) break;
            if (seekable) SetFilePointerEx(file, before, nullptr, FILE_BEGIN);
            if (total) return total;
            return Fail(error);
        }
        total += got;
        bytes -= got;
        if (got < part) break;
    }
    if (seekable) SetFilePointerEx(file, before, nullptr, FILE_BEGIN);
    return total;
}
long long neo98_posix_pwrite(int fd, const void *buffer, size_t bytes, long long offset)
{
    const HANDLE file = Handle(fd);
    if (file == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    if (offset < 0) { errno = EINVAL; return -1; }
    LARGE_INTEGER zero{}, before{};
    const bool seekable = SetFilePointerEx(file, zero, &before, FILE_CURRENT);
    long long total = 0;
    while (bytes)
    {
        OVERLAPPED at{};
        at.Offset = DWORD(offset + total);
        at.OffsetHigh = DWORD((unsigned long long)(offset + total) >> 32);
        const DWORD part = bytes > 0x40000000 ? 0x40000000 : DWORD(bytes);
        DWORD put = 0;
        if (!WriteFile(file, static_cast<const char *>(buffer) + total, part, &put, &at))
        {
            const DWORD error = GetLastError();
            if (seekable) SetFilePointerEx(file, before, nullptr, FILE_BEGIN);
            if (total) return total;
            return Fail(error);
        }
        total += put;
        bytes -= put;
        if (put < part) break;
    }
    if (seekable) SetFilePointerEx(file, before, nullptr, FILE_BEGIN);
    return total;
}
int neo98_posix_ftruncate(int fd, long long size)
{
    const HANDLE file = Handle(fd);
    if (file == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    if (size < 0) { errno = EINVAL; return -1; }
    FILE_END_OF_FILE_INFO end;
    end.EndOfFile.QuadPart = size;
    return SetFileInformationByHandle(file, FileEndOfFileInfo, &end, sizeof end) ? 0 : Fail();
}
int neo98_posix_truncate(const char *path, long long size)
{
    if (!path || !*path) { errno = ENOENT; return -1; }
    if (size < 0) { errno = EINVAL; return -1; }
    const HANDLE file = CreateFileW(WidePath(path).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return Fail();
    FILE_END_OF_FILE_INFO end;
    end.EndOfFile.QuadPart = size;
    const bool done = SetFileInformationByHandle(file, FileEndOfFileInfo, &end, sizeof end);
    const DWORD error = GetLastError();
    CloseHandle(file);
    return done ? 0 : Fail(error);
}
int neo98_posix_fsync(int fd)
{
    const HANDLE file = Handle(fd);
    if (file == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    if (FlushFileBuffers(file)) return 0;
    // Nothing to flush on a handle that cannot write.
    const DWORD error = GetLastError();
    return error == ERROR_ACCESS_DENIED || error == ERROR_INVALID_FUNCTION ? 0 : Fail(error);
}
static int SetTimes(HANDLE file, const timespec times[2])
{
    FILETIME now, access, write;
    GetSystemTimeAsFileTime(&now);
    const FILETIME *set_access = &now, *set_write = &now;
    if (times)
    {
        if (times[0].tv_nsec == -2l) set_access = nullptr;
        else if (times[0].tv_nsec != -1l) access = FileTime(times[0]), set_access = &access;
        if (times[1].tv_nsec == -2l) set_write = nullptr;
        else if (times[1].tv_nsec != -1l) write = FileTime(times[1]), set_write = &write;
    }
    return SetFileTime(file, nullptr, set_access, set_write) ? 0 : Fail();
}
int neo98_posix_utimens(const char *path, const timespec times[2])
{
    if (!path || !*path) { errno = ENOENT; return -1; }
    const HANDLE file = CreateFileW(WidePath(path).c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) return Fail();
    const int result = SetTimes(file, times);
    const int error = errno;
    CloseHandle(file);
    errno = error;
    return result;
}
int neo98_posix_futimens(int fd, const timespec times[2])
{
    const HANDLE file = Handle(fd);
    if (file == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    return SetTimes(file, times);
}
char *neo98_posix_realpath(const char *path, char *resolved);
long long neo98_posix_readlink(const char *path, char *buffer, size_t bytes)
{
    if (!path || !buffer) { errno = EFAULT; return -1; }
    // The program itself, as Linux names it.
    if (!strcmp(path, "/proc/self/exe"))
    {
        wchar_t name[32768];
        const DWORD length = GetModuleFileNameW(nullptr, name, 32767);
        if (!length || length >= 32767) return Fail();
        const std::string text = NarrowText(name);
        const size_t count = text.size() < bytes ? text.size() : bytes;
        memcpy(buffer, text.data(), count);
        return (long long)count;
    }
    // The program of another process, /proc/<id>/exe, as realpath names its
    // file: a second start compares it with its own (tools/linux_session.h).
    if (!strncmp(path, "/proc/", 6))
    {
        char *end = nullptr;
        const unsigned long id = strtoul(path + 6, &end, 10);
        if (end == path + 6 || strcmp(end, "/exe")) { errno = ENOENT; return -1; }
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
        if (!process) return Fail();
        wchar_t name[32768];
        DWORD length = 32767;
        const BOOL found = QueryFullProcessImageNameW(process, 0, name, &length);
        const DWORD error = GetLastError();
        CloseHandle(process);
        if (!found) return Fail(error);
        char resolved[4096];
        if (!neo98_posix_realpath(NarrowText(name).c_str(), resolved)) return -1;
        const size_t count = strlen(resolved) < bytes ? strlen(resolved) : bytes;
        memcpy(buffer, resolved, count);
        return (long long)count;
    }
    const std::wstring wide = WidePath(path);
    const DWORD attributes = GetFileAttributesW(wide.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return Fail();
    if (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) { errno = EINVAL; return -1; }
    const HANDLE file = CreateFileW(wide.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) return Fail();
    wchar_t name[32768];
    const DWORD length = GetFinalPathNameByHandleW(file, name, 32767, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    const DWORD error = GetLastError();
    CloseHandle(file);
    if (!length || length >= 32767) return Fail(error);
    const wchar_t *start = name;
    if (!wcsncmp(start, L"\\\\?\\UNC\\", 8)) start += 6, const_cast<wchar_t *>(start)[0] = L'\\';
    else if (!wcsncmp(start, L"\\\\?\\", 4)) start += 4;
    const std::string text = NarrowText(start);
    const size_t count = text.size() < bytes ? text.size() : bytes;
    memcpy(buffer, text.data(), count);
    return (long long)count;
}
int neo98_posix_symlink(const char *target, const char *path)
{
    if (!target || !path) { errno = EFAULT; return -1; }
    const std::wstring wide_target = WidePath(target), wide = WidePath(path);
    const DWORD attributes = GetFileAttributesW(wide_target.c_str());
    const DWORD directory = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) ? 0x1 : 0;
    // 0x2: without elevation where Windows has the developer mode on.
    if (CreateSymbolicLinkW(wide.c_str(), wide_target.c_str(), directory | 0x2)) return 0;
    return Fail();
}
int neo98_posix_link(const char *from, const char *to)
{
    if (!from || !to) { errno = EFAULT; return -1; }
    return CreateHardLinkW(WidePath(to).c_str(), WidePath(from).c_str(), nullptr) ? 0 : Fail();
}
char *neo98_posix_realpath(const char *path, char *resolved)
{
    if (!path) { errno = EINVAL; return nullptr; }
    if (!*path) { errno = ENOENT; return nullptr; }
    const HANDLE file = CreateFileW(WidePath(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) { Fail(); return nullptr; }
    wchar_t name[32768];
    const DWORD length = GetFinalPathNameByHandleW(file, name, 32767, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    const DWORD error = GetLastError();
    CloseHandle(file);
    if (!length || length >= 32767) { Fail(error); return nullptr; }
    wchar_t *start = name;
    if (!wcsncmp(start, L"\\\\?\\UNC\\", 8)) start += 6, start[0] = L'\\';
    else if (!wcsncmp(start, L"\\\\?\\", 4)) start += 4;
    const std::string text = NarrowText(start);
    if (text.size() >= 4096) { errno = ENAMETOOLONG; return nullptr; }
    if (!resolved && !(resolved = static_cast<char *>(malloc(4096)))) { errno = ENOMEM; return nullptr; }
    memcpy(resolved, text.c_str(), text.size() + 1);
    return resolved;
}
int neo98_posix_statvfs(const char *path, StatVfs *out)
{
    if (!path || !out) { errno = EFAULT; return -1; }
    std::wstring wide = WidePath(path);
    ULARGE_INTEGER available, total, free_bytes;
    if (!GetDiskFreeSpaceExW(wide.c_str(), &available, &total, &free_bytes))
    {
        // A file: the volume of its folder.
        const auto slash = wide.find_last_of(L'\\');
        if (slash == std::wstring::npos) return Fail();
        wide.resize(slash + 1);
        if (!GetDiskFreeSpaceExW(wide.c_str(), &available, &total, &free_bytes)) return Fail();
    }
    memset(out, 0, sizeof *out);
    out->f_bsize = out->f_frsize = 4096;
    out->f_blocks = total.QuadPart / 4096;
    out->f_bfree = free_bytes.QuadPart / 4096;
    out->f_bavail = available.QuadPart / 4096;
    out->f_namemax = 255;
    return 0;
}
int neo98_posix_flock(int fd, int operation)
{
    const HANDLE file = Handle(fd);
    if (file == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    // One byte far behind any content: a lock of Windows keeps others from
    // reading and writing the bytes it covers, and a lock file has text.
    OVERLAPPED at{};
    at.Offset = 0xfffffffe;
    at.OffsetHigh = 0x7fffffff;
    if (operation & 8) // LOCK_UN
        return UnlockFileEx(file, 0, 1, 0, &at) || GetLastError() == ERROR_NOT_LOCKED ? 0 : Fail();
    const DWORD flags = (operation & 2 ? LOCKFILE_EXCLUSIVE_LOCK : 0) | (operation & 4 ? LOCKFILE_FAIL_IMMEDIATELY : 0);
    // flock converts the lock a descriptor holds; Windows would add a second
    // one to it, and refuse an exclusive one over the holder's own shared one.
    while (UnlockFileEx(file, 0, 1, 0, &at)) {}
    if (LockFileEx(file, flags, 0, 1, 0, &at)) return 0;
    const DWORD error = GetLastError();
    if (error == ERROR_LOCK_VIOLATION || error == ERROR_IO_PENDING) { errno = EWOULDBLOCK; return -1; }
    return Fail(error);
}
int neo98_posix_fcntl(int fd, int command, long long argument)
{
    if (fd >= SocketBase) return neo98_net_fcntl(fd, command, argument);
    if (Handle(fd) == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    switch (command)
    {
    case 1: case 2: case 4: return 0; // F_GETFD, F_SETFD, F_SETFL: handles are not inherited and files do not block
    case 3: return 0;                 // F_GETFL
    default: errno = EINVAL; return -1;
    }
}
int neo98_posix_pipe(int fds[2]) { return _pipe(fds, 65536, _O_BINARY | _O_NOINHERIT); }

struct neo98_posix_dir
{
    HANDLE find = INVALID_HANDLE_VALUE;
    WIN32_FIND_DATAW data{};
    bool pending = false, ended = false;
    std::wstring pattern;
    Entry entry{};
};
neo98_posix_dir *neo98_posix_opendir(const char *path)
{
    if (!path || !*path) { errno = ENOENT; return nullptr; }
    std::wstring wide = WidePath(path);
    const DWORD attributes = GetFileAttributesW(wide.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) { Fail(); return nullptr; }
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) { errno = ENOTDIR; return nullptr; }
    if (wide.back() != L'\\') wide += L'\\';
    wide += L'*';
    auto *directory = new (std::nothrow) neo98_posix_dir;
    if (!directory) { errno = ENOMEM; return nullptr; }
    directory->pattern = wide;
    directory->find = FindFirstFileExW(wide.c_str(), FindExInfoBasic, &directory->data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (directory->find == INVALID_HANDLE_VALUE)
    {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_NO_MORE_FILES)
        {
            delete directory;
            Fail(error);
            return nullptr;
        }
        directory->ended = true;
    }
    else
        directory->pending = true;
    return directory;
}
Entry *neo98_posix_readdir(neo98_posix_dir *directory)
{
    if (!directory) { errno = EBADF; return nullptr; }
    for (;;)
    {
        if (directory->ended) return nullptr;
        if (!directory->pending && !FindNextFileW(directory->find, &directory->data))
        {
            directory->ended = true;
            return nullptr;
        }
        directory->pending = false;
        const int count = WideCharToMultiByte(CP_UTF8, 0, directory->data.cFileName, -1, directory->entry.d_name,
                                              sizeof directory->entry.d_name, nullptr, nullptr);
        if (count <= 0) continue;
        const DWORD attributes = directory->data.dwFileAttributes;
        directory->entry.d_ino = 1;
        directory->entry.d_type = (attributes & FILE_ATTRIBUTE_REPARSE_POINT) && directory->data.dwReserved0 == IO_REPARSE_TAG_SYMLINK ? 10
                                  : attributes & FILE_ATTRIBUTE_DIRECTORY ? 4 : 8;
        return &directory->entry;
    }
}
int neo98_posix_closedir(neo98_posix_dir *directory)
{
    if (!directory) { errno = EBADF; return -1; }
    if (directory->find != INVALID_HANDLE_VALUE) FindClose(directory->find);
    delete directory;
    return 0;
}
void neo98_posix_rewinddir(neo98_posix_dir *directory)
{
    if (!directory) return;
    if (directory->find != INVALID_HANDLE_VALUE) FindClose(directory->find);
    directory->find = FindFirstFileExW(directory->pattern.c_str(), FindExInfoBasic, &directory->data, FindExSearchNameMatch, nullptr,
                                       FIND_FIRST_EX_LARGE_FETCH);
    directory->pending = directory->find != INVALID_HANDLE_VALUE;
    directory->ended = !directory->pending;
}
} // extern "C"
