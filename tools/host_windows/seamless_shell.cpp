// SPDX-License-Identifier: GPL-2.0-or-later
// The Win32 part of the seamless view (tools/host_windows/seamless_shell.h).
// SDL makes the windows and reads their keyboard and mouse; this file gives
// them what SDL has no call for: a shape, a picture painted with GDI, the
// styles that decide over the taskbar button and the activation, a place in
// the stacking order, and the wishes of the taskbar. Compiled against the
// real Windows headers, without the POSIX layer.
#define SDL_MAIN_HANDLED
#include "seamless_shell.h"
#include <SDL.h>
#include <SDL_syswm.h>
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <cstdio>
#include <cwchar>
#include <deque>
#include <unordered_map>
#include <vector>

namespace SeamlessShell
{
namespace
{
struct Item
{
    WNDPROC previous = nullptr;
    unsigned guest = 0;
    bool listed = false, through = false, back = false, guest_minimized = false;
    const unsigned *argb = nullptr;
    int width = 0, height = 0, scale = 1;
};
const wchar_t *const Key = L"Neo98SeamlessItem";
std::deque<Event> events;

Item *Of(HWND window) { return window ? static_cast<Item *>(GetPropW(window, Key)) : nullptr; }
HWND Window(void *window) { return static_cast<HWND>(window); }
bool Ours(HWND window)
{
    DWORD process = 0;
    return window && GetWindowThreadProcessId(window, &process) && process == GetCurrentProcessId();
}
void Blit(HDC dc, const Item &item)
{
    if (!item.argb || item.width <= 0 || item.height <= 0) return;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = item.width;
    info.bmiHeader.biHeight = -item.height; // rows from the top
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    if (item.scale <= 1)
        SetDIBitsToDevice(dc, 0, 0, DWORD(item.width), DWORD(item.height), 0, 0, 0, UINT(item.height), item.argb, &info,
                          DIB_RGB_COLORS);
    else
    {
        // Whole pixels, as the window of the desktop shows them.
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, 0, 0, item.width * item.scale, item.height * item.scale, 0, 0, item.width, item.height, item.argb,
                      &info, DIB_RGB_COLORS, SRCCOPY);
    }
}
LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    Item *item = Of(window);
    if (!item) return DefWindowProcW(window, message, wparam, lparam);
    const WNDPROC previous = item->previous;
    switch (message)
    {
    case WM_NCHITTEST:
        if (item->through) return HTTRANSPARENT;
        break;
    case WM_MOUSEACTIVATE:
        // A menu, a tooltip or a dialog of the guest: while this program has
        // the keyboard, a click in it moves nothing on the PC's desktop. The
        // guest decides which of its windows is the active one, and the host
        // follows it (Activate). From another program the click brings this
        // one forward like any window.
        if (item->through) return MA_NOACTIVATE;
        if (!item->listed && Active()) return MA_NOACTIVATE;
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT paint;
        if (HDC dc = BeginPaint(window, &paint))
        {
            Blit(dc, *item);
            EndPaint(window, &paint);
        }
        return 0;
    }
    case WM_SYSCOMMAND:
        // The window follows the guest's: the wish goes there, and what the
        // guest makes of its window shows here.
        switch (wparam & 0xfff0)
        {
        case SC_CLOSE: events.push_back({Wish::Close, item->guest}); return 0;
        case SC_MINIMIZE: events.push_back({Wish::Minimize, item->guest}); return 0;
        case SC_RESTORE:
            if (item->guest_minimized) { events.push_back({Wish::Restore, item->guest}); return 0; }
            break;
        case SC_MAXIMIZE: case SC_SIZE: case SC_MOVE: case SC_KEYMENU: return 0;
        }
        break;
    case WM_CLOSE:
        events.push_back({Wish::Close, item->guest});
        return 0;
    case WM_STYLECHANGING:
        // SDL writes the styles of its windows again (after a restore): what
        // decides over the taskbar button and the activation stays.
        if (auto *styles = reinterpret_cast<STYLESTRUCT *>(lparam))
        {
            if (wparam == WPARAM(GWL_STYLE))
            {
                styles->styleNew &= ~DWORD(WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_SYSMENU | WS_MINIMIZEBOX);
                styles->styleNew |= WS_POPUP | (item->listed ? WS_SYSMENU | WS_MINIMIZEBOX : 0);
            }
            else if (wparam == WPARAM(GWL_EXSTYLE))
            {
                styles->styleNew &= ~DWORD(WS_EX_APPWINDOW | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
                styles->styleNew |= (item->listed ? WS_EX_APPWINDOW : WS_EX_TOOLWINDOW) | (item->through ? WS_EX_NOACTIVATE : 0);
            }
        }
        break;
    case WM_WINDOWPOSCHANGING:
        // The icons of the desktop lie behind every window, also after a
        // click that made their window the active one.
        if (item->back)
        {
            auto *position = reinterpret_cast<WINDOWPOS *>(lparam);
            position->hwndInsertAfter = HWND_BOTTOM;
            position->flags &= ~UINT(SWP_NOZORDER);
        }
        break;
    case WM_NCDESTROY:
        RemovePropW(window, Key);
        SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(previous));
        delete item;
        break;
    }
    return CallWindowProcW(previous, window, message, wparam, lparam);
}
// PKEY_AppUserModel_ID, without the property headers.
const PROPERTYKEY ApplicationId = {{0x9f4c2855, 0x9f79, 0x4b39, {0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3}}, 5};
}

