// SPDX-License-Identifier: GPL-2.0-or-later
// The Win32 side of tools/host_windows/devices_shell.h: drives with a medium,
// the devices on USB, the cameras and the wireless adapters of the PC.
// Compiled without the POSIX layer. Media Foundation and the wireless service
// are opened by name when they are first needed: an N edition of Windows has
// no Media Foundation and a server no wireless service, and the host must
// start there all the same.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <initguid.h>
#include <winioctl.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <iphlpapi.h>
#include <wlanapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include "devices_shell.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <thread>

namespace WindowsDevices
{
namespace
{
std::string Narrow(const wchar_t *text)
{
    if (!text || !*text) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return {};
    std::string out(size_t(bytes), 0);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), bytes, nullptr, nullptr);
    out.pop_back();
    return out;
}
std::wstring Wide(const std::string &text)
{
    if (text.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    if (count <= 0) return {};
    std::wstring out(size_t(count), 0);
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), count);
    return out;
}
std::wstring Upper(std::wstring text)
{
    for (auto &c : text) c = wchar_t(towupper(c));
    return text;
}
std::string Blank(std::string text)
{
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.pop_back();
    size_t first = 0;
    while (first < text.size() && (text[first] == ' ' || text[first] == '\t')) ++first;
    return text.substr(first);
}
std::string Error(const char *sentence, unsigned long error)
{
    char number[32];
    snprintf(number, sizeof number, error > 0xffff ? " (error 0x%08lX)" : " (error %lu)", error);
    return std::string(sentence) + number;
}

// ---- Drives ----------------------------------------------------------------

// Whether the drive has a medium, asked so that the drive does not start to
// turn: the service asks every few seconds.
bool HasMedium(wchar_t letter)
{
    const std::wstring device = std::wstring(L"\\\\.\\") + letter + L":";
    const HANDLE drive = CreateFileW(device.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                     OPEN_EXISTING, 0, nullptr);
    if (drive == INVALID_HANDLE_VALUE) return false;
    DWORD done = 0;
    bool present = DeviceIoControl(drive, IOCTL_STORAGE_CHECK_VERIFY2, nullptr, 0, nullptr, 0, &done, nullptr);
    if (!present)
    {
        // A drive that does not know the question is asked for its volume.
        const DWORD error = GetLastError();
        present = error == ERROR_INVALID_FUNCTION || error == ERROR_NOT_SUPPORTED;
    }
    CloseHandle(drive);
    return present;
}
} // namespace

std::vector<Volume> Volumes()
{
    std::vector<Volume> out;
    // No "There is no disk in the drive" window of Windows for an empty drive.
    DWORD mode = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, &mode);
    wchar_t windows[MAX_PATH] = L"";
    GetWindowsDirectoryW(windows, MAX_PATH);
    const DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
    {
        if (!(drives >> i & 1)) continue;
        const wchar_t letter = wchar_t(L'A' + i);
        const wchar_t root[] = {letter, L':', L'\\', 0};
        const UINT type = GetDriveTypeW(root);
        if ((type != DRIVE_REMOVABLE && type != DRIVE_CDROM) || wchar_t(towupper(windows[0])) == letter) continue;
        if (!HasMedium(letter)) continue;
        wchar_t label[MAX_PATH + 1] = L"", system[MAX_PATH + 1] = L"";
        DWORD serial = 0, length = 0, flags = 0;
        if (!GetVolumeInformationW(root, label, MAX_PATH + 1, &serial, &length, &flags, system, MAX_PATH + 1)) continue;
        Volume volume;
        volume.root = {char('A' + i), ':', '/'};
        volume.serial = serial;
        volume.optical = type == DRIVE_CDROM;
        volume.readonly = volume.optical || (flags & FILE_READ_ONLY_VOLUME);
        // Windows names no floppy drive apart from A: and B: of old; a medium
        // of at most 2.88 MB is a floppy disk, as on the Mac.
        ULARGE_INTEGER total{};
        if (!volume.optical && GetDiskFreeSpaceExW(root, nullptr, &total, nullptr) && total.QuadPart && total.QuadPart <= 2949120)
            volume.floppy = true;
        volume.name = Blank(Narrow(label));
        if (volume.name.empty()) volume.name = volume.optical ? "CD-ROM" : "Removable Disk";
        out.push_back(std::move(volume));
    }
    SetThreadErrorMode(mode, nullptr);
    return out;
}

