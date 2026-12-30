// SPDX-License-Identifier: GPL-2.0-or-later
// The window "Set up Neo98" of the Windows host (tools/host_windows/setup_window.h),
// from Win32 itself. Compiled against the real Windows headers, without the
// POSIX layer, as tools/host_windows/window_shell.cpp.
//
// Setup is a program of its own: the Python of the setup toolkit runs
// tools/linux_setup.py, which copies a Windows 98 folder or installs one
// from a CD image (tools/setup_win98.py). It has no console and no window.
// Its standard output and error are one pipe, whose lines go into the log of
// this window; its standard input is another: the first line is the product
// key, which so never is part of a command line, and a further line or the
// end of the pipe is Cancel, since Windows has no signal to send. The
// process and everything it starts (QEMU) are in a job that ends with this
// program.
#define NOMINMAX
#include "setup_window.h"
#include "window_shell.h"
#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>
#include <windows.h>
#include <commctrl.h>
#include <objidl.h>
namespace Gdiplus
{
using std::max;
using std::min;
}
#include <gdiplus.h>

namespace SetupWindow
{
namespace
{
enum : int { IdStart = IDOK, IdCancel = IDCANCEL, IdFolder = 100, IdImage, IdSource, IdTarget, IdKey, IdPreview, IdLog, IdProgress };
const wchar_t *const ClassName = L"Neo98Setup";
const UINT_PTR Timer = 1;
// How long setup has to take away what it began after Cancel, before its
// processes are ended.
const ULONGLONG CancelGrace = 20000;
HWND window = nullptr, folder_button = nullptr, image_button = nullptr, source = nullptr, target = nullptr, key = nullptr;
HWND preview = nullptr, log_box = nullptr, progress = nullptr, start = nullptr, cancel_button = nullptr;
HFONT font = nullptr;
int dpi = 96;
Request request;
std::string chosen;
bool done = false;
// One run of setup.
struct
{
    bool active = false, cancelled = false;
    HANDLE process = nullptr, job = nullptr, input = nullptr, output = nullptr;
    // What it printed after its last line end.
    std::string pending;
    std::wstring to, preview_folder, preview_file;
    ULONGLONG cancel_time = 0, next_frame = 0;
    FILETIME frame_time{};
} run;
// The screen of the installation, as setup last wrote it.
std::unique_ptr<Gdiplus::Bitmap> frame;

int Px(int points) { return MulDiv(points, dpi, 96); }
std::wstring Wide(const std::string &text)
{
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring wide(size_t(std::max(count, 0)), L'\0');
    if (count > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), wide.data(), count);
    return wide;
}
std::string Narrow(const std::wstring &text)
{
    const int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string narrow(size_t(std::max(count, 0)), '\0');
    if (count > 0) WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), narrow.data(), count, nullptr, nullptr);
    return narrow;
}
std::wstring Text(HWND control)
{
    std::wstring text(size_t(GetWindowTextLengthW(control)) + 1, L'\0');
    text.resize(size_t(GetWindowTextW(control, text.data(), int(text.size()))));
    return text;
}
// A path as a person types or pastes it: Explorer's "Copy as path" puts it
// in quotation marks.
std::wstring PathText(HWND control)
{
    std::wstring text = Text(control);
    const auto space = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'"'; };
    while (!text.empty() && space(text.back())) text.pop_back();
    size_t from = 0;
    while (from < text.size() && space(text[from])) ++from;
    text.erase(0, from);
    while (text.size() > 3 && (text.back() == L'\\' || text.back() == L'/')) text.pop_back();
    return text;
}
bool IsFile(const std::wstring &path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}
bool IsDirectory(const std::wstring &path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}
// An argument as the program it is for takes its command line apart
// (CommandLineToArgvW and the C runtime).
std::wstring Quote(const std::wstring &argument)
{
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) return argument;
    std::wstring quoted = L"\"";
    for (auto at = argument.begin();; ++at)
    {
        size_t slashes = 0;
        while (at != argument.end() && *at == L'\\') { ++at; ++slashes; }
        if (at == argument.end()) { quoted.append(slashes * 2, L'\\'); break; }
        quoted.append(*at == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        quoted.push_back(*at);
    }
    quoted.push_back(L'"');
    return quoted;
}
// A line for the log of the window and, as on the other systems, for who
// started the host from a terminal.
void Append(const std::string &text)
{
    fputs(text.c_str(), stdout);
    fflush(stdout);
    std::wstring lines;
    for (const wchar_t c : Wide(text))
    {
        if (c == L'\r') continue;
        if (c == L'\n') lines += L"\r\n";
        else lines += c;
    }
    int length = GetWindowTextLengthW(log_box);
    if (length > 100000)
    {
        SendMessageW(log_box, EM_SETSEL, 0, 20000);
        SendMessageW(log_box, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
        length = GetWindowTextLengthW(log_box);
    }
    SendMessageW(log_box, EM_SETSEL, WPARAM(length), LPARAM(length));
    SendMessageW(log_box, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(lines.c_str()));
    SendMessageW(log_box, EM_SCROLLCARET, 0, 0);
}
std::string ErrorText(DWORD error)
{
    wchar_t text[512] = L"";
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0, text, 511, nullptr);
    std::wstring message = text;
    while (!message.empty() && (message.back() == L'\n' || message.back() == L'\r' || message.back() == L' ')) message.pop_back();
    return message.empty() ? "error " + std::to_string(error) : Narrow(message);
}
// The form while setup runs and while it waits for the person.
void Enable(bool idle)
{
    for (HWND control : {folder_button, image_button, source, target, key, start}) EnableWindow(control, idle);
    EnableWindow(cancel_button, TRUE);
    SendMessageW(progress, PBM_SETMARQUEE, !idle, 30);
    ShowWindow(progress, idle ? SW_HIDE : SW_SHOWNA);
}
void CloseHandles()
{
    for (HANDLE *handle : {&run.input, &run.output, &run.process, &run.job})
    {
        if (*handle) CloseHandle(*handle);
        *handle = nullptr;
    }
}
// Setup with its pipes, in a job that ends with this program.
bool Spawn(const std::wstring &program, std::wstring command, std::string &why)
{
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE input_read = nullptr, output_write = nullptr;
    const auto failed = [&](const char *what) {
        why = std::string(what) + ": " + ErrorText(GetLastError());
        for (HANDLE handle : {input_read, output_write}) if (handle) CloseHandle(handle);
        CloseHandles();
        return false;
    };
    if (!CreatePipe(&input_read, &run.input, &inherit, 0) || !CreatePipe(&run.output, &output_write, &inherit, 0)) return failed("pipe");
    SetHandleInformation(run.input, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(run.output, HANDLE_FLAG_INHERIT, 0);
    run.job = CreateJobObjectW(nullptr, nullptr);
    if (!run.job) return failed("job");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(run.job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    // Only the two ends of the pipes go to setup, whatever else this program
    // holds open.
    HANDLE handles[] = {input_read, output_write};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> storage(size);
    const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size) ||
        !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof handles, nullptr, nullptr))
        return failed("handles");
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input_read;
    startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = output_write;
    startup.lpAttributeList = list;
    // What setup prints is UTF-8, whatever the code page of the PC.
    SetEnvironmentVariableW(L"PYTHONUTF8", L"1");
    SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8");
    PROCESS_INFORMATION made{};
    const BOOL created = CreateProcessW(program.empty() ? nullptr : program.c_str(), command.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                        &startup.StartupInfo, &made);
    const DWORD error = GetLastError();
    DeleteProcThreadAttributeList(list);
    if (!created)
    {
        SetLastError(error);
        return failed(program.empty() ? "python.exe" : Narrow(program).c_str());
    }
    AssignProcessToJobObject(run.job, made.hProcess);
    ResumeThread(made.hThread);
    CloseHandle(made.hThread);
    CloseHandle(input_read);
    CloseHandle(output_write);
    run.process = made.hProcess;
    return true;
}
// What setup printed since the last look, in whole lines.
void Drain(bool all)
{
    for (;;)
    {
        DWORD available = 0, count = 0;
        char bytes[4096];
        if (!PeekNamedPipe(run.output, nullptr, 0, nullptr, &available, nullptr) || !available) break;
        if (!ReadFile(run.output, bytes, std::min<DWORD>(available, sizeof bytes), &count, nullptr) || !count) break;
        run.pending.append(bytes, count);
    }
    const auto end = run.pending.rfind('\n');
    if (end != std::string::npos)
    {
        Append(run.pending.substr(0, end + 1));
        run.pending.erase(0, end + 1);
    }
    if (all && !run.pending.empty())
    {
        Append(run.pending + "\n");
        run.pending.clear();
    }
}
// The picture setup writes of the installation's screen, read whole: the
// file is not held open, since setup replaces it twice a second.
void LoadFrame()
{
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(run.preview_file.c_str(), GetFileExInfoStandard, &info) ||
        !CompareFileTime(&info.ftLastWriteTime, &run.frame_time))
        return;
    HANDLE file = CreateFileW(run.preview_file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const DWORD size = GetFileSize(file, nullptr);
    HGLOBAL memory = size && size < (64u << 20) ? GlobalAlloc(GMEM_MOVEABLE, size) : nullptr;
    DWORD count = 0;
    bool read = false;
    if (memory)
    {
        void *bytes = GlobalLock(memory);
        read = bytes && ReadFile(file, bytes, size, &count, nullptr) && count == size;
        GlobalUnlock(memory);
    }
    CloseHandle(file);
    IStream *stream = nullptr;
    if (read && SUCCEEDED(CreateStreamOnHGlobal(memory, TRUE, &stream)))
    {
        {
            Gdiplus::Bitmap picture(stream);
            if (picture.GetLastStatus() == Gdiplus::Ok && picture.GetWidth() && picture.GetHeight())
            {
                auto copy = std::make_unique<Gdiplus::Bitmap>(INT(picture.GetWidth()), INT(picture.GetHeight()), PixelFormat32bppRGB);
                Gdiplus::Graphics draw(copy.get());
                draw.DrawImage(&picture, 0, 0, INT(picture.GetWidth()), INT(picture.GetHeight()));
                frame = std::move(copy);
                run.frame_time = info.ftLastWriteTime;
                InvalidateRect(preview, nullptr, FALSE);
            }
        }
        stream->Release();
    }
    else if (memory)
        GlobalFree(memory);
}
void DrawPreview(const DRAWITEMSTRUCT &item)
{
    const int width = item.rcItem.right - item.rcItem.left, height = item.rcItem.bottom - item.rcItem.top;
    HDC memory = CreateCompatibleDC(item.hDC);
    HBITMAP bitmap = CreateCompatibleBitmap(item.hDC, width, height);
    HGDIOBJ before = SelectObject(memory, bitmap);
    const RECT whole{0, 0, width, height};
    FillRect(memory, &whole, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    if (frame)
    {
        const double scale = std::min(double(width) / frame->GetWidth(), double(height) / frame->GetHeight());
        const int w = std::max(1, int(frame->GetWidth() * scale)), h = std::max(1, int(frame->GetHeight() * scale));
        Gdiplus::Graphics draw(memory);
        draw.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        draw.DrawImage(frame.get(), (width - w) / 2, (height - h) / 2, w, h);
    }
    BitBlt(item.hDC, item.rcItem.left, item.rcItem.top, width, height, memory, 0, 0, SRCCOPY);
    SelectObject(memory, before);
    DeleteObject(bitmap);
    DeleteDC(memory);
}
void RemovePreview()
{
    frame.reset();
    InvalidateRect(preview, nullptr, FALSE);
    if (run.preview_folder.empty()) return;
    DeleteFileW(run.preview_file.c_str());
    DeleteFileW((run.preview_file + L".tmp").c_str());
    RemoveDirectoryW(run.preview_folder.c_str());
    run.preview_folder.clear();
}
// Setup ended with this exit code.
void Ended(DWORD code)
{
    KillTimer(window, Timer);
    Drain(true);
    CloseHandles();
    RemovePreview();
    const bool cancelled = run.cancelled;
    run.active = run.cancelled = false;
    if (cancelled)
    {
        done = true;
        return;
    }
    if (code == 0 && Valid(Narrow(run.to)))
    {
        chosen = Narrow(run.to);
        done = true;
        return;
    }
    Enable(true);
    if (code == 3)
    {
        // The key: refused by Windows Setup, missing or malformed. Setup
        // removed what it made; the next Start begins again.
        Append("Windows Setup did not accept the product key. Check it and click Start again.\n");
        SetFocus(key);
    }
    else
        Append("Setup failed. See the message above for details.\n");
    if (request.automatic) done = true;
}
void Tick()
{
    if (!run.active) return;
    Drain(false);
    const ULONGLONG now = GetTickCount64();
    if (now >= run.next_frame)
    {
        LoadFrame();
        run.next_frame = now + 500;
    }
    if (run.cancelled && run.job && now - run.cancel_time > CancelGrace)
    {
        Append("Setup did not stop by itself and was ended.\n");
        TerminateJobObject(run.job, 2);
        run.cancel_time = now;
    }
    if (WaitForSingleObject(run.process, 0) != WAIT_OBJECT_0) return;
    DWORD code = 1;
    GetExitCodeProcess(run.process, &code);
    Ended(code);
}
void Begin()
{
    if (run.active) return;
    const std::wstring from = PathText(source), to = PathText(target);
    if (from.empty())
    {
        Append("Name a Windows 98 folder, an archive of one or a Windows 98 SE CD image first.\n");
        SetFocus(source);
        return;
    }
    // A folder setup has finished is used where it is.
    if (Valid(Narrow(from)) && IsFile(from + L"\\.neo98-setup.json"))
    {
        chosen = Narrow(from);
        done = true;
        return;
    }
    if (to.empty())
    {
        Append("Name the folder for the new machine first.\n");
        SetFocus(target);
        return;
    }
    wchar_t temporary[MAX_PATH + 2] = L"";
    GetTempPathW(MAX_PATH + 1, temporary);
    run.preview_folder = std::wstring(temporary) + L"neo98-preview-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                         std::to_wstring(GetTickCount64());
    if (!CreateDirectoryW(run.preview_folder.c_str(), nullptr))
    {
        Append("Could not create the temporary preview folder.\n");
        run.preview_folder.clear();
        return;
    }
    run.preview_file = run.preview_folder + L"\\live.png";
    const bool import = IsDirectory(from);
    const std::wstring program = Wide(request.python);
    std::wstring command = Quote(program.empty() ? L"python.exe" : program) + L" -u " + Quote(Wide(request.script)) +
                           (import ? L" import " : L" auto ") + Quote(from) + L" --target " + Quote(to) + L" --work " +
                           Quote(Wide(request.work)) + L" --preview " + Quote(run.preview_file) + L" --cancel-stdin";
    std::string why;
    if (!Spawn(program, command, why))
    {
        Append("Could not start setup: " + why + "\n");
        RemovePreview();
        return;
    }
    // The key is the first line setup reads. It goes nowhere else, and the
    // field is empty again afterwards.
    std::wstring typed = Text(key);
    std::string secret = import ? std::string() : typed.empty() ? request.key : Narrow(typed);
    secret += '\n';
    DWORD written = 0;
    WriteFile(run.input, secret.data(), DWORD(secret.size()), &written, nullptr);
    SecureZeroMemory(secret.data(), secret.size());
    SecureZeroMemory(typed.data(), typed.size() * sizeof(wchar_t));
    SecureZeroMemory(request.key.data(), request.key.size());
    request.key.clear();
    SetWindowTextW(key, L"");
    run.to = to;
    run.active = true;
    run.cancelled = false;
    run.pending.clear();
    run.frame_time = {};
    run.next_frame = 0;
    Enable(false);
    SetFocus(cancel_button);
    SetTimer(window, Timer, 50, nullptr);
}
// Cancel and the close box: without a run the person gives up; a run is
// asked to stop first, and the window closes when it has.
void Cancel()
{
    if (!run.active)
    {
        done = true;
        return;
    }
    if (run.cancelled) return;
    run.cancelled = true;
    run.cancel_time = GetTickCount64();
    Append("Cancelling: setup takes away what it began.\n");
    DWORD written = 0;
    WriteFile(run.input, "cancel\n", 7, &written, nullptr);
    CloseHandle(run.input);
    run.input = nullptr;
    EnableWindow(cancel_button, FALSE);
}
void Choose(bool folder)
{
    const std::string path = folder ? WindowShell::Choose(window, "Choose a Windows 98 folder", true)
                                    : WindowShell::Choose(window, "Choose an ISO, ZIP or 7z file", false, "CD images and archives",
                                                          "*.iso;*.zip;*.7z");
    if (!path.empty()) SetWindowTextW(source, Wide(path).c_str());
}
LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message)
    {
    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IdStart: Begin(); return 0;
        case IdCancel: Cancel(); return 0;
        case IdFolder: Choose(true); return 0;
        case IdImage: Choose(false); return 0;
        }
        break;
    case WM_TIMER:
        if (wparam == Timer) Tick();
        return 0;
    case WM_DRAWITEM:
        if (wparam == IdPreview)
        {
            DrawPreview(*reinterpret_cast<const DRAWITEMSTRUCT *>(lparam));
            return TRUE;
        }
        break;
    case WM_CLOSE:
        Cancel();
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
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSW type{};
    type.lpfnWndProc = Procedure;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hIcon = LoadIconW(type.hInstance, MAKEINTRESOURCEW(1));
    type.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)) /* IDC_ARROW */;
    type.hbrBackground = reinterpret_cast<HBRUSH>(INT_PTR(COLOR_BTNFACE + 1));
    type.lpszClassName = ClassName;
    RegisterClassW(&type);
    dpi = int(GetDpiForSystem());
    if (dpi <= 0) dpi = 96;
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof metrics;
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0, UINT(dpi));
    font = CreateFontIndirectW(&metrics.lfMessageFont);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT frame_size{0, 0, Px(640), Px(546)};
    AdjustWindowRectExForDpi(&frame_size, style, FALSE, 0, UINT(dpi));
    const int width = frame_size.right - frame_size.left, height = frame_size.bottom - frame_size.top;
    RECT area{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    window = CreateWindowExW(0, ClassName, L"Set up Neo98", style, area.left + std::max(0L, (area.right - area.left - width) / 2),
                             area.top + std::max(0L, (area.bottom - area.top - height) / 2), width, height, nullptr, nullptr,
                             type.hInstance, nullptr);
    if (!window) return false;
    Control(L"STATIC",
            L"Choose your Windows 98 folder, or import it from a ZIP archive. Neo98 can also install a new machine from the "
            L"CD image of Windows 98 Second Edition (an ISO file, also inside a ZIP or 7z archive). The installation needs "
            L"the product key of your copy.",
            SS_NOPREFIX, 0, -1, 16, 14, 608, 50);
    folder_button = Control(L"BUTTON", L"Choose an existing &folder\x2026", WS_TABSTOP, 0, IdFolder, 16, 72, 300, 28);
    image_button = Control(L"BUTTON", L"Choose an &ISO, ZIP or 7z file\x2026", WS_TABSTOP, 0, IdImage, 324, 72, 300, 28);
    Control(L"STATIC", L"&Windows 98 folder, ISO, ZIP or 7z file:", 0, 0, -1, 16, 110, 608, 18);
    source = Control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, IdSource, 16, 130, 608, 24);
    Control(L"STATIC", L"&Destination folder for an import or a new installation:", 0, 0, -1, 16, 162, 608, 18);
    target = Control(L"EDIT", Wide(request.target).c_str(), WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, IdTarget, 16, 182, 608, 24);
    Control(L"STATIC", L"Product &key of Windows 98, needed only to install from an ISO:", 0, 0, -1, 16, 214, 608, 18);
    key = Control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, WS_EX_CLIENTEDGE, IdKey, 16, 234, 300, 24);
    SendMessageW(key, EM_SETLIMITTEXT, 64, 0);
    preview = Control(L"STATIC", L"", SS_OWNERDRAW, WS_EX_CLIENTEDGE, IdPreview, 16, 270, 288, 216);
    log_box = Control(L"EDIT", L"", WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, WS_EX_CLIENTEDGE, IdLog, 312, 270, 312, 216);
    SendMessageW(log_box, EM_SETLIMITTEXT, 0, 0);
    progress = Control(PROGRESS_CLASSW, L"", PBS_MARQUEE, 0, IdProgress, 16, 504, 380, 14);
    ShowWindow(progress, SW_HIDE);
    start = Control(L"BUTTON", L"&Start", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, IdStart, 416, 498, 100, 28);
    cancel_button = Control(L"BUTTON", L"Cancel", WS_TABSTOP, 0, IdCancel, 524, 498, 100, 28);
    if (!request.source.empty()) SetWindowTextW(source, Wide(request.source).c_str());
    return true;
}
}

