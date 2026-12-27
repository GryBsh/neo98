// SPDX-License-Identifier: GPL-2.0-or-later
// BSD sockets over Winsock. The structures have Winsock's layout and the
// constants its values, so posix_net.cpp passes both through; a socket is a
// descriptor of its own table (NEO98_POSIX_SOCKET_BASE), which close, read,
// write, fcntl and poll of the layer know.
#pragma once
#ifdef _WIN32
#include "neo98_posix.h"
#include <errno.h>
#include <sys/time.h>
typedef int socklen_t;
typedef unsigned short sa_family_t;
typedef unsigned in_addr_t;
typedef unsigned short in_port_t;
typedef unsigned long nfds_t;
struct in_addr { in_addr_t s_addr; };
struct sockaddr { unsigned short sa_family; char sa_data[14]; };
struct sockaddr_in { short sin_family; unsigned short sin_port; struct in_addr sin_addr; char sin_zero[8]; };
struct in6_addr { unsigned char s6_addr[16]; };
struct sockaddr_in6 { short sin6_family; unsigned short sin6_port; unsigned sin6_flowinfo; struct in6_addr sin6_addr; unsigned sin6_scope_id; };
struct sockaddr_storage { short ss_family; char neo98_pad1[6]; long long neo98_align; char neo98_pad2[112]; };
struct linger { unsigned short l_onoff, l_linger; };
struct ip_mreq { struct in_addr imr_multiaddr, imr_interface; };
struct addrinfo
{
    int ai_flags, ai_family, ai_socktype, ai_protocol;
    size_t ai_addrlen;
    char *ai_canonname;
    struct sockaddr *ai_addr;
    struct addrinfo *ai_next;
};
struct hostent { char *h_name; char **h_aliases; short h_addrtype, h_length; char **h_addr_list; };
#define h_addr h_addr_list[0]
struct pollfd { int fd; short events, revents; };
struct ifaddrs
{
    struct ifaddrs *ifa_next;
    char *ifa_name;
    unsigned ifa_flags;
    struct sockaddr *ifa_addr, *ifa_netmask, *ifa_broadaddr;
    void *ifa_data;
};
#define ifa_dstaddr ifa_broadaddr

#define AF_UNSPEC 0
#define AF_INET 2
#define AF_INET6 23
#define PF_UNSPEC AF_UNSPEC
#define PF_INET AF_INET
#define PF_INET6 AF_INET6
#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_RAW 3
#define IPPROTO_IP 0
#define IPPROTO_ICMP 1
#define IPPROTO_TCP 6
#define IPPROTO_UDP 17
#define IPPROTO_IPV6 41
#define INADDR_ANY 0u
#define INADDR_LOOPBACK 0x7f000001u
#define INADDR_BROADCAST 0xffffffffu
#define INADDR_NONE 0xffffffffu
#define SOL_SOCKET 0xffff
#define SO_DEBUG 0x0001
#define SO_ACCEPTCONN 0x0002
#define SO_REUSEADDR 0x0004
#define SO_KEEPALIVE 0x0008
#define SO_DONTROUTE 0x0010
#define SO_BROADCAST 0x0020
#define SO_LINGER 0x0080
#define SO_OOBINLINE 0x0100
#define SO_SNDBUF 0x1001
#define SO_RCVBUF 0x1002
#define SO_SNDTIMEO 0x1005
#define SO_RCVTIMEO 0x1006
#define SO_ERROR 0x1007
#define SO_TYPE 0x1008
#define SOMAXCONN 0x7fffffff
#define TCP_NODELAY 1
#define IP_OPTIONS 1
#define IP_HDRINCL 2
#define IP_TOS 3
#define IP_TTL 4
#define IP_DONTFRAG 14
#define IP_MULTICAST_IF 9
#define IP_MULTICAST_TTL 10
#define IP_MULTICAST_LOOP 11
#define IP_ADD_MEMBERSHIP 12
#define IP_DROP_MEMBERSHIP 13
#define MSG_OOB 1
#define MSG_PEEK 2
#define MSG_DONTROUTE 4
#define MSG_WAITALL 8
#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2
#define FIONREAD 0x4004667fu
#define FIONBIO 0x8004667eu
#define SIOCATMARK 0x40047307u
#define AI_PASSIVE 1
#define AI_CANONNAME 2
#define AI_NUMERICHOST 4
#define NI_MAXHOST 1025
#define NI_MAXSERV 32
#define NI_NOFQDN 1
#define NI_NUMERICHOST 2
#define NI_NAMEREQD 4
#define NI_NUMERICSERV 8
#define NI_DGRAM 16
#define EAI_AGAIN 11002
#define EAI_BADFLAGS 10022
#define EAI_FAIL 11003
#define EAI_FAMILY 10047
#define EAI_MEMORY 8
#define EAI_NONAME 11001
#define EAI_SERVICE 10109
#define EAI_SOCKTYPE 10044
#define INET_ADDRSTRLEN 16
#define INET6_ADDRSTRLEN 46
#define POLLIN 0x001
#define POLLPRI 0x002
#define POLLOUT 0x004
#define POLLERR 0x008
#define POLLHUP 0x010
#define POLLNVAL 0x020
#define POLLRDNORM POLLIN
#define POLLWRNORM POLLOUT
#define IFF_UP 0x1
#define IFF_BROADCAST 0x2
#define IFF_LOOPBACK 0x8
#define IFF_POINTOPOINT 0x10
#define IFF_RUNNING 0x40
#define IFF_MULTICAST 0x1000
#define IF_NAMESIZE 256
// errno values MinGW has no name for.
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

