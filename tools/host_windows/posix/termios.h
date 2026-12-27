// SPDX-License-Identifier: GPL-2.0-or-later
// The serial line settings of tools/host_comm.h. The Windows host has no
// serial device behind them yet (posix_process.cpp answers ENOTTY); the TCP
// endpoints of a COM port do not come through here.
#pragma once
#ifdef _WIN32
#include "neo98_posix.h"
#include "neo98_posix_net.h"
typedef unsigned tcflag_t;
typedef unsigned char cc_t;
typedef unsigned speed_t;
#define NCCS 32
struct termios { tcflag_t c_iflag, c_oflag, c_cflag, c_lflag; cc_t c_cc[NCCS]; speed_t c_ispeed, c_ospeed; };
#define VTIME 5
#define VMIN 6
#define B0 0
#define B300 300
#define B600 600
#define B1200 1200
#define B2400 2400
#define B4800 4800
#define B9600 9600
#define B19200 19200
#define B38400 38400
#define B57600 57600
#define B115200 115200
#define B230400 230400
#define CSIZE 0x0030
#define CS5 0x0000
#define CS6 0x0010
#define CS7 0x0020
#define CS8 0x0030
#define CSTOPB 0x0040
#define CREAD 0x0080
#define PARENB 0x0100
#define PARODD 0x0200
#define HUPCL 0x0400
#define CLOCAL 0x0800
#define CRTSCTS 0x80000000u
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
#define TCIFLUSH 0
#define TCOFLUSH 1
#define TCIOFLUSH 2
#define TIOCMGET 0x5415
#define TIOCMBIS 0x5416
#define TIOCMBIC 0x5417
#define TIOCMSET 0x5418
#define TIOCSBRK 0x5427
#define TIOCCBRK 0x5428
#define TIOCM_DTR 0x002
#define TIOCM_RTS 0x004
#define TIOCM_CTS 0x020
#define TIOCM_CD 0x040
#define TIOCM_CAR TIOCM_CD
#define TIOCM_RI 0x080
#define TIOCM_RNG TIOCM_RI
#define TIOCM_DSR 0x100
#ifdef __cplusplus
extern "C" {
#endif
int neo98_posix_tcgetattr(int fd, struct termios *settings);
int neo98_posix_tcsetattr(int fd, int when, const struct termios *settings);
#ifdef __cplusplus
}
static inline int tcgetattr(int fd, struct termios *settings) { return neo98_posix_tcgetattr(fd, settings); }
static inline int tcsetattr(int fd, int when, const struct termios *settings) { return neo98_posix_tcsetattr(fd, when, settings); }
static inline void cfmakeraw(struct termios *settings) { settings->c_iflag = settings->c_oflag = settings->c_lflag = 0; settings->c_cflag = (settings->c_cflag & ~(tcflag_t)(CSIZE | PARENB)) | CS8; }
static inline int cfsetspeed(struct termios *settings, speed_t speed) { settings->c_ispeed = settings->c_ospeed = speed; return 0; }
static inline int cfsetispeed(struct termios *settings, speed_t speed) { settings->c_ispeed = speed; return 0; }
static inline int cfsetospeed(struct termios *settings, speed_t speed) { settings->c_ospeed = speed; return 0; }
static inline int tcflush(int, int) { return 0; }
static inline int tcdrain(int) { return 0; }
static inline int tcsendbreak(int, int) { return 0; }
#endif
#endif
