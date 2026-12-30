// SPDX-License-Identifier: GPL-2.0-or-later
// What the window of the Windows host (tools/neo98_windows.cpp) has from
// Win32 itself: the menu bar over the guest's screen. The host is compiled
// against the POSIX layer (tools/host_windows/posix) and cannot include
// <windows.h>; tools/host_windows/window_shell.cpp is compiled without that
// layer, and this header is all the two share.
//
// The menu only queues requests, as the menu bars of the other hosts do
// (tools/host_menu.h); the host takes them out of the queue in its loop.
#pragma once
#include <functional>
#include <string>
#include <vector>
struct SDL_Window;
namespace WindowShell
{
enum class Action
{
    Open,          // File > Open program...; path set. value 1: a path of Windows 98; 2: without the question about a game machine
    OpenAsk,       // File > Ask about game machines when opening
    Quit,          // File > Quit
    Reboot,        // Machine > Restart
    Report,        // Machine > Write crash report
    CtrlAltDelete, // Machine > Send Ctrl+Alt+Delete
    StartMenu,     // Machine > Start menu: Ctrl+Esc belongs to the PC's own Windows
    Pause,         // Machine > Pause
    Fullscreen,    // View > Full screen
    Scale,         // View > Scale; value 1 to 4
    ChooseDriveD,  // Drives > Folder as drive D:...; path set
    InsertCdrom,   // Drives > Insert CD-ROM image... or folder; path set
    EjectCdrom,    // Drives > Eject CD-ROM
    Network,       // Network > Internet connected
    Edit,          // Edit > Cut, Copy, Paste; value is the key the guest gets with Ctrl
    GameCreate,    // File > Open as game machine...; path set ("FILE|NAME" from a script: made, not started)
    GameLaunch,    // File > Game machines > a game machine; path is its folder
    StateSave,     // Machine > Save state; path: a name, empty for a quick save
    StateLoad,     // Machine > Load latest state; path: the id of a state, empty for the last
    StateList,     // Machine > States...: the window with all states (tools/host_state_window.h)
    Seamless,        // View > Seamless view (tools/host_windows/seamless.h)
    SeamlessTaskbar, // View > Windows 98 taskbar in the seamless view
    SeamlessIcons,   // View > Desktop icons in the seamless view
    Update,          // Help > Check for updates ... (tools/host_update.h): what the title of the item says
    UpdateAutomatic, // Help > Install updates automatically; value 1 turns it on
    Wifi,            // Network > Wireless networks in Windows 98 (tools/host_devices)
    ComPort,         // Machine > Serial ports > COMn; value 1 to 4, path the endpoint (empty: none)
};
struct Request
{
    Action action;
    int value = 0;
    std::string path; // UTF-8, as the file layer takes it
};
// What the menu shows as checked or as information.
struct State
{
    unsigned scale = 1;
    bool fullscreen = false, paused = false, online = true;
    bool seamless = false, seamless_taskbar = false, seamless_icons = false;
    bool wifi = false;   // Windows 98 sees the wireless adapter of the PC
    bool open_ask = true; // a program opened from the PC is asked about: normally or as a game machine
    std::string com[4];  // the endpoint of COM1 to COM4, empty without one (tools/host_comm.h)
    std::string cdrom;   // host path behind the CD-ROM drive, empty without one
    char cdrom_letter = 0;
    std::string drive_d; // host path behind D:, empty without one
    // A game machine (tools/host_game_machine.h): it has the saved states.
    bool game = false;
    bool states_save = false, states_last = false; // a state can be saved now; there is one to load
    // The game machines of the machine for File > Game machines.
    struct Game
    {
        std::string name, folder;
        bool running = false;
        bool operator==(const Game &other) const { return name == other.name && folder == other.folder && running == other.running; }
    };
    std::vector<Game> games;
    // The title of the item for updates (tools/host_update.h); empty in a
    // build that does not update itself, whose menu bar has no Help. Busy
    // while the person waits for an answer.
    std::string update;
    bool update_automatic = true, update_busy = false;
    bool operator==(const State &other) const
    {
        return scale == other.scale && fullscreen == other.fullscreen && paused == other.paused && online == other.online &&
               seamless == other.seamless && seamless_taskbar == other.seamless_taskbar && seamless_icons == other.seamless_icons &&
               cdrom == other.cdrom && cdrom_letter == other.cdrom_letter && drive_d == other.drive_d && game == other.game &&
               states_save == other.states_save && states_last == other.states_last && games == other.games &&
               update == other.update && update_automatic == other.update_automatic && update_busy == other.update_busy &&
               wifi == other.wifi && open_ask == other.open_ask && com[0] == other.com[0] && com[1] == other.com[1] && com[2] == other.com[2] &&
               com[3] == other.com[3];
    }
};
// The program has no console of its own (-mwindows). Started from a terminal
// that did not redirect its output, it writes into that terminal.
void Console();
// Why the host does not start: a line on the terminal, and a message box
// when there is no terminal to read it on (a start from Explorer).
void Failure(const char *message);
// Gives the window its menu bar; false where the window is not a Win32 one
// (SDL's dummy driver), which leaves the host without a menu.
bool Attach(SDL_Window *window);
// The HWND of the host's window, for a window of the host that belongs to it
// (tools/host_windows/state_window.cpp); null without one.
void *Handle();
// Full screen shows the guest alone.
void ShowMenu(bool show);
// The seamless view hides the host's window, and its menu bar with it: an
// icon in the notification area of the taskbar has the menu then (a click
// with the right button), and opens the Start menu of Windows 98 (a click
// with the left one).
// False where the taskbar took no icon (no shell on the desktop).
bool Tray(bool show);
// A window of its own over the picture, for a renderer that shows its
// pictures itself (Vulkan, tools/host_vulkan.h): a second swap chain cannot
// share the window with SDL's. It takes no input, so the mouse still
// reaches the window below. `module` and `child` are the HINSTANCE and the
// HWND; false without a window.
bool GpuSurface(void *&module, void *&child);
// Show it over the whole picture, or hide it for SDL's again. The size is
// that of the picture in pixels.
void GpuShow(bool show, int &width, int &height);
void Update(const State &state);
// Called when the person opens the menu bar, before it shows: the host
// brings up to date what it does not follow all the time (the list of the
// game machines) and calls Update.
void BeforeMenu(std::function<void()> refresh);
// The next queued request, oldest first.
bool Next(Request &request);
// The clipboard of Windows, for the bridge to the one of the guest
// (src/host_clipboard.h). The sequence moves with every change, also with
// one this program made.
unsigned ClipboardSequence();
// What it holds: 1 text, 4 a picture (X86::HostClipboard's kinds).
unsigned ClipboardKinds();
// The text as UTF-16 with CR LF line ends.
bool ClipboardText(std::u16string &text);
// The picture as a packed DIB.
bool ClipboardImage(std::vector<unsigned char> &dib);
// What a program of the guest copied; null leaves a kind out.
bool SetClipboard(const char16_t *text, unsigned units, const unsigned char *dib, unsigned dib_bytes);
// How to open a program of the PC: 1 normally, 2 as a game machine, 0 not at
// all. `never` says the person does not want to be asked again. Without a
// window nobody is asked, and the answer is 0.
int AskOpen(const std::string &path, bool &never);
// Which of the game machines of a program to start: its place in `names`, or
// -1 for none.
int ChooseGame(const std::vector<std::string> &names);
// The host's own name for a menu item ("reboot", "scale2", "cdrom", ...), for
// a script; `path` stands in for what the item's dialog would ask.
bool Perform(const char *name, const char *path = nullptr);
// The file or folder a person picks in the dialog of Windows over `owner` (an
// HWND), UTF-8; empty when they close it. `kind` names the files that match
// `patterns` ("*.iso;*.zip").
std::string Choose(void *owner, const char *title, bool folder, const char *kind = nullptr, const char *patterns = nullptr);
// A message of the host itself, over its window.
void Notice(const char *title, const char *message);
// A question with up to three buttons over the window, the first one the
// default; `answer` gets the number of the button before Ask returns. Nobody
// is asked, and nothing answered, without a window.
void Ask(const char *title, const char *message, const std::vector<std::string> &buttons, const std::function<void(int)> &answer);
// A page (https) in the browser of the PC.
void OpenPage(const char *address);
// Queues a request the host makes itself (a file dropped on the window).
void Post(const Request &request);
}
