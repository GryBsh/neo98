// SPDX-License-Identifier: GPL-2.0-or-later
// The devices of a Windows PC for the devices service: the drives with a
// medium that can be taken out, the devices on USB, the cameras and the
// wireless adapters. The calls to Windows are in
// tools/host_windows/devices_shell.cpp; this file puts what they find into
// the words of the service. docs/WINDOWS-HOST.md.
#include "platform.h"
#include "../host_windows/devices_shell.h"
#include <algorithm>
#include <cstring>
namespace HostDeviceService
{
namespace
{
class Windows final : public Platform
{
    std::atomic<bool> cancelled{false};
    std::map<unsigned, Medium> media;
    std::map<unsigned, WindowsDevices::Network> networks;
    std::map<unsigned, std::string> cameras;
    unsigned adapter = 0; // the index into the sorted adapter names Windows 98 uses
    WindowsDevices::Capture capture;
    std::vector<unsigned char> picture;
    unsigned picture_sequence = 0;

    void Wifi(AH_Status &out)
    {
        out.features |= AH_WIFI;
        const auto wireless = WindowsDevices::Networks(adapter);
        out.adapters = unsigned(std::min<size_t>(wireless.adapters.size(), AH_MAX_ADAPTERS));
        for (unsigned i = 0; i < out.adapters; ++i) Text(out.adapter_name[i], wireless.adapters[i]);
        if (adapter >= out.adapters) adapter = 0;
        out.adapter = adapter;
        out.wifi_on = wireless.on;
        out.wifi_connected = wireless.connected;
        Text(out.wifi_name, wireless.name);
        out.wifi_bitrate = wireless.bitrate;
        out.wifi_address = wireless.address;
        networks.clear();
        for (const auto &found : wireless.networks)
        {
            const unsigned id = Id("wifi:" + found.ssid);
            if (networks.count(id) || out.networks == AH_MAX_NETWORKS) continue;
            auto &n = out.network[out.networks++];
            n.id = id;
            n.ssid_bytes = unsigned(found.ssid.size());
            memcpy(n.ssid, found.ssid.data(), found.ssid.size());
            Text(n.name, found.name);
            n.signal = found.signal;
            n.flags = (found.active ? AH_NET_ACTIVE : 0u) | (found.saved ? AH_NET_SAVED : 0u) | (found.secure ? AH_NET_SECURE : 0u) |
                      (found.enterprise ? AH_NET_ENTERPRISE : 0u) | (found.sae ? AH_NET_SAE : 0u) | (found.wep ? AH_NET_WEP : 0u);
            networks[id] = found;
        }
        if (!wireless.message.empty()) Text(out.message, wireless.message);
    }

