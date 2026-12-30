// SPDX-License-Identifier: GPL-2.0-or-later
// What the PC has for the devices service of Windows 98, in the words of the
// service (tools/host_devices/windows.cpp): the Win32 calls behind them are
// in devices_shell.cpp, which is compiled without the POSIX layer, as
// window_shell.cpp is. Plain types only, so that both sides read this file.
// docs/WINDOWS-HOST.md.
#pragma once
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace WindowsDevices
{
// A drive of the PC with a medium in it that the person can take out: a
// stick, a memory card, a floppy disk, a disc or a mounted disc image. A
// fixed disk on USB is not among them: Windows calls it a fixed disk, and a
// backup disk that is always connected is no medium for Windows 98 to write
// on by itself; --drive gives it to Windows 98 when the person wants that.
struct Volume
{
    std::string root;   // "E:/"
    std::string name;   // the label, or what the drive is
    unsigned serial = 0; // of the medium: another disc in the same drive is another medium
    bool optical = false, floppy = false, readonly = false;
};
std::vector<Volume> Volumes();
// Takes the medium out, as Eject of the PC does. 0, or the error of Windows
// with a sentence for Windows 98.
unsigned Eject(const std::string &root, std::string &message);

// A device on USB, without the hubs.
struct Usb
{
    std::string id, name, kind; // kind: "Input device", "Drive", "Camera", "USB device"
    unsigned vendor = 0, product = 0;
};
std::vector<Usb> UsbDevices();

// The cameras of the PC, found without opening one.
struct Camera { std::string id, name; };
std::vector<Camera> Cameras();
// A running camera: pictures of 32-bit BGRA rows, the first row on top.
class Capture
{
  public:
    Capture();
    ~Capture();
    // 0, or the error for Windows 98 with a sentence: 5 access is switched
    // off in Windows, 21 the camera does not open.
    unsigned Start(const std::string &id, std::string &message);
    void Stop();
    // The newest picture when it is another one than `sequence` names.
    bool Read(std::vector<unsigned char> &pixels, unsigned &width, unsigned &height, unsigned &sequence);

  private:
    struct State;
    std::unique_ptr<State> state;
};

// The wireless adapters of the PC and what the chosen one sees.
struct Network
{
    std::string ssid, name, profile; // the bytes of the name, the name as text, the saved profile
    unsigned signal = 0;             // 0 to 100
    bool active = false, saved = false, secure = false, enterprise = false, sae = false, wep = false;
};
struct Wireless
{
    std::vector<std::string> adapters;
    bool on = false, connected = false;
    std::string name;       // of the network it is connected to
    unsigned bitrate = 0;   // kbit/s
    unsigned address = 0;   // IPv4, the first byte in the low byte
    std::vector<Network> networks;
    std::string message;    // why there is nothing to show
};
Wireless Networks(unsigned adapter);
enum class WirelessAction { Scan, Disconnect, On, Off, Connect, Forget };
// Connect: `network` with its key (empty: the saved one), `keep` saves the
// profile on the PC; a network that does not announce itself has `hidden`.
// `cancelled` ends the wait for a connection.
struct WirelessRequest
{
    WirelessAction action = WirelessAction::Scan;
    unsigned adapter = 0;
    Network network;
    std::string key;
    bool keep = false, hidden = false;
    const std::atomic<bool> *cancelled = nullptr;
};
unsigned Perform(const WirelessRequest &request, std::string &message);
} // namespace WindowsDevices