unsigned Eject(const std::string &root, std::string &message)
{
    if (root.size() < 2) return ERROR_DEVICE_NOT_CONNECTED;
    const std::wstring device = std::wstring(L"\\\\.\\") + wchar_t(root[0]) + L":";
    HANDLE drive = CreateFileW(device.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, 0, nullptr);
    if (drive == INVALID_HANDLE_VALUE)
        drive = CreateFileW(device.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (drive == INVALID_HANDLE_VALUE)
    {
        message = Error("The device cannot be stopped right now.", GetLastError());
        return ERROR_ACCESS_DENIED;
    }
    // The volume is locked first: a program of the PC that still has a file
    // open on it keeps its medium.
    DWORD done = 0;
    bool locked = false;
    for (int i = 0; i < 10 && !locked; ++i)
    {
        locked = DeviceIoControl(drive, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0, &done, nullptr);
        if (!locked) Sleep(100);
    }
    if (!locked)
    {
        CloseHandle(drive);
        message = "The device cannot be stopped because a program on the PC is still using it.";
        return ERROR_BUSY;
    }
    DeviceIoControl(drive, FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr, 0, &done, nullptr);
    PREVENT_MEDIA_REMOVAL removal{FALSE};
    DeviceIoControl(drive, IOCTL_STORAGE_MEDIA_REMOVAL, &removal, sizeof removal, nullptr, 0, &done, nullptr);
    const bool ejected = DeviceIoControl(drive, IOCTL_STORAGE_EJECT_MEDIA, nullptr, 0, nullptr, 0, &done, nullptr);
    const DWORD error = GetLastError();
    CloseHandle(drive);
    if (ejected) return 0;
    message = Error("The device cannot be stopped right now.", error);
    return ERROR_ACCESS_DENIED;
}

// ---- Devices on USB ----------------------------------------------------------

namespace
{
std::wstring Property(HDEVINFO set, SP_DEVINFO_DATA &device, DWORD property)
{
    wchar_t text[1024] = L"";
    DWORD type = 0, needed = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(set, &device, property, &type, reinterpret_cast<BYTE *>(text), sizeof text - 4, &needed))
        return {};
    // A list of strings becomes one text: only words are looked for in it.
    if (type == REG_MULTI_SZ)
    {
        const size_t count = std::min<size_t>(needed / sizeof(wchar_t), std::size(text) - 2);
        std::wstring out(text, count);
        std::replace(out.begin(), out.end(), L'\0', L' ');
        return out;
    }
    return text;
}
// What the interfaces of a device with several are, by the classes of
// Windows: the device itself says only that it has several.
void ChildClasses(DEVINST parent, bool &input, bool &drive)
{
    DEVINST child = 0;
    if (CM_Get_Child(&child, parent, 0) != CR_SUCCESS) return;
    do
    {
        wchar_t name[128] = L"";
        ULONG bytes = sizeof name;
        if (CM_Get_DevNode_Registry_PropertyW(child, CM_DRP_CLASS, nullptr, name, &bytes, 0) == CR_SUCCESS)
        {
            const std::wstring found = Upper(name);
            if (found == L"HIDCLASS" || found == L"KEYBOARD" || found == L"MOUSE") input = true;
            if (found == L"DISKDRIVE" || found == L"WPD") drive = true;
        }
    } while (CM_Get_Sibling(&child, child, 0) == CR_SUCCESS);
}
} // namespace

std::vector<Usb> UsbDevices()
{
    std::vector<Usb> out;
    const HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return out;
    SP_DEVINFO_DATA device{};
    device.cbSize = sizeof device;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &device); ++i)
    {
        wchar_t instance[512] = L"";
        if (!SetupDiGetDeviceInstanceIdW(set, &device, instance, 512, nullptr)) continue;
        const std::wstring id = Upper(instance);
        // A device has a maker and a product number; an interface of a device
        // with several (&MI_) is no device of its own, and a hub is none.
        const auto vendor = id.find(L"VID_"), product = id.find(L"PID_");
        if (vendor == std::wstring::npos || product == std::wstring::npos || id.find(L"&MI_") != std::wstring::npos) continue;
        const std::wstring kinds = Upper(Property(set, device, SPDRP_COMPATIBLEIDS));
        if (kinds.find(L"CLASS_09") != std::wstring::npos) continue;
        Usb found;
        found.id = Narrow(id.c_str());
        found.vendor = unsigned(wcstoul(id.c_str() + vendor + 4, nullptr, 16));
        found.product = unsigned(wcstoul(id.c_str() + product + 4, nullptr, 16));
        // The name the device gives itself; Windows calls many "USB Composite Device".
        wchar_t reported[512] = L"";
        DEVPROPTYPE type = 0;
        if (SetupDiGetDevicePropertyW(set, &device, &DEVPKEY_Device_BusReportedDeviceDesc, &type, reinterpret_cast<BYTE *>(reported),
                                      sizeof reported - 2, nullptr, 0) && type == DEVPROP_TYPE_STRING)
            found.name = Blank(Narrow(reported));
        if (found.name.empty()) found.name = Blank(Narrow(Property(set, device, SPDRP_FRIENDLYNAME).c_str()));
        if (found.name.empty()) found.name = Blank(Narrow(Property(set, device, SPDRP_DEVICEDESC).c_str()));
        if (found.name.empty()) found.name = "USB device";
        const std::wstring service = Upper(Property(set, device, SPDRP_SERVICE));
        bool input = kinds.find(L"CLASS_03") != std::wstring::npos;
        bool drive = kinds.find(L"CLASS_08") != std::wstring::npos || service == L"USBSTOR" || service == L"UASPSTOR";
        const bool camera = kinds.find(L"CLASS_0E") != std::wstring::npos;
        if (!input && !drive && !camera) ChildClasses(device.DevInst, input, drive);
        found.kind = camera ? "Camera" : drive ? "Drive" : input ? "Input device" : "USB device";
        out.push_back(std::move(found));
    }
    SetupDiDestroyDeviceInfoList(set);
    std::sort(out.begin(), out.end(), [](const Usb &a, const Usb &b) { return a.id < b.id; });
    return out;
}