#ifdef __cplusplus
extern "C" {
#endif
int neo98_posix_socket(int family, int type, int protocol);
int neo98_posix_bind(int fd, const struct sockaddr *address, socklen_t length);
int neo98_posix_listen(int fd, int backlog);
int neo98_posix_accept(int fd, struct sockaddr *address, socklen_t *length);
int neo98_posix_connect(int fd, const struct sockaddr *address, socklen_t length);
long long neo98_posix_send(int fd, const void *data, size_t bytes, int flags);
long long neo98_posix_sendto(int fd, const void *data, size_t bytes, int flags, const struct sockaddr *address, socklen_t length);
long long neo98_posix_recv(int fd, void *data, size_t bytes, int flags);
long long neo98_posix_recvfrom(int fd, void *data, size_t bytes, int flags, struct sockaddr *address, socklen_t *length);
int neo98_posix_shutdown(int fd, int how);
int neo98_posix_getsockname(int fd, struct sockaddr *address, socklen_t *length);
int neo98_posix_getpeername(int fd, struct sockaddr *address, socklen_t *length);
int neo98_posix_getsockopt(int fd, int level, int name, void *value, socklen_t *length);
int neo98_posix_setsockopt(int fd, int level, int name, const void *value, socklen_t length);
int neo98_posix_ioctl(int fd, unsigned long request, void *argument);
int neo98_posix_sockatmark(int fd);
int neo98_posix_poll(struct pollfd *set, nfds_t count, int milliseconds);
int neo98_posix_getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **result);
void neo98_posix_freeaddrinfo(struct addrinfo *list);
int neo98_posix_getnameinfo(const struct sockaddr *address, socklen_t length, char *host, unsigned host_bytes, char *service, unsigned service_bytes, int flags);
const char *neo98_posix_gai_strerror(int error);
struct hostent *neo98_posix_gethostbyname(const char *name);
int neo98_posix_inet_pton(int family, const char *text, void *address);
const char *neo98_posix_inet_ntop(int family, const void *address, char *text, socklen_t bytes);
int neo98_posix_getifaddrs(struct ifaddrs **list);
void neo98_posix_freeifaddrs(struct ifaddrs *list);
unsigned neo98_posix_if_nametoindex(const char *name);
#ifdef __cplusplus
}
static inline int socket(int family, int type, int protocol) { return neo98_posix_socket(family, type, protocol); }
static inline int bind(int fd, const struct sockaddr *address, socklen_t length) { return neo98_posix_bind(fd, address, length); }
static inline int listen(int fd, int backlog) { return neo98_posix_listen(fd, backlog); }
static inline int accept(int fd, struct sockaddr *address, socklen_t *length) { return neo98_posix_accept(fd, address, length); }
static inline int connect(int fd, const struct sockaddr *address, socklen_t length) { return neo98_posix_connect(fd, address, length); }
static inline ssize_t send(int fd, const void *data, size_t bytes, int flags) { return (ssize_t)neo98_posix_send(fd, data, bytes, flags); }
static inline ssize_t sendto(int fd, const void *data, size_t bytes, int flags, const struct sockaddr *address, socklen_t length) { return (ssize_t)neo98_posix_sendto(fd, data, bytes, flags, address, length); }
static inline ssize_t recv(int fd, void *data, size_t bytes, int flags) { return (ssize_t)neo98_posix_recv(fd, data, bytes, flags); }
static inline ssize_t recvfrom(int fd, void *data, size_t bytes, int flags, struct sockaddr *address, socklen_t *length) { return (ssize_t)neo98_posix_recvfrom(fd, data, bytes, flags, address, length); }
static inline int shutdown(int fd, int how) { return neo98_posix_shutdown(fd, how); }
static inline int getsockname(int fd, struct sockaddr *address, socklen_t *length) { return neo98_posix_getsockname(fd, address, length); }
static inline int getpeername(int fd, struct sockaddr *address, socklen_t *length) { return neo98_posix_getpeername(fd, address, length); }
static inline int getsockopt(int fd, int level, int name, void *value, socklen_t *length) { return neo98_posix_getsockopt(fd, level, name, value, length); }
static inline int setsockopt(int fd, int level, int name, const void *value, socklen_t length) { return neo98_posix_setsockopt(fd, level, name, value, length); }
static inline int ioctl(int fd, unsigned long request, void *argument = nullptr) { return neo98_posix_ioctl(fd, request, argument); }
static inline int sockatmark(int fd) { return neo98_posix_sockatmark(fd); }
static inline int poll(struct pollfd *set, nfds_t count, int milliseconds) { return neo98_posix_poll(set, count, milliseconds); }
static inline int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **result) { return neo98_posix_getaddrinfo(node, service, hints, result); }
static inline void freeaddrinfo(struct addrinfo *list) { neo98_posix_freeaddrinfo(list); }
static inline int getnameinfo(const struct sockaddr *address, socklen_t length, char *host, unsigned host_bytes, char *service, unsigned service_bytes, int flags) { return neo98_posix_getnameinfo(address, length, host, host_bytes, service, service_bytes, flags); }
static inline const char *gai_strerror(int error) { return neo98_posix_gai_strerror(error); }
static inline struct hostent *gethostbyname(const char *name) { return neo98_posix_gethostbyname(name); }
static inline int inet_pton(int family, const char *text, void *address) { return neo98_posix_inet_pton(family, text, address); }
static inline const char *inet_ntop(int family, const void *address, char *text, socklen_t bytes) { return neo98_posix_inet_ntop(family, address, text, bytes); }
static inline in_addr_t inet_addr(const char *text) { struct in_addr a; return neo98_posix_inet_pton(AF_INET, text, &a) == 1 ? a.s_addr : INADDR_NONE; }
static inline int getifaddrs(struct ifaddrs **list) { return neo98_posix_getifaddrs(list); }
static inline void freeifaddrs(struct ifaddrs *list) { neo98_posix_freeifaddrs(list); }
static inline unsigned if_nametoindex(const char *name) { return neo98_posix_if_nametoindex(name); }
static inline unsigned short htons(unsigned short value) { return __builtin_bswap16(value); }
static inline unsigned short ntohs(unsigned short value) { return __builtin_bswap16(value); }
static inline unsigned htonl(unsigned value) { return __builtin_bswap32(value); }
static inline unsigned ntohl(unsigned value) { return __builtin_bswap32(value); }
#endif
#endif
