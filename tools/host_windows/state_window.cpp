// SPDX-License-Identifier: GPL-2.0-or-later
// The window "States" of a game machine in the Windows host
// (tools/host_state_window.h), from Win32 itself. Compiled against the real
// Windows headers, without the POSIX layer, as tools/host_windows/window_shell.cpp.
//
// The left side lists "Now", the game as it is, and below it the saved
// states, the newest first, each with its picture, its name and its time.
// The right side shows the chosen one large with its name to edit, why it
// cannot be loaded when it cannot, and the buttons. The first button saves a
// state when "Now" is chosen and loads the chosen state otherwise.
//
// The window only queues requests; the host takes them in its loop
// (LinuxHost::States::Poll, tools/host_states_linux.h) and hands a new model
// back. Its messages come with those of the host's own window, on the same
// thread. Without a screen (SDL's dummy driver) it is built the same and
// never shown; Perform drives it and draws it into a PNG.
#define NOMINMAX
#include "../host_state_window.h"
#include "window_shell.h"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <windows.h>
#include <objidl.h>
namespace Gdiplus
{
using std::max;
using std::min;
}
#include <gdiplus.h>

namespace HostStateWindow
{
namespace
{
enum : int { IdList = 200, IdName, IdPrimary, IdRename, IdKeep, IdDelete, IdClose, IdPreview };
const wchar_t *const ClassName = L"Neo98States";
HWND window = nullptr, list = nullptr, name = nullptr, primary = nullptr, rename_button = nullptr, keep = nullptr;
HWND remove_button = nullptr, detail = nullptr, when = nullptr, preview = nullptr;
HFONT font = nullptr, bold = nullptr;
WNDPROC name_procedure = nullptr;
Model model;
// The id of the chosen state; empty for "Now".
std::string selected;
std::deque<Request> requests;
std::deque<bool> answers;
ULONG_PTR graphics_token = 0;
std::map<std::string, std::unique_ptr<Gdiplus::Bitmap>> pictures;
int dpi = 96;

int Px(int points) { return MulDiv(points, dpi, 96); }
std::wstring Wide(const std::string &text)
{
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (count <= 1) return {};
    std::wstring wide(size_t(count - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), count);
    return wide;
}
std::string Narrow(const std::wstring &text)
{
    const int count = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (count <= 1) return {};
    std::string narrow(size_t(count - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, narrow.data(), count, nullptr, nullptr);
    return narrow;
}
std::string TimeText(long long seconds)
{
    const time_t value = time_t(seconds);
    struct tm parts = {};
    localtime_s(&parts, &value);
    char text[64] = {};
    strftime(text, sizeof text, "%d.%m.%Y %H:%M:%S", &parts);
    return text;
}
const Row *Chosen()
{
    for (const auto &row : model.rows)
        if (row.id == selected) return &row;
    return nullptr;
}
std::string NameText()
{
    std::wstring text(size_t(GetWindowTextLengthW(name)) + 1, L'\0');
    text.resize(size_t(GetWindowTextW(name, text.data(), int(text.size()))));
    return Narrow(text);
}
// The picture of a state, read whole and drawn into a bitmap of its own:
// the file is not held open, so the state can be deleted while it is shown.
Gdiplus::Bitmap *Picture(const std::string &path)
{
    if (path.empty()) return nullptr;
    const auto known = pictures.find(path);
    if (known != pictures.end()) return known->second.get();
    std::unique_ptr<Gdiplus::Bitmap> copy;
    if (FILE *file = _wfopen(Wide(path).c_str(), L"rb"))
    {
        fseek(file, 0, SEEK_END);
        const long size = ftell(file);
        fseek(file, 0, SEEK_SET);
        HGLOBAL memory = size > 0 && size < (64 << 20) ? GlobalAlloc(GMEM_MOVEABLE, size_t(size)) : nullptr;
        if (memory)
        {
            void *bytes = GlobalLock(memory);
            const bool read = bytes && fread(bytes, 1, size_t(size), file) == size_t(size);
            GlobalUnlock(memory);
            IStream *stream = nullptr;
            if (read && SUCCEEDED(CreateStreamOnHGlobal(memory, TRUE, &stream)))
            {
                {
                    Gdiplus::Bitmap source(stream);
                    if (source.GetLastStatus() == Gdiplus::Ok && source.GetWidth() && source.GetHeight())
                    {
                        copy = std::make_unique<Gdiplus::Bitmap>(INT(source.GetWidth()), INT(source.GetHeight()), PixelFormat32bppARGB);
                        Gdiplus::Graphics draw(copy.get());
                        draw.DrawImage(&source, 0, 0, INT(source.GetWidth()), INT(source.GetHeight()));
                    }
                }
                stream->Release();
            }
            else
                GlobalFree(memory);
        }
        fclose(file);
    }
    return (pictures[path] = std::move(copy)).get();
}
// Draws a picture into a box, as large as fits, its proportions kept.
void DrawPicture(HDC dc, const RECT &box, Gdiplus::Bitmap *picture)
{
    if (!picture) return;
    const int room_width = box.right - box.left, room_height = box.bottom - box.top;
    const double scale = std::min(double(room_width) / picture->GetWidth(), double(room_height) / picture->GetHeight());
    const int width = std::max(1, int(picture->GetWidth() * scale)), height = std::max(1, int(picture->GetHeight() * scale));
    Gdiplus::Graphics draw(dc);
    draw.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    draw.DrawImage(picture, box.left + (room_width - width) / 2, box.top + (room_height - height) / 2, width, height);
}
void SetText(HWND control, const std::string &text) { SetWindowTextW(control, Wide(text).c_str()); }
// The right side for the chosen row.
void Selection()
{
    const Row *row = Chosen();
    SetText(name, row ? row->name : std::string());
    SetText(when, row ? TimeText(row->time) + (row->kind == "auto" ? " \xC2\xB7 automatic" : "") +
                            (row->current ? " \xC2\xB7 the game stands on it" : "")
                      : std::string("The game as it is now"));
    SetText(primary, row ? "Load" : "Save state");
    EnableWindow(primary, row ? row->usable : model.can_save);
    EnableWindow(rename_button, row != nullptr);
    EnableWindow(remove_button, row != nullptr);
    ShowWindow(keep, row && row->kind == "auto" ? SW_SHOWNA : SW_HIDE);
    SetText(detail, row ? row->reason : model.save_reason);
    InvalidateRect(preview, nullptr, TRUE);
}
int ChosenIndex()
{
    for (size_t i = 0; i < model.rows.size(); ++i)
        if (model.rows[i].id == selected) return int(i) + 1;
    return 0;
}
void Push(Request::Kind kind) { requests.push_back({kind, selected, NameText()}); }
void Press()
{
    const Row *row = Chosen();
    if (row ? row->usable : model.can_save) Push(row ? Request::Load : Request::Save);
}
void AskDelete()
{
    const Row *row = Chosen();
    if (!row) return;
    bool yes = true;
    if (!answers.empty()) { yes = answers.front(); answers.pop_front(); }
    else if (IsWindowVisible(window))
        yes = MessageBoxW(window, Wide("Delete the state \"" + row->name + "\"?").c_str(), L"States",
                          MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
    if (yes) requests.push_back({Request::Delete, selected, {}});
}
void DrawRow(const DRAWITEMSTRUCT &item)
{
    if (item.itemID == UINT(-1)) return;
    const Row *row = item.itemID && item.itemID <= model.rows.size() ? &model.rows[item.itemID - 1] : nullptr;
    const bool chosen = item.itemState & ODS_SELECTED;
    FillRect(item.hDC, &item.rcItem, GetSysColorBrush(chosen ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    RECT picture{item.rcItem.left + Px(6), item.rcItem.top + Px(4), item.rcItem.left + Px(6) + Px(64), item.rcItem.bottom - Px(4)};
    if (row && !row->picture.empty()) DrawPicture(item.hDC, picture, Picture(row->picture));
    SetBkMode(item.hDC, TRANSPARENT);
    RECT text{picture.right + Px(8), item.rcItem.top + Px(5), item.rcItem.right - Px(6), item.rcItem.top + (item.rcItem.bottom - item.rcItem.top) / 2};
    SetTextColor(item.hDC, GetSysColor(chosen ? COLOR_HIGHLIGHTTEXT : row && !row->usable ? COLOR_GRAYTEXT : COLOR_WINDOWTEXT));
    HGDIOBJ old = SelectObject(item.hDC, bold);
    const std::wstring title = Wide(row ? std::string(row->current ? "\xE2\x97\x8F " : "") + row->name : std::string("Now"));
    DrawTextW(item.hDC, title.c_str(), -1, &text, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(item.hDC, font);
    text.top = text.bottom;
    text.bottom = item.rcItem.bottom - Px(5);
    if (!chosen) SetTextColor(item.hDC, GetSysColor(COLOR_GRAYTEXT));
    const std::wstring second = Wide(row ? TimeText(row->time) + (row->kind == "auto" ? " \xC2\xB7 automatic" : "") +
                                               (row->usable ? "" : row->damaged ? " \xC2\xB7 damaged" : " \xC2\xB7 does not fit")
                                         : std::string("The game as it is"));
    DrawTextW(item.hDC, second.c_str(), -1, &text, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(item.hDC, old);
    if (item.itemState & ODS_FOCUS) DrawFocusRect(item.hDC, &item.rcItem);
}
void DrawPreview(const DRAWITEMSTRUCT &item)
{
    FillRect(item.hDC, &item.rcItem, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    const Row *row = Chosen();
    Gdiplus::Bitmap *picture = row ? Picture(row->picture) : nullptr;
    if (picture) { DrawPicture(item.hDC, item.rcItem, picture); return; }
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, RGB(160, 160, 160));
    HGDIOBJ old = SelectObject(item.hDC, font);
    RECT box = item.rcItem;
    DrawTextW(item.hDC, row ? L"No picture" : L"Now", -1, &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(item.hDC, old);
}
// Enter in the name field renames the chosen state, or saves one with that
// name; Escape closes the window.
LRESULT CALLBACK NameProcedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_KEYDOWN && wparam == VK_RETURN) { if (Chosen()) Push(Request::Rename); else Press(); return 0; }
    if (message == WM_KEYDOWN && wparam == VK_ESCAPE) { requests.push_back({Request::Close, {}, {}}); return 0; }
    if (message == WM_CHAR && (wparam == VK_RETURN || wparam == VK_ESCAPE)) return 0;
    return CallWindowProcW(name_procedure, hwnd, message, wparam, lparam);
}
LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message)
    {
    case WM_MEASUREITEM:
        if (wparam == IdList) { reinterpret_cast<MEASUREITEMSTRUCT *>(lparam)->itemHeight = UINT(Px(56)); return TRUE; }
        break;
    case WM_DRAWITEM:
    {
        const auto &item = *reinterpret_cast<const DRAWITEMSTRUCT *>(lparam);
        if (item.CtlID == IdList) DrawRow(item);
        else if (item.CtlID == IdPreview) DrawPreview(item);
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IdList:
            if (HIWORD(wparam) == LBN_SELCHANGE)
            {
                const LRESULT index = SendMessageW(list, LB_GETCURSEL, 0, 0);
                selected = index > 0 && size_t(index) <= model.rows.size() ? model.rows[size_t(index) - 1].id : std::string();
                Selection();
            }
            else if (HIWORD(wparam) == LBN_DBLCLK) Press();
            return 0;
        case IdPrimary: Press(); return 0;
        case IdRename: if (Chosen()) Push(Request::Rename); return 0;
        case IdKeep: if (Chosen()) Push(Request::Keep); return 0;
        case IdDelete: AskDelete(); return 0;
        case IdClose: requests.push_back({Request::Close, {}, {}}); return 0;
        }
        break;
    case WM_CLOSE:
        requests.push_back({Request::Close, {}, {}});
        return 0;
    case WM_DESTROY:
        if (hwnd == window) window = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}
HWND Control(const wchar_t *type, const wchar_t *text, DWORD style, DWORD extended, int id, int x, int y, int width, int height)
{
    HWND control = CreateWindowExW(extended, type, text, WS_CHILD | WS_VISIBLE | style, Px(x), Px(y), Px(width), Px(height), window,
                                   reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    return control;
}
bool Create()
{
    if (!graphics_token)
    {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&graphics_token, &input, nullptr) != Gdiplus::Ok) return false;
    }
    WNDCLASSW type{};
    type.lpfnWndProc = Procedure;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)) /* IDC_ARROW */;
    type.hbrBackground = reinterpret_cast<HBRUSH>(INT_PTR(COLOR_BTNFACE + 1));
    type.lpszClassName = ClassName;
    RegisterClassW(&type);
    HWND owner = static_cast<HWND>(WindowShell::Handle());
    dpi = owner ? int(GetDpiForWindow(owner)) : int(GetDpiForSystem());
    if (dpi <= 0) dpi = 96;
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof metrics;
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0, UINT(dpi));
    font = CreateFontIndirectW(&metrics.lfMessageFont);
    metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
    bold = CreateFontIndirectW(&metrics.lfMessageFont);
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT frame{0, 0, Px(760), Px(468)};
    AdjustWindowRectExForDpi(&frame, style, FALSE, WS_EX_DLGMODALFRAME, UINT(dpi));
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (RECT over{}; owner && GetWindowRect(owner, &over))
    {
        x = over.left + ((over.right - over.left) - (frame.right - frame.left)) / 2;
        y = over.top + ((over.bottom - over.top) - (frame.bottom - frame.top)) / 2;
    }
    window = CreateWindowExW(WS_EX_DLGMODALFRAME | (owner ? 0 : WS_EX_TOOLWINDOW), ClassName, L"States", style, x, y, frame.right - frame.left, frame.bottom - frame.top,
                             owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return false;
    list = Control(L"LISTBOX", L"", WS_VSCROLL | WS_TABSTOP | LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT | LBS_NOTIFY, WS_EX_CLIENTEDGE,
                   IdList, 14, 14, 330, 440);
    preview = Control(L"STATIC", L"", SS_OWNERDRAW, 0, IdPreview, 358, 14, 388, 240);
    name = Control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, IdName, 358, 264, 388, 24);
    SendMessageW(name, EM_SETLIMITTEXT, 120, 0);
    SendMessageW(name, 0x1501 /* EM_SETCUEBANNER */, TRUE, reinterpret_cast<LPARAM>(L"Name of the state"));
    name_procedure = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(name, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(NameProcedure)));
    when = Control(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS, 0, -1, 358, 294, 388, 18);
    detail = Control(L"STATIC", L"", SS_NOPREFIX, 0, -1, 358, 316, 388, 66);
    primary = Control(L"BUTTON", L"Save state", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, IdPrimary, 358, 390, 124, 28);
    rename_button = Control(L"BUTTON", L"Rename", WS_TABSTOP, 0, IdRename, 490, 390, 124, 28);
    remove_button = Control(L"BUTTON", L"Delete\x2026", WS_TABSTOP, 0, IdDelete, 622, 390, 124, 28);
    keep = Control(L"BUTTON", L"Keep automatic state", WS_TABSTOP, 0, IdKeep, 358, 426, 190, 28);
    Control(L"BUTTON", L"Close", WS_TABSTOP, 0, IdClose, 622, 426, 124, 28);
    return true;
}
bool SavePng(const std::string &path)
{
    // WM_PRINT draws from the corner of the window, its frame included.
    RECT frame{};
    GetWindowRect(window, &frame);
    const int width = frame.right - frame.left, height = frame.bottom - frame.top;
    if (width <= 0 || height <= 0) return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool saved = false;
    if (bitmap)
    {
        HGDIOBJ old = SelectObject(dc, bitmap);
        // An edit control draws itself only while it can be seen: a window
        // that is not shown stands beside the screen for the picture.
        const bool hidden = !IsWindowVisible(window);
        if (hidden)
        {
            SetWindowPos(window, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            ShowWindow(window, SW_SHOWNOACTIVATE);
        }
        SendMessageW(window, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_NONCLIENT | PRF_CLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
        if (hidden)
        {
            ShowWindow(window, SW_HIDE);
            SetWindowPos(window, nullptr, frame.left, frame.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        GdiFlush();
        SelectObject(dc, old);
        // The colours without their fourth byte, which GDI leaves at zero.
        Gdiplus::Bitmap picture(width, height, width * 4, PixelFormat32bppRGB, static_cast<BYTE *>(bits));
        static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        saved = picture.Save(Wide(path).c_str(), &png, nullptr) == Gdiplus::Ok;
        DeleteObject(bitmap);
    }
    DeleteDC(dc);
    return saved;
}
void Describe()
{
    for (size_t i = 0; i <= model.rows.size(); ++i)
    {
        const Row *row = i ? &model.rows[i - 1] : nullptr;
        printf("NEO98 HOST state-window row %zu id=%s kind=%s usable=%d current=%d chosen=%d picture=%d name=\"%s\"\n", i,
               row ? row->id.c_str() : "jetzt", row ? row->kind.c_str() : "-", !row || row->usable ? 1 : 0, row && row->current ? 1 : 0,
               int(i) == ChosenIndex() ? 1 : 0, row && Picture(row->picture) ? 1 : 0, row ? row->name.c_str() : "Now");
    }
    const auto text = [](HWND control) {
        std::wstring value(size_t(GetWindowTextLengthW(control)) + 1, L'\0');
        value.resize(size_t(GetWindowTextW(control, value.data(), int(value.size()))));
        return Narrow(value);
    };
    printf("NEO98 HOST state-window side title=\"%s\" name=\"%s\" when=\"%s\" button=\"%s\" enabled=%d delete=%d keep=%d picture=%d "
           "reason=\"%s\"\n",
           text(window).c_str(), text(name).c_str(), text(when).c_str(), text(primary).c_str(), IsWindowEnabled(primary) ? 1 : 0,
           IsWindowEnabled(remove_button) ? 1 : 0, GetWindowLongPtrW(keep, GWL_STYLE) & WS_VISIBLE ? 1 : 0,
           Chosen() && Picture(Chosen()->picture) ? 1 : 0, text(detail).c_str());
    fflush(stdout);
}
} // namespace

void Update(const Model &value, const std::string &select)
{
    model = value;
    if (!window) return;
    if (!select.empty()) selected = select;
    if (!selected.empty() && !Chosen()) selected.clear();
    // A picture of a state that is gone is not kept.
    for (auto known = pictures.begin(); known != pictures.end();)
        if (std::none_of(model.rows.begin(), model.rows.end(), [&](const Row &row) { return row.picture == known->first; }))
            known = pictures.erase(known);
        else
            ++known;
    SetText(window, model.game + " \xC2\xB7 States");
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i <= model.rows.size(); ++i) SendMessageW(list, LB_ADDSTRING, 0, LPARAM(i));
    SendMessageW(list, LB_SETCURSEL, WPARAM(ChosenIndex()), 0);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    Selection();
}
bool Open(const Model &value)
{
    if (!window)
    {
        selected.clear();
        if (!Create()) return false;
    }
    Update(value, selected);
    // On a screen only: SDL's dummy driver gives the host no window to own it.
    if (WindowShell::Handle())
    {
        ShowWindow(window, SW_SHOW);
        SetForegroundWindow(window);
        SetFocus(list);
    }
    return true;
}
bool IsOpen() { return window != nullptr; }
void Close()
{
    if (window)
    {
        HWND old = window;
        window = nullptr;
        DestroyWindow(old);
    }
    pictures.clear();
    if (font) { DeleteObject(font); font = nullptr; }
    if (bold) { DeleteObject(bold); bold = nullptr; }
}
bool Next(Request &request)
{
    if (requests.empty()) return false;
    request = std::move(requests.front());
    requests.pop_front();
    return true;
}
void Answers(const char *given)
{
    answers.clear();
    std::string text = given ? given : "";
    for (size_t begin = 0; begin <= text.size() && !text.empty();)
    {
        const size_t end = std::min(text.find('|', begin), text.size());
        answers.push_back(text.compare(begin, end - begin, "yes") == 0);
        begin = end + 1;
    }
}
bool Perform(const std::string &command)
{
    if (!window) return false;
    const auto equals = command.find('=');
    const std::string what = command.substr(0, equals), value = equals == std::string::npos ? std::string() : command.substr(equals + 1);
    if (what == "select")
    {
        std::string id;
        if (value != "jetzt" && value != "now")
        {
            for (const auto &row : model.rows)
                if (id.empty() && (row.id == value || row.name == value)) id = row.id;
            if (id.empty()) return false;
        }
        selected = id;
        SendMessageW(list, LB_SETCURSEL, WPARAM(ChosenIndex()), 0);
        Selection();
        return true;
    }
    if (what == "load")
    {
        if (!Chosen() || !Chosen()->usable) return false;
        requests.push_back({Request::Load, selected, {}});
        return true;
    }
    if (what == "save")
    {
        if (!model.can_save) return false;
        requests.push_back({Request::Save, {}, value});
        return true;
    }
    if (what == "rename")
    {
        if (!Chosen()) return false;
        SetText(name, value);
        requests.push_back({Request::Rename, selected, value});
        return true;
    }
    if (what == "keep")
    {
        if (!Chosen() || Chosen()->kind != "auto") return false;
        requests.push_back({Request::Keep, selected, {}});
        return true;
    }
    if (what == "delete")
    {
        if (!Chosen()) return false;
        AskDelete();
        return true;
    }
    if (what == "close") { requests.push_back({Request::Close, {}, {}}); return true; }
    if (what == "describe") { Describe(); return true; }
    if (what == "png") return SavePng(value);
    return false;
}
} // namespace HostStateWindow