// ---- Cameras -----------------------------------------------------------------

namespace
{
// KSCATEGORY_VIDEO_CAMERA: every camera of Windows is in this group, and the
// path of its entry is the name Media Foundation opens it by.
const GUID VideoCameras = {0xe5323777, 0xf976, 0x4f5b, {0x9b, 0x55, 0xb9, 0x46, 0x99, 0xc4, 0x6e, 0x44}};

struct MediaFoundation
{
    decltype(&MFStartup) Startup = nullptr;
    decltype(&MFCreateAttributes) CreateAttributes = nullptr;
    decltype(&MFCreateMediaType) CreateMediaType = nullptr;
    decltype(&MFCreateDeviceSource) CreateDeviceSource = nullptr;
    decltype(&MFCreateSourceReaderFromMediaSource) CreateReader = nullptr;
    bool ready = false;
    MediaFoundation()
    {
        const HMODULE platform = LoadLibraryW(L"mfplat.dll"), foundation = LoadLibraryW(L"mf.dll"),
                      readers = LoadLibraryW(L"mfreadwrite.dll");
        if (!platform || !foundation || !readers) return;
        Startup = reinterpret_cast<decltype(Startup)>(reinterpret_cast<void *>(GetProcAddress(platform, "MFStartup")));
        CreateAttributes = reinterpret_cast<decltype(CreateAttributes)>(reinterpret_cast<void *>(GetProcAddress(platform, "MFCreateAttributes")));
        CreateMediaType = reinterpret_cast<decltype(CreateMediaType)>(reinterpret_cast<void *>(GetProcAddress(platform, "MFCreateMediaType")));
        CreateDeviceSource = reinterpret_cast<decltype(CreateDeviceSource)>(reinterpret_cast<void *>(GetProcAddress(foundation, "MFCreateDeviceSource")));
        CreateReader = reinterpret_cast<decltype(CreateReader)>(reinterpret_cast<void *>(GetProcAddress(readers, "MFCreateSourceReaderFromMediaSource")));
        ready = Startup && CreateAttributes && CreateMediaType && CreateDeviceSource && CreateReader &&
                SUCCEEDED(Startup(MF_VERSION, MFSTARTUP_LITE));
    }
    static MediaFoundation &Get()
    {
        static MediaFoundation only;
        return only;
    }
};
// COM for the thread that calls: the worker of the service and the reader of
// the camera each have their own.
struct ComThread
{
    HRESULT result;
    ComThread() : result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComThread() { if (SUCCEEDED(result)) CoUninitialize(); }
};
// What Windows 98 is told when the camera does not start.
unsigned Failure(HRESULT result, std::string &message)
{
    if (result == E_ACCESSDENIED)
    {
        message = "On the PC, open Settings, click Privacy & security, click Camera, and turn on Camera access and "
                  "Let desktop apps access your camera. Then close Camera and open it again.";
        return ERROR_ACCESS_DENIED;
    }
    if (result == MF_E_HW_MFT_FAILED_START_STREAMING || result == HRESULT(0xC00D3EA3) || result == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION))
        message = "The camera is in use by another program on the PC.";
    else
        message = Error("The camera cannot be opened.", static_cast<unsigned long>(result));
    return ERROR_NOT_READY;
}
// The picture of the camera nearest to the 640x480 that Windows 98 reads:
// that size itself, else the smallest larger one, else the largest. Then
// the reader is asked for 32-bit rows of it.
HRESULT Choose(MediaFoundation &foundation, IMFSourceReader *reader)
{
    const DWORD stream = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    IMFMediaType *best = nullptr;
    unsigned long long best_score = ~0ull;
    for (DWORD i = 0;; ++i)
    {
        IMFMediaType *type = nullptr;
        if (FAILED(reader->GetNativeMediaType(stream, i, &type)) || !type) break;
        UINT64 size = 0;
        type->GetUINT64(MF_MT_FRAME_SIZE, &size);
        const unsigned long long width = size >> 32, height = size & 0xffffffffu, wanted = 640ull * 480;
        const unsigned long long score = width >= 640 && height >= 480 ? width * height - wanted : (1ull << 40) + wanted - width * height;
        if (width && height && score < best_score)
        {
            if (best) best->Release();
            best = type;
            best_score = score;
        }
        else
            type->Release();
    }
    if (best)
    {
        reader->SetCurrentMediaType(stream, nullptr, best);
        best->Release();
    }
    IMFMediaType *output = nullptr;
    HRESULT result = foundation.CreateMediaType(&output);
    if (SUCCEEDED(result)) result = output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(result)) result = output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (SUCCEEDED(result)) result = reader->SetCurrentMediaType(stream, nullptr, output);
    if (output) output->Release();
    if (SUCCEEDED(result)) reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (SUCCEEDED(result)) result = reader->SetStreamSelection(stream, TRUE);
    return result;
}
} // namespace