  public:
    void Cancel() override { cancelled = true; }
    void Refresh(AH_Status &out, std::map<unsigned, Medium> &result) override
    {
        out.features |= AH_MEDIA | AH_USB;
        if (wifi) Wifi(out);
        media.clear();
        for (const auto &volume : WindowsDevices::Volumes())
        {
            Medium m;
            m.path = volume.root;
            // Another disc in the same drive is another medium.
            m.id = Id("media:" + volume.root + std::to_string(volume.serial));
            m.name = volume.name;
            m.flags = AH_MEDIA_MOUNTED | (volume.readonly ? AH_MEDIA_READONLY : 0u) |
                      (volume.optical ? AH_MEDIA_OPTICAL | AH_MEDIA_READONLY : 0u) | (volume.floppy ? AH_MEDIA_FLOPPY : 0u);
            media[m.id] = m;
            result[m.id] = m;
            if (out.media < AH_MAX_MEDIA)
            {
                auto &entry = out.medium[out.media++];
                entry.id = m.id;
                entry.flags = m.flags;
                Text(entry.name, m.name);
            }
        }
        for (const auto &found : WindowsDevices::UsbDevices())
        {
            if (out.devices == AH_MAX_DEVICES) break;
            auto &d = out.device[out.devices++];
            d.id = Id("usb:" + found.id);
            d.vendor = found.vendor;
            d.product = found.product;
            Text(d.name, found.name);
            Text(d.kind, found.kind);
        }
        cameras.clear();
        for (const auto &found : WindowsDevices::Cameras())
        {
            const unsigned id = Id("camera:" + found.id);
            cameras[id] = found.id;
            out.features |= AH_CAMERA;
            if (!out.camera_id) out.camera_id = id;
            if (out.devices < AH_MAX_DEVICES)
            {
                auto &d = out.device[out.devices++];
                d.id = id;
                Text(d.name, found.name);
                Text(d.kind, "Camera");
            }
        }
    }
    unsigned Mount(unsigned id, std::string &path, std::string &) override
    {
        const auto found = media.find(id);
        if (found == media.end()) return 1167;
        path = found->second.path;
        return 0;
    }
    unsigned Eject(unsigned id, std::string &message) override
    {
        const auto found = media.find(id);
        if (found == media.end()) return 1167;
        return WindowsDevices::Eject(found->second.path, message);
    }
    unsigned Action(const AH_Request &request, std::string &message) override
    {
        if (request.action == AH_CAMERA_START)
        {
            const auto found = cameras.find(request.id);
            if (found == cameras.end()) return 1167;
            picture_sequence = 0;
            return capture.Start(found->second, message);
        }
        if (request.action == AH_CAMERA_STOP)
        {
            capture.Stop();
            return 0;
        }
        if (request.action == AH_SELECT_ADAPTER)
        {
            adapter = request.id < AH_MAX_ADAPTERS ? request.id : 0;
            return 0;
        }
        WindowsDevices::WirelessRequest wanted;
        wanted.adapter = adapter;
        wanted.cancelled = &cancelled;
        using Kind = WindowsDevices::WirelessAction;
        switch (request.action)
        {
        case AH_SCAN: wanted.action = Kind::Scan; break;
        case AH_DISCONNECT: wanted.action = Kind::Disconnect; break;
        case AH_WIFI_ON: wanted.action = Kind::On; break;
        case AH_WIFI_OFF: wanted.action = Kind::Off; break;
        case AH_CONNECT_HIDDEN:
        {
            const auto length = strnlen(request.ssid, 32);
            if (!length) return 87;
            wanted.action = Kind::Connect;
            wanted.network.ssid.assign(request.ssid, length);
            wanted.network.name = wanted.network.ssid;
            wanted.network.secure = request.flags & AH_HIDDEN_SECURE;
            wanted.key = wanted.network.secure ? request.password : "";
            wanted.keep = request.flags & AH_HIDDEN_SAVE;
            wanted.hidden = true;
            break;
        }
        case AH_CONNECT:
        case AH_FORGET:
        {
            const auto found = networks.find(request.id);
            if (found == networks.end()) return 1167;
            wanted.action = request.action == AH_CONNECT ? Kind::Connect : Kind::Forget;
            wanted.network = found->second;
            wanted.key = request.password;
            wanted.keep = request.flags & 1;
            break;
        }
        default: return 50;
        }
        const unsigned error = WindowsDevices::Perform(wanted, message);
        // The key was in this request only.
        volatile char *secret = wanted.key.data();
        for (size_t i = 0; i < wanted.key.size(); ++i) secret[i] = 0;
        return error;
    }
    void CameraTick(AH_Frame &out) override
    {
        unsigned width = 0, height = 0;
        if (capture.Read(picture, width, height, picture_sequence)) CopyFrame(out, picture.data(), width, height, width * 4);
    }
};
} // namespace
std::unique_ptr<Platform> MakePlatform() { return std::make_unique<Windows>(); }
// Windows asks nobody before a program looks for networks: what a person
// switched off in its Settings stays off, and the service says so.
void RequestPermission(unsigned) {}
} // namespace HostDeviceService