bool Valid(const std::string &root)
{
    if (root.empty()) return false;
    for (const wchar_t *name : {L"\\WINDOWS\\EXPLORER.EXE", L"\\WINDOWS\\SYSTEM.DAT", L"\\WINDOWS\\USER.DAT", L"\\WINDOWS\\FONTS\\VGAFIX.FON"})
        if (!IsFile(Wide(root) + name)) return false;
    return true;
}

std::string Run(Request given)
{
    request = std::move(given);
    chosen.clear();
    done = false;
    ULONG_PTR graphics = 0;
    Gdiplus::GdiplusStartupInput graphics_input;
    if (Gdiplus::GdiplusStartup(&graphics, &graphics_input, nullptr) != Gdiplus::Ok) return {};
    if (!Create())
    {
        Gdiplus::GdiplusShutdown(graphics);
        return {};
    }
    if (!request.hidden)
    {
        ShowWindow(window, SW_SHOWNORMAL);
        SetForegroundWindow(window);
    }
    SetFocus(source);
    if (request.automatic) PostMessageW(window, WM_COMMAND, IdStart, 0);
    MSG message;
    while (!done && GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        if (IsDialogMessageW(window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    KillTimer(window, Timer);
    // Closing the job ends a setup that is still running.
    CloseHandles();
    RemovePreview();
    run.active = run.cancelled = false;
    DestroyWindow(window);
    window = nullptr;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    DeleteObject(font);
    font = nullptr;
    UnregisterClassW(ClassName, GetModuleHandleW(nullptr));
    Gdiplus::GdiplusShutdown(graphics);
    SecureZeroMemory(request.key.data(), request.key.size());
    request = {};
    return chosen;
}
}