std::vector<Camera> Cameras()
{
    std::vector<Camera> out;
    const HDEVINFO set = SetupDiGetClassDevsW(&VideoCameras, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return out;
    SP_DEVICE_INTERFACE_DATA entry{};
    entry.cbSize = sizeof entry;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &VideoCameras, i, &entry); ++i)
    {
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &entry, nullptr, 0, &needed, nullptr);
        if (needed < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<unsigned char> bytes(needed);
        auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(bytes.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA device{};
        device.cbSize = sizeof device;
        if (!SetupDiGetDeviceInterfaceDetailW(set, &entry, detail, needed, nullptr, &device)) continue;
        Camera camera;
        camera.id = Narrow(detail->DevicePath);
        camera.name = Blank(Narrow(Property(set, device, SPDRP_FRIENDLYNAME).c_str()));
        if (camera.name.empty()) camera.name = Blank(Narrow(Property(set, device, SPDRP_DEVICEDESC).c_str()));
        if (camera.name.empty()) camera.name = "Camera";
        if (!camera.id.empty()) out.push_back(std::move(camera));
    }
    SetupDiDestroyDeviceInfoList(set);
    std::sort(out.begin(), out.end(), [](const Camera &a, const Camera &b) { return a.id < b.id; });
    return out;
}

struct Capture::State
{
    std::mutex lock;
    std::vector<unsigned char> pixels;
    unsigned width = 0, height = 0, sequence = 0;
    std::thread thread;
    std::atomic<bool> stop{false};
    IMFMediaSource *source = nullptr;
    IMFSourceReader *reader = nullptr;

    // One picture, the first row on top, whatever order the camera has.
    void Store(const BYTE *first, LONG pitch, unsigned w, unsigned h)
    {
        std::lock_guard<std::mutex> guard(lock);
        pixels.resize(size_t(w) * h * 4);
        for (unsigned y = 0; y < h; ++y)
        {
            const BYTE *row = first + ptrdiff_t(y) * pitch;
            unsigned char *out = pixels.data() + size_t(y) * w * 4;
            memcpy(out, row, size_t(w) * 4);
            for (unsigned x = 0; x < w; ++x) out[x * 4 + 3] = 255;
        }
        width = w;
        height = h;
        if (!++sequence) sequence = 1;
    }
    void Size(unsigned &w, unsigned &h, LONG &stride)
    {
        w = h = 0;
        stride = 0;
        IMFMediaType *type = nullptr;
        if (FAILED(reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &type)) || !type) return;
        UINT64 size = 0;
        type->GetUINT64(MF_MT_FRAME_SIZE, &size);
        w = unsigned(size >> 32);
        h = unsigned(size);
        UINT32 rows = 0;
        if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &rows))) stride = LONG(rows);
        type->Release();
    }
    void Run()
    {
        ComThread com;
        unsigned w = 0, h = 0;
        LONG stride = 0;
        Size(w, h, stride);
        while (!stop)
        {
            DWORD stream = 0, flags = 0;
            LONGLONG time = 0;
            IMFSample *sample = nullptr;
            const HRESULT result = reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &stream, &flags, &time, &sample);
            if (FAILED(result) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)))
            {
                if (sample) sample->Release();
                printf("NEO98 HOST camera ended result=0x%08lX flags=0x%lX\n", static_cast<unsigned long>(result), flags);
                fflush(stdout);
                break;
            }
            if (flags & (MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED | MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED)) Size(w, h, stride);
            if (!sample) continue;
            IMFMediaBuffer *buffer = nullptr;
            if (w && h && SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && buffer)
            {
                IMF2DBuffer *plane = nullptr;
                BYTE *first = nullptr, *data = nullptr;
                LONG pitch = 0;
                DWORD length = 0;
                if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&plane))) && plane && SUCCEEDED(plane->Lock2D(&first, &pitch)))
                {
                    if (first && (pitch >= LONG(w * 4) || -pitch >= LONG(w * 4))) Store(first, pitch, w, h);
                    plane->Unlock2D();
                }
                else if (SUCCEEDED(buffer->Lock(&data, nullptr, &length)))
                {
                    // Rows from the bottom up have a negative row length here.
                    const LONG rows = stride ? stride : LONG(w * 4);
                    const size_t step = size_t(rows < 0 ? -rows : rows);
                    if (data && step >= size_t(w) * 4 && length >= step * h)
                        Store(rows < 0 ? data + step * (h - 1) : data, rows, w, h);
                    buffer->Unlock();
                }
                if (plane) plane->Release();
            }
            if (buffer) buffer->Release();
            sample->Release();
        }
    }
};

Capture::Capture() : state(std::make_unique<State>()) {}
Capture::~Capture() { Stop(); }

