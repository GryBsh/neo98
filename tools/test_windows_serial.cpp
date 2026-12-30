// SPDX-License-Identifier: GPL-2.0-or-later
// The serial devices of the Windows host (tools/host_windows/posix_serial.cpp)
// through the calls tools/host_comm.h makes, and through host_comm.h itself.
// A PC rarely has a COM port, and no test may count on one: the far end is a
// named pipe tools/test_windows_serial.py serves, which the layer takes as a
// serial device without lines. Of a COM port the test checks what needs no
// port: how its line format is read from a termios, and that a port the PC
// does not have is a port with no cable.
#include "host_comm.h"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

extern "C" int neo98_posix_serial_format(const void *settings, void *out);
struct Format { unsigned baud, data_bits, parity, stop_bits, cts_flow; };
static int failures = 0;
static void Check(bool okay, const char *what)
{
    printf("%s %s\n", okay ? "ok  " : "FAIL", what);
    fflush(stdout);
    if (!okay) ++failures;
}
// The line format of a COM port as host_comm.h asks for it (ApplyFormat),
// in the numbers of the DCB of Windows.
static std::string Asked(unsigned baud, unsigned data_bits, unsigned parity, unsigned stop_bits)
{
    termios t{};
    cfmakeraw(&t);
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | PARODD | CSTOPB | CRTSCTS);
    t.c_cflag |= data_bits == 5 ? CS5 : data_bits == 6 ? CS6 : data_bits == 7 ? CS7 : CS8;
    if (parity == 1) t.c_cflag |= PARENB | PARODD;
    else if (parity) t.c_cflag |= PARENB;
    if (stop_bits == 2) t.c_cflag |= CSTOPB;
    cfsetspeed(&t, baud);
    Format format{};
    const int result = neo98_posix_serial_format(&t, &format);
    char text[96];
    snprintf(text, sizeof text, "%d:%u,%u,%u,%u,%u", result, format.baud, format.data_bits, format.parity, format.stop_bits,
             format.cts_flow);
    return text;
}
static std::string Block(size_t bytes)
{
    std::string block(bytes, 0);
    for (size_t i = 0; i < bytes; ++i) block[i] = char('a' + i % 23);
    return block;
}

// The calls themselves: argv[1] is the pipe.
static void Calls(const char *pipe)
{
    const int fd = open(pipe, O_RDWR | O_NOCTTY | O_NONBLOCK);
    Check(fd >= 0, "a named pipe opens as a serial device");
    if (fd < 0) return;
    termios t{};
    int bits = 0;
    char buffer[4096];
    Check(tcgetattr(fd, &t) < 0 && errno == ENOTTY, "a pipe has no line format");
    Check(ioctl(fd, TIOCMGET, &bits) < 0, "and no modem lines");
    Check(read(fd, buffer, sizeof buffer) < 0 && errno == EAGAIN, "a read with nothing there does not wait");
    Check(write(fd, "ready\n", 6) == 6, "a write is taken");
    pollfd wait{fd, POLLIN, 0};
    Check(poll(&wait, 1, 5000) == 1 && (wait.revents & POLLIN), "poll sees the answer of the far end");
    Check(read(fd, buffer, sizeof buffer) == 6 && !memcmp(buffer, "hello\n", 6), "the answer is read");
    // More than the far end takes at once: it starts to read after a while.
    const std::string block = Block(300000);
    size_t sent = 0;
    unsigned waits = 0;
    while (sent < block.size())
    {
        const int n = (int)write(fd, block.data() + sent, unsigned(block.size() - sent));
        if (n > 0) { sent += size_t(n); continue; }
        if (n < 0 && errno == EAGAIN)
        {
            ++waits;
            pollfd out{fd, POLLOUT, 0};
            poll(&out, 1, 1000);
            continue;
        }
        break;
    }
    Check(sent == block.size(), "a large block goes out in parts");
    Check(waits > 0, "a write the far end does not take yet does not wait: it says so");
    std::string back;
    for (int turns = 0; back.size() < block.size() && turns < 20000; ++turns)
    {
        const int n = (int)read(fd, buffer, sizeof buffer);
        if (n > 0) { back.append(buffer, size_t(n)); continue; }
        if (n < 0 && errno == EAGAIN)
        {
            pollfd in{fd, POLLIN, 0};
            poll(&in, 1, 1000);
            continue;
        }
        break;
    }
    Check(back == block, "and comes back whole");
    Check(write(fd, "bye\n", 4) == 4, "the far end is told to go");
    bool gone = false;
    for (int turns = 0; turns < 500 && !gone; ++turns)
    {
        const int n = (int)read(fd, buffer, sizeof buffer);
        if (n < 0 && errno != EAGAIN) gone = true;
        else usleep(10000);
    }
    Check(gone, "a far end that went away is a read that fails");
    Check(close(fd) == 0, "the device closes");
    Check(read(fd, buffer, 1) < 0 && errno == EBADF, "and its descriptor is none afterwards");
}

