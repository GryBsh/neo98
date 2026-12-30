// SPDX-License-Identifier: GPL-2.0-or-later
// The Win32 part of the Windows host's window (tools/host_windows/window_shell.h):
// its menu bar, the dialogs of the menu's items and the clipboard. Compiled
// against the real Windows headers, without the POSIX layer.
#define SDL_MAIN_HANDLED
#include "window_shell.h"
#include <SDL.h>
#include <SDL_syswm.h>
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <shobjidl.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>

namespace WindowShell
{
namespace
{
enum : unsigned
{
    IdOpen = 100, IdQuit,
    IdCut, IdCopy, IdPaste,
    IdPause, IdReboot, IdCtrlAltDelete, IdStartMenu, IdReport,
    IdScale1, IdScale2, IdScale3, IdScale4, IdFullscreen,
    IdSeamless, IdSeamlessTaskbar, IdSeamlessIcons,
    IdDriveD, IdCdromImage, IdCdromFolder, IdEject,
    IdNetwork,
    IdGameCreate, IdGameNone, IdStateSave, IdStateLoad, IdStates,
    IdUpdate, IdUpdateAutomatic,
    IdWifi,
    IdOpenAsk,
    IdGameFirst = 400, IdGameLast = 499,
    // Machine > Serial ports: SerialStep ids for each of COM1 to COM4, the
    // first for no endpoint, the second for one the person types, then the
    // endpoints the menu lists.
    IdSerialFirst = 500, SerialStep = 40, IdSerialLast = IdSerialFirst + 4 * SerialStep - 1,
};
// The buttons of the two questions about game machines: a test presses them
// by these numbers (tools/test_windows_game_machine.py).
enum : int { AskOpenNormal = 101, AskOpenGame = 102, ChooseGameFirst = 200 };
HWND window = nullptr;
HMENU bar = nullptr, games_menu = nullptr, help_menu = nullptr, serial_menus[4] = {};
// What the menu of each COM port lists after its first two items.
std::vector<std::string> serial_items[4];
WNDPROC previous = nullptr;
std::deque<Request> requests;
std::function<void()> before_menu;
State shown;
bool shown_once = false;

std::wstring Wide(const std::string &text)
{
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (count <= 1) return {};
    std::wstring wide(size_t(count - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), count);
    return wide;
}
std::string Narrow(const wchar_t *text)
{
    const int count = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (count <= 1) return {};
    std::string narrow(size_t(count - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, narrow.data(), count, nullptr, nullptr);
    return narrow;
}
// The file or folder a person picks; empty when they close the dialog.
std::string Pick(const wchar_t *title, bool folder, const COMDLG_FILTERSPEC *types, unsigned type_count, HWND over = window)
{
    std::string path;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog *dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
    {
        FILEOPENDIALOGOPTIONS options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
        dialog->SetTitle(title);
        if (!folder && type_count) dialog->SetFileTypes(type_count, types);
        if (SUCCEEDED(dialog->Show(over)))
        {
            IShellItem *item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item)))
            {
                wchar_t *name = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)) && name)
                {
                    path = Narrow(name);
                    CoTaskMemFree(name);
                }
                item->Release();
            }
        }
        dialog->Release();
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
    return path;
}
void Queue(Action action, int value = 0, std::string path = {}) { requests.push_back({action, value, std::move(path)}); }
// An item that asks for a file first: `given` stands in for the dialog.
void QueuePath(Action action, const char *given, const wchar_t *title, bool folder,
               const COMDLG_FILTERSPEC *types = nullptr, unsigned type_count = 0)
{
    std::string path = given ? given : Pick(title, folder, types, type_count);
    if (!path.empty()) Queue(action, 0, std::move(path));
}
// A line of text from the person: Windows has no window of its own for it.
struct TextAsk { std::wstring title, prompt, text; };
INT_PTR CALLBACK TextProcedure(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_INITDIALOG)
    {
        const auto *ask = reinterpret_cast<const TextAsk *>(lparam);
        SetWindowLongPtrW(dialog, DWLP_USER, lparam);
        SetWindowTextW(dialog, ask->title.c_str());
        SetDlgItemTextW(dialog, 100, ask->prompt.c_str());
        SetDlgItemTextW(dialog, 101, ask->text.c_str());
        SendDlgItemMessageW(dialog, 101, EM_SETSEL, 0, -1);
        return TRUE;
    }
    if (message == WM_COMMAND && (LOWORD(wparam) == IDOK || LOWORD(wparam) == IDCANCEL))
    {
        auto *ask = reinterpret_cast<TextAsk *>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (LOWORD(wparam) == IDOK && ask)
        {
            wchar_t text[512] = L"";
            GetDlgItemTextW(dialog, 101, text, 512);
            ask->text = text;
        }
        EndDialog(dialog, LOWORD(wparam));
        return TRUE;
    }
    return FALSE;
}
bool AskText(TextAsk &ask)
{
    // The dialog is described in memory, in the units Windows reads: a
    // header, then each control on a 4-byte boundary.
    std::vector<WORD> words;
    const auto number = [&](DWORD value) { words.push_back(LOWORD(value)); words.push_back(HIWORD(value)); };
    const auto text = [&](const wchar_t *value) { for (; *value; ++value) words.push_back(WORD(*value)); words.push_back(0); };
    const auto control = [&](DWORD style, WORD x, WORD y, WORD width, WORD height, WORD id, WORD kind, const wchar_t *title) {
        if (words.size() & 1) words.push_back(0);
        number(style | WS_CHILD | WS_VISIBLE); number(0);
        for (const WORD value : {x, y, width, height, id, WORD(0xffff), kind}) words.push_back(value);
        text(title);
        words.push_back(0);
    };
    number(WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT); number(0);
    for (const WORD value : {WORD(4), WORD(0), WORD(0), WORD(270), WORD(84), WORD(0), WORD(0)}) words.push_back(value);
    text(L"");
    words.push_back(9);
    text(L"Segoe UI");
    control(SS_LEFT, 8, 8, 254, 28, 100, 0x0082, L"");
    control(ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 8, 40, 254, 14, 101, 0x0081, L"");
    control(BS_DEFPUSHBUTTON | WS_TABSTOP, 156, 62, 50, 14, IDOK, 0x0080, L"OK");
    control(BS_PUSHBUTTON | WS_TABSTOP, 212, 62, 50, 14, IDCANCEL, 0x0080, L"Cancel");
    return DialogBoxIndirectParamW(GetModuleHandleW(nullptr), reinterpret_cast<const DLGTEMPLATE *>(words.data()), window,
                                   TextProcedure, reinterpret_cast<LPARAM>(&ask)) == IDOK;
}
// The COM ports of the PC, in the order of their numbers.
std::vector<std::string> SerialPorts()
{
    std::vector<std::string> ports;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &key) != ERROR_SUCCESS) return ports;
    for (DWORD i = 0;; ++i)
    {
        wchar_t name[256] = L"", value[64] = L"";
        DWORD name_count = 256, bytes = sizeof value - sizeof(wchar_t), type = 0;
        const LSTATUS found = RegEnumValueW(key, i, name, &name_count, nullptr, &type, reinterpret_cast<BYTE *>(value), &bytes);
        if (found == ERROR_NO_MORE_ITEMS) break;
        if (found != ERROR_SUCCESS || type != REG_SZ || !value[0]) continue;
        ports.push_back(Narrow(value));
    }
    RegCloseKey(key);
    const auto order = [](const std::string &port) { return port.size() > 3 ? atoi(port.c_str() + 3) : 0; };
    std::sort(ports.begin(), ports.end(), [&](const std::string &a, const std::string &b) { return order(a) < order(b); });
    ports.erase(std::unique(ports.begin(), ports.end()), ports.end());
    if (ports.size() > SerialStep - 3) ports.resize(SerialStep - 3);
    return ports;
}
// Machine > Serial ports > COMn: no endpoint, the COM ports the PC has now,
// the endpoint in use when it is another one, and one to type.
void SerialMenus()
{
    const auto ports = SerialPorts();
    for (unsigned port = 0; port < 4; ++port)
    {
        const HMENU menu = serial_menus[port];
        if (!menu) continue;
        while (GetMenuItemCount(menu) > 0) DeleteMenu(menu, 0, MF_BYPOSITION);
        const unsigned first = IdSerialFirst + port * SerialStep;
        const std::string &now = shown.com[port];
        auto &items = serial_items[port];
        items = ports;
        if (!now.empty() && std::find(items.begin(), items.end(), now) == items.end()) items.push_back(now);
        AppendMenuW(menu, MF_STRING | (now.empty() ? MF_CHECKED : 0), first, L"&Not connected");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        for (size_t i = 0; i < items.size(); ++i)
        {
            std::wstring text;
            for (const wchar_t c : Wide(items[i])) { text += c; if (c == L'&') text += c; }
            if (i < ports.size()) text += L" of the PC";
            AppendMenuW(menu, MF_STRING | (items[i] == now ? MF_CHECKED : 0), first + 2 + unsigned(i), text.c_str());
        }
        if (ports.empty()) AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"(the PC has no COM port)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, first + 1, L"&Other...");
    }
}
bool Command(unsigned id, const char *path = nullptr)
{
    static const COMDLG_FILTERSPEC programs[] = {
        {L"Programs and CD images", L"*.exe;*.com;*.bat;*.pif;*.lnk;*.iso;*.cue"}, {L"All files", L"*.*"}};
    static const COMDLG_FILTERSPEC images[] = {{L"CD images", L"*.iso;*.cue"}, {L"All files", L"*.*"}};
    static const COMDLG_FILTERSPEC games[] = {{L"Programs", L"*.exe;*.com;*.bat"}, {L"All files", L"*.*"}};
    if (id >= IdSerialFirst && id <= IdSerialLast)
    {
        const unsigned port = (id - IdSerialFirst) / SerialStep, item = (id - IdSerialFirst) % SerialStep;
        if (path) { Queue(Action::ComPort, int(port) + 1, path); return true; }
        if (item == 0) { Queue(Action::ComPort, int(port) + 1); return true; }
        if (item == 1)
        {
            TextAsk ask;
            ask.title = L"COM" + std::to_wstring(port + 1) + L" of Windows 98";
            ask.prompt = L"Where this port leads: a COM port of the PC (COM3), a program on the network "
                         L"(tcp:HOST:PORT) or a named pipe (\\\\.\\pipe\\NAME).";
            ask.text = Wide(shown.com[port]);
            if (!AskText(ask)) return true;
            std::string endpoint = Narrow(ask.text.c_str());
            while (!endpoint.empty() && endpoint.back() == ' ') endpoint.pop_back();
            while (!endpoint.empty() && endpoint.front() == ' ') endpoint.erase(0, 1);
            Queue(Action::ComPort, int(port) + 1, endpoint);
            return true;
        }
        if (item - 2 >= serial_items[port].size()) return false;
        Queue(Action::ComPort, int(port) + 1, serial_items[port][item - 2]);
        return true;
    }
    if (id >= IdGameFirst && id <= IdGameLast)
    {
        if (id - IdGameFirst >= shown.games.size()) return false;
        Queue(Action::GameLaunch, 0, shown.games[id - IdGameFirst].folder);
        return true;
    }
    switch (id)
    {
    case IdGameCreate: QueuePath(Action::GameCreate, path, L"Open as game machine", false, games, 2); return true;
    case IdStateSave: Queue(Action::StateSave, 0, path ? path : ""); return true;
    case IdStateLoad: Queue(Action::StateLoad, 0, path ? path : ""); return true;
    case IdStates: Queue(Action::StateList); return true;
    case IdOpen: QueuePath(Action::Open, path, L"Open program", false, programs, 2); return true;
    case IdOpenAsk: Queue(Action::OpenAsk); return true;
    case IdQuit: Queue(Action::Quit); return true;
    case IdCut: Queue(Action::Edit, 'X'); return true;
    case IdCopy: Queue(Action::Edit, 'C'); return true;
    case IdPaste: Queue(Action::Edit, 'V'); return true;
    case IdPause: Queue(Action::Pause); return true;
    case IdReboot: Queue(Action::Reboot); return true;
    case IdCtrlAltDelete: Queue(Action::CtrlAltDelete); return true;
    case IdStartMenu: Queue(Action::StartMenu); return true;
    case IdReport: Queue(Action::Report); return true;
    case IdScale1: case IdScale2: case IdScale3: case IdScale4: Queue(Action::Scale, int(id - IdScale1) + 1); return true;
    case IdFullscreen: Queue(Action::Fullscreen); return true;
    case IdSeamless: Queue(Action::Seamless); return true;
    case IdSeamlessTaskbar: Queue(Action::SeamlessTaskbar); return true;
    case IdSeamlessIcons: Queue(Action::SeamlessIcons); return true;
    case IdDriveD: QueuePath(Action::ChooseDriveD, path, L"Folder for drive D:", true); return true;
    case IdCdromImage: QueuePath(Action::InsertCdrom, path, L"CD-ROM image", false, images, 2); return true;
    case IdCdromFolder: QueuePath(Action::InsertCdrom, path, L"Folder as CD-ROM", true); return true;
    case IdEject: Queue(Action::EjectCdrom); return true;
    case IdNetwork: Queue(Action::Network); return true;
    case IdWifi: Queue(Action::Wifi, !shown.wifi); return true;
    case IdUpdate: Queue(Action::Update); return true;
    case IdUpdateAutomatic: Queue(Action::UpdateAutomatic, !shown.update_automatic); return true;
    }
    return false;
}
// The icon in the notification area while the seamless view hides the
// window: its messages come to the window under this number.
constexpr UINT TrayMessage = WM_APP + 1;
UINT taskbar_created = 0;
bool tray_shown = false;
bool TrayIcon(bool add)
{
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof icon;
    icon.hWnd = window;
    icon.uID = 1;
    if (add)
    {
        icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        icon.uCallbackMessage = TrayMessage;
        // The icon of the program (tools/native_app.py, windows_resources).
        icon.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        if (!icon.hIcon) icon.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
        wcscpy(icon.szTip, L"Neo98: click for the Start menu of Windows 98, right-click for the menu of Neo98");
    }
    return Shell_NotifyIconW(add ? NIM_ADD : NIM_DELETE, &icon) != 0;
}
// The menus of the bar as one menu at the pointer.
void TrayMenu()
{
    if (before_menu) before_menu();
    HMENU popup = CreatePopupMenu();
    const int count = GetMenuItemCount(bar);
    for (int i = 0; i < count; ++i)
    {
        wchar_t text[64] = {};
        GetMenuStringW(bar, UINT(i), text, 64, MF_BYPOSITION);
        AppendMenuW(popup, MF_POPUP, reinterpret_cast<UINT_PTR>(GetSubMenu(bar, i)), text);
    }
    POINT at{};
    GetCursorPos(&at);
    // A menu of a window that is not the active one never closes.
    SetForegroundWindow(window);
    const unsigned id = unsigned(TrackPopupMenu(popup, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, 0, window, nullptr));
    // The menus stay the bar's.
    for (int i = count; i-- > 0;) RemoveMenu(popup, UINT(i), MF_BYPOSITION);
    DestroyMenu(popup);
    PostMessageW(window, WM_NULL, 0, 0);
    if (id) Command(id);
}
LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == TrayMessage)
    {
        if (LOWORD(lparam) == WM_LBUTTONUP) Queue(Action::StartMenu);
        else if (LOWORD(lparam) == WM_RBUTTONUP || LOWORD(lparam) == WM_CONTEXTMENU) TrayMenu();
        return 0;
    }
    // Explorer started again: its new taskbar knows no icon.
    if (taskbar_created && message == taskbar_created && tray_shown) TrayIcon(true);
    // A choice in the menu bar; accelerators and controls have none here.
    if (message == WM_COMMAND && !lparam && HIWORD(wparam) == 0 && Command(LOWORD(wparam))) return 0;
    if (message == WM_ENTERMENULOOP)
    {
        // The COM ports of the PC come and go with their devices.
        SerialMenus();
        if (before_menu) before_menu();
    }
    // Alt and F10 are keys of the guest: they do not open this menu bar.
    if (message == WM_SYSCOMMAND && (wparam & 0xfff0) == SC_KEYMENU) return 0;
    return CallWindowProcW(previous, hwnd, message, wparam, lparam);
}
HMENU Popup(HMENU parent, const wchar_t *title)
{
    HMENU menu = CreatePopupMenu();
    AppendMenuW(parent, MF_POPUP, reinterpret_cast<UINT_PTR>(menu), title);
    return menu;
}
// The last part of a path, for the text of a menu item.
std::wstring Leaf(const std::string &path)
{
    const auto slash = path.find_last_of("/\\");
    return Wide(slash == std::string::npos || slash + 1 >= path.size() ? path : path.substr(slash + 1));
}
void SetText(unsigned id, const std::wstring &text)
{
    MENUITEMINFOW info{};
    info.cbSize = sizeof info;
    info.fMask = MIIM_STRING;
    info.dwTypeData = const_cast<wchar_t *>(text.c_str());
    SetMenuItemInfoW(bar, id, FALSE, &info);
}
// Another program may hold the clipboard for a moment.
bool OpenIt()
{
    for (unsigned attempt = 0; attempt < 8; ++attempt)
    {
        if (OpenClipboard(window)) return true;
        Sleep(2);
    }
    return false;
}
HGLOBAL Block(const void *bytes, size_t count, size_t zeros)
{
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, count + zeros);
    if (!block) return nullptr;
    auto *out = static_cast<unsigned char *>(GlobalLock(block));
    if (!out) { GlobalFree(block); return nullptr; }
    memcpy(out, bytes, count);
    memset(out + count, 0, zeros);
    GlobalUnlock(block);
    return block;
}
}