unsigned Capture::Start(const std::string &id, std::string &message)
{
    Stop();
    auto &foundation = MediaFoundation::Get();
    if (!foundation.ready)
    {
        message = "Windows on the PC has no Media Foundation, which the camera needs. Install the Media Feature Pack.";
        return ERROR_NOT_READY;
    }
    static thread_local ComThread com;
    IMFAttributes *attributes = nullptr, *options = nullptr;
    IMFMediaSource *source = nullptr;
    IMFSourceReader *reader = nullptr;
    HRESULT result = foundation.CreateAttributes(&attributes, 2);
    if (SUCCEEDED(result)) result = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (SUCCEEDED(result)) result = attributes->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, Wide(id).c_str());
    if (SUCCEEDED(result)) result = foundation.CreateDeviceSource(attributes, &source);
    if (attributes) attributes->Release();
    if (SUCCEEDED(result)) result = foundation.CreateAttributes(&options, 1);
    // The reader turns what the camera sends (YUY2, NV12, MJPG) into 32-bit rows.
    if (SUCCEEDED(result)) result = options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (SUCCEEDED(result)) result = foundation.CreateReader(source, options, &reader);
    if (options) options->Release();
    if (SUCCEEDED(result)) result = Choose(foundation, reader);
    if (FAILED(result))
    {
        if (reader) reader->Release();
        if (source)
        {
            source->Shutdown();
            source->Release();
        }
        return Failure(result, message);
    }
    state->source = source;
    state->reader = reader;
    state->stop = false;
    state->thread = std::thread([only = state.get()] { only->Run(); });
    return 0;
}

void Capture::Stop()
{
    if (!state->reader && !state->source) return;
    state->stop = true;
    // Ends a read that waits for a picture.
    if (state->source) state->source->Shutdown();
    if (state->thread.joinable()) state->thread.join();
    if (state->reader) state->reader->Release();
    if (state->source) state->source->Release();
    state->reader = nullptr;
    state->source = nullptr;
    std::lock_guard<std::mutex> guard(state->lock);
    state->pixels.clear();
    state->width = state->height = state->sequence = 0;
}

bool Capture::Read(std::vector<unsigned char> &pixels, unsigned &width, unsigned &height, unsigned &sequence)
{
    std::lock_guard<std::mutex> guard(state->lock);
    if (!state->sequence || state->sequence == sequence || state->pixels.empty()) return false;
    pixels = state->pixels;
    width = state->width;
    height = state->height;
    sequence = state->sequence;
    return true;
}

// ---- Wireless ----------------------------------------------------------------

