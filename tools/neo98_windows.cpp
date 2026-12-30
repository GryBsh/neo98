// SPDX-License-Identifier: GPL-2.0-or-later
// The window host of Windows (docs/WINDOWS-HOST.md): one SDL window that
// shows the guest's screen, with the keyboard, the mouse and the sound of the
// PC. The machine around it is the one of the Linux hosts
// (tools/linux_session.h); what the Linux window host has beyond that (GTK
// menus, Kodi) has no counterpart here yet. The seamless view shows every
// window of the guest as a window of the PC's desktop
// (tools/host_windows/seamless.h). Game machines
// and their saved states are those of the Linux host
// (tools/host_game_machine.h, tools/host_states_linux.h), with a window of
// the states from Win32 (tools/host_windows/state_window.cpp); the test
// switches of saved states are here too (--state-save, --state-load, the
// steps wstate=...; tools/host_state.h).
// The host adapter reaches the runtime's host service methods, as
// tools/neo98_linux.cpp does.
#define SDL_MAIN_HANDLED
#define private public
#include "../src/x86_app.h"
#undef private
#include "../src/usb_keys.h"
#include "../src/host_clipboard.h"
#include "host_audio.h"
#include "host_gpu.h"
#include "host_mouse_buttons.h"
#include "host_scroll_linux.h"
#include "host_seamless.h"
#include "guest_screen_scale.h"
#include "linux_session.h"
#include "host_input_linux.h"
#include "host_state.h"
#include "host_game_machine_command_linux.h"
#include "host_states_linux.h"
#include "host_windows/window_shell.h"
#include "host_windows/seamless.h"
#include "host_update.h"
#include "host_devices/service.h"
#include <algorithm>
#include <map>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
namespace
{
volatile sig_atomic_t interrupted = 0;
void Signal(int) { interrupted = 1; }
struct SessionEnd
{
    bool requested = false;
    unsigned flags = 0, code = 0;
};
void EndSession(void *context, X86::Application &, unsigned flags, unsigned code)
{
    auto &end = *static_cast<SessionEnd *>(context);
    end.requested = true; end.flags = flags; end.code = code;
}
// The guest holds the mouse, as on the other hosts: a program that puts the
// pointer back after every movement (four SetCursorPos within a second, the
// last of them not three seconds ago), DirectInput's exclusive mouse, or a
// pointer clip smaller than the screen. Ctrl+Alt lets it go; a press in the
// window takes it back.
struct MouseHold
{
    std::chrono::steady_clock::time_point warps[4]{};
    unsigned next = 0;
    bool released = false;
};
MouseHold mouse_hold;
int last_mouse_x = -1, last_mouse_y = -1;
bool MouseRecentres()
{
    if (mouse_hold.next < 4) return false;
    const auto oldest = mouse_hold.warps[mouse_hold.next & 3], newest = mouse_hold.warps[(mouse_hold.next + 3) & 3];
    return newest - oldest < std::chrono::seconds(1) && std::chrono::steady_clock::now() - newest < std::chrono::seconds(3);
}
bool MouseHeld()
{
    if (X86::Application::DinputMouseExclusive()) return true;
    if (User::PointerClipActive())
    {
        Gdi::RECT clip{};
        int sw = 0, sh = 0, depth = 0;
        User::ScreenMode(sw, sh, depth);
        if (User::PointerClip(&clip) && (clip.right - clip.left < sw || clip.bottom - clip.top < sh)) return true;
    }
    return MouseRecentres();
}
// The guest path of a file of the PC that lies in a mounted folder; empty
// for one outside of them. Names of the PC's file system compare without
// regard to case.
std::string GuestPath(const std::string &path, const std::map<char, std::string> &roots)
{
    char real[PATH_MAX];
    if (!realpath(path.c_str(), real)) return {};
    const std::string absolute = real;
    for (const auto &drive : roots)
    {
        char root[PATH_MAX];
        if (!realpath(drive.second.c_str(), root)) continue;
        std::string folder = root;
        while (!folder.empty() && folder.back() == '/') folder.pop_back();
        if (absolute.size() <= folder.size() + 1 || absolute[folder.size()] != '/' ||
            strncasecmp(absolute.c_str(), folder.c_str(), folder.size())) continue;
        std::string guest(1, drive.first);
        guest += ":\\";
        guest += HostVolume::ToGuest(absolute.substr(folder.size() + 1));
        std::replace(guest.begin(), guest.end(), '/', '\\');
        return guest;
    }
    return {};
}
// Whether the guest has this file.
bool GuestFile(const std::string &path)
{
    if (!SystemTreeHost::GuestPath(path.c_str())) return false;
    Files::Session session(Files::System());
    unsigned handle = 0, status = 0;
    if (session.Open(path.c_str(), 1, 1, 3, 0, handle, status)) return false;
    session.Close(handle);
    return true;
}
bool IsDirectory(const std::string &path)
{
    struct stat info;
    return !stat(path.c_str(), &info) && S_ISDIR(info.st_mode);
}
// The clipboard of Windows and the one of the guest (src/host_clipboard.h):
// text and pictures go both ways. What the PC holds is offered to the guest
// and read when a program there asks for it; what a program of the guest
// copied goes to the PC at once.
struct ClipboardBridge
{
    X86::HostClipboard::Provider provider{};
    unsigned sequence = 0, generation = 0;
    static bool Text(void *, uint16_t **units, unsigned *count)
    {
        std::u16string text;
        if (!WindowShell::ClipboardText(text)) return false;
        *count = unsigned(text.size());
        *units = static_cast<uint16_t *>(malloc((text.size() + 1) * 2));
        if (!*units) return false;
        memcpy(*units, text.data(), text.size() * 2);
        (*units)[text.size()] = 0;
        return true;
    }
    static bool Files(void *, char **, unsigned *) { return false; }
    static bool Image(void *, unsigned char **dib, unsigned *bytes)
    {
        std::vector<unsigned char> data;
        if (!WindowShell::ClipboardImage(data)) return false;
        *bytes = unsigned(data.size());
        *dib = static_cast<unsigned char *>(malloc(data.size()));
        if (!*dib) return false;
        memcpy(*dib, data.data(), data.size());
        return true;
    }
    // Without a screen (SDL's dummy driver, as the tests start the host)
    // there is no bridge: the clipboard of the PC belongs to the person in
    // front of it, and a test must neither read it nor write to it.
    const bool bridged;
    explicit ClipboardBridge(bool bridge) : bridged(bridge)
    {
        if (!bridged) return;
        provider = {this, Text, Files, Image};
        X86::HostClipboard::SetProvider(&provider);
        generation = X86::HostClipboard::Guest().generation;
    }
    ~ClipboardBridge() { if (bridged) X86::HostClipboard::SetProvider(nullptr); }
    void Pump()
    {
        if (!bridged) return;
        const auto &content = X86::HostClipboard::Guest();
        if (content.generation != generation)
        {
            generation = content.generation;
            if (content.text || content.image)
            {
                WindowShell::SetClipboard(reinterpret_cast<const char16_t *>(content.text), content.text_units,
                                          content.image, content.image_bytes);
                // Its own change is not an offer of the PC.
                sequence = WindowShell::ClipboardSequence();
                return;
            }
        }
        if (const unsigned now = WindowShell::ClipboardSequence(); now != sequence)
        {
            sequence = now;
            X86::HostClipboard::Offer(WindowShell::ClipboardKinds());
        }
    }
};
struct Sdl
{
    bool started = false;
    ~Sdl() { if (started) SDL_Quit(); }
};
// The machine folder that the game machines of a drive C: belong to: the
// folder that is drive C:, or the one the settings name when drive C: is its
// folder "C", as a machine of the Mac host lies (tools/host_settings.h).
std::string MachineOf(const std::string &drive_c)
{
    const std::string machine = LinuxHost::MachineFolder();
    return HostSettings::DriveC(machine) == LinuxHost::RealPath(drive_c) ? machine : drive_c;
}
// Whether a program opened from the PC is asked about, normally or as a game
// machine, and the programs that were answered "normally". Both lie in the
// settings of the normal machine under the names of the other hosts
// (open.ask and open.normal, tools/host_settings.h); a game machine has
// settings of its own and asks nothing.
struct OpenQuestion
{
    bool ask = true;
    std::vector<std::string> normal;
    void Load()
    {
        HostSettings::Settings saved;
        HostSettings::Load(saved);
        ask = saved.open_ask;
        normal = saved.open_normal;
    }
    bool Ask(const std::string &path) const
    {
        if (!ask) return false;
        for (const auto &known : normal)
            if (HostGameMachine::SameFile(known, path)) return false;
        return true;
    }
    // The other lines of the file stay as they are at this moment.
    void Save() const
    {
        HostSettings::Settings saved;
        HostSettings::Load(saved);
        saved.open_ask = ask;
        saved.open_normal = normal;
        if (!HostSettings::Save(saved)) fprintf(stderr, "Could not save settings: %s\n", HostSettings::File().c_str());
    }
};
// A game machine as the start names it, --game-machine NAME or FOLDER
// (tools/host_game_machine.h). Its settings.ini says which program it runs
// and which machine it was made from; the command line that follows from
// that is the one of the Linux host (tools/host_settings_linux.h): the drives
// of that machine below, a write layer of its own above each.
struct GameMachine
{
    std::string folder;
    HostSettings::Settings saved;
    std::vector<std::string> arguments;
    std::vector<char *> pointers;
    bool Load(int &argc, char **&argv, LinuxHost::Options &options)
    {
        const auto drives = HostVolume::Scan(argc, argv);
        for (int i = 1; i + 1 < argc; ++i)
            if (!strcmp(argv[i], "--game-machine"))
            {
                folder = HostGameMachine::Resolve(argv[i + 1], drives.drive_c ? MachineOf(drives.drive_c) : LinuxHost::MachineFolder());
                if (folder.empty()) { fprintf(stderr, "Game machine not found: %s\n", argv[i + 1]); return false; }
            }
        if (folder.empty()) return true;
        HostSettings::FileOverride() = HostGameMachine::SettingsFile(folder);
        if (!HostSettings::Load(saved) || !HostSettings::Ready(saved.game_source))
        {
            fprintf(stderr, "The Windows 98 installation for this game machine is missing.\n");
            return false;
        }
        options.scale = saved.scale;
        options.fullscreen = saved.fullscreen;
        options.seamless = saved.seamless;
        options.seamless_taskbar = saved.seamless_taskbar;
        options.seamless_windows = saved.seamless_windows;
        options.seamless_icons = saved.seamless_icons;
        options.seamless_dock = saved.seamless_dock;
        options.offline = !saved.online;
        options.wifi = saved.wifi;
        options.net_listen = saved.net_listen;
        options.wheel_focus = saved.wheel_focus;
        for (unsigned port = 0; port < 4; ++port)
        {
            const auto name = "NEO98_COM" + std::to_string(port + 1);
            if (!getenv(name.c_str()) && !saved.com[port].empty()) setenv(name.c_str(), saved.com[port].c_str(), 1);
        }
        bool letters[26] = {}, scale_named = false, cd = false;
        for (unsigned i = 0; i < drives.count; ++i) letters[drives.extra[i].letter - 'A'] = true;
        for (int i = 0; i < argc; ++i)
        {
            arguments.emplace_back(argv[i]);
            scale_named |= !strcmp(argv[i], "--scale");
            cd |= !strcmp(argv[i], "--cdrom");
        }
        // The name was looked up in the machine folder; the --drive-c that
        // follows is the write layer of the game machine.
        for (size_t i = 1; i + 1 < arguments.size(); ++i)
            if (arguments[i] == "--game-machine") arguments[i + 1] = folder;
        setenv("NEO98_LOG_DIR", (folder + "/logs").c_str(), 1);
        arguments.insert(arguments.end(), {"--system-tree", HostSettings::DriveC(saved.game_source), "--drive-c",
                                           HostGameMachine::Layer(folder), "--exe", saved.game_program, "--printer-output",
                                           HostSettings::MachinePrintDirectory(folder), "--crash-report-dir", folder + "/crash-reports"});
        if (!saved.game_arguments.empty())
            arguments.insert(arguments.end(), {"--command", "\"" + saved.game_program + "\" " + saved.game_arguments});
        // The window has the size the person gave this game.
        if (!scale_named) arguments.insert(arguments.end(), {"--scale", std::to_string(saved.scale)});
        for (char letter = 'D'; letter <= 'Z'; ++letter)
            if (!saved.drives[letter - 'A'].empty() && !letters[letter - 'A'])
            {
                arguments.insert(arguments.end(), {"--drive", std::string(1, letter) + "=" + HostGameMachine::DriveLayer(folder, letter),
                                                   "--drive-below", std::string(1, letter) + "=" + saved.drives[letter - 'A']});
                letters[letter - 'A'] = true;
            }
        // A CD-ROM of the command line comes before the kept one.
        if (!cd && !saved.cdrom.empty() && !letters[4])
            arguments.insert(arguments.end(), {"--cdrom", "E=" + saved.cdrom});
        if (!HostGameMachine::LauncherCurrent(folder, HostSettings::Executable()))
            HostGameMachine::WriteLauncher(folder, HostSettings::Executable());
        for (auto &argument : arguments) pointers.push_back(argument.data());
        argc = int(pointers.size());
        pointers.push_back(nullptr);
        argv = pointers.data();
        return true;
    }
    // What the person changed of the view is the game's from then on.
    void Keep(unsigned scale, bool fullscreen, bool online, bool seamless, const WindowsHost::SeamlessChoice &choice, bool wifi,
              const std::string *com)
    {
        if (folder.empty() || (saved.scale == int(scale) && saved.fullscreen == fullscreen && saved.online == online &&
                               saved.seamless == seamless && saved.seamless_taskbar == choice.taskbar &&
                               saved.seamless_icons == choice.icons && saved.wifi == wifi && saved.com[0] == com[0] &&
                               saved.com[1] == com[1] && saved.com[2] == com[2] && saved.com[3] == com[3])) return;
        saved.scale = int(scale); saved.fullscreen = fullscreen; saved.online = online;
        saved.seamless = seamless; saved.seamless_taskbar = choice.taskbar; saved.seamless_icons = choice.icons;
        saved.wifi = wifi;
        for (unsigned port = 0; port < 4; ++port) saved.com[port] = com[port];
        if (!HostSettings::Save(saved)) fprintf(stderr, "Could not save settings: %s\n", HostSettings::File().c_str());
    }
};
// The program again with other arguments, for the restart of Windows. There
// is no exec that keeps the process: the next machine is a child, and this
// process ends with what it returns.
int StartAgain(const std::vector<std::string> &arguments)
{
    std::vector<std::string> copy = arguments;
    std::vector<char *> again;
    for (auto &argument : copy) again.push_back(argument.data());
    again.push_back(nullptr);
    pid_t child = 0;
    HostUpdate::Leave();
    if (const int error = posix_spawn(&child, again[0], nullptr, nullptr, again.data(), nullptr))
    {
        fprintf(stderr, "Restart failed: %s\n", strerror(error));
        return 1;
    }
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
// The machine a start will run, as far as its command line tells: its game
// machines have the saved states an update may take away
// (tools/host_update.h). The start itself finds it later, step by step.
std::string NormalMachine(int argc, char **argv)
{
    for (int i = 1; i + 1 < argc; ++i)
        if (!strcmp(argv[i], "--system-tree") || !strcmp(argv[i], "--drive-c")) return argv[i + 1];
    if (const char *root = getenv("NEO98_WIN98_ROOT"); root && *root) return root;
    if (WindowsSetup::Packaged())
        if (const std::string root = WindowsSetup::Remembered(); !root.empty()) return root;
    return LinuxHost::MachineFolder();
}
}

int main(int argc, char **argv)
{
    WindowShell::Console();
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (const int code = HostUpdate::Command(argc, argv, HostMachineState::Engines()); code >= 0) return code;
    // The game machines and their states from the command line, as in the
    // other hosts; no machine runs for these.
    if (const int code = LinuxHost::GameMachineCommand(argc, argv); code >= 0) return code;
    if (const int code = LinuxHost::GameMachineStateCommand(argc, argv); code >= 0) return code;
    // A prepared update goes in before anything of this version runs.
    if (argc < 2 || (strcmp(argv[1], "--help") && strcmp(argv[1], "-h")))
        HostUpdate::AtStart(argc, argv, HostMachineState::Engines(), NormalMachine(argc, argv));
    // The package's machine, or the window that sets one up
    // (tools/host_setup_windows.h).
    // A host without Unicorn on a PC without the hypervisor runs no Windows
    // 98 (tools/host_windows/engines.h): it says so before it installs one.
    const std::string engines = WindowsEngines::Problem();
    if (WindowsSetup::Needed(argc, argv))
    {
        if (!engines.empty()) { WindowShell::Failure(engines.c_str()); return 1; }
        if (!WindowsSetup::Ask()) return 1;
    }
    LinuxHost::Options options;
    // The command line as it was given: a restart starts from it again.
    const int given_argc = argc;
    char **const given_argv = argv;
    static GameMachine game;
    if (!game.Load(argc, argv, options)) return 2;
    // Started from Explorer, a game machine and the package write their
    // session into a log.
    if (!game.folder.empty() || WindowsSetup::Packaged()) HostSettings::RedirectLog();
    if (!LinuxHost::Parse(argc, argv, options)) { LinuxHost::Help(true); return 2; }
    if (options.help) { LinuxHost::Help(true); return 0; }
    if (!engines.empty()) { WindowShell::Failure(engines.c_str()); return 1; }
    HostState::save_path = options.state_save;
    HostState::load_path = options.state_load;
    // A file of the PC to open is named in full and with '/': a machine that
    // is already running takes it over, and tells it by that from a path of
    // Windows 98.
    if (!options.open_host.empty() && options.program_action.empty())
    {
        char real[PATH_MAX];
        if (!realpath(options.open_host.c_str(), real)) { fprintf(stderr, "Could not find %s\n", options.open_host.c_str()); return 2; }
        options.open_host = real;
    }
    // Full screen and a desktop size of its own come before the seamless
    // view; out of full screen the view comes back.
    const bool seamless_after_fullscreen = options.seamless && options.fullscreen;
    if (options.fullscreen || options.desktop_width) options.seamless = false;
    signal(SIGINT, Signal); signal(SIGTERM, Signal);
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    SDL_SetHint(SDL_HINT_WINDOWS_NO_CLOSE_ON_ALT_F4, "1");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    Sdl sdl;
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    sdl.started = true;
    unsigned scale = options.scale;
    // The window is drawn in the pixels of its monitor (the manifest,
    // tools/host_windows/neo98.manifest): without --scale it is as large as
    // Windows shows everything else there.
    bool scale_named = false;
    for (int i = 1; i < argc; ++i) scale_named |= !strcmp(argv[i], "--scale");
    if (float dpi = 0; !scale_named && !SDL_GetDisplayDPI(0, nullptr, &dpi, nullptr) && dpi > 0)
        scale = unsigned(std::clamp(int(std::lround(dpi / 96)), 1, 4));
    WindowsHost::Seamless seamless;
    // The seamless view: the desktop of the guest is the work area of the
    // PC's monitor, there before the display driver starts.
    if (options.seamless)
    {
        int desktop_width = 0, desktop_height = 0;
        WindowsHost::Seamless::Desktop(seamless.Area(nullptr, int(scale)), int(scale), desktop_width, desktop_height);
        X86::Application::SetHostDisplay(desktop_width, desktop_height, false);
        X86::Application::SetHostWorkArea(!options.seamless_taskbar);
    }
    // Without a desktop size of the host's, the size that fills the screen
    // in full screen is a mode of the display like any other, there before
    // the first program reads the registry's mode.
    else if (!options.desktop_width)
    {
        SDL_Rect full{};
        if (!SDL_GetDisplayBounds(0, &full)) X86::Application::OfferHostScreen(full.w, full.h);
    }
    // The start in MS-DOS mode after Windows ended for it, as on Linux.
    if (const char *program = getenv("NEO98_DOS_MODE"); program && *program)
    {
        options.exe = program;
        const char *line = getenv("NEO98_DOS_MODE_COMMAND");
        options.command = line ? line : "";
        unsetenv("NEO98_DOS_MODE"); unsetenv("NEO98_DOS_MODE_COMMAND");
        X86::Application::SetDosModeBoot(true);
        printf("NEO98 HOST MS-DOS mode: %s\n", options.exe.c_str());
    }
    // Started from Explorer, nobody sees what the session prints.
    {
        const auto named = HostVolume::Scan(argc, argv);
        bool tree = false;
        for (int i = 1; i < argc; ++i) tree |= !strcmp(argv[i], "--system-tree");
        if (!named.drive_c && !named.ram && !tree && !IsDirectory(HostVolume::DefaultDriveC()))
        {
            WindowShell::Failure(("Neo98 found no Windows 98 folder. It looked for:\n\n" + HostVolume::DriveCPlaces() +
                                  "\n\nStart the program with --setup to choose or install one, or name its folder with "
                                  "--drive-c or NEO98_WIN98_ROOT. docs/WINDOWS-HOST.md has the steps.").c_str());
            return 1;
        }
    }
    // MS-DOS mode is a machine that ends with its program, and so is a game
    // machine.
    DosVm::EndWithProgram(!game.folder.empty() || X86::Application::DosModeBoot());
    // The devices of the PC for Windows 98: drives with a medium, cameras,
    // game controllers, the battery and, with --wifi, the wireless adapter
    // (tools/host_devices/service.h, tools/host_devices/windows.cpp).
    HostDeviceService::Service hardware;
    hardware.Install();
    static LinuxHost::Session session(argc, argv, options);
    struct SessionCleanup { ~SessionCleanup() { session.Stop(); } } session_cleanup;
    LinuxHost::States states(game.folder);
    static SessionEnd session_end;
    X86::Application::SetSessionEndHook(&session_end, EndSession);
    static HostAudio::Device audio;
    audio.Install();
    Gpu::Backend *const gpu_backend = HostGpu::Install();
    X86::Application::SetGpuBackend(gpu_backend);
    const auto mounted = HostVolume::Scan(argc, argv);
    if (mounted.drive_c) printf("NEO98 HOST drive C: %s\n", mounted.drive_c);
    // The machine of a game machine's state, or of --state-load FILE
    // (tools/host_state.h), in the place of the started program.
    if (!session.Start(true, [&] { return states.Prepare(options.load_state); },
                       [&](X86::Application &app, const unsigned short *clock) {
                           if (const int made = states.BeforeStart(app, clock)) return made;
                           return HostState::LoadMachine(app) ? 1 : 0;
                       }))
    {
        if (states.LoadRefused())
        {
            // The files are those of the state and its machine could not be
            // built: the game starts over on them, as in the other hosts. No
            // destructor may see the half-loaded machine.
            std::vector<std::string> arguments;
            for (int i = 0; i < given_argc; ++i)
            {
                if (!strcmp(given_argv[i], "--load-state") && i + 1 < given_argc) { ++i; continue; }
                arguments.emplace_back(given_argv[i]);
            }
            printf("NEO98 HOST restart reason=state not loaded\n");
            fflush(stdout);
            fflush(stderr);
            // The lock of the drive goes to the new process, which this one
            // only waits for.
            while (!HostSingle::HeldLocks().empty()) HostSingle::Release(HostSingle::HeldLocks().front().base);
            _exit(StartAgain(arguments));
        }
        if (!session.forwarded) WindowShell::Failure("Neo98 could not start. Start neo98-host.exe from a terminal to read why.");
        return session.forwarded ? 0 : 1;
    }
    const bool windows_start = options.command.empty() && !strcasecmp(options.exe.c_str(), "C:\\WINDOWS\\EXPLORER.EXE");
    // A machine out of a saved state has no sound of the start.
    if (windows_start && !states.Rebuilt() && !HostState::loaded && !X86::Application::DosModeBoot()) session.app->PlayStartupSound();
    // A game starts in the folder its settings name, or in its own.
    if (!game.folder.empty() && !states.Rebuilt() && !HostState::loaded && options.directory.empty())
    {
        std::string directory = game.saved.game_directory;
        if (const auto slash = options.exe.rfind('\\'); directory.empty() && slash != std::string::npos && SystemTreeHost::GuestPath(options.exe.c_str()))
            directory = options.exe.substr(0, slash == 2 ? 3 : slash);
        if (!directory.empty() && session.app->files.SetDirectory(directory.c_str()))
            fprintf(stderr, "Could not open guest working directory: %s\n", directory.c_str());
    }

    int width = 0, height = 0;
    User::PixelsSize(width, height);
    bool fullscreen = options.fullscreen;
    // The window for a canvas: as many points per pixel as the scale says,
    // fewer where the screen is smaller. The frame and the menu bar take
    // their part of the screen. NEO98_HOST_SCREEN=WxH stands in for the room
    // the window has, as in the other hosts: the dummy driver of the tests
    // has one display of its own size.
    const auto window_size = [&](int canvas_width, int canvas_height, int &window_width, int &window_height) {
        SDL_Rect usable{};
        if (SDL_GetDisplayUsableBounds(0, &usable)) usable = {};
        if (usable.w) usable.w -= 16;
        if (usable.h) usable.h -= 80;
        if (const char *screen = getenv("NEO98_HOST_SCREEN"); screen && *screen) sscanf(screen, "%dx%d", &usable.w, &usable.h);
        GuestScreenScale::WindowForCanvas(canvas_width, canvas_height, int(scale), usable.w, usable.h, window_width,
                                          window_height);
    };
    int window_width = 0, window_height = 0;
    window_size(width, height, window_width, window_height);
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("Neo98", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, window_width, window_height,
                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) |
                             (options.seamless ? SDL_WINDOW_HIDDEN : 0)),
        SDL_DestroyWindow);
    if (!window) { fprintf(stderr, "SDL window: %s\n", SDL_GetError()); return 1; }
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(
        SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_ACCELERATED), SDL_DestroyRenderer);
    if (!renderer) renderer.reset(SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE));
    if (!renderer) { fprintf(stderr, "SDL renderer: %s\n", SDL_GetError()); return 1; }
    SDL_RenderSetLogicalSize(renderer.get(), width, height);
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture(nullptr, SDL_DestroyTexture);
    int texture_width = 0, texture_height = 0;
    // The menu bar takes its height from the window's inside: the guest's
    // screen gets it back.
    if (WindowShell::Attach(window.get()))
    {
        WindowShell::ShowMenu(!fullscreen);
        SDL_PumpEvents();
        if (!fullscreen) SDL_SetWindowSize(window.get(), window_width, window_height);
    }
