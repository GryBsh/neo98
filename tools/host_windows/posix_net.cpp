// SPDX-License-Identifier: GPL-2.0-or-later
// BSD sockets of the POSIX layer of the Windows host over Winsock
// (posix/neo98_posix_net.h). A socket is a descriptor of the table here,
// from NEO98_POSIX_SOCKET_BASE on; errno carries what WSAGetLastError says.
#ifndef _WIN32
#error "posix_net.cpp belongs to the Windows host"
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <icmpapi.h>
#include <errno.h>
#include <io.h>
#include <stdlib.h>
#include <string.h>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef ESHUTDOWN
#define ESHUTDOWN 200
#endif
#ifndef EHOSTDOWN
#define EHOSTDOWN 201
#endif
#ifndef ESOCKTNOSUPPORT
#define ESOCKTNOSUPPORT 202
#endif
#ifndef EPFNOSUPPORT
#define EPFNOSUPPORT 203
#endif

extern "C"
{
// posix_serial.cpp
int neo98_serial_ready(int fd, int in, int out);
int neo98_serial_ioctl(int fd, unsigned long request, void *argument);
}

namespace
{
constexpr int SocketBase = 0x10000;
constexpr int SerialBase = 0x8000; // the serial devices of posix_serial.cpp, up to the sockets
constexpr int NonBlock = 0x4000000; // O_NONBLOCK of posix/fcntl.h
// poll of posix/neo98_posix_net.h
constexpr short PollIn = 0x001, PollPri = 0x002, PollOut = 0x004, PollErr = 0x008, PollHup = 0x010, PollNval = 0x020;
struct PollFd { int fd; short events, revents; };
struct IfAddrs
{
    IfAddrs *ifa_next;
    char *ifa_name;
    unsigned ifa_flags;
    sockaddr *ifa_addr, *ifa_netmask, *ifa_broadaddr;
    void *ifa_data;
};

struct Slot
{
    SOCKET socket = INVALID_SOCKET;
    bool nonblocking = false;
    // A ping socket (Ping below) and the IP options of its next echo.
    bool icmp = false;
    unsigned char ttl = 128, tos = 0;
    bool whole = false; // do not fragment
};
std::mutex table_lock;
std::vector<Slot> table;

void Start()
{
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    (void)started;
}
int Error(int error)
{
    switch (error)
    {
    case 0: return 0;
    case WSAEINTR: return EINTR;
    case WSAEBADF: case WSAENOTSOCK: return EBADF;
    case WSAEACCES: return EACCES;
    case WSAEFAULT: return EFAULT;
    case WSAEINVAL: return EINVAL;
    case WSAEMFILE: return EMFILE;
    case WSAEWOULDBLOCK: return EWOULDBLOCK;
    case WSAEINPROGRESS: return EINPROGRESS;
    case WSAEALREADY: return EALREADY;
    case WSAEDESTADDRREQ: return EDESTADDRREQ;
    case WSAEMSGSIZE: return EMSGSIZE;
    case WSAEPROTOTYPE: return EPROTOTYPE;
    case WSAENOPROTOOPT: return ENOPROTOOPT;
    case WSAEPROTONOSUPPORT: return EPROTONOSUPPORT;
    case WSAESOCKTNOSUPPORT: return ESOCKTNOSUPPORT;
    case WSAEOPNOTSUPP: return EOPNOTSUPP;
    case WSAEPFNOSUPPORT: return EPFNOSUPPORT;
    case WSAEAFNOSUPPORT: return EAFNOSUPPORT;
    case WSAEADDRINUSE: return EADDRINUSE;
    case WSAEADDRNOTAVAIL: return EADDRNOTAVAIL;
    case WSAENETDOWN: return ENETDOWN;
    case WSAENETUNREACH: return ENETUNREACH;
    case WSAENETRESET: return ENETRESET;
    case WSAECONNABORTED: return ECONNABORTED;
    case WSAECONNRESET: return ECONNRESET;
    case WSAENOBUFS: return ENOBUFS;
    case WSAEISCONN: return EISCONN;
    case WSAENOTCONN: return ENOTCONN;
    case WSAESHUTDOWN: return ESHUTDOWN;
    case WSAETIMEDOUT: return ETIMEDOUT;
    case WSAECONNREFUSED: return ECONNREFUSED;
    case WSAELOOP: return ELOOP;
    case WSAENAMETOOLONG: return ENAMETOOLONG;
    case WSAEHOSTDOWN: return EHOSTDOWN;
    case WSAEHOSTUNREACH: return EHOSTUNREACH;
    case WSAENOTEMPTY: return ENOTEMPTY;
    case WSANOTINITIALISED: case WSASYSNOTREADY: return ENETDOWN;
    case WSA_NOT_ENOUGH_MEMORY: return ENOMEM;
    default: return EIO;
    }
}
int Fail()
{
    errno = Error(WSAGetLastError());
    return -1;
}
SOCKET Socket(int fd)
{
    std::lock_guard<std::mutex> hold(table_lock);
    const int index = fd - SocketBase;
    if (index < 0 || size_t(index) >= table.size() || table[size_t(index)].socket == INVALID_SOCKET)
    {
        errno = EBADF;
        return INVALID_SOCKET;
    }
    return table[size_t(index)].socket;
}
int Add(SOCKET socket)
{
    std::lock_guard<std::mutex> hold(table_lock);
    for (size_t i = 0; i < table.size(); ++i)
        if (table[i].socket == INVALID_SOCKET)
        {
            table[i] = Slot{};
            table[i].socket = socket;
            return SocketBase + int(i);
        }
    table.push_back(Slot{});
    table.back().socket = socket;
    return SocketBase + int(table.size() - 1);
}
// A socket of Windows is inherited by a child unless told otherwise.
void Private(SOCKET socket) { SetHandleInformation(reinterpret_cast<HANDLE>(socket), HANDLE_FLAG_INHERIT, 0); }
int Bytes(size_t bytes) { return bytes > 0x7fffffff ? 0x7fffffff : int(bytes); }
// What a descriptor of the C runtime can do now: a pipe by its bytes, a
// console by its key presses, a file always.
short FileReady(int fd, short events)
{
    if (fd >= SerialBase)
    {
        const int ready = neo98_serial_ready(fd, events & PollIn, events & PollOut);
        if (ready < 0) return PollNval;
        return short((ready & 1 ? PollIn : 0) | (ready & 2 ? PollOut : 0) | (ready & 4 ? PollErr | PollHup : 0));
    }
    const HANDLE handle = reinterpret_cast<HANDLE>(_get_osfhandle(fd));
    if (handle == INVALID_HANDLE_VALUE) return PollNval;
    short ready = events & PollOut;
    if (!(events & PollIn)) return ready;
    switch (GetFileType(handle))
    {
    case FILE_TYPE_PIPE:
    {
        DWORD available = 0;
        if (!PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr)) return short(ready | PollIn | PollHup);
        return available ? short(ready | PollIn) : ready;
    }
    case FILE_TYPE_CHAR:
    {
        DWORD mode = 0, count = 0;
        if (!GetConsoleMode(handle, &mode)) return short(ready | PollIn);
        INPUT_RECORD records[64];
        while (PeekConsoleInputW(handle, records, 64, &count) && count)
        {
            for (DWORD i = 0; i < count; ++i)
                if (records[i].EventType == KEY_EVENT && records[i].Event.KeyEvent.bKeyDown &&
                    ((mode & ENABLE_LINE_INPUT) ? records[i].Event.KeyEvent.uChar.UnicodeChar == L'\r'
                                                : records[i].Event.KeyEvent.uChar.UnicodeChar != 0))
                    return short(ready | PollIn);
            // Events that are no input would keep a wait from ever sleeping.
            bool keys = false;
            for (DWORD i = 0; i < count; ++i)
                if (records[i].EventType == KEY_EVENT && records[i].Event.KeyEvent.bKeyDown) keys = true;
            if (keys) break;
            ReadConsoleInputW(handle, records, count, &count);
        }
        return ready;
    }
    default: return short(ready | PollIn);
    }
}

