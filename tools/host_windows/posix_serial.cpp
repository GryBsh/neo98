// SPDX-License-Identifier: GPL-2.0-or-later
// Serial devices of the POSIX layer of the Windows host: what open, read,
// write, poll, tcsetattr and ioctl of tools/host_comm.h reach when the
// endpoint of a COM port of Windows 98 is a device of the PC.
//
//   COM3, \\.\COM12       a COM port of the PC, with its line format, its
//                         modem lines and its break
//   \\.\pipe\NAME         a named pipe another program serves (a virtual
//                         machine, an emulator of a device): bytes only, as a
//                         pty on the other systems
//
// A descriptor of them never blocks, as host_comm.h opens a device
// (O_NONBLOCK). Windows has no such handle: each descriptor keeps one read
// and one write under way and answers EAGAIN while they are. What a write
// took is on its way, as what the line discipline of a POSIX system took.
#ifndef _WIN32
#error "posix_serial.cpp belongs to the Windows host"
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <errno.h>
#include <string.h>
#include <algorithm>
#include <mutex>
#include <string>

extern "C" int neo98_posix_error(unsigned long windows_error);

namespace
{
// Above the descriptors of the C runtime, below the sockets (posix_net.cpp).
constexpr int SerialBase = 0x8000, SerialCount = 64;
// posix/termios.h
struct Termios
{
    unsigned c_iflag, c_oflag, c_cflag, c_lflag;
    unsigned char c_cc[32];
    unsigned c_ispeed, c_ospeed;
};
constexpr unsigned Csize = 0x0030, Cs5 = 0x0000, Cs6 = 0x0010, Cs7 = 0x0020, Cs8 = 0x0030, Cstopb = 0x0040, Cread = 0x0080,
                   Parenb = 0x0100, Parodd = 0x0200, Clocal = 0x0800, Crtscts = 0x80000000u;
constexpr unsigned long Tiocmget = 0x5415, Tiocmbis = 0x5416, Tiocmbic = 0x5417, Tiocmset = 0x5418, Tiocsbrk = 0x5427,
                        Tioccbrk = 0x5428;
constexpr int TiocmDtr = 0x002, TiocmRts = 0x004, TiocmCts = 0x020, TiocmCd = 0x040, TiocmRi = 0x080, TiocmDsr = 0x100;
// The line format in numbers: neo98_posix_serial_format below.
struct Format
{
    unsigned baud, data_bits;
    unsigned parity;    // 0 none, 1 odd, 2 even, as the DCB of Windows numbers them
    unsigned stop_bits; // 0 one, 1 one and a half, 2 two
    unsigned cts_flow;
};

struct Line
{
    HANDLE handle = INVALID_HANDLE_VALUE;
    bool port = false; // a COM port; a pipe has no format and no lines
    bool dtr = false, rts = false, failed = false;
    OVERLAPPED reading{}, writing{};
    bool read_pending = false, write_pending = false;
    unsigned char in[4096], out[1024];
    DWORD in_count = 0, in_taken = 0;
};
std::mutex lock;
Line *lines[SerialCount];

Line *Find(int fd)
{
    if (fd < SerialBase || fd >= SerialBase + SerialCount) return nullptr;
    return lines[fd - SerialBase];
}
int Missing()
{
    errno = EBADF;
    return -1;
}
// The far end went away: the cable was pulled.
int Broken(Line &line)
{
    line.failed = true;
    errno = EIO;
    return -1;
}
// The name Windows opens, and whether it is a COM port.
bool Parse(const char *path, std::wstring &device, bool &port)
{
    if (!path) return false;
    std::string name = path;
    std::replace(name.begin(), name.end(), '/', '\\');
    const bool prefixed = name.compare(0, 4, "\\\\.\\") == 0;
    const std::string rest = prefixed ? name.substr(4) : name;
    if (rest.size() >= 4 && !_strnicmp(rest.c_str(), "COM", 3))
    {
        size_t end = 3;
        while (end < rest.size() && rest[end] >= '0' && rest[end] <= '9') ++end;
        if (end == 3 || end > 6 || (end != rest.size() && !(end + 1 == rest.size() && rest[end] == ':'))) return false;
        device = L"\\\\.\\COM" + std::wstring(rest.begin() + 3, rest.begin() + end);
        port = true;
        return true;
    }
    if (prefixed && rest.size() > 5 && !_strnicmp(rest.c_str(), "pipe\\", 5))
    {
        const int count = MultiByteToWideChar(CP_UTF8, 0, name.c_str(), int(name.size()), nullptr, 0);
        if (count <= 0) return false;
        device.assign(size_t(count), 0);
        MultiByteToWideChar(CP_UTF8, 0, name.c_str(), int(name.size()), device.data(), count);
        port = false;
        return true;
    }
    return false;
}
// Sees to it that the line has bytes for a reader or a read under way.
// True with bytes to take.
bool Fill(Line &line)
{
    for (int pass = 0; pass < 2 && !line.failed; ++pass)
    {
        if (line.in_taken < line.in_count) return true;
        DWORD got = 0;
        if (!line.read_pending)
        {
            line.in_count = line.in_taken = 0;
            ResetEvent(line.reading.hEvent);
            if (ReadFile(line.handle, line.in, sizeof line.in, &got, &line.reading))
            {
                line.in_count = got;
                continue;
            }
            if (GetLastError() != ERROR_IO_PENDING)
            {
                line.failed = true;
                return false;
            }
            line.read_pending = true;
        }
        if (GetOverlappedResult(line.handle, &line.reading, &got, FALSE))
        {
            line.read_pending = false;
            line.in_count = got;
            line.in_taken = 0;
            continue;
        }
        if (GetLastError() != ERROR_IO_INCOMPLETE)
        {
            line.read_pending = false;
            line.failed = true;
        }
        return false;
    }
    return line.in_taken < line.in_count;
}
// True when the line takes a write now.
bool Writable(Line &line)
{
    if (line.failed) return false;
    if (!line.write_pending) return true;
    DWORD done = 0;
    if (GetOverlappedResult(line.handle, &line.writing, &done, FALSE))
    {
        line.write_pending = false;
        return true;
    }
    if (GetLastError() != ERROR_IO_INCOMPLETE)
    {
        line.write_pending = false;
        line.failed = true;
    }
    return false;
}
bool Apply(Line &line, const Format &format)
{
    DCB dcb{};
    dcb.DCBlength = sizeof dcb;
    if (!GetCommState(line.handle, &dcb)) return false;
    dcb.BaudRate = format.baud;
    dcb.ByteSize = BYTE(format.data_bits);
    dcb.fBinary = TRUE;
    dcb.fParity = format.parity != 0;
    dcb.Parity = BYTE(format.parity);
    dcb.StopBits = BYTE(format.stop_bits);
    dcb.fOutxCtsFlow = format.cts_flow != 0;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fOutX = dcb.fInX = FALSE;
    dcb.fNull = FALSE;
    dcb.fErrorChar = FALSE;
    // An error on the line does not stop the port until someone asks about it.
    dcb.fAbortOnError = FALSE;
    // SetCommState puts the lines where the DCB has them.
    dcb.fDtrControl = line.dtr ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
    dcb.fRtsControl = format.cts_flow ? RTS_CONTROL_HANDSHAKE : line.rts ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;
    return SetCommState(line.handle, &dcb);
}
} // namespace