namespace
{
struct Wlan
{
    decltype(&WlanOpenHandle) OpenHandle = nullptr;
    decltype(&WlanEnumInterfaces) EnumInterfaces = nullptr;
    decltype(&WlanQueryInterface) QueryInterface = nullptr;
    decltype(&WlanSetInterface) SetInterface = nullptr;
    decltype(&WlanGetAvailableNetworkList) GetAvailableNetworkList = nullptr;
    decltype(&WlanScan) Scan = nullptr;
    decltype(&WlanConnect) Connect = nullptr;
    decltype(&WlanDisconnect) Disconnect = nullptr;
    decltype(&WlanSetProfile) SetProfile = nullptr;
    decltype(&WlanDeleteProfile) DeleteProfile = nullptr;
    decltype(&WlanFreeMemory) FreeMemory = nullptr;
    HANDLE client = nullptr;
    bool loaded = false;
    Wlan()
    {
        const HMODULE library = LoadLibraryW(L"wlanapi.dll");
        if (!library) return;
        const auto find = [&](const char *name) { return reinterpret_cast<void *>(GetProcAddress(library, name)); };
        OpenHandle = reinterpret_cast<decltype(OpenHandle)>(find("WlanOpenHandle"));
        EnumInterfaces = reinterpret_cast<decltype(EnumInterfaces)>(find("WlanEnumInterfaces"));
        QueryInterface = reinterpret_cast<decltype(QueryInterface)>(find("WlanQueryInterface"));
        SetInterface = reinterpret_cast<decltype(SetInterface)>(find("WlanSetInterface"));
        GetAvailableNetworkList = reinterpret_cast<decltype(GetAvailableNetworkList)>(find("WlanGetAvailableNetworkList"));
        Scan = reinterpret_cast<decltype(Scan)>(find("WlanScan"));
        Connect = reinterpret_cast<decltype(Connect)>(find("WlanConnect"));
        Disconnect = reinterpret_cast<decltype(Disconnect)>(find("WlanDisconnect"));
        SetProfile = reinterpret_cast<decltype(SetProfile)>(find("WlanSetProfile"));
        DeleteProfile = reinterpret_cast<decltype(DeleteProfile)>(find("WlanDeleteProfile"));
        FreeMemory = reinterpret_cast<decltype(FreeMemory)>(find("WlanFreeMemory"));
        loaded = OpenHandle && EnumInterfaces && QueryInterface && SetInterface && GetAvailableNetworkList && Scan && Connect &&
                 Disconnect && SetProfile && DeleteProfile && FreeMemory;
    }
    // The wireless service of Windows may start after the host; it is asked
    // again until it answers.
    bool Open()
    {
        if (!loaded) return false;
        if (client) return true;
        DWORD version = 0;
        if (OpenHandle(2, nullptr, &version, &client) != ERROR_SUCCESS) client = nullptr;
        return client != nullptr;
    }
    static Wlan &Get()
    {
        static Wlan only;
        return only;
    }
};
struct Adapter
{
    GUID id{};
    std::string name;
    WLAN_INTERFACE_STATE state = wlan_interface_state_not_ready;
};
// The adapters in the order of their names, which is the order Windows 98 numbers them by.
std::vector<Adapter> Adapters(Wlan &wlan)
{
    std::vector<Adapter> out;
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    const DWORD error = wlan.EnumInterfaces(wlan.client, nullptr, &list);
    if (error == ERROR_INVALID_HANDLE) wlan.client = nullptr; // the service started again
    if (error != ERROR_SUCCESS || !list) return out;
    for (DWORD i = 0; i < list->dwNumberOfItems; ++i)
    {
        Adapter adapter;
        adapter.id = list->InterfaceInfo[i].InterfaceGuid;
        adapter.name = Narrow(list->InterfaceInfo[i].strInterfaceDescription);
        adapter.state = list->InterfaceInfo[i].isState;
        out.push_back(std::move(adapter));
    }
    wlan.FreeMemory(list);
    std::sort(out.begin(), out.end(), [](const Adapter &a, const Adapter &b) { return a.name < b.name; });
    if (out.size() > 4) out.resize(4);
    return out;
}
unsigned Address(const GUID &id)
{
    wchar_t wide[64] = L"";
    StringFromGUID2(id, wide, 64);
    const std::string wanted = Narrow(wide);
    ULONG bytes = 16384;
    std::vector<unsigned char> buffer(bytes);
    auto *list = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
    ULONG error = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &bytes);
    if (error == ERROR_BUFFER_OVERFLOW)
    {
        buffer.resize(bytes);
        list = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
        error = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &bytes);
    }
    if (error != ERROR_SUCCESS) return 0;
    for (auto *adapter = list; adapter; adapter = adapter->Next)
    {
        if (!adapter->AdapterName || _stricmp(adapter->AdapterName, wanted.c_str())) continue;
        for (auto *address = adapter->FirstUnicastAddress; address; address = address->Next)
            if (address->Address.lpSockaddr && address->Address.lpSockaddr->sa_family == AF_INET)
            {
                unsigned value = 0;
                memcpy(&value, &reinterpret_cast<sockaddr_in *>(address->Address.lpSockaddr)->sin_addr, 4);
                return value;
            }
    }
    return 0;
}
template <class T> bool Query(Wlan &wlan, const GUID &id, WLAN_INTF_OPCODE what, T &out)
{
    DWORD size = 0;
    void *data = nullptr;
    WLAN_OPCODE_VALUE_TYPE kind = wlan_opcode_value_type_invalid;
    if (wlan.QueryInterface(wlan.client, &id, what, nullptr, &size, &data, &kind) != ERROR_SUCCESS || !data) return false;
    const bool whole = size >= sizeof(T);
    if (whole) memcpy(&out, data, sizeof(T));
    wlan.FreeMemory(data);
    return whole;
}
std::string Escaped(const std::string &text)
{
    std::string out;
    for (const char c : text)
        switch (c)
        {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        default: out += c;
        }
    return out;
}
// The settings of a network as Windows keeps them. A key of 64 hexadecimal
// digits is the key itself, a shorter one the pass phrase.
std::wstring Profile(const Network &network, const std::string &key, bool hidden, bool keep)
{
    std::string hex;
    for (const unsigned char c : network.ssid)
    {
        char two[3];
        snprintf(two, sizeof two, "%02X", c);
        hex += two;
    }
    const bool whole = key.size() == 64 && key.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
    std::string security;
    if (!network.secure)
        security = "<authEncryption><authentication>open</authentication><encryption>none</encryption><useOneX>false</useOneX></authEncryption>";
    else if (network.wep)
        security = "<authEncryption><authentication>open</authentication><encryption>WEP</encryption><useOneX>false</useOneX></authEncryption>"
                   "<sharedKey><keyType>networkKey</keyType><protected>false</protected><keyMaterial>" + Escaped(key) + "</keyMaterial></sharedKey>";
    else
        security = std::string("<authEncryption><authentication>") + (network.sae ? "WPA3SAE" : "WPA2PSK") +
                   "</authentication><encryption>AES</encryption><useOneX>false</useOneX></authEncryption><sharedKey><keyType>" +
                   (whole && !network.sae ? "networkKey" : "passPhrase") + "</keyType><protected>false</protected><keyMaterial>" +
                   Escaped(key) + "</keyMaterial></sharedKey>";
    const std::string text = "<?xml version=\"1.0\"?><WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\"><name>" +
                             Escaped(network.name) + "</name><SSIDConfig><SSID><hex>" + hex + "</hex></SSID><nonBroadcast>" +
                             (hidden ? "true" : "false") + "</nonBroadcast></SSIDConfig><connectionType>ESS</connectionType><connectionMode>" +
                             (keep ? "auto" : "manual") + "</connectionMode><MSM><security>" + security + "</security></MSM></WLANProfile>";
    return Wide(text);
}
unsigned Connect(Wlan &wlan, const Adapter &adapter, const WirelessRequest &request, std::string &message)
{
    const Network &network = request.network;
    if (network.ssid.empty() || network.ssid.size() > 32) return ERROR_INVALID_PARAMETER;
    DOT11_SSID ssid{};
    ssid.uSSIDLength = ULONG(network.ssid.size());
    memcpy(ssid.ucSSID, network.ssid.data(), network.ssid.size());
    WLAN_CONNECTION_PARAMETERS parameters{};
    parameters.pDot11Ssid = &ssid;
    parameters.dot11BssType = dot11_BSS_type_infrastructure;
    std::wstring profile;
    if (request.key.empty() && !network.profile.empty() && !request.hidden)
    {
        // Windows has the settings of this network, with the key.
        parameters.wlanConnectionMode = wlan_connection_mode_profile;
        profile = Wide(network.profile);
    }
    else
    {
        if (network.enterprise)
        {
            message = "Connect to enterprise networks in Windows on the PC first.";
            return ERROR_NOT_SUPPORTED;
        }
        if (network.secure && request.key.empty())
        {
            message = "The network key is needed to connect to this network.";
            return ERROR_INVALID_PASSWORD;
        }
        profile = Profile(network, request.key, request.hidden, request.keep);
        parameters.wlanConnectionMode = wlan_connection_mode_temporary_profile;
        if (request.keep)
        {
            DWORD reason = 0;
            const DWORD error = wlan.SetProfile(wlan.client, &adapter.id, 0, profile.c_str(), nullptr, TRUE, nullptr, &reason);
            if (error != ERROR_SUCCESS)
            {
                message = Error("The settings of the network could not be saved on the PC.", error);
                return ERROR_ACCESS_DENIED;
            }
            parameters.wlanConnectionMode = wlan_connection_mode_profile;
            profile = Wide(network.name);
        }
    }
    parameters.strProfile = profile.c_str();
    const DWORD error = wlan.Connect(wlan.client, &adapter.id, &parameters, nullptr);
    if (error != ERROR_SUCCESS)
    {
        message = Error("Windows cannot connect to this network.", error);
        return ERROR_ACCESS_DENIED;
    }
    // Windows connects on its own time; the answer for Windows 98 waits for
    // the result, at most 20 seconds.
    for (int i = 0; i < 200 && !(request.cancelled && request.cancelled->load()); ++i)
    {
        Sleep(100);
        WLAN_INTERFACE_STATE state = wlan_interface_state_not_ready;
        if (!Query(wlan, adapter.id, wlan_intf_opcode_interface_state, state)) continue;
        if (state == wlan_interface_state_connected)
        {
            WLAN_CONNECTION_ATTRIBUTES now{};
            if (Query(wlan, adapter.id, wlan_intf_opcode_current_connection, now) &&
                now.wlanAssociationAttributes.dot11Ssid.uSSIDLength == ssid.uSSIDLength &&
                !memcmp(now.wlanAssociationAttributes.dot11Ssid.ucSSID, ssid.ucSSID, ssid.uSSIDLength))
                return 0;
        }
        if (i > 20 && state == wlan_interface_state_disconnected) break;
    }
    message = request.key.empty() ? "Windows cannot connect to this network."
                                  : "Windows cannot connect to this network. The network key may not be correct.";
    return ERROR_ACCESS_DENIED;
}
} // namespace