// The ping socket. Windows has no ICMP socket for a user without rights, so
// socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP) is a datagram socket on the
// loopback, and an echo request sent on it goes out through IcmpSendEcho on a
// thread of its own. The answer comes back to that socket as the ICMP socket
// of macOS gives it: an IPv4 header and the ICMP message. poll and a
// non-blocking receive work on it like on any other socket.
unsigned short Sum(const unsigned char *data, size_t bytes)
{
    unsigned sum = 0;
    for (size_t i = 0; i + 1 < bytes; i += 2) sum += unsigned(data[i]) << 8 | data[i + 1];
    if (bytes & 1) sum += unsigned(data[bytes - 1]) << 8;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return static_cast<unsigned short>(~sum);
}
void IpHeader(unsigned char *ip, size_t total, unsigned char ttl, unsigned char tos, unsigned from, unsigned to)
{
    memset(ip, 0, 20);
    ip[0] = 0x45; ip[1] = tos;
    ip[2] = static_cast<unsigned char>(total >> 8); ip[3] = static_cast<unsigned char>(total);
    ip[8] = ttl; ip[9] = 1;
    memcpy(ip + 12, &from, 4); memcpy(ip + 16, &to, 4);
    const unsigned short sum = Sum(ip, 20);
    ip[10] = static_cast<unsigned char>(sum >> 8); ip[11] = static_cast<unsigned char>(sum);
}
// The ICMP error message (type, code) of a status of IcmpSendEcho.
bool EchoError(ULONG status, unsigned char &type, unsigned char &code)
{
    switch (status)
    {
    case IP_DEST_NET_UNREACHABLE: type = 3; code = 0; return true;
    case IP_DEST_HOST_UNREACHABLE: type = 3; code = 1; return true;
    case IP_DEST_PROT_UNREACHABLE: type = 3; code = 2; return true;
    case IP_DEST_PORT_UNREACHABLE: type = 3; code = 3; return true;
    case IP_PACKET_TOO_BIG: type = 3; code = 4; return true;
    case IP_TTL_EXPIRED_TRANSIT: type = 11; code = 0; return true;
    case IP_TTL_EXPIRED_REASSEM: type = 11; code = 1; return true;
    case IP_PARAM_PROBLEM: type = 12; code = 0; return true;
    case IP_SOURCE_QUENCH: type = 4; code = 0; return true;
    default: return false;
    }
}
void Echo(std::vector<unsigned char> request, unsigned target, sockaddr_in back, unsigned char ttl, unsigned char tos, bool whole)
{
    const HANDLE icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE) return;
    IP_OPTION_INFORMATION options{};
    options.Ttl = ttl; options.Tos = tos; options.Flags = whole ? IP_FLAG_DF : 0;
    const size_t data = request.size() - 8;
    std::vector<unsigned char> answer(sizeof(ICMP_ECHO_REPLY) + data + 8 + 64);
    const DWORD count = IcmpSendEcho(icmp, target, data ? request.data() + 8 : nullptr, static_cast<WORD>(data), &options,
                                     answer.data(), static_cast<DWORD>(answer.size()), 10000);
    const DWORD failure = count ? 0 : GetLastError();
    IcmpCloseHandle(icmp);
    const auto *reply = reinterpret_cast<const ICMP_ECHO_REPLY *>(answer.data());
    const ULONG status = count ? reply->Status : failure;
    std::vector<unsigned char> datagram;
    unsigned char type = 0, code = 0;
    const unsigned local = htonl(INADDR_LOOPBACK);
    if (count && status == IP_SUCCESS)
    {
        datagram.resize(20 + 8 + reply->DataSize);
        unsigned char *message = datagram.data() + 20;
        memcpy(message + 4, request.data() + 4, 4); // identifier and sequence number
        if (reply->DataSize) memcpy(message + 8, reply->Data, reply->DataSize);
        const unsigned short sum = Sum(message, 8 + reply->DataSize);
        message[2] = static_cast<unsigned char>(sum >> 8); message[3] = static_cast<unsigned char>(sum);
        IpHeader(datagram.data(), datagram.size(), reply->Options.Ttl, reply->Options.Tos, reply->Address, local);
    }
    else if (EchoError(status, type, code) && reply->Address)
    {
        // The error quotes the IP header and the first eight bytes of the
        // echo request.
        datagram.resize(20 + 8 + 20 + 8);
        unsigned char *message = datagram.data() + 20;
        message[0] = type; message[1] = code;
        IpHeader(message + 8, 20 + request.size(), 1, tos, local, target);
        memcpy(message + 8 + 20, request.data(), 8);
        const unsigned short sum = Sum(message, 8 + 20 + 8);
        message[2] = static_cast<unsigned char>(sum >> 8); message[3] = static_cast<unsigned char>(sum);
        IpHeader(datagram.data(), datagram.size(), 255, 0, reply->Address, local);
    }
    else return; // no answer: the caller's own timeout says so
    const SOCKET out = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (out == INVALID_SOCKET) return;
    ::sendto(out, reinterpret_cast<const char *>(datagram.data()), int(datagram.size()), 0,
             reinterpret_cast<const sockaddr *>(&back), sizeof back);
    closesocket(out);
}
// The ping socket of a descriptor, or false.
bool Ping(int fd, Slot &slot)
{
    std::lock_guard<std::mutex> hold(table_lock);
    const int index = fd - SocketBase;
    if (index < 0 || size_t(index) >= table.size() || table[size_t(index)].socket == INVALID_SOCKET) return false;
    slot = table[size_t(index)];
    return slot.icmp;
}
} // namespace