extern "C"
{
// What a termios of posix/termios.h asks of the line, in numbers. 0, or -1
// for settings no COM port has.
int neo98_posix_serial_format(const void *settings, void *out)
{
    const auto &asked = *static_cast<const Termios *>(settings);
    auto &format = *static_cast<Format *>(out);
    format.baud = asked.c_ospeed ? asked.c_ospeed : asked.c_ispeed;
    switch (asked.c_cflag & Csize)
    {
    case Cs5: format.data_bits = 5; break;
    case Cs6: format.data_bits = 6; break;
    case Cs7: format.data_bits = 7; break;
    default: format.data_bits = 8;
    }
    format.parity = !(asked.c_cflag & Parenb) ? NOPARITY : asked.c_cflag & Parodd ? ODDPARITY : EVENPARITY;
    // Two stop bits after five data bits are one and a half on a UART.
    format.stop_bits = !(asked.c_cflag & Cstopb) ? ONESTOPBIT : format.data_bits == 5 ? ONE5STOPBITS : TWOSTOPBITS;
    format.cts_flow = (asked.c_cflag & Crtscts) != 0;
    return format.baud ? 0 : -1;
}
int neo98_serial_path(const char *path)
{
    std::wstring device;
    bool port = false;
    return Parse(path, device, port);
}
int neo98_serial_open(const char *path)
{
    std::wstring device;
    bool port = false;
    if (!Parse(path, device, port)) { errno = ENOENT; return -1; }
    const HANDLE handle = CreateFileW(device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        errno = neo98_posix_error(GetLastError());
        return -1;
    }
    if (port)
    {
        // A read ends with the bytes that are there, or with the first one
        // that comes: it is never left half full.
        COMMTIMEOUTS timeouts{MAXDWORD, MAXDWORD, MAXDWORD - 1, 0, 0};
        DCB dcb{};
        dcb.DCBlength = sizeof dcb;
        if (!GetCommState(handle, &dcb) || !SetCommTimeouts(handle, &timeouts))
        {
            CloseHandle(handle);
            errno = ENOTTY;
            return -1;
        }
        SetupComm(handle, 4096, 4096);
        PurgeComm(handle, PURGE_RXCLEAR | PURGE_TXCLEAR);
    }
    auto *line = new Line;
    line->handle = handle;
    line->port = port;
    line->reading.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    line->writing.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::lock_guard<std::mutex> hold(lock);
    for (int i = 0; i < SerialCount; ++i)
        if (!lines[i])
        {
            lines[i] = line;
            return SerialBase + i;
        }
    CloseHandle(line->reading.hEvent);
    CloseHandle(line->writing.hEvent);
    CloseHandle(handle);
    delete line;
    errno = EMFILE;
    return -1;
}
int neo98_serial_close(int fd)
{
    Line *line = nullptr;
    {
        std::lock_guard<std::mutex> hold(lock);
        line = Find(fd);
        if (!line) return Missing();
        lines[fd - SerialBase] = nullptr;
    }
    // What a write took still goes out, as a POSIX system sends what its
    // line took before the device closes; a line that does not move gets
    // two seconds.
    if (line->write_pending) WaitForSingleObject(line->writing.hEvent, 2000);
    CancelIo(line->handle);
    DWORD done = 0;
    if (line->read_pending) GetOverlappedResult(line->handle, &line->reading, &done, TRUE);
    if (line->write_pending) GetOverlappedResult(line->handle, &line->writing, &done, TRUE);
    CloseHandle(line->handle);
    CloseHandle(line->reading.hEvent);
    CloseHandle(line->writing.hEvent);
    delete line;
    return 0;
}
int neo98_serial_read(int fd, void *buffer, unsigned bytes)
{
    std::lock_guard<std::mutex> hold(lock);
    Line *line = Find(fd);
    if (!line) return Missing();
    if (!bytes) return 0;
    if (!Fill(*line))
    {
        if (line->failed) return Broken(*line);
        errno = EAGAIN;
        return -1;
    }
    const DWORD count = std::min<DWORD>(bytes, line->in_count - line->in_taken);
    memcpy(buffer, line->in + line->in_taken, count);
    line->in_taken += count;
    return int(count);
}
int neo98_serial_write(int fd, const void *buffer, unsigned bytes)
{
    std::lock_guard<std::mutex> hold(lock);
    Line *line = Find(fd);
    if (!line) return Missing();
    if (!Writable(*line))
    {
        if (line->failed) return Broken(*line);
        errno = EAGAIN;
        return -1;
    }
    if (!bytes) return 0;
    const DWORD count = std::min<DWORD>(bytes, sizeof line->out);
    memcpy(line->out, buffer, count);
    ResetEvent(line->writing.hEvent);
    DWORD done = 0;
    if (!WriteFile(line->handle, line->out, count, &done, &line->writing))
    {
        if (GetLastError() != ERROR_IO_PENDING) return Broken(*line);
        line->write_pending = true;
    }
    return int(count);
}
// For poll: bit 0 there are bytes to read, bit 1 a write is taken, bit 2
// the line is gone; -1 for no such descriptor.
int neo98_serial_ready(int fd, int in, int out)
{
    std::lock_guard<std::mutex> hold(lock);
    Line *line = Find(fd);
    if (!line) return -1;
    int ready = 0;
    if (in && Fill(*line)) ready |= 1;
    if (out && Writable(*line)) ready |= 2;
    if (line->failed) ready |= 4;
    return ready;
}
int neo98_serial_ioctl(int fd, unsigned long request, void *argument)
{
    std::lock_guard<std::mutex> hold(lock);
    Line *line = Find(fd);
    if (!line) return Missing();
    if (!line->port)
    {
        // A pipe has no lines: host_comm.h counts it as a cable with all of them on.
        errno = ENOTTY;
        return -1;
    }
    const int bits = argument ? *static_cast<const int *>(argument) : 0;
    bool done = true;
    switch (request)
    {
    case Tiocmget:
    {
        DWORD status = 0;
        if (!argument || !GetCommModemStatus(line->handle, &status)) { errno = EIO; return -1; }
        *static_cast<int *>(argument) = (status & MS_CTS_ON ? TiocmCts : 0) | (status & MS_DSR_ON ? TiocmDsr : 0) |
                                        (status & MS_RING_ON ? TiocmRi : 0) | (status & MS_RLSD_ON ? TiocmCd : 0) |
                                        (line->dtr ? TiocmDtr : 0) | (line->rts ? TiocmRts : 0);
        return 0;
    }
    case Tiocmbis:
    case Tiocmbic:
    case Tiocmset:
    {
        const bool set = request != Tiocmbic;
        if (request == Tiocmset || (bits & TiocmDtr))
        {
            const bool on = request == Tiocmset ? (bits & TiocmDtr) != 0 : set;
            done &= EscapeCommFunction(line->handle, on ? SETDTR : CLRDTR) != 0;
            line->dtr = on;
        }
        if (request == Tiocmset || (bits & TiocmRts))
        {
            const bool on = request == Tiocmset ? (bits & TiocmRts) != 0 : set;
            done &= EscapeCommFunction(line->handle, on ? SETRTS : CLRRTS) != 0;
            line->rts = on;
        }
        break;
    }
    case Tiocsbrk: done = SetCommBreak(line->handle); break;
    case Tioccbrk: done = ClearCommBreak(line->handle); break;
    default: errno = ENOTTY; return -1;
    }
    if (done) return 0;
    errno = EIO;
    return -1;
}
// Serial devices: posix/termios.h.
int neo98_posix_tcgetattr(int fd, void *settings)
{
    std::lock_guard<std::mutex> hold(lock);
    Line *line = Find(fd);
    DCB dcb{};
    dcb.DCBlength = sizeof dcb;
    if (!line || !line->port || !settings || !GetCommState(line->handle, &dcb)) { errno = ENOTTY; return -1; }
    auto &out = *static_cast<Termios *>(settings);
    memset(&out, 0, sizeof out);
    out.c_cflag = Cread | Clocal | (dcb.ByteSize == 5 ? Cs5 : dcb.ByteSize == 6 ? Cs6 : dcb.ByteSize == 7 ? Cs7 : Cs8) |
                  (dcb.Parity == NOPARITY ? 0 : dcb.Parity == ODDPARITY ? Parenb | Parodd : Parenb) |
                  (dcb.StopBits == ONESTOPBIT ? 0 : Cstopb) | (dcb.fOutxCtsFlow ? Crtscts : 0);
    out.c_ispeed = out.c_ospeed = dcb.BaudRate;
    return 0;
}
int neo98_posix_tcsetattr(int fd, int, const void *settings)
{
    std::lock_guard<std::mutex> hold(lock);
    Line *line = Find(fd);
    if (!line || !line->port || !settings) { errno = ENOTTY; return -1; }
    Format format{};
    if (neo98_posix_serial_format(settings, &format) || !Apply(*line, format)) { errno = EINVAL; return -1; }
    return 0;
}
} // extern "C"