#ifdef NEO98_WITH_VULKAN
    // The picture of a Direct3D or Glide program stays on the GPU and goes
    // from there into a window over SDL's (WindowShell::GpuSurface), as on
    // Linux into the X11 window. NEO98_VULKAN_PRESENT=copy reads it back.
    bool vulkan_desktop = false;
    if (gpu_backend && !(getenv("NEO98_VULKAN_PRESENT") && !strcmp(getenv("NEO98_VULKAN_PRESENT"), "copy")))
    {
        void *module = nullptr, *child = nullptr;
        if (WindowShell::GpuSurface(module, child)) vulkan_desktop = HostVulkan::AttachWin32(module, child);
    }
    static bool scanout_enabled;
    scanout_enabled = vulkan_desktop;
    if (vulkan_desktop)
        User::SetHostScanoutProvider(&scanout_enabled, [](void *context, const unsigned char *bits, bool read) {
            if (read) { HostVulkan::ReadScanout(bits); return true; }
            return *static_cast<bool *>(context) && HostVulkan::CanPresent(bits);
        });
    struct VulkanEnd { ~VulkanEnd() { User::SetHostScanoutProvider(nullptr, nullptr); HostVulkan::Detach(); } } vulkan_end;
    printf("NEO98 HOST 3D graphics: %s\n", !gpu_backend ? "none (no Vulkan device)" : vulkan_desktop ? "Vulkan, shown from the GPU" : "Vulkan, read back");