extern "C"
{
int neo98_posix_socket(int family, int type, int protocol)
{
    Start();
    if (family == AF_INET && type == SOCK_DGRAM && protocol == IPPROTO_ICMP)
    {
        const SOCKET made = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (made == INVALID_SOCKET) return Fail();
        Private(made);
        sockaddr_in loopback{};
        loopback.sin_family = AF_INET;
        loopback.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::bind(made, reinterpret_cast<const sockaddr *>(&loopback), sizeof loopback))
        {
            Fail();
            closesocket(made);
            return -1;
        }
        const int fd = Add(made);
        std::lock_guard<std::mutex> hold(table_lock);
        table[size_t(fd - SocketBase)].icmp = true;
        return fd;
    }
    const SOCKET made = ::socket(family, type, protocol);
    if (made == INVALID_SOCKET) return Fail();
    Private(made);
    if (type == SOCK_DGRAM)
    {
        // A datagram that nobody received (an ICMP port unreachable) must
        // not fail the next receive of this socket: POSIX reports it on the
        // send, or not at all.
        BOOL off = FALSE;
        DWORD done = 0;
        WSAIoctl(made, _WSAIOW(IOC_VENDOR, 12), &off, sizeof off, nullptr, 0, &done, nullptr, nullptr); // SIO_UDP_CONNRESET
    }
    return Add(made);
}
int neo98_net_close(int fd)
{
    SOCKET socket;
    {
        std::lock_guard<std::mutex> hold(table_lock);
        const int index = fd - SocketBase;
        if (index < 0 || size_t(index) >= table.size() || table[size_t(index)].socket == INVALID_SOCKET)
        {
            errno = EBADF;
            return -1;
        }
        socket = table[size_t(index)].socket;
        table[size_t(index)] = Slot{};
    }
    return closesocket(socket) ? Fail() : 0;
}
long long neo98_net_read(int fd, void *data, size_t bytes)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    const int got = ::recv(socket, static_cast<char *>(data), Bytes(bytes), 0);
    return got == SOCKET_ERROR ? Fail() : got;
}
long long neo98_net_write(int fd, const void *data, size_t bytes)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    const int put = ::send(socket, static_cast<const char *>(data), Bytes(bytes), 0);
    return put == SOCKET_ERROR ? Fail() : put;
}
int neo98_net_fcntl(int fd, int command, long long argument)
{
    std::lock_guard<std::mutex> hold(table_lock);
    const int index = fd - SocketBase;
    if (index < 0 || size_t(index) >= table.size() || table[size_t(index)].socket == INVALID_SOCKET)
    {
        errno = EBADF;
        return -1;
    }
    Slot &slot = table[size_t(index)];
    switch (command)
    {
    case 1: return 1; // F_GETFD: FD_CLOEXEC, a socket here is never inherited
    case 2: return 0; // F_SETFD
    case 3: return slot.nonblocking ? NonBlock : 0; // F_GETFL
    case 4: // F_SETFL
    {
        u_long on = argument & NonBlock ? 1 : 0;
        if (ioctlsocket(slot.socket, FIONBIO, &on)) return Fail();
        slot.nonblocking = on != 0;
        return 0;
    }
    default: errno = EINVAL; return -1;
    }
}
int neo98_posix_bind(int fd, const sockaddr *address, int length)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    return ::bind(socket, address, length) ? Fail() : 0;
}
int neo98_posix_listen(int fd, int backlog)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    return ::listen(socket, backlog) ? Fail() : 0;
}
int neo98_posix_accept(int fd, sockaddr *address, int *length)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    const SOCKET made = ::accept(socket, address, length);
    if (made == INVALID_SOCKET) return Fail();
    Private(made);
    // Winsock hands the listener's mode on; POSIX starts a socket blocking.
    u_long off = 0;
    ioctlsocket(made, FIONBIO, &off);
    return Add(made);
}
int neo98_posix_connect(int fd, const sockaddr *address, int length)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    if (!::connect(socket, address, length)) return 0;
    const int error = WSAGetLastError();
    // The connection of a socket that does not block is under way.
    errno = error == WSAEWOULDBLOCK ? EINPROGRESS : error == WSAEINVAL ? EALREADY : Error(error);
    return -1;
}
long long neo98_posix_send(int fd, const void *data, size_t bytes, int flags)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    const int put = ::send(socket, static_cast<const char *>(data), Bytes(bytes), flags);
    return put == SOCKET_ERROR ? Fail() : put;
}
long long neo98_posix_sendto(int fd, const void *data, size_t bytes, int flags, const sockaddr *address, int length)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    Slot ping;
    if (Ping(fd, ping))
    {
        const auto *bytes_in = static_cast<const unsigned char *>(data);
        if (!address || length < int(sizeof(sockaddr_in)) || address->sa_family != AF_INET || bytes > 0xffff)
        {
            errno = EINVAL;
            return -1;
        }
        // An echo request alone has an answer to wait for.
        if (bytes < 8 || bytes_in[0] != 8) return Bytes(bytes);
        sockaddr_in back{};
        int size = sizeof back;
        if (::getsockname(socket, reinterpret_cast<sockaddr *>(&back), &size)) return Fail();
        const unsigned target = reinterpret_cast<const sockaddr_in *>(address)->sin_addr.s_addr;
        std::thread(Echo, std::vector<unsigned char>(bytes_in, bytes_in + bytes), target, back, ping.ttl, ping.tos, ping.whole).detach();
        return Bytes(bytes);
    }
    const int put = ::sendto(socket, static_cast<const char *>(data), Bytes(bytes), flags, address, length);
    return put == SOCKET_ERROR ? Fail() : put;
}
long long neo98_posix_recv(int fd, void *data, size_t bytes, int flags)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    const int got = ::recv(socket, static_cast<char *>(data), Bytes(bytes), flags);
    if (got != SOCKET_ERROR) return got;
    // A datagram longer than the buffer: POSIX gives its start and no error.
    if (WSAGetLastError() == WSAEMSGSIZE) return Bytes(bytes);
    return Fail();
}
long long neo98_posix_recvfrom(int fd, void *data, size_t bytes, int flags, sockaddr *address, int *length)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    Slot ping;
    if (Ping(fd, ping))
    {
        // The sender is the source of the IP header, not the loopback
        // socket the answer came through.
        unsigned char datagram[65536];
        const int got = ::recv(socket, reinterpret_cast<char *>(datagram), sizeof datagram, flags);
        if (got == SOCKET_ERROR) return Fail();
        if (address && length && *length >= int(sizeof(sockaddr_in)))
        {
            sockaddr_in from{};
            from.sin_family = AF_INET;
            if (got >= 20) memcpy(&from.sin_addr, datagram + 12, 4);
            memcpy(address, &from, sizeof from);
            *length = sizeof from;
        }
        const size_t kept = size_t(got) < bytes ? size_t(got) : bytes;
        memcpy(data, datagram, kept);
        return static_cast<long long>(kept);
    }
    const int got = ::recvfrom(socket, static_cast<char *>(data), Bytes(bytes), flags, address, length);
    if (got != SOCKET_ERROR) return got;
    if (WSAGetLastError() == WSAEMSGSIZE) return Bytes(bytes);
    return Fail();
}
int neo98_posix_shutdown(int fd, int how)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    return ::shutdown(socket, how) ? Fail() : 0;
}
int neo98_posix_getsockname(int fd, sockaddr *address, int *length)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    return ::getsockname(socket, address, length) ? Fail() : 0;
}
int neo98_posix_getpeername(int fd, sockaddr *address, int *length)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    return ::getpeername(socket, address, length) ? Fail() : 0;
}
int neo98_posix_getsockopt(int fd, int level, int name, void *value, int *length)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    // Winsock counts a timeout in milliseconds, POSIX in a timeval.
    if (level == SOL_SOCKET && (name == SO_RCVTIMEO || name == SO_SNDTIMEO) && length && *length == sizeof(timeval))
    {
        DWORD milliseconds = 0;
        int size = sizeof milliseconds;
        if (::getsockopt(socket, level, name, reinterpret_cast<char *>(&milliseconds), &size)) return Fail();
        auto *time = static_cast<timeval *>(value);
        time->tv_sec = long(milliseconds / 1000);
        time->tv_usec = long(milliseconds % 1000) * 1000;
        return 0;
    }
    if (::getsockopt(socket, level, name, static_cast<char *>(value), length)) return Fail();
    // The error of a socket is one of Winsock's.
    if (level == SOL_SOCKET && name == SO_ERROR && length && *length >= int(sizeof(int)))
        *static_cast<int *>(value) = Error(*static_cast<int *>(value));
    return 0;
}
int neo98_posix_setsockopt(int fd, int level, int name, const void *value, int length)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    if (level == SOL_SOCKET && (name == SO_RCVTIMEO || name == SO_SNDTIMEO) && length == sizeof(timeval))
    {
        const auto *time = static_cast<const timeval *>(value);
        const DWORD milliseconds = DWORD(time->tv_sec) * 1000 + DWORD(time->tv_usec) / 1000;
        return ::setsockopt(socket, level, name, reinterpret_cast<const char *>(&milliseconds), sizeof milliseconds) ? Fail() : 0;
    }
    if (level == IPPROTO_IP && (name == IP_TTL || name == IP_TOS || name == IP_DONTFRAGMENT) && length >= int(sizeof(int)))
    {
        // The IP options of a ping socket are those of its echo requests.
        std::lock_guard<std::mutex> hold(table_lock);
        Slot &slot = table[size_t(fd - SocketBase)];
        if (slot.icmp)
        {
            const int set = *static_cast<const int *>(value);
            if (name == IP_TTL) slot.ttl = static_cast<unsigned char>(set);
            else if (name == IP_TOS) slot.tos = static_cast<unsigned char>(set);
            else slot.whole = set != 0;
            return 0;
        }
    }
    return ::setsockopt(socket, level, name, static_cast<const char *>(value), length) ? Fail() : 0;
}
int neo98_posix_ioctl(int fd, unsigned long request, void *argument)
{
    if (fd < SocketBase)
    {
        // The modem lines and the break of a serial device.
        if (fd >= SerialBase) return neo98_serial_ioctl(fd, request, argument);
        errno = ENOTTY;
        return -1;
    }
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    if (request != (unsigned long)FIONREAD && request != (unsigned long)FIONBIO && request != (unsigned long)SIOCATMARK)
    {
        errno = ENOTTY;
        return -1;
    }
    u_long value = argument ? *static_cast<u_long *>(argument) : 0;
    if (ioctlsocket(socket, long(request), &value)) return Fail();
    if (argument) *static_cast<u_long *>(argument) = value;
    if (request == (unsigned long)FIONBIO)
    {
        std::lock_guard<std::mutex> hold(table_lock);
        table[size_t(fd - SocketBase)].nonblocking = value != 0;
    }
    return 0;
}
int neo98_posix_sockatmark(int fd)
{
    const SOCKET socket = Socket(fd);
    if (socket == INVALID_SOCKET) return -1;
    // Winsock says whether no urgent data is left before the next byte to
    // read; a socket with urgent data waiting is the one not at its mark.
    u_long value = 0;
    if (ioctlsocket(socket, SIOCATMARK, &value)) return Fail();
    if (value) return 0;
    char urgent;
    return ::recv(socket, &urgent, 1, MSG_OOB | MSG_PEEK) == 1 ? 1 : 0;
}
int neo98_posix_poll(PollFd *set, unsigned long count, int milliseconds)
{
    Start();
    if (!count)
    {
        if (milliseconds) Sleep(milliseconds < 0 ? INFINITE : DWORD(milliseconds));
        return 0;
    }
    std::vector<WSAPOLLFD> sockets;
    std::vector<unsigned long> owner;
    bool files = false;
    for (unsigned long i = 0; i < count; ++i)
    {
        set[i].revents = 0;
        if (set[i].fd < 0) continue;
        if (set[i].fd < SocketBase) { files = true; continue; }
        const SOCKET socket = Socket(set[i].fd);
        if (socket == INVALID_SOCKET) { set[i].revents = PollNval; continue; }
        WSAPOLLFD entry{};
        entry.fd = socket;
        entry.events = short((set[i].events & PollIn ? POLLRDNORM : 0) | (set[i].events & PollPri ? POLLRDBAND : 0) |
                             (set[i].events & PollOut ? POLLWRNORM : 0));
        sockets.push_back(entry);
        owner.push_back(i);
    }
    const ULONGLONG start = GetTickCount64();
    for (;;)
    {
        int ready = 0;
        for (unsigned long i = 0; i < count; ++i)
        {
            if (set[i].fd >= 0 && set[i].fd < SocketBase) set[i].revents = FileReady(set[i].fd, set[i].events);
            if (set[i].revents) ++ready;
        }
        const ULONGLONG passed = GetTickCount64() - start;
        const bool expired = milliseconds >= 0 && passed >= ULONGLONG(milliseconds);
        // Descriptors of the C runtime have no handle to wait on together
        // with sockets: they are asked again every few milliseconds.
        int wait = ready || expired ? 0 : files ? 10 : milliseconds < 0 ? -1 : int(ULONGLONG(milliseconds) - passed);
        if (files && milliseconds >= 0 && !ready && !expired && ULONGLONG(milliseconds) - passed < 10)
            wait = int(ULONGLONG(milliseconds) - passed);
        if (!sockets.empty())
        {
            const int result = WSAPoll(sockets.data(), ULONG(sockets.size()), wait);
            if (result == SOCKET_ERROR) return Fail();
            for (size_t i = 0; i < sockets.size(); ++i)
            {
                const short got = sockets[i].revents;
                const short out = short((got & POLLRDNORM ? PollIn : 0) | (got & POLLRDBAND ? PollPri : 0) |
                                        (got & POLLWRNORM ? PollOut : 0) | (got & POLLERR ? PollErr : 0) |
                                        (got & POLLHUP ? PollHup : 0) | (got & POLLNVAL ? PollNval : 0));
                if (out && !set[owner[i]].revents) ++ready;
                set[owner[i]].revents = short(set[owner[i]].revents | out);
            }
        }
        else if (wait)
            Sleep(wait < 0 ? 10 : DWORD(wait));
        if (ready || expired) return ready;
    }
}
int neo98_posix_getaddrinfo(const char *node, const char *service, const addrinfo *hints, addrinfo **result)
{
    Start();
    return ::getaddrinfo(node, service, hints, result);
}
void neo98_posix_freeaddrinfo(addrinfo *list) { ::freeaddrinfo(list); }
int neo98_posix_getnameinfo(const sockaddr *address, int length, char *host, unsigned host_bytes, char *service, unsigned service_bytes, int flags)
{
    Start();
    return ::getnameinfo(address, length, host, host_bytes, service, service_bytes, flags);
}
const char *neo98_posix_gai_strerror(int error)
{
    static thread_local char text[256];
    if (!FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, DWORD(error), 0, text, sizeof text, nullptr))
        snprintf(text, sizeof text, "name resolution error %d", error);
    return text;
}
hostent *neo98_posix_gethostbyname(const char *name)
{
    Start();
    return ::gethostbyname(name);
}
int neo98_posix_gethostname(char *name, size_t bytes)
{
    Start();
    return ::gethostname(name, Bytes(bytes)) ? Fail() : 0;
}
int neo98_posix_inet_pton(int family, const char *text, void *address)
{
    Start();
    return ::inet_pton(family, text, address);
}
const char *neo98_posix_inet_ntop(int family, const void *address, char *text, int bytes)
{
    Start();
    const char *out = ::inet_ntop(family, const_cast<void *>(address), text, size_t(bytes));
    if (!out) errno = ENOSPC;
    return out;
}
// The IPv4 addresses of the adapters, as getifaddrs lists them. One block
// of memory per entry, the name and the three addresses behind it.
int neo98_posix_getifaddrs(IfAddrs **list)
{
    if (!list) { errno = EFAULT; return -1; }
    *list = nullptr;
    ULONG bytes = 32768;
    std::vector<unsigned char> storage;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 4 && result == ERROR_BUFFER_OVERFLOW; ++attempt)
    {
        storage.resize(bytes);
        result = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
                                      reinterpret_cast<IP_ADAPTER_ADDRESSES *>(storage.data()), &bytes);
    }
    if (result == ERROR_NO_DATA) return 0;
    if (result != NO_ERROR) { errno = ENETDOWN; return -1; }
    IfAddrs *first = nullptr, **link = &first;
    for (auto *adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(storage.data()); adapter; adapter = adapter->Next)
    {
        char name[256] = "";
        WideCharToMultiByte(CP_UTF8, 0, adapter->FriendlyName, -1, name, sizeof name, nullptr, nullptr);
        if (!*name) strncpy(name, adapter->AdapterName, sizeof name - 1);
        for (auto *unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next)
        {
            if (!unicast->Address.lpSockaddr || unicast->Address.lpSockaddr->sa_family != AF_INET) continue;
            struct Block { IfAddrs entry; sockaddr_in address, mask, broadcast; char name[256]; };
            auto *block = static_cast<Block *>(calloc(1, sizeof(Block)));
            if (!block) break;
            block->address = *reinterpret_cast<const sockaddr_in *>(unicast->Address.lpSockaddr);
            const unsigned prefix = unicast->OnLinkPrefixLength > 32 ? 32 : unicast->OnLinkPrefixLength;
            const unsigned mask = prefix ? ~0u << (32 - prefix) : 0;
            block->mask.sin_family = AF_INET;
            block->mask.sin_addr.s_addr = htonl(mask);
            block->broadcast.sin_family = AF_INET;
            block->broadcast.sin_addr.s_addr = block->address.sin_addr.s_addr | htonl(~mask);
            strncpy(block->name, name, sizeof block->name - 1);
            block->entry.ifa_name = block->name;
            block->entry.ifa_flags = (adapter->OperStatus == IfOperStatusUp ? 0x1u | 0x40u : 0u) |
                                     (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK ? 0x8u : 0x2u | 0x1000u);
            block->entry.ifa_addr = reinterpret_cast<sockaddr *>(&block->address);
            block->entry.ifa_netmask = reinterpret_cast<sockaddr *>(&block->mask);
            block->entry.ifa_broadaddr = reinterpret_cast<sockaddr *>(&block->broadcast);
            *link = &block->entry;
            link = &block->entry.ifa_next;
        }
    }
    *list = first;
    return 0;
}
void neo98_posix_freeifaddrs(IfAddrs *list)
{
    while (list)
    {
        IfAddrs *next = list->ifa_next;
        free(list); // the entry is the first member of its block
        list = next;
    }
}
unsigned neo98_posix_if_nametoindex(const char *name)
{
    if (!name) return 0;
    wchar_t wide[256];
    if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 256)) return 0;
    ULONG bytes = 32768;
    std::vector<unsigned char> storage(bytes);
    if (GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(storage.data()), &bytes) != NO_ERROR) return 0;
    for (auto *adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(storage.data()); adapter; adapter = adapter->Next)
        if (!wcscmp(adapter->FriendlyName, wide) || !strcmp(adapter->AdapterName, name)) return adapter->IfIndex;
    return 0;
}
} // extern "C"