void *Adopt(SDL_Window *sdl_window, unsigned guest)
{
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!sdl_window || !SDL_GetWindowWMInfo(sdl_window, &info) || info.subsystem != SDL_SYSWM_WINDOWS) return nullptr;
    const HWND window = info.info.win.window;
    if (!window || Of(window)) return window;
    auto *item = new Item;
    item->guest = guest;
    if (!SetPropW(window, Key, item)) { delete item; return nullptr; }
    item->previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Procedure)));
    return window;
}
void Style(void *handle, bool listed, bool through, bool back)
{
    const HWND window = Window(handle);
    Item *item = Of(window);
    if (!item) return;
    item->listed = listed; item->through = through; item->back = back;
    // The taskbar reads the styles when a window shows.
    const bool visible = IsWindowVisible(window) != 0;
    if (visible) ShowWindow(window, SW_HIDE);
    LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE), extended = GetWindowLongPtrW(window, GWL_EXSTYLE);
    style |= WS_POPUP;
    style &= ~LONG_PTR(WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_SYSMENU | WS_MINIMIZEBOX);
    // The taskbar minimizes and closes a window that has these.
    if (listed) style |= WS_SYSMENU | WS_MINIMIZEBOX;
    extended &= ~LONG_PTR(WS_EX_APPWINDOW | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
    extended |= listed ? WS_EX_APPWINDOW : WS_EX_TOOLWINDOW;
    if (through) extended |= WS_EX_NOACTIVATE;
    SetWindowLongPtrW(window, GWL_STYLE, style);
    SetWindowLongPtrW(window, GWL_EXSTYLE, extended);
    SetWindowPos(window, back ? HWND_BOTTOM : nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | (back ? 0 : SWP_NOZORDER));
    if (visible) ShowWindow(window, SW_SHOWNOACTIVATE);
}
void Owner(void *handle, void *owner)
{
    const HWND window = Window(handle);
    if (!Of(window) || GetWindow(window, GW_OWNER) == Window(owner)) return;
    SetWindowLongPtrW(window, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
}
void Place(void *handle, int x, int y, int width, int height)
{
    const HWND window = Window(handle);
    if (!Of(window) || IsIconic(window)) return;
    SetWindowPos(window, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}
void Shape(void *handle, const Rect *rects, unsigned count)
{
    const HWND window = Window(handle);
    if (!Of(window)) return;
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    for (unsigned i = 0; i < count; ++i)
        if (HRGN one = CreateRectRgn(rects[i].left, rects[i].top, rects[i].right, rects[i].bottom))
        {
            CombineRgn(region, region, one, RGN_OR);
            DeleteObject(one);
        }
    // The region is the system's from here on.
    if (!SetWindowRgn(window, region, TRUE)) DeleteObject(region);
}
void Paint(void *handle, const unsigned *argb, int width, int height, int scale)
{
    const HWND window = Window(handle);
    Item *item = Of(window);
    if (!item) return;
    item->argb = argb; item->width = width; item->height = height; item->scale = scale < 1 ? 1 : scale;
    if (!argb || !IsWindowVisible(window) || IsIconic(window)) return;
    if (HDC dc = GetDC(window))
    {
        Blit(dc, *item);
        ReleaseDC(window, dc);
    }
}
void Show(void *handle, bool minimized)
{
    const HWND window = Window(handle);
    Item *item = Of(window);
    if (!item) return;
    // Hidden from the compositor until the first picture is in it: a new
    // window never shows an empty frame.
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof cloak);
    ShowWindow(window, minimized ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE);
    if (!minimized)
        if (HDC dc = GetDC(window))
        {
            Blit(dc, *item);
            ReleaseDC(window, dc);
        }
    cloak = FALSE;
    DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof cloak);
}
void Minimize(void *handle, bool minimized)
{
    const HWND window = Window(handle);
    if (!Of(window) || (IsIconic(window) != 0) == minimized) return;
    // The active window hands the activation on when it goes.
    if (minimized) ShowWindow(window, GetForegroundWindow() == window ? SW_MINIMIZE : SW_SHOWMINNOACTIVE);
    else
    {
        // Back in front of the other windows: somebody asked for it.
        ShowWindow(window, SW_SHOWNOACTIVATE);
        SetWindowPos(window, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}
bool Minimized(void *handle) { return Of(Window(handle)) && IsIconic(Window(handle)); }
void GuestMinimized(void *handle, bool minimized)
{
    if (Item *item = Of(Window(handle))) item->guest_minimized = minimized;
}
void Order(void *const *windows, unsigned count)
{
    if (count < 2) return;
    // Where each stands now, from the front.
    struct Depths { std::unordered_map<HWND, double> of; double next = 0; } depths;
    for (unsigned i = 0; i < count; ++i)
        if (windows[i]) depths.of[Window(windows[i])] = -1;
    EnumWindows([](HWND window, LPARAM context) -> BOOL {
        auto &all = *reinterpret_cast<Depths *>(context);
        if (const auto found = all.of.find(window); found != all.of.end()) found->second = all.next;
        all.next += 1;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&depths));
    for (unsigned i = count; i-- > 1;)
    {
        const HWND front = Window(windows[i - 1]), behind = Window(windows[i]);
        if (!front || !behind) continue;
        const double front_depth = depths.of[front], behind_depth = depths.of[behind];
        if (front_depth < 0 || behind_depth < 0 || front_depth < behind_depth) continue;
        // Just in front of the one it belongs in front of; what stands
        // between other windows of the PC stays there.
        const HWND above = GetWindow(behind, GW_HWNDPREV);
        SetWindowPos(front, above ? above : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        depths.of[front] = behind_depth - 0.5;
    }
}
bool Active() { return Ours(GetForegroundWindow()); }
bool IsActive(void *handle) { return handle && GetForegroundWindow() == Window(handle); }
bool Activate(void *handle, bool first)
{
    const HWND window = Window(handle);
    if (!Of(window) || (!first && !Active())) return false;
    if (GetForegroundWindow() == window) return true;
    return SetForegroundWindow(window) != 0;
}
void Program(void *handle, const char *name)
{
    const HWND window = Window(handle);
    if (!Of(window) || !name) return;
    wchar_t wide[128] = L"Neo98.Program.";
    const size_t prefix = wcslen(wide);
    size_t length = prefix;
    // The identifier takes no spaces.
    for (const char *p = name; *p && length + 1 < sizeof wide / sizeof *wide; ++p)
        wide[length++] = (*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '.' ? wchar_t(*p) : L'_';
    wide[length] = 0;
    if (length == prefix) return;
    IPropertyStore *store = nullptr;
    if (FAILED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&store))) || !store) return;
    PROPVARIANT value;
    PropVariantInit(&value);
    const size_t bytes = (length + 1) * sizeof(wchar_t);
    if (auto *text = static_cast<wchar_t *>(CoTaskMemAlloc(bytes)))
    {
        memcpy(text, wide, bytes);
        value.vt = VT_LPWSTR;
        value.pwszVal = text;
        store->SetValue(ApplicationId, value);
        store->Commit();
        PropVariantClear(&value);
    }
    store->Release();
}
bool Next(Event &event)
{
    if (events.empty()) return false;
    event = events.front(); events.pop_front(); return true;
}
std::string Describe(void *handle)
{
    const HWND window = Window(handle);
    if (!Of(window)) return "win=0";
    RECT frame{};
    GetWindowRect(window, &frame);
    // The shape: its bounds, the number of its rectangles and its area.
    int rects = 0;
    long long area = 0;
    RECT bounds{};
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (GetWindowRgn(window, region) != ERROR)
    {
        GetRgnBox(region, &bounds);
        if (const DWORD size = GetRegionData(region, 0, nullptr))
        {
            std::vector<char> buffer(size);
            auto *data = reinterpret_cast<RGNDATA *>(buffer.data());
            if (GetRegionData(region, size, data))
            {
                rects = int(data->rdh.nCount);
                const auto *each = reinterpret_cast<const RECT *>(data->Buffer);
                for (int i = 0; i < rects; ++i) area += (long long)(each[i].right - each[i].left) * (each[i].bottom - each[i].top);
            }
        }
    }
    DeleteObject(region);
    struct Depth { HWND window; int at = 0, found = -1; } depth{window};
    EnumWindows([](HWND each, LPARAM context) -> BOOL {
        auto &d = *reinterpret_cast<Depth *>(context);
        if (each == d.window) { d.found = d.at; return FALSE; }
        ++d.at;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&depth));
    char line[320];
    snprintf(line, sizeof line,
             "win=%llx wx=%ld wy=%ld ww=%ld wh=%ld visible=%d iconic=%d style=%08lx exstyle=%08lx wowner=%llx "
             "shape=%ld,%ld,%ld,%ld rects=%d area=%lld z=%d active=%d",
             (unsigned long long)reinterpret_cast<UINT_PTR>(window), frame.left, frame.top, frame.right - frame.left,
             frame.bottom - frame.top, IsWindowVisible(window) ? 1 : 0, IsIconic(window) ? 1 : 0,
             (unsigned long)GetWindowLongPtrW(window, GWL_STYLE), (unsigned long)GetWindowLongPtrW(window, GWL_EXSTYLE),
             (unsigned long long)reinterpret_cast<UINT_PTR>(GetWindow(window, GW_OWNER)), bounds.left, bounds.top, bounds.right,
             bounds.bottom, rects, area, depth.found, GetForegroundWindow() == window ? 1 : 0);
    return line;
}
}