// The same far end behind COM2 of the machine, as a program of Windows 98
// reaches it: argv[2] is a second pipe.
static void Port(const char *pipe)
{
    HostComm::Ports ports;
    ports.Install();
    const CommHost::Provider *provider = CommHost::Current();
    const unsigned long long holder = CommHost::ProcessHolder(7);
    Check(provider && !CommHost::Attached(1), "COM2 has no endpoint at first");
    Check(ports.Attach(0, "COM250") && ports.Attach(1, pipe) && CommHost::Attached(1), "the menu gives COM1 and COM2 an endpoint");
    Check(provider->Open(provider->owner, 0, holder) && !ports.Connected(0), "a COM port the PC does not have is a port with no cable");
    const unsigned char lost[] = "lost";
    provider->Write(provider->owner, 0, lost, 4);
    Check(ports.Seen(0).lost == 4 && ports.Seen(0).sent == 0, "what is sent there is lost");
    provider->Close(provider->owner, 0, holder);
    Check(provider->Open(provider->owner, 1, holder) && ports.Connected(1), "COM2 connects to the pipe");
    Check(!provider->Open(provider->owner, 1, CommHost::ProcessHolder(8)), "a second holder is refused");
    Check(!ports.Attach(1, ""), "and the menu cannot change the port while a program has it");
    provider->Configure(provider->owner, 1, 9600, 8, 0, 0);
    provider->Control(provider->owner, 1, true, true, false);
    Check(provider->Lines(provider->owner, 1) == (CommHost::Cts | CommHost::Dsr | CommHost::Carrier),
          "a pipe is a cable with CTS, DSR and carrier");
    const std::string block = Block(200000);
    provider->Write(provider->owner, 1, reinterpret_cast<const unsigned char *>("ready\n"), 6);
    provider->Write(provider->owner, 1, reinterpret_cast<const unsigned char *>(block.data()), unsigned(block.size()));
    Check(provider->Pending(provider->owner, 1) > 0, "what the far end does not take yet waits in the queue");
    std::string back;
    unsigned char buffer[4096];
    for (int turns = 0; back.size() < 6 + block.size() && turns < 3000; ++turns)
    {
        const unsigned n = provider->Read(provider->owner, 1, buffer, sizeof buffer);
        if (n) back.append(reinterpret_cast<const char *>(buffer), n);
        else usleep(10000);
    }
    Check(back == "hello\n" + block, "the answer and the block come back whole");
    Check(provider->Pending(provider->owner, 1) == 0 && ports.Seen(1).sent == 6 + block.size() && ports.Seen(1).lost == 0,
          "nothing was lost on the way out");
    provider->Write(provider->owner, 1, reinterpret_cast<const unsigned char *>("bye\n"), 4);
    provider->Close(provider->owner, 1, holder);
    Check(!ports.Connected(1) && ports.Attach(1, "") && !CommHost::Attached(1), "after the program closed it the port can be taken away");
}

int main(int argc, char **argv)
{
    Check(Asked(9600, 8, 0, 0) == "0:9600,8,0,0,0", "9600 baud, 8 data bits, no parity, 1 stop bit");
    Check(Asked(115200, 7, 2, 0) == "0:115200,7,2,0,0", "115200 baud, 7 data bits, even parity");
    Check(Asked(300, 7, 1, 2) == "0:300,7,1,2,0", "300 baud, odd parity, 2 stop bits");
    Check(Asked(1200, 5, 0, 2) == "0:1200,5,0,1,0", "2 stop bits after 5 data bits are one and a half");
    Check(Asked(57600, 6, 0, 0) == "0:57600,6,0,0,0", "6 data bits");
    Check(open("COM250", O_RDWR | O_NOCTTY | O_NONBLOCK) < 0 && errno == ENOENT, "a COM port the PC does not have is not there");
    Check(open("\\\\.\\COM251", O_RDWR | O_NONBLOCK) < 0 && errno == ENOENT, "nor one named with its device prefix");
    if (argc > 1) Calls(argv[1]);
    if (argc > 2) Port(argv[2]);
    printf("WINDOWS SERIAL %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