#else
    (void)gpu_backend;
#endif

    // The seamless view (tools/host_windows/seamless.h). `seamless_wanted`
    // is what the person chose; `seamless_enabled` says that the windows of
    // the guest are shown that way right now, which a program that takes the
    // whole screen ends for its time.
    bool seamless_wanted = options.seamless;
    static bool seamless_enabled;
    seamless_enabled = options.seamless;
    bool fullscreen_from_seamless = seamless_after_fullscreen;
    WindowsHost::SeamlessChoice seamless_choice{options.seamless_taskbar, options.seamless_icons, options.seamless_windows,
                                                options.seamless_dock};
    // SetCursorPos of the guest moves the pointer of the PC.
    struct CursorMove { SDL_Renderer *renderer; WindowsHost::Seamless *seamless; };
    static CursorMove cursor_move;
    cursor_move = {renderer.get(), &seamless};
    X86::Application::SetHostCursorProvider(&cursor_move, [](void *context, int x, int y) {
        auto &move = *static_cast<CursorMove *>(context);
        if (seamless_enabled) { move.seamless->Warp(x, y); return; }
        auto *renderer = move.renderer;
        int guest_width = 0, guest_height = 0, depth = 0, canvas_width = 0, canvas_height = 0;
        User::ScreenMode(guest_width, guest_height, depth);
        User::PixelsSize(canvas_width, canvas_height);
        GuestScreenScale::GuestToCanvas(x, y, guest_width, guest_height, canvas_width, canvas_height);
        mouse_hold.warps[mouse_hold.next++ & 3] = std::chrono::steady_clock::now();
        if (mouse_hold.released) return;
        if (last_mouse_x == x && last_mouse_y == y) return;
        last_mouse_x = x; last_mouse_y = y;
        int window_x = 0, window_y = 0;
        SDL_RenderLogicalToWindow(renderer, float(x), float(y), &window_x, &window_y);
        auto *window = SDL_RenderGetWindow(renderer);
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) SDL_WarpMouseInWindow(window, window_x, window_y);
    });
    struct CursorProvider { ~CursorProvider() { X86::Application::SetHostCursorProvider(nullptr, nullptr); } } cursor_provider;
    // What the other hosts say of their window, and the tests read: the
    // canvas, the window, and where SDL's logical size puts the canvas in it
    // (as large as it fits with its proportions, in the middle). A line for a
    // new canvas size, another for a new scale or full screen.
    int framed_width = width, framed_height = height;
    const auto say_window = [&](bool view) {
        int w = 0, h = 0;
        SDL_GetWindowSize(window.get(), &w, &h);
        const double fit = std::min(double(w) / width, double(h) / height);
        const int guest_width = int(width * fit), guest_height = int(height * fit);
        if (view) printf("NEO98 HOST view scale=%u fullscreen=%d window=%dx%d", scale, fullscreen ? 1 : 0, w, h);
        else printf("NEO98 HOST canvas %dx%d window=%dx%d", width, height, w, h);
        printf(" guest=%d,%d,%dx%d\n", (w - guest_width) / 2, (h - guest_height) / 2, guest_width, guest_height);
        fflush(stdout);
    };
    say_window(false);
    // A person sits in front of this host: an unhandled exception shows the
    // error box of Win98 and ends only its process, and leaves a report.
    X86::Application::SetFaultBox(true);
    X86::Application::SetCrashHook(&session, [](void *context, X86::Application &process, const char *reason) {
        static_cast<LinuxHost::Session *>(context)->Report(reason, process);
    });
    const bool headless = SDL_GetCurrentVideoDriver() && !strcmp(SDL_GetCurrentVideoDriver(), "dummy");
    ClipboardBridge clipboard(!headless);
    // In the seamless view the pointer of the PC shows the guest's cursor.
    User::ShowPointer(!seamless_enabled);
    // --wheel-focus: the wheel scrolls the window with the focus, as in
    // Windows 98, and not the one under the pointer. NEO98_WHEEL_FOCUS=1 is
    // the option for a test, as in the other hosts.
    bool wheel_focus = options.wheel_focus;
    if (const char *wanted = getenv("NEO98_WHEEL_FOCUS"); wanted && *wanted == '1') wheel_focus = true;
    User::SetWheelToPointer(!wheel_focus);
    const unsigned language = HostKeymap::Language();
    LinuxScroll::Wheel host_wheel;
    struct HeldKey { unsigned vk, scan; bool extended; };
    std::map<int, HeldKey> held_keys;
    unsigned buttons = 0;
    const auto release_input = [&] {
        for (const auto &key : held_keys) session.app->RawKey(key.second.vk, 0, false, key.second.scan, key.second.extended);
        held_keys.clear();
        session.app->KeyboardModifiers(0);
        session.app->MouseButtons(session.app->mouse_x, session.app->mouse_y, 0);
        buttons = 0;
    };
    const auto deliver_motion = [&](int canvas_x, int canvas_y, int distance_x, int distance_y) {
        const Gdi::POINT motion{distance_x, distance_y};
        int guest_width = 0, guest_height = 0, depth = 0;
        User::ScreenMode(guest_width, guest_height, depth);
        int gx = canvas_x, gy = canvas_y, mx = 0, my = 0;
        if (MouseRecentres() || X86::Application::DinputMouseExclusive())
        {
            // The guest owns the motion here: the pointer moves by the
            // hand's distance accelerated as Windows 98 does.
            Gdi::POINT at{};
            User::CursorPosition(&at);
            int dx = motion.x, dy = motion.y;
            User::AccelerateMouse(dx, dy);
            mx = at.x + dx; my = at.y + dy;
            User::ConfinePointer(mx, my);
            gx = mx; gy = my;
            GuestScreenScale::GuestToCanvas(gx, gy, guest_width, guest_height, width, height);
        }
        else
        {
            mx = gx; my = gy;
            GuestScreenScale::CanvasToGuest(mx, my, guest_width, guest_height, width, height);
        }
        last_mouse_x = gx; last_mouse_y = gy;
        session.app->MouseButtons(mx, my, buttons, &motion);
    };
    const auto set_fullscreen = [&](bool value) {
        fullscreen = value;
        SDL_SetWindowFullscreen(window.get(), value ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        WindowShell::ShowMenu(!value);
        say_window(true);
    };
    const auto set_scale = [&](unsigned value) {
        scale = value;
        if (!fullscreen)
        {
            int w = 0, h = 0;
            window_size(width, height, w, h);
            SDL_SetWindowSize(window.get(), w, h);
        }
        say_window(true);
    };
    bool texture_dirty = true;
    // The windows of the guest on the PC's desktop in place of the host's
    // window, or that window again. The host's window goes when the first
    // windows of the view are there (`seamless_fresh`), so that the keyboard
    // passes to one of them and not to another program.
    bool seamless_fresh = seamless_enabled;
    const auto show_seamless = [&](bool value) {
        seamless_enabled = value;
        User::ShowPointer(!value);
        // The menu is at the icon in the notification area meanwhile.
        if (const bool icon = WindowShell::Tray(value); value) printf("NEO98 HOST seamless tray=%d\n", icon ? 1 : 0);
        seamless_fresh = value;
        if (value) return;
        seamless.Close();
        SDL_ShowWindow(window.get());
        SDL_RaiseWindow(window.get());
        texture_dirty = true;
    };
    const auto set_seamless = [&](bool value) {
        seamless_wanted = value;
        int desktop_width = 0, desktop_height = 0;
        WindowsHost::Seamless::Desktop(seamless.Area(window.get(), int(scale)), int(scale), desktop_width, desktop_height);
        X86::Application::SetHostDisplay(value ? desktop_width : 0, value ? desktop_height : 0, true);
        // Back to the size the registry names, with the full-screen size a
        // mode again in place of the seamless one.
        if (SDL_Rect full{}; !value && !SDL_GetDisplayBounds(0, &full)) X86::Application::OfferHostScreen(full.w, full.h);
        X86::Application::SetHostWorkArea(value && !seamless_choice.taskbar);
        // The view begins when the guest's desktop has the size of the work
        // area (the loop below); it ends at once.
        if (!value && seamless_enabled) show_seamless(false);
        printf("NEO98 HOST seamless=%d\n", value ? 1 : 0);
        fflush(stdout);
    };
    if (seamless_enabled) printf("NEO98 HOST seamless tray=%d\n", WindowShell::Tray(true) ? 1 : 0);
    struct TrayEnd { ~TrayEnd() { WindowShell::Tray(false); } } tray_end;

    const bool input_trace = getenv("NEO98_HOST_INPUT_TRACE") != nullptr;
    const auto start = std::chrono::steady_clock::now();
    auto last_present = start - std::chrono::seconds(1);
    auto menu_previous = start;
    unsigned long long last_console_hash = 0, last_frame = User::FrameSerial();
    const unsigned char *last_console = nullptr;
    bool running = true, expired = false, reboot = false, exitwindows_reboot = false, dos_mode_next = false;
    bool first_end_said = false;
    bool paused = false, online = !options.offline;
    // `paused`: the machine stands. `user_paused`: the person, a script or a
    // loaded state asked for that; while a state is saved or its list is open
    // the two differ. `standing`: after a load, until a key or a click.
    bool user_paused = false, standing = false;
    std::string state_restart;
    auto next_state_menu = start;
    WindowShell::State shell_state;
    shell_state.game = !game.folder.empty();
    bool wifi = options.wifi;
    hardware.SetWifi(wifi);
    shell_state.wifi = wifi;
    OpenQuestion open_question;
    if (game.folder.empty()) open_question.Load();
    shell_state.open_ask = open_question.ask;
    for (unsigned port = 0; port < 4; ++port)
        if (const char *endpoint = getenv(("NEO98_COM" + std::to_string(port + 1)).c_str())) shell_state.com[port] = endpoint;
    // The package looks for a new version of itself (tools/host_update.h).
    HostUpdate::Watch updates;
    updates.Begin(HostMachineState::Engines(),
                  !game.folder.empty() ? game.saved.game_source : mounted.drive_c ? mounted.drive_c : HostVolume::DefaultDriveC(),
                  !game.folder.empty());
    HostMenu::State update_menu;
    // NEO98_HOST_INPUT="seconds:action=value;...": the input script of the
    // other hosts (tools/host_input_linux.h), by which the host tests press
    // keys, click and take pictures. The steps of a host that this one has
    // not are named as unknown on the terminal.
    LinuxHost::Script input;
    LinuxGtk::resize = [&](int w, int h) { if (!fullscreen) SDL_SetWindowSize(window.get(), w, h); };
    LinuxHost::scroll_input = [&](bool trackpad, double up, double right, bool first, bool momentum) {
        if (trackpad)
        {
            const HostScroll out = host_wheel.wheel.Points(up, right, double(scale), first, momentum);
            printf("NEO98 HOST input scroll up=%g right=%g units=%d,%d flags=%u pointer=%d\n", up, right, out.y, out.x,
                   out.flags, User::WheelToPointer() ? 1 : 0);
            fflush(stdout);
            if (out.y || out.x) session.app->MouseScroll(out.y, out.x, out.flags);
            return;
        }
        const auto step = host_wheel.Convert(up, right, User::CaptureOperation(0), User::GetForegroundWindow(),
                                             double(scale), SDL_GetTicks64());
        if (step.kind == HostWheelStep::Notches) session.app->MouseWheel(step.steps);
        else if (step.kind == HostWheelStep::Scroll) session.app->MouseScroll(step.out.y, step.out.x, step.out.flags);
    };
    LinuxHost::focus_input = [&](bool value) {
        if (!value) release_input();
        X86::Application::HostActivation(value);
    };
    // The whole machine stands: its clock and its sound too
    // (X86::Application::PauseMachine), as a saved state asks of its host.
    auto pause_machine = [&](bool value) {
        if (paused == value) return;
        paused = value;
        if (paused) release_input();
        X86::Application::HostActivation(!paused);
        X86::Application::PauseMachine(paused);
#ifdef NEO98_WITH_DOSBOX
        // The DOS machines run on threads of their own.
        HostDosVm::Pause(paused);
#endif
        texture_dirty = true;
    };
    auto set_pause = [&](bool value) {
        user_paused = value;
        if (!value) standing = false;
        pause_machine(value);
    };
    states.Attach(*session.app, [&](bool value, const char *) { pause_machine(value || user_paused || states.ListOpen()); },
                  [&](const std::string &id) { state_restart = id; reboot = true; running = false; });
    states.stand = [&] { set_pause(true); standing = true; };
    // After a load the machine stands until the person goes on: any key or a
    // click, or Pause in the menu.
    auto state_go_on = [&] {
        if (!standing || !paused || states.ListOpen()) return false;
        set_pause(false);
        return true;
    };
    // A machine out of --state-load stands paused until a step or the menu
    // lets it go on, as in the other hosts (tools/host_state.h).
    if (HostState::loaded) { set_pause(true); standing = true; }
    LinuxHost::machine_step = [&](const std::string &action, const std::string &value) {
        // pause=1 stops the whole machine as the menu does, pause=0 lets it
        // go on. Touch is not in this host.
        if (action == "pause") set_pause(atoi(value.c_str()) != 0);
        else if (action == "wstate")
            HostState::Step(*session.app, value, [&](bool on, const char *) { set_pause(on); }, paused,
                            [&] { session.app->Pump(8); });
        else if (action == "state")
        {
            // state=save[:NAME], state=quick, state=load:ID,
            // state=loadname:NAME, state=last: what the items of Machine do
            // in a game machine, as in the Linux host.
            const auto colon = value.find(':');
            const std::string what = value.substr(0, colon), argument = colon == std::string::npos ? "" : value.substr(colon + 1);
            if (what == "save") states.Save(argument, {}, "manual");
            else if (what == "quick") states.Save("");
            else if (what == "load") states.Load(argument);
            else if (what == "loadname") states.Load(states.IdByName(argument));
            else if (what == "last") states.Load("");
        }
        else fprintf(stderr, "Unknown Windows test input: %s\n", action.c_str());
    };
    LinuxHost::hold_steps = [&] { return !running || states.NeedsRun(); };
    // The steps of the Linux host (tools/neo98_linux.cpp) that need the
    // window. motion=x,y is the hand on the mouse at a point of the window.
    // Its distance runs from the point where the guest's pointer was last
    // put; motion=x,y,dx,dy names the distance too. It reaches the guest as a
    // movement of the real mouse does, without the way through SDL's queue.
    // windows=1 prints the work area, the windows of the seamless view and
    // the guest windows that have a button on the taskbar.
    LinuxHost::host_step = [&](const std::string &action, const std::string &value, int x, int y) {
        if (action == "motion")
        {
            int window_x = 0, window_y = 0;
            SDL_RenderLogicalToWindow(renderer.get(), float(last_mouse_x), float(last_mouse_y), &window_x, &window_y);
            int at_x = x, at_y = y, distance_x = x - window_x, distance_y = y - window_y;
            sscanf(value.c_str(), "%d,%d,%d,%d", &at_x, &at_y, &distance_x, &distance_y);
            float canvas_x = 0, canvas_y = 0;
            SDL_RenderWindowToLogical(renderer.get(), at_x, at_y, &canvas_x, &canvas_y);
            if (!paused && !mouse_hold.released) deliver_motion(int(canvas_x), int(canvas_y), distance_x, distance_y);
            return true;
        }
        if (action == "press" || action == "release")
        {
            // press=x,y and release=x,y: the left button as an event of SDL,
            // the way of the real mouse. In the seamless view the point is
            // one of the work area in pixels of the PC, and the window of
            // the view that shows there gets the event; the release goes to
            // the window of the press, as the mouse held by a window does.
            static unsigned pressed_window;
            static int pressed_left, pressed_top;
            SDL_Event button{};
            button.type = action == "press" ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
            button.button.windowID = SDL_GetWindowID(window.get());
            button.button.button = SDL_BUTTON_LEFT;
            button.button.state = action == "press" ? SDL_PRESSED : SDL_RELEASED;
            button.button.x = x; button.button.y = y;
            if (seamless_enabled)
            {
                if (action == "press" && !seamless.At(x, y, pressed_window, pressed_left, pressed_top))
                {
                    printf("NEO98 HOST input press %d,%d outside the windows of the view\n", x, y);
                    pressed_window = 0;
                }
                if (!pressed_window) return true;
                button.button.windowID = pressed_window;
                button.button.x = x - pressed_left; button.button.y = y - pressed_top;
            }
            SDL_PushEvent(&button);
            return true;
        }
        if (action == "state-window")
        {
            // The window of the states, driven as the Mac host's is
            // (tools/host_state_window.h); "open" opens it as the menu does.
            const bool okay = value == "open" ? (states.Open(), states.ListOpen()) : HostStateWindow::Perform(value);
            printf("NEO98 HOST state-window %s %s\n", value.c_str(), okay ? "ok" : "refused");
            return true;
        }
        if (action == "windows")
        {
            if (Gdi::RECT work{}; User::WorkArea(&work))
                printf("NEO98 HOST seamless work=%d,%d,%d,%d\n", work.left, work.top, work.right, work.bottom);
            printf("NEO98 HOST seamless items %u mode=%s native=%u\n", seamless_enabled ? seamless.Windows() : 0,
                   !seamless_enabled ? "off" : seamless_choice.windows ? "windows" : "layer", seamless_enabled ? seamless.Windows() : 0);
            if (seamless_enabled) seamless.Print(stdout);
            unsigned handles[User::WindowCapacity], count = 0;
            if (User::WindowSnapshot(0, handles, User::WindowCapacity, count))
                for (unsigned i = 0; i < count; ++i)
                    if (User::IsVisible(handles[i]) && HostSeamless::TaskbarWindow(handles[i]))
                        if (const auto title = HostSeamless::WindowTitle(handles[i]); !title.empty())
                            printf("NEO98 HOST menu window id=%x title=%s\n", handles[i], title.c_str());
            fflush(stdout);
            return true;
        }
        return false;
    };
    // mask=FILE: what the seamless view shows of the guest's screen, as a
    // picture with the rest left clear (tools/host_seamless.h).
    LinuxHost::mask_shot = [&](const std::string &path) {
        const bool okay = seamless_enabled && seamless.WriteMask(path, seamless_choice, User::Pixels());
        printf("NEO98 HOST seamless mask %s %s\n", path.c_str(), okay ? "written" : "refused");
        fflush(stdout);
    };
    struct ScriptEnd
    {
        ~ScriptEnd()
        {
            LinuxGtk::resize = nullptr; LinuxHost::mask_shot = nullptr;
            LinuxHost::scroll_input = nullptr; LinuxHost::focus_input = nullptr;
            LinuxHost::machine_step = nullptr; LinuxHost::hold_steps = nullptr; LinuxHost::host_step = nullptr;
        }
    } script_end;
    // NEO98_HOST_DEADLINE=seconds ends the host after that time whatever the
    // guest or a script does. NEO98_HOST_STATS=1 writes a line a second.
    const char *deadline = getenv("NEO98_HOST_DEADLINE");
    const char *stats = getenv("NEO98_HOST_STATS");
    auto next_stats = start + std::chrono::seconds(1);
    // The folders behind the drives, and what the menu mounted since the start.
    std::unique_ptr<HostCdImage::Image> cd;
    std::vector<std::unique_ptr<HostVolume::Drive>> added_drives;
    std::string added_drive_d;
    std::map<char, std::string> changed_cdroms;
    std::map<char, std::string> roots{{'C', mounted.drive_c ? mounted.drive_c : HostVolume::DefaultDriveC()}};
    for (unsigned i = 0; i < mounted.count; ++i)
        if (const auto &drive = mounted.extra[i]; drive.directory)
        {
            roots[drive.letter] = drive.directory;
            if (drive.letter == 'D' && !drive.cdrom) shell_state.drive_d = drive.directory;
            if (drive.cdrom) { shell_state.cdrom = drive.directory; shell_state.cdrom_letter = drive.letter; }
        }
    // A DOS machine that runs gets a drive that came later, as a DOS box of
    // Windows 98 does (HostDosVm, "DOSVM drives changed").
    const auto refresh_dos = [&] {
#ifdef NEO98_WITH_DOSBOX
        session.RefreshDos(&roots);
#endif
    };
    // A medium of the PC that the devices service gave a letter is a drive
    // like the others: a file on it has a guest path, and a DOS machine gets
    // it. The service leaves out what the host serves itself, so that a disc
    // of the PC behind E: does not get a second letter; its own drives are
    // not among those.
    std::set<char> service_letters;
    std::map<char, std::string> claimed_roots;
    bool claimed_once = false;
    const auto claim_drives = [&] {
        if (claimed_once && claimed_roots == roots) return;
        claimed_roots = roots;
        claimed_once = true;
        std::string paths[26];
        for (const auto &root : roots)
            if (root.first >= 'A' && root.first <= 'Z' && !service_letters.count(root.first)) paths[root.first - 'A'] = root.second;
        HostDeviceService::Claim(paths, 26);
    };
    hardware.media_changed = [&](char letter, const std::string &path) {
        if (path.empty()) { roots.erase(letter); service_letters.erase(letter); }
        else { roots[letter] = path; service_letters.insert(letter); }
        // A line in the session log for a hand test, as for the other drives.
        if (path.empty()) printf("NEO98 HOST drive %c: medium removed\n", letter);
        else printf("NEO98 HOST drive %c: medium %s\n", letter, path.c_str());
        refresh_dos();
    };
    claim_drives();
    // A file of the PC as the guest names it: in a mounted folder, or else
    // its own folder becomes the next free drive. That drive comes without
    // WM_DEVICECHANGE: Explorer answers the arrival of a drive with a folder
    // window of it, which nobody asked for who opened a file, and which takes
    // the screen from a program in full screen. The drives of the Drives menu
    // are announced.
    const auto map_host_file = [&](const std::string &path, std::string &guest) {
        guest = GuestPath(path, roots);
        if (!guest.empty()) return true;
        char real[PATH_MAX];
        if (!realpath(path.c_str(), real)) return false;
        std::string parent = real;
        const auto slash = parent.rfind('/');
        if (slash == std::string::npos) return false;
        parent.erase(slash < 3 ? slash + 1 : slash);
        for (char letter = 'F'; letter <= 'Z'; ++letter)
            if (!Volume::Mounted(letter))
            {
                auto drive = std::make_unique<HostVolume::Drive>();
                if (!drive->Open(parent.c_str(), true, "HOST")) return false;
                Volume::Mount(letter, drive.get(), Volume::Fixed, true);
                roots[letter] = parent;
                added_drives.push_back(std::move(drive));
                session.app->ChangeMedium(letter, false);
                refresh_dos();
                guest = GuestPath(path, roots);
                return !guest.empty();
            }
        return false;
    };
    // The game machines of this machine, for the menu File: read when the
    // person opens the menu bar.
    WindowShell::BeforeMenu([&] {
        const std::string machine = game.folder.empty() ? MachineOf(roots['C']) : game.saved.game_source;
        shell_state.games.clear();
        for (const auto &entry : HostGameMachine::List(machine)) shell_state.games.push_back({entry.name, entry.folder, entry.running});
        WindowShell::Update(shell_state);
    });
    struct MenuEnd { ~MenuEnd() { WindowShell::BeforeMenu(nullptr); } } menu_end;
    auto next_handoff = start;
    if (!options.open_host.empty() && options.program_action.empty())
        WindowShell::Post({WindowShell::Action::Open, 0, options.open_host});
    while (running && !interrupted && !session.Finished())
    {
        if (deadline && *deadline &&
            std::chrono::steady_clock::now() - start >= std::chrono::seconds(strtol(deadline, nullptr, 10)))
        {
            printf("NEO98 HOST deadline %s s reached\n", deadline);
            fflush(stdout);
            break;
        }
        // Without a screen nobody can close the window: as in the other
        // hosts, this one ends when its first program has, whatever that
        // started (the dummy driver of the tests).
        // A game machine runs on with what its first program started.
        const bool first_ended = session.app->Status() == X86::Application::Exited || session.app->Status() == X86::Application::Failed;
        if (headless && game.folder.empty() && first_ended) break;
        if (first_ended && !game.folder.empty() && !first_end_said)
        {
            first_end_said = true;
            printf("NEO98 HOST game machine: first process %s code=%u, %u more running\n",
                   session.app->Status() == X86::Application::Exited ? "exited" : "failed", session.app->ExitCode(),
                   X86::Application::LiveChildren());
        }
        if (stats && *stats && std::chrono::steady_clock::now() >= next_stats)
        {
            // The pictures presented through DirectDraw and the frames the
            // mixer rendered, all and those that were not silence.
            next_stats += std::chrono::seconds(1);
            timespec used{};
            clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &used);
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
            const long long cpu = used.tv_sec * 100ll + used.tv_nsec / 10000000;
            printf("NEO98 HOST stats t=%lld.%02lld presents=%u sound=%llu audible=%llu cpu=%lld.%02lld\n",
                   (long long)elapsed / 1000, ((long long)elapsed % 1000) / 10, session.app->HalPresents(),
                   Sound::Shared().RenderedFrames(), Sound::Shared().AudibleFrames(), cpu / 100, cpu % 100);
            fflush(stdout);
        }
        // A game machine has no tray, and so no hardware program in it.
        claim_drives();
        hardware.Pump(*session.app, game.folder.empty());
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            // NEO98_HOST_INPUT_TRACE=1 prints what SDL reports of the keyboard,
            // the mouse buttons and the focus.
            if (input_trace)
            {
                if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP)
                    printf("NEO98 HOST INPUT key %s scancode=%d mods=%04x\n", event.type == SDL_KEYDOWN ? "down" : "up",
                           int(event.key.keysym.scancode), unsigned(event.key.keysym.mod));
                else if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP)
                    printf("NEO98 HOST INPUT button %d %s at %d,%d\n", int(event.button.button),
                           event.type == SDL_MOUSEBUTTONDOWN ? "down" : "up", event.button.x, event.button.y);
                else if (event.type == SDL_WINDOWEVENT && (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED ||
                                                           event.window.event == SDL_WINDOWEVENT_FOCUS_LOST))
                    printf("NEO98 HOST INPUT focus %s\n", event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED ? "gained" : "lost");
            }
            if (event.type == SDL_QUIT) running = false;
            else if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
            {
                // From one window of the seamless view to another the guest
                // keeps the keyboard: only another program takes it.
                if (seamless_enabled && SeamlessShell::Active()) continue;
                release_input();
                X86::Application::HostActivation(false);
            }
            else if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
            {
                X86::Application::HostActivation(true);
                // The person chose a window on the PC's desktop (a click, its
                // taskbar button, Alt+Tab): the guest brings its own forward.
                if (seamless_enabled)
                    if (const unsigned h = seamless.Guest(event.window.windowID); h && h < 0xffff0000u)
                    {
                        seamless.Activated();
                        X86::Application::RequestForeground(h);
                    }
            }
            else if (event.type == SDL_WINDOWEVENT && (event.window.event == SDL_WINDOWEVENT_EXPOSED ||
                                                       event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED))
                texture_dirty = true;
            else if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_F11 && !event.key.repeat)
                WindowShell::Perform("fullscreen");
            // Ctrl+Shift+S: the seamless view and back, as in the Linux host.
            else if (event.type == SDL_KEYDOWN && (event.key.keysym.mod & KMOD_CTRL) && (event.key.keysym.mod & KMOD_SHIFT) &&
                     event.key.keysym.sym == SDLK_s)
            {
                if (!event.key.repeat) WindowShell::Perform("seamless");
            }
            // The first key or click after a load only lets the machine go on.
            else if (event.type == SDL_MOUSEBUTTONDOWN && state_go_on()) continue;
            else if (event.type == SDL_KEYDOWN && !event.key.repeat && !(event.key.keysym.mod & KMOD_CTRL) &&
                     !(event.key.keysym.scancode >= SDL_SCANCODE_LCTRL && event.key.keysym.scancode <= SDL_SCANCODE_RGUI) && state_go_on())
                continue;
            else if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP)
            {
                const auto mods = event.key.keysym.mod;
                // Ctrl+Alt lets a held mouse go.
                if (event.type == SDL_KEYDOWN && (mods & KMOD_CTRL) && (mods & KMOD_ALT) && !mouse_hold.released && MouseHeld() &&
                    (event.key.keysym.scancode == SDL_SCANCODE_LALT || event.key.keysym.scancode == SDL_SCANCODE_LCTRL))
                {
                    mouse_hold.released = true;
                    printf("NEO98 HOST mouse released (Ctrl+Alt)\n");
                }
                unsigned usb = (mods & KMOD_LCTRL ? 1 : 0) | (mods & KMOD_LSHIFT ? 2 : 0) |
                               (mods & KMOD_LALT ? 4 : 0) | (mods & KMOD_LGUI ? 8 : 0) |
                               (mods & KMOD_RCTRL ? 16 : 0) | (mods & KMOD_RSHIFT ? 32 : 0) |
                               (mods & KMOD_RALT ? 64 : 0) | (mods & KMOD_RGUI ? 128 : 0);
                if (language != 0x409 && (mods & KMOD_RALT)) usb |= 1;
                if (paused) continue;
                session.app->KeyboardModifiers(usb);
                const auto key = UsbKeys::Map(event.key.keysym.scancode, language, mods & KMOD_NUM);
                if (key.vk)
                {
                    if (event.type == SDL_KEYDOWN) held_keys[event.key.keysym.scancode] = {key.vk, key.scan, key.extended};
                    else held_keys.erase(event.key.keysym.scancode);
                    session.app->RawKey(key.vk, 0, event.type == SDL_KEYDOWN, key.scan, key.extended);
                }
            }
            else if (event.type == SDL_MOUSEMOTION && !paused && seamless_enabled)
            {
                // A point of one of the view's windows is a point of the
                // guest's screen.
                int x = event.motion.x, y = event.motion.y;
                unsigned guest = 0;
                if (seamless.Translate(event.motion.windowID, x, y, guest)) session.app->MouseButtons(x, y, buttons);
            }
            else if ((event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) && !paused && seamless_enabled)
            {
                int x = event.button.x, y = event.button.y;
                unsigned guest = 0;
                if (!seamless.Translate(event.button.windowID, x, y, guest)) continue;
                mouse_hold.released = false;
                buttons = HostMouseButtons::Apply(buttons, event.button.button, event.type == SDL_MOUSEBUTTONDOWN);
                session.app->MouseButtons(x, y, buttons);
                // The buttons stay this window's while one is down.
                SDL_CaptureMouse(buttons ? SDL_TRUE : SDL_FALSE);
            }
            else if (event.type == SDL_MOUSEMOTION && !paused && !mouse_hold.released)
            {
                // SDL gives the distance in canvas pixels; the hand's is in
                // points of the window.
                float scale_x = 1, scale_y = 1;
                SDL_RenderGetScale(renderer.get(), &scale_x, &scale_y);
                deliver_motion(event.motion.x, event.motion.y, int(std::lround(event.motion.xrel * scale_x)),
                               int(std::lround(event.motion.yrel * scale_y)));
            }
            else if ((event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) && !paused)
            {
                if (mouse_hold.released)
                {
                    if (event.type != SDL_MOUSEBUTTONDOWN) continue;
                    mouse_hold.released = false;
                    printf("NEO98 HOST mouse captured (press)\n");
                }
                buttons = HostMouseButtons::Apply(buttons, event.button.button, event.type == SDL_MOUSEBUTTONDOWN);
                int x = event.button.x, y = event.button.y;
                int guest_width = 0, guest_height = 0, depth = 0;
                User::ScreenMode(guest_width, guest_height, depth);
                GuestScreenScale::CanvasToGuest(x, y, guest_width, guest_height, width, height);
                // For a program that recentres or DirectInput's exclusive
                // mouse the press is where the guest's pointer stands.
                if (MouseRecentres() || X86::Application::DinputMouseExclusive())
                {
                    Gdi::POINT at{};
                    User::CursorPosition(&at);
                    x = at.x; y = at.y;
                }
                int gx = x, gy = y;
                GuestScreenScale::GuestToCanvas(gx, gy, guest_width, guest_height, width, height);
                last_mouse_x = gx; last_mouse_y = gy;
                const Gdi::POINT motion{};
                session.app->MouseButtons(x, y, buttons, &motion);
                // The buttons stay this window's while one is down, also
                // outside of it.
                SDL_CaptureMouse(buttons ? SDL_TRUE : SDL_FALSE);
            }
            else if (event.type == SDL_MOUSEWHEEL && !paused)
            {
                const double sign = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1;
                const auto step = host_wheel.Convert(sign * event.wheel.preciseY, sign * event.wheel.preciseX,
                    User::CaptureOperation(0), User::GetForegroundWindow(), double(scale), SDL_GetTicks64());
                if (step.kind == HostWheelStep::Notches) session.app->MouseWheel(step.steps);
                else if (step.kind == HostWheelStep::Scroll) session.app->MouseScroll(step.out.y, step.out.x, step.out.flags);
            }
            else if (event.type == SDL_DROPFILE)
            {
                WindowShell::Post({WindowShell::Action::Open, 0, event.drop.file});
                SDL_free(event.drop.file);
            }
        }
        // What the person asked of a window of the seamless view through the
        // PC's taskbar: the guest decides, and the view follows its window.
        for (SeamlessShell::Event wish; SeamlessShell::Next(wish);)
            // The one window of the layer stands for all of Windows 98: its
            // close is the close of the host's window.
            if (wish.guest == 0xfffffff0u && wish.wish == SeamlessShell::Wish::Close) WindowShell::Perform("quit");
            else if (wish.guest && wish.guest < 0xffff0000u)
            {
                using Wish = SeamlessShell::Wish;
                if (wish.wish == Wish::Close) User::PostMessage(wish.guest, 0x10, 0, 0);
                else User::PostMessage(wish.guest, 0x112, wish.wish == Wish::Minimize ? 0xf020 : 0xf120, 0);
            }
        // NEO98_HOST_MENU="seconds:item;..." runs items of the menu as the
        // other hosts take them: each step waits its seconds after the
        // previous one.
        if (const char *script = getenv("NEO98_HOST_MENU"); script && *script)
        {
            const std::string text = script;
            const auto end = text.find(';');
            const std::string step = text.substr(0, end), rest = end == std::string::npos ? "" : text.substr(end + 1);
            const auto colon = step.find(':');
            const long seconds = colon == std::string::npos ? 0 : strtol(step.c_str(), nullptr, 10);
            if (std::chrono::steady_clock::now() - menu_previous >= std::chrono::seconds(seconds))
            {
                menu_previous = std::chrono::steady_clock::now();
                setenv("NEO98_HOST_MENU", rest.c_str(), 1);
                const std::string command = colon == std::string::npos ? step : step.substr(colon + 1);
                const auto split = command.find('=');
                WindowShell::Perform(command.substr(0, split).c_str(),
                                     split == std::string::npos ? nullptr : command.substr(split + 1).c_str());
            }
        }
        // What a second start on this drive C: handed over (tools/host_single.h).
        if (std::chrono::steady_clock::now() >= next_handoff)
        {
            next_handoff = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
            std::vector<std::string> handed;
            HostSingle::Take(handed);
            for (const auto &line : handed)
            {
                printf("NEO98 HOST second start: %s\n", line.c_str());
                if (!seamless_enabled)
                {
                    SDL_RestoreWindow(window.get());
                    SDL_RaiseWindow(window.get());
                }
                // --exe hands a path of Windows 98 over ("C:\\..."), --open-host
                // a file of the PC ("C:/...").
                if (line.compare(0, 5, "open ") == 0)
                {
                    const std::string path = line.substr(5);
                    const bool guest = path.size() > 2 && path[2] == '\\' && GuestFile(path);
                    WindowShell::Post({WindowShell::Action::Open, guest ? 1 : 0, path});
                }
            }
        }
        // What the menu bar of the window asked for.
        WindowShell::Request request;
        while (WindowShell::Next(request))
        {
            using Action = WindowShell::Action;
            if (request.action == Action::Quit) running = false;
            else if (request.action == Action::Update) updates.Chosen();
            else if (request.action == Action::UpdateAutomatic) updates.SetAutomatic(request.value);
            else if (request.action == Action::Reboot) { reboot = true; running = false; }
            else if (request.action == Action::Open)
            {
                const auto dot = request.path.rfind('.');
                const std::string extension = dot == std::string::npos ? "" : request.path.substr(dot);
                if (!strcasecmp(extension.c_str(), ".iso") || !strcasecmp(extension.c_str(), ".cue"))
                { WindowShell::Post({Action::InsertCdrom, 0, request.path}); continue; }
                // A program of the PC that has a game machine starts that
                // one; a program without is asked about once, normally or as
                // a game machine, as in the other hosts. Not one that
                // installs something, and nothing where no window can ask.
                if (!request.value && game.folder.empty() && HostGameMachine::ProgramName(request.path) &&
                    !HostGameMachine::InstallerName(request.path))
                {
                    const auto games = HostGameMachine::FindFor(MachineOf(roots['C']), request.path, GuestPath(request.path, roots));
                    if (games.size() == 1)
                    {
                        printf("NEO98 HOST open %s: its game machine %s\n", request.path.c_str(), games.front().name.c_str());
                        WindowShell::Post({Action::GameLaunch, 0, games.front().folder});
                        continue;
                    }
                    if (games.size() > 1 && WindowShell::Handle())
                    {
                        std::vector<std::string> names;
                        for (const auto &entry : games) names.push_back(entry.name);
                        const int chosen = WindowShell::ChooseGame(names);
                        printf("NEO98 HOST open %s: %zu game machines, chosen %s\n", request.path.c_str(), games.size(),
                               chosen < 0 ? "none" : names[size_t(chosen)].c_str());
                        if (chosen >= 0) WindowShell::Post({Action::GameLaunch, 0, games[size_t(chosen)].folder});
                        continue;
                    }
                    if (open_question.Ask(request.path) && WindowShell::Handle())
                    {
                        bool never = false;
                        const int answer = WindowShell::AskOpen(request.path, never);
                        printf("NEO98 HOST open %s: asked, answer=%s never=%d\n", request.path.c_str(),
                               answer == 1 ? "normally" : answer == 2 ? "game machine" : "none", never ? 1 : 0);
                        if (!answer) continue;
                        if (answer == 1) open_question.normal.push_back(request.path);
                        if (never) open_question.ask = false;
                        if (answer == 1 || never) open_question.Save();
                        shell_state.open_ask = open_question.ask;
                        if (answer == 2) { WindowShell::Post({Action::GameCreate, 0, request.path}); continue; }
                    }
                }
                // value 1: a path of the guest (a second start handed it
                // over). Every other path is a file of the PC.
                std::string guest = request.value == 1 ? request.path : std::string();
                if (guest.empty()) map_host_file(request.path, guest);
                if (!guest.empty())
                {
                    printf("NEO98 HOST open %s\n", guest.c_str());
                    X86::Application::HostActivation(true);
                    X86::Application::RequestOpen(guest.c_str());
                }
                else WindowShell::Notice("Open program", "Could not open the file.");
            }
            else if (request.action == Action::OpenAsk)
            {
                if (!game.folder.empty()) continue;
                open_question.ask = !open_question.ask;
                open_question.Save();
                shell_state.open_ask = open_question.ask;
                printf("NEO98 HOST open question %s\n", open_question.ask ? "on" : "off");
            }
            else if (request.action == Action::ChooseDriveD)
            {
                auto drive = std::make_unique<HostVolume::Drive>();
                if (drive->Open(request.path.c_str(), true, "HOST"))
                {
                    CdAudio::Stop('D');
                    CdAudio::Insert('D', nullptr);
                    Volume::Mount('D', drive.get(), Volume::Fixed, true);
                    added_drives.push_back(std::move(drive));
                    roots['D'] = request.path;
                    shell_state.drive_d = added_drive_d = request.path;
                    if (shell_state.cdrom_letter == 'D')
                    {
                        shell_state.cdrom.clear(); shell_state.cdrom_letter = 0;
                        changed_cdroms['D'].clear();
                    }
                    session.app->ChangeMedium('D');
                    refresh_dos();
                    printf("NEO98 HOST drive D: fixed %s\n", request.path.c_str());
                }
                else WindowShell::Notice("Drive D:", "Could not mount the folder.");
            }
            else if (request.action == Action::InsertCdrom)
            {
                const char letter = shell_state.cdrom_letter ? shell_state.cdrom_letter : 'E';
                if (Volume::Mounted(letter) && !shell_state.cdrom_letter)
                { WindowShell::Notice("CD-ROM", "Drive E: is already in use."); continue; }
                std::string error;
                auto image = std::make_unique<HostCdImage::Image>();
                auto folder = std::make_unique<HostVolume::Drive>();
                if (IsDirectory(request.path) && folder->Open(request.path.c_str(), false, "CDROM"))
                {
                    CdAudio::Stop(letter);
                    CdAudio::Insert(letter, nullptr);
                    Volume::Mount(letter, folder.get(), Volume::Cdrom, false);
                    cd.reset();
                    added_drives.push_back(std::move(folder));
                    roots[letter] = request.path;
                }
                else if (image->Open(request.path.c_str(), error))
                {
                    CdAudio::Stop(letter);
                    CdAudio::Insert(letter, nullptr);
                    Volume::Mount(letter, nullptr, Volume::Cdrom, false);
                    cd = std::move(image);
                    Volume::Mount(letter, cd.get(), Volume::Cdrom, false);
                    CdAudio::Insert(letter, cd.get());
                    roots.erase(letter);
                }
                else { WindowShell::Notice("CD-ROM", error.empty() ? "Could not open the image." : error.c_str()); continue; }
                shell_state.cdrom = request.path; shell_state.cdrom_letter = letter;
                changed_cdroms[letter] = request.path;
                session.app->ChangeMedium(letter);
                printf("NEO98 HOST drive %c: cdrom %s\n", letter, request.path.c_str());
            }
            else if (request.action == Action::EjectCdrom && shell_state.cdrom_letter)
            {
                const char letter = shell_state.cdrom_letter;
                CdAudio::Stop(letter);
                CdAudio::Insert(letter, nullptr);
                Volume::Mount(letter, nullptr, Volume::Cdrom, false);
                session.app->ChangeMedium(letter);
                cd.reset();
                roots.erase(letter);
                changed_cdroms[letter].clear();
                shell_state.cdrom.clear(); shell_state.cdrom_letter = 0;
            }
            else if (request.action == Action::Report)
            {
                session.Report("menu");
                printf("NEO98 HOST crash report written to %s\n", options.reports.c_str());
            }
            else if (request.action == Action::CtrlAltDelete)
            {
                session.app->KeyboardModifiers(5);
                session.app->RawKey(0x2e, 0, true, 0x53, true); session.app->RawKey(0x2e, 0, false, 0x53, true);
                session.app->KeyboardModifiers(0);
            }
            else if (request.action == Action::Pause) set_pause(!user_paused);
            else if (request.action == Action::StateSave) states.Save(request.path);
            else if (request.action == Action::StateLoad) states.Load(request.path);
            else if (request.action == Action::StateList) states.Open();
            else if (request.action == Action::GameLaunch)
            {
                const auto folder = HostGameMachine::Resolve(request.path, game.folder.empty() ? MachineOf(roots['C']) : game.saved.game_source);
                const bool started = !folder.empty() && HostGameMachine::Spawn({HostSettings::Executable(), "--game-machine", folder}, {});
                printf("NEO98 HOST game machine start name=%s %s\n",
                       folder.empty() ? request.path.c_str() : HostGameMachine::Leaf(folder).c_str(), started ? "ok" : "failed");
                if (!started) WindowShell::Notice("Game machine", "Could not start the game machine.");
            }
            else if (request.action == Action::GameCreate)
            {
                if (!game.folder.empty()) { WindowShell::Notice("Game machine", "Create game machines from the main machine."); continue; }
                // "FILE|NAME" comes from a script: the game machine is made
                // under that name and not started.
                HostGameMachine::Request make;
                std::string path = request.path;
                const auto separator = path.find('|');
                const bool scripted = separator != std::string::npos;
                if (scripted) { make.name = path.substr(separator + 1); path.resize(separator); }
                make.machine = MachineOf(roots['C']);
                const bool guest_path = SystemTreeHost::GuestPath(path.c_str());
                make.program = guest_path ? path : GuestPath(path, roots);
                if (make.program.empty()) map_host_file(path, make.program);
                if (!guest_path) make.program_file = path;
                make.source.scale = int(scale);
                make.source.seamless = seamless_wanted;
                make.source.seamless_windows = seamless_choice.windows;
                make.source.online = online;
                make.source.wifi = wifi;
                for (unsigned port = 0; port < 4; ++port) make.source.com[port] = shell_state.com[port];
                make.source.net_listen = options.net_listen;
                // A stick of the PC is no drive of the game: it comes and goes.
                for (const auto &root : roots)
                    if (root.first > 'C' && Volume::Type(root.first) != Volume::Cdrom && !service_letters.count(root.first))
                        make.source.drives[root.first - 'A'] = root.second;
                Registry::Flush();
                HostGameMachine::Result result;
                if (!HostGameMachine::Create(make, HostSettings::Executable(), result))
                    WindowShell::Notice("Game machine", result.error.c_str());
                else if (scripted)
                    printf("NEO98 HOST game machine created name=%s program=%s folder=%s\n", result.name.c_str(), make.program.c_str(),
                           result.folder.c_str());
                else if (!HostGameMachine::Spawn({HostSettings::Executable(), "--game-machine", result.folder}, {}))
                    WindowShell::Notice("Game machine", "The game machine was created but could not be started.");
                else
                    fprintf(stderr, "NEO98 game machine created name=%s folder=%s\n", result.name.c_str(), result.folder.c_str());
            }
            else if (request.action == Action::Fullscreen)
            {
                // Full screen is the host's window: the seamless view makes
                // way for it and comes back after it.
                const bool value = !fullscreen;
                if (value && seamless_wanted)
                {
                    fullscreen_from_seamless = true;
                    set_seamless(false);
                }
                set_fullscreen(value);
                if (!value && fullscreen_from_seamless)
                {
                    fullscreen_from_seamless = false;
                    set_seamless(true);
                }
            }
            else if (request.action == Action::Seamless)
            {
                if (fullscreen) set_fullscreen(false);
                fullscreen_from_seamless = false;
                set_seamless(!seamless_wanted);
            }
            else if (request.action == Action::SeamlessTaskbar)
            {
                seamless_choice.taskbar = !seamless_choice.taskbar;
                X86::Application::SetHostWorkArea(seamless_wanted && !seamless_choice.taskbar);
            }
            else if (request.action == Action::SeamlessIcons) seamless_choice.icons = !seamless_choice.icons;
            else if (request.action == Action::Scale) set_scale(unsigned(request.value));
            else if (request.action == Action::Network)
            {
                online = !online;
                session.network.SetOnline(online);
                printf("NEO98 HOST network %s\n", online ? "online" : "offline");
            }
            else if (request.action == Action::Wifi)
            {
                wifi = request.value != 0;
                hardware.SetWifi(wifi);
                printf("NEO98 HOST wireless %s\n", wifi ? "shown" : "hidden");
            }
            else if (request.action == Action::ComPort && request.value >= 1 && request.value <= 4)
            {
                // The port leads elsewhere from now on; a program of Windows
                // 98 that has it open keeps its line until it closes the port.
                const unsigned port = unsigned(request.value - 1);
                const std::string name = "NEO98_COM" + std::to_string(request.value);
                if (!session.serial.Attach(port, request.path.c_str()))
                {
                    WindowShell::Notice("Serial port", ("COM" + std::to_string(request.value) + " is in use by a program in Windows 98. "
                                                        "Close the program, then choose again.").c_str());
                    continue;
                }
                if (request.path.empty()) unsetenv(name.c_str());
                else setenv(name.c_str(), request.path.c_str(), 1);
                shell_state.com[port] = request.path;
                printf("NEO98 HOST serial COM%d %s\n", request.value, request.path.empty() ? "not connected" : request.path.c_str());
            }
            else if (request.action == Action::Edit)
            {
                X86::Application::HostActivation(true);
                session.app->Key(unsigned(request.value), 0, false, true);
                session.app->KeyUp(unsigned(request.value));
                if (seamless_enabled) seamless.Raise();
            }
            else if (request.action == Action::StartMenu)
            {
                // A press on the Start button, as the other hosts do it.
                X86::Application::HostActivation(true);
                Gdi::RECT bar = {};
                const unsigned tray = User::FindWindow("Shell_TrayWnd", nullptr);
                // Without the taskbar on the screen the button gets the click
                // itself, as in the Linux host.
                if (const unsigned button = tray ? User::FindWindowEx(tray, 0, "Button", nullptr) : 0;
                    seamless_enabled && !seamless_choice.taskbar && button)
                {
                    User::PostMessage(button, 0x201, 1, 10 | (10 << 16));
                    User::PostMessage(button, 0x202, 0, 10 | (10 << 16));
                }
                else if (tray && User::GetWindowRect(tray, &bar))
                {
                    session.app->MouseButtons(std::max(0, bar.left) + 20, std::max(0, bar.top) + 14, 1);
                    session.app->MouseButtons(std::max(0, bar.left) + 20, std::max(0, bar.top) + 14, 0);
                }
            }
        }
        shell_state.scale = scale; shell_state.fullscreen = fullscreen; shell_state.paused = paused; shell_state.online = online;
        shell_state.wifi = wifi;
        shell_state.seamless = seamless_wanted; shell_state.seamless_taskbar = seamless_choice.taskbar;
        shell_state.seamless_icons = seamless_choice.icons;
        if (const auto now = std::chrono::steady_clock::now(); shell_state.game && now >= next_state_menu)
        {
            shell_state.states_save = states.Blocked().empty();
            shell_state.states_last = !states.NeedsRun() && !states.Last().empty();
            next_state_menu = now + std::chrono::milliseconds(250);
        }
        updates.Turn();
        updates.Fill(update_menu);
        shell_state.update = update_menu.update;
        shell_state.update_automatic = update_menu.update_automatic;
        shell_state.update_busy = update_menu.update_busy;
        // An update the person wants now: the machine ends, and the start
        // after it puts the new version in place.
        if (updates.Restart()) { reboot = true; running = false; }
        WindowShell::Update(shell_state);

        // A state that waits for the current call lets a paused machine run
        // on until its threads stand well (tools/host_states_linux.h); the
        // list of the states holds the machine while it is open.
        pause_machine(states.HoldUi() || (!states.NeedsRun() && (user_paused || states.ListOpen())));
        if (!states.HoldUi() && (states.NeedsRun() || (!user_paused && !states.ListOpen()))) session.app->Pump(8);
        HostState::ProbeTurn(*session.app);
        states.Poll();
        // The script looks at the guest right after its turn, as in the Linux
        // host: a thread that wakes at regular times (the multimedia timer's,
        // every 20 ms once a sound has played) has just run then and sleeps.
        // Asked before the turn it was due on most rounds, and no "idle" step
        // of a script ever saw a quiet guest.
        input.Pump(session, window.get());
        // The machine goes when ExitWindowsEx has run to its end (the hook),
        // or when the shell ended on WM_ENDSESSION of an ExitWindowsEx another
        // process runs.
        unsigned end_flags = 0, end_code = 0;
        if (session_end.requested || (session.app->Status() == X86::Application::Exited &&
                                      X86::Application::SessionCommitted(end_flags, end_code)))
        {
            if (session_end.requested) { end_flags = session_end.flags; end_code = session_end.code; }
            printf("NEO98 HOST exitwindows flags=%08x code=%u\n", end_flags, end_code);
            // Shut down and power off end the machine, restart brings it up
            // again. A log off does that too in the normal machine, which
            // has no login; in a game machine it would start the game the
            // person has just left, so it ends there, as in the Mac host.
            reboot = (end_flags & 2) || (!(end_flags & 9) && game.folder.empty());
            dos_mode_next = end_code == X86::Application::SessionExitToDos;
            exitwindows_reboot = reboot;
            running = false;
        }

        clipboard.Pump();
        // The pointer of the PC makes way for the guest's over its screen.
        const bool mouse_in_guest = SDL_GetMouseFocus() == window.get();
        if (!seamless_enabled)
        {
            SDL_ShowCursor(mouse_in_guest && !last_console && !mouse_hold.released && !paused ? SDL_DISABLE : SDL_ENABLE);
            User::ShowPointer(mouse_in_guest && !last_console);
        }

        texture_dirty |= User::Render();
        User::PixelsSize(width, height);
        texture_dirty |= last_frame != User::FrameSerial();
        last_frame = User::FrameSerial();
        const unsigned char *pixels = reinterpret_cast<const unsigned char *>(session.app->ConsolePixels());
        texture_dirty |= pixels != last_console || (pixels && last_console_hash != session.app->ConsoleFrameHash());
        last_console_hash = session.app->ConsoleFrameHash();
        last_console = pixels;
        if (pixels) { if (!User::DisplayPower()) { width = 800; height = 600; } }
        else if (!User::DeferScreenRead()) pixels = User::Pixels();
        if (width != texture_width || height != texture_height)
        {
            // The desktop has another size: the window follows it.
            texture.reset(SDL_CreateTexture(renderer.get(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, width, height));
            if (!texture) { fprintf(stderr, "SDL texture: %s\n", SDL_GetError()); return 1; }
            SDL_RenderSetLogicalSize(renderer.get(), width, height);
            if (width != framed_width || height != framed_height)
            {
                if (!fullscreen)
                {
                    int w = 0, h = 0;
                    window_size(width, height, w, h);
                    SDL_SetWindowSize(window.get(), w, h);
                }
                framed_width = width; framed_height = height;
                say_window(false);
            }
            texture_width = width; texture_height = height;
            texture_dirty = true;
            printf("NEO98 HOST screen %dx%d\n", width, height);
        }
        const auto now = std::chrono::steady_clock::now();
        // The seamless view shows the desktop of the guest. A program that
        // takes the whole screen (a display mode of its own, DirectDraw's
        // exclusive mode, a DOS screen) has the host's window for its time.
        int overlay_width = 0, overlay_height = 0;
        unsigned overlay_serial = 0;
        const bool program_view = last_console || User::ScreenModeActive() || User::ExclusiveMode() ||
                                  User::Overlay(overlay_width, overlay_height, overlay_serial) != nullptr;
        bool native_view = seamless_wanted && !fullscreen && !program_view;
        if (native_view)
        {
            int wanted_width = 0, wanted_height = 0, desktop_width = 0, desktop_height = 0;
            X86::Application::HostDisplay(wanted_width, wanted_height);
            WindowsHost::Seamless::Desktop(seamless.Area(window.get(), int(scale)), int(scale), desktop_width, desktop_height);
            // The guest refused the size: the view is off again.
            if (!X86::Application::HostDisplayPending() && !wanted_width) seamless_wanted = native_view = false;
            else
            {
                // Another scale, or another work area of the PC.
                if (wanted_width != desktop_width || wanted_height != desktop_height)
                    X86::Application::SetHostDisplay(desktop_width, desktop_height, true);
                native_view = width == desktop_width && height == desktop_height;
            }
        }
        if (native_view != seamless_enabled)
        {
            show_seamless(native_view);
            printf("NEO98 HOST seamless presentation=%d program=%d\n", native_view ? 1 : 0, program_view ? 1 : 0);
            fflush(stdout);
        }
        if (seamless_enabled)
        {
#ifdef NEO98_WITH_VULKAN
            // The picture comes back from the GPU for the windows of the view.
            scanout_enabled = false;
            if (!pixels && !last_console) pixels = User::Pixels();
#endif
            if (now - last_present >= std::chrono::milliseconds(16))
            {
                seamless.Present(window.get(), int(scale), seamless_choice, pixels, texture_dirty);
                last_present = now;
                texture_dirty = false;
                if (seamless_fresh)
                {
                    // The first windows are there and one has the keyboard:
                    // the host's window goes.
                    seamless_fresh = false;
                    SDL_HideWindow(window.get());
                }
                // The menu of the notification area left the host's hidden
                // window as the active one.
                else if (SeamlessShell::IsActive(WindowShell::Handle())) seamless.Raise();
                if (const char *path = getenv("NEO98_SEAMLESS_DUMP")) seamless.Describe(path);
            }
            if (options.seconds && now - start >= std::chrono::seconds(options.seconds)) { expired = true; break; }
            if (paused || !session.app->SystemRunnable()) SDL_Delay(1);
            continue;
        }
        bool gpu_shown = false;
#ifdef NEO98_WITH_VULKAN
        // A picture that lies on the GPU goes from there to the screen.
        if (texture_dirty && !pixels && vulkan_desktop && !paused && now - last_present >= std::chrono::milliseconds(16))
        {
            int output_width = 0, output_height = 0;
            WindowShell::GpuShow(true, output_width, output_height);
            if (output_width > 0 && output_height > 0 &&
                HostVulkan::Present(User::ScanoutBits(), output_width, output_height, width, height))
            {
                gpu_shown = true;
                last_present = now;
                texture_dirty = false;
            }
            else
            {
                fprintf(stderr, "NEO98 Vulkan presentation falls back to CPU image\n");
                scanout_enabled = vulkan_desktop = false;
                User::SetHostScanoutProvider(nullptr, nullptr);
                HostVulkan::Detach();
            }
        }
        scanout_enabled = vulkan_desktop && !paused;
        // Paused, or after the fallback, the picture comes back from the GPU.
        if (texture_dirty && !pixels && !last_console && (!vulkan_desktop || paused)) pixels = User::Pixels();
#endif
        if (!gpu_shown && texture_dirty && pixels && now - last_present >= std::chrono::milliseconds(16))
        {
#ifdef NEO98_WITH_VULKAN
            { int w = 0, h = 0; WindowShell::GpuShow(false, w, h); }
#endif
            SDL_UpdateTexture(texture.get(), nullptr, pixels, width * 4);
            if (paused) SDL_SetTextureColorMod(texture.get(), 102, 102, 102);
            else SDL_SetTextureColorMod(texture.get(), 255, 255, 255);
            SDL_SetRenderDrawColor(renderer.get(), 0, 0, 0, 255);
            SDL_RenderClear(renderer.get());
            SDL_RenderCopy(renderer.get(), texture.get(), nullptr, nullptr);
            SDL_RenderPresent(renderer.get());
            last_present = now;
            texture_dirty = false;
        }
        if (options.seconds && now - start >= std::chrono::seconds(options.seconds)) { expired = true; break; }
        // Yield when the guest waits. Sleeping after every pump adds several
        // milliseconds to each frame of a busy game.
        if (paused || !session.app->SystemRunnable()) SDL_Delay(1);
    }
    HostState::ProbeReport();
    seamless.Close();
    if (paused) pause_machine(false);
    game.Keep(scale, fullscreen, online, seamless_wanted || fullscreen_from_seamless, seamless_choice, wifi, shell_state.com);
    if (expired || !options.quiet) session.Describe();
    if (session.app->Status() == X86::Application::Exited || session.app->Status() == X86::Application::Failed)
    {
        printf("NEO98 HOST %s code=%u calls=%u error=%s\n",
               session.app->Status() == X86::Application::Exited ? "exited" : "failed", session.app->ExitCode(),
               session.app->ApiCalls(), session.app->Error() ? session.app->Error() : "(null)");
        // A game machine ends with its game, as in the other hosts.
        if (!game.folder.empty() && session.Finished())
            printf("NEO98 HOST game machine ends (%s)\n",
                   session.app->Status() == X86::Application::Exited ? "the game has ended" : "the game failed");
    }
    // MS-DOS mode ends with its program: Windows boots again.
    if (X86::Application::DosModeBoot() && !reboot && !interrupted && !expired && running &&
        (session.app->Status() == X86::Application::Exited || session.app->Status() == X86::Application::Failed))
    {
        printf("NEO98 HOST MS-DOS mode ends; Windows starts again\n");
        reboot = true;
    }
    if (!options.screenshot.empty() && !session.Screenshot(options.screenshot)) return 1;
    if (session.app->Status() == X86::Application::Failed) fprintf(stderr, "%s\n", session.app->Error());
    if (reboot)
    {
        // From the command line as it was given: a game machine adds its
        // own part to it again.
        argc = given_argc;
        argv = given_argv;
        std::vector<std::string> arguments;
        for (int i = 0; i < argc; ++i)
        {
            if ((!strcmp(argv[i], "--scale") || !strcmp(argv[i], "--open-host") || !strcmp(argv[i], "--load-state")) && i + 1 < argc)
            { ++i; continue; }
            if (!strcmp(argv[i], "--fullscreen") || !strcmp(argv[i], "--no-fullscreen") ||
                !strcmp(argv[i], "--online") || !strcmp(argv[i], "--offline") || !strncmp(argv[i], "--seamless", 10) ||
                !strcmp(argv[i], "--no-seamless")) continue;
            // What the menu put into a drive replaces what the start named.
            if ((!strcmp(argv[i], "--drive") || !strcmp(argv[i], "--drive-readonly")) && i + 1 < argc && !added_drive_d.empty() &&
                (argv[i + 1][0] == 'D' || argv[i + 1][0] == 'd') && argv[i + 1][1] == '=') { ++i; continue; }
            if (!strcmp(argv[i], "--cdrom") && i + 1 < argc)
            {
                const char *path = argv[i + 1];
                const char letter = path[0] && path[1] == '=' ? char(HostVolume::Fold(path[0])) : 'D';
                if (changed_cdroms.count(letter)) { ++i; continue; }
            }
            arguments.emplace_back(argv[i]);
        }
        if (!added_drive_d.empty()) { arguments.emplace_back("--drive"); arguments.emplace_back("D=" + added_drive_d); }
        for (const auto &medium : changed_cdroms)
            if (!medium.second.empty())
            {
                arguments.emplace_back("--cdrom");
                arguments.emplace_back(std::string(1, medium.first) + "=" + medium.second);
            }
        arguments.emplace_back(fullscreen ? "--fullscreen" : "--no-fullscreen");
        arguments.emplace_back(seamless_wanted || fullscreen_from_seamless ? "--seamless" : "--no-seamless");
        arguments.emplace_back(seamless_choice.taskbar ? "--seamless-taskbar" : "--seamless-no-taskbar");
        arguments.emplace_back(seamless_choice.windows ? "--seamless-windows" : "--seamless-layer");
        arguments.emplace_back(seamless_choice.icons ? "--seamless-icons" : "--seamless-no-icons");
        arguments.emplace_back(seamless_choice.listed ? "--seamless-dock" : "--seamless-no-dock");
        arguments.emplace_back(online ? "--online" : "--offline");
        arguments.emplace_back("--scale");
        arguments.emplace_back(std::to_string(scale));
        if (!state_restart.empty()) { arguments.emplace_back("--load-state"); arguments.push_back(state_restart); }
        printf("NEO98 HOST restart reason=%s\n", !state_restart.empty() ? "load state" : getenv("NEO98_LINUX_STATE_ERROR") ? "state not loaded"
                                                 : exitwindows_reboot ? "exitwindows" : X86::Application::DosModeBoot() ? "ms-dos mode"
                                                 : updates.Restart() ? "update" : "menu");
        fflush(stdout);
        // The new image starts from the drive and the registry's journal:
        // what Windows wrote goes there first.
        if (exitwindows_reboot) X86::Application::SystemExitHives();
        if (exitwindows_reboot && dos_mode_next && *X86::Application::DosModeProgram())
        {
            setenv("NEO98_DOS_MODE", X86::Application::DosModeProgram(), 1);
            setenv("NEO98_DOS_MODE_COMMAND", X86::Application::DosModeCommand(), 1);
        }
        Files::System().Flush();
        Registry::Flush();
        X86::Application::SetHostCursorProvider(nullptr, nullptr);
        session.Stop();
        cd.reset();
        texture.reset(); renderer.reset(); window.reset();
        return StartAgain(arguments);
    }
    if (interrupted) return 130;
    if (expired) return 124;
    return 0;
}