Wireless Networks(unsigned chosen)
{
    Wireless out;
    auto &wlan = Wlan::Get();
    const auto adapters = wlan.Open() ? Adapters(wlan) : std::vector<Adapter>();
    if (adapters.empty())
    {
        out.message = "No wireless network adapter was found.";
        return out;
    }
    for (const auto &adapter : adapters) out.adapters.push_back(adapter.name);
    const Adapter &adapter = adapters[chosen < adapters.size() ? chosen : 0];
    // The radio: on when one of its bands is.
    {
        DWORD size = 0;
        void *data = nullptr;
        WLAN_OPCODE_VALUE_TYPE kind = wlan_opcode_value_type_invalid;
        out.on = true;
        if (wlan.QueryInterface(wlan.client, &adapter.id, wlan_intf_opcode_radio_state, nullptr, &size, &data, &kind) == ERROR_SUCCESS && data)
        {
            const auto *radio = static_cast<const WLAN_RADIO_STATE *>(data);
            out.on = false;
            for (DWORD i = 0; i < radio->dwNumberOfPhys && i < 64; ++i)
                if (radio->PhyRadioState[i].dot11SoftwareRadioState == dot11_radio_state_on &&
                    radio->PhyRadioState[i].dot11HardwareRadioState == dot11_radio_state_on)
                    out.on = true;
            wlan.FreeMemory(data);
        }
    }
    std::string active;
    WLAN_CONNECTION_ATTRIBUTES connection{};
    if (adapter.state == wlan_interface_state_connected && Query(wlan, adapter.id, wlan_intf_opcode_current_connection, connection))
    {
        const auto &ssid = connection.wlanAssociationAttributes.dot11Ssid;
        active.assign(reinterpret_cast<const char *>(ssid.ucSSID), std::min<ULONG>(ssid.uSSIDLength, 32));
        out.connected = true;
        out.name = active;
        out.bitrate = unsigned(connection.wlanAssociationAttributes.ulTxRate);
        out.address = Address(adapter.id);
    }
    PWLAN_AVAILABLE_NETWORK_LIST list = nullptr;
    const DWORD error = wlan.GetAvailableNetworkList(wlan.client, &adapter.id, 0, nullptr, &list);
    if (error == ERROR_ACCESS_DENIED)
        out.message = "Showing wireless networks needs Location services for desktop apps in the Settings of the PC.";
    if (error != ERROR_SUCCESS || !list) return out;
    for (DWORD i = 0; i < list->dwNumberOfItems; ++i)
    {
        const auto &found = list->Network[i];
        if (!found.dot11Ssid.uSSIDLength || found.dot11Ssid.uSSIDLength > 32) continue;
        if (found.dot11BssType != dot11_BSS_type_infrastructure) continue;
        Network network;
        network.ssid.assign(reinterpret_cast<const char *>(found.dot11Ssid.ucSSID), found.dot11Ssid.uSSIDLength);
        network.name = network.ssid;
        network.signal = unsigned(std::min<ULONG>(found.wlanSignalQuality, 100));
        network.active = (found.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) || (!active.empty() && network.ssid == active);
        network.saved = found.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE;
        if (network.saved) network.profile = Narrow(found.strProfileName);
        network.secure = found.bSecurityEnabled;
        const auto way = found.dot11DefaultAuthAlgorithm;
        network.enterprise = way == DOT11_AUTH_ALGO_WPA || way == DOT11_AUTH_ALGO_RSNA || int(way) == 8 || int(way) == 11;
        network.sae = int(way) == 9;
        const auto cipher = found.dot11DefaultCipherAlgorithm;
        network.wep = network.secure && (cipher == DOT11_CIPHER_ALGO_WEP40 || cipher == DOT11_CIPHER_ALGO_WEP104 || cipher == DOT11_CIPHER_ALGO_WEP);
        // Windows lists a network once for each saved profile and once
        // without: Windows 98 gets it once, with what any entry knows.
        auto same = std::find_if(out.networks.begin(), out.networks.end(), [&](const Network &n) { return n.ssid == network.ssid; });
        if (same == out.networks.end())
        {
            out.networks.push_back(std::move(network));
            continue;
        }
        same->active |= network.active;
        same->signal = std::max(same->signal, network.signal);
        if (network.saved && !same->saved)
        {
            same->saved = true;
            same->profile = network.profile;
        }
    }
    wlan.FreeMemory(list);
    return out;
}