static bool terminal = false; // somebody reads what the host prints
void Console()
{
    const auto usable = [](DWORD which) {
        HANDLE handle = GetStdHandle(which);
        return handle && handle != INVALID_HANDLE_VALUE && GetFileType(handle) != FILE_TYPE_UNKNOWN;
    };
    const bool output = usable(STD_OUTPUT_HANDLE), error = usable(STD_ERROR_HANDLE);
    terminal = output || error;
    if ((output && error) || !AttachConsole(ATTACH_PARENT_PROCESS)) return;
    terminal = true;
    if (!output) freopen("CONOUT$", "w", stdout);
    if (!error) freopen("CONOUT$", "w", stderr);
}
bool Attach(SDL_Window *sdl_window)
{
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!sdl_window || !SDL_GetWindowWMInfo(sdl_window, &info) || info.subsystem != SDL_SYSWM_WINDOWS) return false;
    window = info.info.win.window;
    bar = CreateMenu();
    HMENU file = Popup(bar, L"&File");
    AppendMenuW(file, MF_STRING, IdOpen, L"&Open program...");
    AppendMenuW(file, MF_STRING, IdGameCreate, L"Open as &game machine...");
    games_menu = Popup(file, L"Game &machines");
    AppendMenuW(games_menu, MF_STRING | MF_GRAYED, IdGameNone, L"(none yet)");
    AppendMenuW(file, MF_STRING, IdOpenAsk, L"&Ask about game machines when opening");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, IdQuit, L"&Quit");
    HMENU edit = Popup(bar, L"&Edit");
    AppendMenuW(edit, MF_STRING, IdCut, L"Cu&t");
    AppendMenuW(edit, MF_STRING, IdCopy, L"&Copy");
    AppendMenuW(edit, MF_STRING, IdPaste, L"&Paste");
    HMENU machine = Popup(bar, L"&Machine");
    AppendMenuW(machine, MF_STRING, IdPause, L"&Pause");
    AppendMenuW(machine, MF_STRING, IdReboot, L"&Restart");
    AppendMenuW(machine, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(machine, MF_STRING, IdStateSave, L"Sa&ve state");
    AppendMenuW(machine, MF_STRING, IdStateLoad, L"&Load latest state");
    AppendMenuW(machine, MF_STRING, IdStates, L"S&tates...");
    AppendMenuW(machine, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(machine, MF_STRING, IdCtrlAltDelete, L"Send Ctrl+Alt+&Delete");
    AppendMenuW(machine, MF_STRING, IdStartMenu, L"&Start menu");
    AppendMenuW(machine, MF_SEPARATOR, 0, nullptr);
    HMENU serial = Popup(machine, L"Serial p&orts");
    for (unsigned port = 0; port < 4; ++port) serial_menus[port] = Popup(serial, (L"COM&" + std::to_wstring(port + 1)).c_str());
    AppendMenuW(machine, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(machine, MF_STRING, IdReport, L"&Write crash report");
    HMENU view = Popup(bar, L"&View");
    AppendMenuW(view, MF_STRING, IdScale1, L"Scale &1x");
    AppendMenuW(view, MF_STRING, IdScale2, L"Scale &2x");
    AppendMenuW(view, MF_STRING, IdScale3, L"Scale &3x");
    AppendMenuW(view, MF_STRING, IdScale4, L"Scale &4x");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, IdFullscreen, L"&Full screen\tF11");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, IdSeamless, L"&Seamless view\tCtrl+Shift+S");
    AppendMenuW(view, MF_STRING, IdSeamlessTaskbar, L"Show Windows 98 &taskbar in seamless view");
    AppendMenuW(view, MF_STRING, IdSeamlessIcons, L"Show Windows 98 desktop &icons in seamless view");
    HMENU drives = Popup(bar, L"&Drives");
    AppendMenuW(drives, MF_STRING, IdDriveD, L"Folder as drive &D:...");
    AppendMenuW(drives, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(drives, MF_STRING, IdCdromImage, L"Insert CD-ROM &image...");
    AppendMenuW(drives, MF_STRING, IdCdromFolder, L"Insert &folder as CD-ROM...");
    AppendMenuW(drives, MF_STRING, IdEject, L"&Eject CD-ROM");
    HMENU network = Popup(bar, L"&Network");
    AppendMenuW(network, MF_STRING, IdNetwork, L"&Internet connected");
    AppendMenuW(network, MF_STRING, IdWifi, L"&Wireless networks of the PC in Windows 98");
    previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Procedure)));
    SetMenu(window, bar);
    shown_once = false;
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    return true;
}
bool Tray(bool show)
{
    if (!window) return false;
    if (tray_shown == show) return true;
    tray_shown = show;
    return TrayIcon(show);
}
static HWND gpu_window = nullptr;
bool GpuSurface(void *&module, void *&child)
{
    if (!window) return false;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!gpu_window)
    {
        WNDCLASSW type{};
        type.lpfnWndProc = DefWindowProcW;
        type.hInstance = instance;
        type.lpszClassName = L"Neo98GpuSurface";
        type.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        RegisterClassW(&type);
        // Disabled: Windows gives the mouse of a disabled child to its parent.
        gpu_window = CreateWindowExW(WS_EX_NOPARENTNOTIFY, type.lpszClassName, L"", WS_CHILD | WS_DISABLED, 0, 0, 1, 1,
                                     window, nullptr, instance, nullptr);
    }
    module = instance;
    child = gpu_window;
    return gpu_window != nullptr;
}
void GpuShow(bool show, int &width, int &height)
{
    width = height = 0;
    if (!gpu_window) return;
    RECT inside{};
    GetClientRect(window, &inside);
    width = inside.right; height = inside.bottom;
    const bool visible = IsWindowVisible(gpu_window) != 0;
    if (!show)
    {
        if (visible) ShowWindow(gpu_window, SW_HIDE);
        return;
    }
    RECT now{};
    GetClientRect(gpu_window, &now);
    if (now.right != width || now.bottom != height || !visible)
        SetWindowPos(gpu_window, HWND_TOP, 0, 0, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}
void *Handle() { return window; }
void BeforeMenu(std::function<void()> refresh) { before_menu = std::move(refresh); }
void ShowMenu(bool show)
{
    if (!window || !bar) return;
    if ((GetMenu(window) != nullptr) == show) return;
    SetMenu(window, show ? bar : nullptr);
}
void Update(const State &state)
{
    if (!bar || (shown_once && state == shown)) return;
    if (!shown_once || !(state.games == shown.games))
    {
        while (GetMenuItemCount(games_menu) > 0) DeleteMenu(games_menu, 0, MF_BYPOSITION);
        if (state.games.empty()) AppendMenuW(games_menu, MF_STRING | MF_GRAYED, IdGameNone, L"(none yet)");
        for (size_t i = 0; i < state.games.size() && i <= IdGameLast - IdGameFirst; ++i)
        {
            // An ampersand in a name is no key of the menu.
            std::wstring text;
            for (const wchar_t c : Wide(state.games[i].name)) { text += c; if (c == L'&') text += c; }
            if (state.games[i].running) text += L" (running)";
            AppendMenuW(games_menu, MF_STRING | (state.games[i].running ? MF_GRAYED : 0), IdGameFirst + unsigned(i), text.c_str());
        }
    }
    // Help exists in a package that updates itself (tools/host_update.h).
    if (!state.update.empty() && !help_menu)
    {
        help_menu = Popup(bar, L"&Help");
        AppendMenuW(help_menu, MF_STRING, IdUpdate, L"Check for &updates \x2026");
        AppendMenuW(help_menu, MF_STRING, IdUpdateAutomatic, L"Install updates &automatically");
        DrawMenuBar(window);
    }
    if (help_menu)
    {
        SetText(IdUpdate, Wide(state.update));
        EnableMenuItem(bar, IdUpdate, state.update_busy || state.update.empty() ? MF_GRAYED : MF_ENABLED);
        CheckMenuItem(bar, IdUpdateAutomatic, state.update_automatic ? MF_CHECKED : MF_UNCHECKED);
    }
    shown = state; shown_once = true;
    // Game machines are made from the normal machine, and only they have states.
    EnableMenuItem(bar, IdGameCreate, state.game ? MF_GRAYED : MF_ENABLED);
    EnableMenuItem(bar, IdOpenAsk, state.game ? MF_GRAYED : MF_ENABLED);
    CheckMenuItem(bar, IdOpenAsk, state.open_ask && !state.game ? MF_CHECKED : MF_UNCHECKED);
    EnableMenuItem(bar, IdStateSave, state.game && state.states_save ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(bar, IdStateLoad, state.game && state.states_last ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(bar, IdStates, state.game ? MF_ENABLED : MF_GRAYED);
    CheckMenuItem(bar, IdPause, state.paused ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(bar, IdFullscreen, state.fullscreen ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(bar, IdSeamless, state.seamless ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(bar, IdSeamlessTaskbar, state.seamless_taskbar ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(bar, IdSeamlessIcons, state.seamless_icons ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(bar, IdNetwork, state.online ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(bar, IdWifi, state.wifi ? MF_CHECKED : MF_UNCHECKED);
    SerialMenus();
    CheckMenuRadioItem(bar, IdScale1, IdScale4, IdScale1 + (state.scale >= 1 && state.scale <= 4 ? state.scale - 1 : 0), MF_BYCOMMAND);
    EnableMenuItem(bar, IdEject, state.cdrom.empty() ? MF_GRAYED : MF_ENABLED);
    SetText(IdEject, state.cdrom.empty() ? std::wstring(L"&Eject CD-ROM")
                                         : L"&Eject " + std::wstring(1, wchar_t(state.cdrom_letter ? state.cdrom_letter : L'E')) +
                                           L": (" + Leaf(state.cdrom) + L")");
    SetText(IdDriveD, state.drive_d.empty() ? std::wstring(L"Folder as drive &D:...")
                                            : L"Folder as drive &D: (" + Leaf(state.drive_d) + L")...");
}
bool Next(Request &request)
{
    if (requests.empty()) return false;
    request = std::move(requests.front()); requests.pop_front(); return true;
}
void Post(const Request &request) { requests.push_back(request); }
bool Perform(const char *name, const char *path)
{
    static const struct { const char *name; unsigned id; } items[] = {
        {"open", IdOpen}, {"quit", IdQuit}, {"cut", IdCut}, {"copy", IdCopy}, {"paste", IdPaste},
        {"pause", IdPause}, {"reboot", IdReboot}, {"ctrl-alt-delete", IdCtrlAltDelete}, {"start-menu", IdStartMenu},
        {"report", IdReport}, {"scale1", IdScale1}, {"scale2", IdScale2}, {"scale3", IdScale3}, {"scale4", IdScale4},
        {"fullscreen", IdFullscreen}, {"seamless", IdSeamless}, {"seamless-taskbar", IdSeamlessTaskbar},
        {"seamless-icons", IdSeamlessIcons}, {"drive-d", IdDriveD}, {"cdrom", IdCdromImage}, {"eject", IdEject},
        {"network", IdNetwork}, {"game-create", IdGameCreate}, {"state-save", IdStateSave}, {"state-load", IdStateLoad},
        {"states", IdStates}, {"update", IdUpdate}, {"update-automatic", IdUpdateAutomatic}, {"wifi", IdWifi},
        {"open-ask", IdOpenAsk}};
    // A file opened without the question about a game machine, as a script
    // and a second start with a program of its own mean it.
    if (name && !strcmp(name, "open-normal") && path && *path) { Queue(Action::Open, 2, path); return true; }
    // A COM port with its endpoint, as the menu of the other hosts names it: an empty one is none.
    if (name && !strncmp(name, "com", 3) && name[3] >= '1' && name[3] <= '4' && !name[4])
    { Queue(Action::ComPort, name[3] - '0', path ? path : ""); return true; }
    // A game machine is named by its folder: the menu's items are numbered.
    if (name && !strcmp(name, "game-launch") && path && *path) { Queue(Action::GameLaunch, 0, path); return true; }
    for (const auto &item : items)
        if (name && !strcmp(name, item.name)) return Command(item.id, path && *path ? path : nullptr);
    return false;
}
void Failure(const char *message)
{
    fprintf(stderr, "%s\n", message);
    if (!terminal) MessageBoxW(window, Wide(message).c_str(), L"Neo98", MB_OK | MB_ICONERROR);
}
std::string Choose(void *owner, const char *title, bool folder, const char *kind, const char *patterns)
{
    const std::wstring name = Wide(kind ? kind : ""), pattern = Wide(patterns ? patterns : "");
    const COMDLG_FILTERSPEC types[] = {{name.c_str(), pattern.c_str()}, {L"All files", L"*.*"}};
    return Pick(Wide(title).c_str(), folder, types, kind && patterns ? 2 : 0, static_cast<HWND>(owner));
}
void Notice(const char *title, const char *message)
{
    fprintf(stderr, "NEO98 HOST notice %s: %s\n", title, message);
    if (window) MessageBoxW(window, Wide(message).c_str(), Wide(title).c_str(), MB_OK | MB_ICONINFORMATION);
}
void Ask(const char *title, const char *message, const std::vector<std::string> &buttons, const std::function<void(int)> &answer)
{
    if (!window || buttons.empty()) return;
    // The person presses one of the buttons: the dialog has no close box,
    // whose meaning would differ from question to question.
    std::vector<std::wstring> labels;
    for (const auto &button : buttons) labels.push_back(Wide(button));
    std::vector<TASKDIALOG_BUTTON> list;
    for (size_t i = 0; i < labels.size(); ++i) list.push_back({int(100 + i), labels[i].c_str()});
    const std::wstring heading = Wide(title), text = Wide(message);
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof config;
    config.hwndParent = window;
    config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"Neo98";
    config.pszMainInstruction = heading.c_str();
    config.pszContent = text.c_str();
    config.cButtons = UINT(list.size());
    config.pButtons = list.data();
    config.nDefaultButton = 100;
    int pressed = 0;
    if (SUCCEEDED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr)) && pressed >= 100 && pressed < 100 + int(list.size()))
        answer(pressed - 100);
}
int AskOpen(const std::string &path, bool &never)
{
    never = false;
    if (!window) return 0;
    const std::wstring heading = L"How do you want to open " + Leaf(path) + L"?";
    // The path as this PC writes it.
    std::wstring shown = Wide(path);
    for (auto &letter : shown)
        if (letter == L'/') letter = L'\\';
    const std::wstring text = L"A game machine keeps what the program writes (settings, saved games, patches) in a folder "
                              L"of its own and leaves Windows 98 as it is.\n\n" + shown;
    const TASKDIALOG_BUTTON buttons[] = {{AskOpenNormal, L"Open &normally"}, {AskOpenGame, L"Open as &game machine"}};
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof config;
    config.hwndParent = window;
    config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pszWindowTitle = L"Open program";
    config.pszMainInstruction = heading.c_str();
    config.pszContent = text.c_str();
    config.cButtons = 2;
    config.pButtons = buttons;
    config.nDefaultButton = AskOpenNormal;
    config.pszVerificationText = L"Do not ask again";
    int pressed = 0;
    BOOL checked = FALSE;
    if (FAILED(TaskDialogIndirect(&config, &pressed, nullptr, &checked))) return 0;
    never = checked != FALSE;
    return pressed == AskOpenNormal ? 1 : pressed == AskOpenGame ? 2 : 0;
}
int ChooseGame(const std::vector<std::string> &names)
{
    if (!window || names.empty()) return -1;
    std::vector<std::wstring> labels;
    for (const auto &name : names) labels.push_back(Wide(name));
    std::vector<TASKDIALOG_BUTTON> list;
    for (size_t i = 0; i < labels.size(); ++i) list.push_back({int(ChooseGameFirst + i), labels[i].c_str()});
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof config;
    config.hwndParent = window;
    config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_COMMAND_LINKS;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pszWindowTitle = L"Choose a game machine";
    config.pszMainInstruction = L"This program has more than one game machine.";
    config.cButtons = UINT(list.size());
    config.pButtons = list.data();
    config.nDefaultButton = ChooseGameFirst;
    int pressed = 0;
    if (FAILED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr))) return -1;
    return pressed >= ChooseGameFirst && pressed < ChooseGameFirst + int(list.size()) ? pressed - ChooseGameFirst : -1;
}
void OpenPage(const char *address)
{
    if (!address || strncmp(address, "https://", 8)) return;
    ShellExecuteW(window, L"open", Wide(address).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

unsigned ClipboardSequence() { return GetClipboardSequenceNumber(); }
unsigned ClipboardKinds()
{
    return (IsClipboardFormatAvailable(CF_UNICODETEXT) ? 1u : 0u) | (IsClipboardFormatAvailable(CF_DIB) ? 4u : 0u);
}
bool ClipboardText(std::u16string &text)
{
    text.clear();
    if (!OpenIt()) return false;
    bool found = false;
    if (HANDLE block = GetClipboardData(CF_UNICODETEXT))
        if (const auto *units = static_cast<const char16_t *>(GlobalLock(block)))
        {
            const size_t capacity = GlobalSize(block) / 2;
            size_t count = 0;
            while (count < capacity && units[count]) ++count;
            text.assign(units, count);
            GlobalUnlock(block);
            found = true;
        }
    CloseClipboard();
    return found;
}
bool ClipboardImage(std::vector<unsigned char> &dib)
{
    dib.clear();
    if (!OpenIt()) return false;
    if (HANDLE block = GetClipboardData(CF_DIB))
        if (const auto *bytes = static_cast<const unsigned char *>(GlobalLock(block)))
        {
            dib.assign(bytes, bytes + GlobalSize(block));
            GlobalUnlock(block);
        }
    CloseClipboard();
    return dib.size() >= sizeof(BITMAPINFOHEADER);
}
bool SetClipboard(const char16_t *text, unsigned units, const unsigned char *dib, unsigned dib_bytes)
{
    if (!OpenIt()) return false;
    EmptyClipboard();
    bool okay = true;
    if (text)
    {
        HGLOBAL block = Block(text, size_t(units) * 2, 2);
        if (!block || !SetClipboardData(CF_UNICODETEXT, block)) { okay = false; if (block) GlobalFree(block); }
    }
    if (dib && dib_bytes)
    {
        HGLOBAL block = Block(dib, dib_bytes, 0);
        if (!block || !SetClipboardData(CF_DIB, block)) { okay = false; if (block) GlobalFree(block); }
    }
    CloseClipboard();
    return okay;
}
}