unsigned Perform(const WirelessRequest &request, std::string &message)
{
    auto &wlan = Wlan::Get();
    const auto adapters = wlan.Open() ? Adapters(wlan) : std::vector<Adapter>();
    if (adapters.empty()) return ERROR_DEVICE_NOT_CONNECTED;
    const Adapter &adapter = adapters[request.adapter < adapters.size() ? request.adapter : 0];
    DWORD error = ERROR_SUCCESS;
    switch (request.action)
    {
    case WirelessAction::Scan: error = wlan.Scan(wlan.client, &adapter.id, nullptr, nullptr, nullptr); break;
    case WirelessAction::Disconnect: error = wlan.Disconnect(wlan.client, &adapter.id, nullptr); break;
    case WirelessAction::On:
    case WirelessAction::Off:
    {
        DWORD size = 0, bands = 1;
        void *data = nullptr;
        WLAN_OPCODE_VALUE_TYPE kind = wlan_opcode_value_type_invalid;
        if (wlan.QueryInterface(wlan.client, &adapter.id, wlan_intf_opcode_radio_state, nullptr, &size, &data, &kind) == ERROR_SUCCESS && data)
        {
            bands = std::max<DWORD>(1, std::min<DWORD>(static_cast<const WLAN_RADIO_STATE *>(data)->dwNumberOfPhys, 64));
            wlan.FreeMemory(data);
        }
        for (DWORD i = 0; i < bands && error == ERROR_SUCCESS; ++i)
        {
            WLAN_PHY_RADIO_STATE wanted{};
            wanted.dwPhyIndex = i;
            wanted.dot11SoftwareRadioState = request.action == WirelessAction::On ? dot11_radio_state_on : dot11_radio_state_off;
            wanted.dot11HardwareRadioState = dot11_radio_state_unknown;
            error = wlan.SetInterface(wlan.client, &adapter.id, wlan_intf_opcode_radio_state, sizeof wanted, &wanted, nullptr);
        }
        break;
    }
    case WirelessAction::Forget:
        if (request.network.profile.empty()) return ERROR_DEVICE_NOT_CONNECTED;
        error = wlan.DeleteProfile(wlan.client, &adapter.id, Wide(request.network.profile).c_str(), nullptr);
        break;
    case WirelessAction::Connect: return Connect(wlan, adapter, request, message);
    }
    if (error == ERROR_SUCCESS) return 0;
    message = Error(error == ERROR_ACCESS_DENIED ? "Windows on the PC does not allow this." : "The wireless request failed.", error);
    return ERROR_ACCESS_DENIED;
}
} // namespace WindowsDevices
