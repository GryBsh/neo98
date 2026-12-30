// SPDX-License-Identifier: GPL-2.0-or-later
// The first start of the Windows package (tools/windows_app.py), as
// tools/host_setup_linux.h is for the Linux one.
//
// A package is a folder with the setup scripts beside the program
// (setup/tools) and the setup toolkit (toolkit). Started from it, the host
// has no build/win98-c to fall back on: it uses the Windows 98 folder that
// <settings>/machine-path names, and opens the window "Set up Neo98"
// (tools/host_windows/setup_window.h) when there is none yet. --setup opens
// that window in any case, also in a checkout. A start that names its drive
// C: (--drive-c, --system-tree, --game-machine, NEO98_WIN98_ROOT) is left
// alone, and so is a checkout without --setup.
//
// Tests: NEO98_SETUP_SOURCE fills in the source and presses Start, the window
// then closes after that one run; NEO98_SETUP_TARGET names the destination;
// NEO98_SETUP_KEY_STDIN=1 reads the product key from the host's own standard
// input; NEO98_SETUP_SCRIPT and NEO98_SETUP_PYTHON name another script and
// Python.
#pragma once
#include "host_settings.h"
#include "host_windows/setup_window.h"
#include <cstdio>
#include <cstring>
#include <string>

namespace WindowsSetup
{
inline bool IsFile(const std::string &path)
{
    struct stat info;
    return !path.empty() && !stat(path.c_str(), &info) && S_ISREG(info.st_mode);
}
// Whether a folder holds the files Windows 98 starts from.
inline bool Valid(const std::string &root)
{
    if (root.empty()) return false;
    for (const char *name : {"/WINDOWS/EXPLORER.EXE", "/WINDOWS/SYSTEM.DAT", "/WINDOWS/USER.DAT", "/WINDOWS/FONTS/VGAFIX.FON"})
        if (!IsFile(root + name)) return false;
    return true;
}
// The folder the program lies in.
inline std::string Folder() { return HostSettings::Parent(HostSettings::Executable()); }
// Whether this program is part of a package.
inline bool Packaged() { return IsFile(Folder() + "/setup/tools/linux_setup.py"); }
inline std::string Script()
{
    if (const char *path = getenv("NEO98_SETUP_SCRIPT"); path && *path) return path;
    const std::string packaged = Folder() + "/setup/tools/linux_setup.py";
    // In a checkout the program is build/native-app/neo98-host.exe.
    return IsFile(packaged) ? packaged : HostSettings::Parent(HostSettings::Parent(Folder())) + "/tools/linux_setup.py";
}
// The Python of the setup toolkit; empty when there is none, and setup runs
// with the python.exe of the PATH.
inline std::string Python()
{
    if (const char *path = getenv("NEO98_SETUP_PYTHON"); path && *path) return path;
    for (const std::string &toolkit : {Folder() + "/toolkit", HostSettings::Parent(Folder()) + "/setup-toolkit"})
        if (IsFile(toolkit + "/python/bin/python.exe")) return toolkit + "/python/bin/python.exe";
    return {};
}
inline std::string MachinePathFile() { return HostSettings::Directory() + "/machine-path"; }
// The Windows 98 folder an earlier setup left for the package; empty without
// one that is still there.
inline std::string Remembered()
{
    std::string root;
    if (FILE *file = fopen(MachinePathFile().c_str(), "rb"))
    {
        char line[PATH_MAX + 2] = "";
        if (fgets(line, sizeof line, file)) root = HostSettings::Trim(line);
        fclose(file);
    }
    return Valid(root) ? root : std::string();
}
inline bool Remember(const std::string &root)
{
    if (!HostSettings::MakeDirectories(HostSettings::Directory())) return false;
    const std::string path = MachinePathFile(), temporary = path + "." + std::to_string(getpid());
    FILE *file = fopen(temporary.c_str(), "wb");
    if (!file) return false;
    const bool written = fprintf(file, "%s\n", root.c_str()) > 0;
    if (fclose(file) || !written || rename(temporary.c_str(), path.c_str()))
    {
        unlink(temporary.c_str());
        return false;
    }
    return true;
}
// Whether the command line or the environment names drive C: itself.
inline bool Named(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i)
        if (!strcmp(argv[i], "--drive-c") || !strcmp(argv[i], "--system-tree") || !strcmp(argv[i], "--game-machine") ||
            !strcmp(argv[i], "--ram-drive"))
            return true;
    const char *root = getenv("NEO98_WIN98_ROOT");
    return root && Valid(root);
}
// The package's machine for a start that names none: neo98-cli.exe, which
// has no window to ask in, and the host before it asks. True when drive C:
// is known afterwards.
inline bool UseRemembered(int argc, char **argv)
{
    if (Named(argc, argv)) return true;
    if (!Packaged()) return false;
    const std::string root = Remembered();
    if (root.empty()) return false;
    setenv("NEO98_WIN98_ROOT", root.c_str(), 1);
    return true;
}
// Where the package keeps what a machine leaves outside drive C:.
inline std::string ReportDirectory() { return HostSettings::DataDirectory() + "/Crash Reports"; }
inline std::string PrintDirectory() { return HostSettings::DataDirectory() + "/Print Output"; }

// Whether this start has to ask for a Windows 98 folder first: a package
// without a machine, or --setup. A remembered machine becomes drive C:.
inline bool Needed(int argc, char **argv)
{
    bool force = false;
    for (int i = 1; i < argc; ++i)
    {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) return false;
        // A restart of Windows starts the program again with its arguments:
        // setup was then already done by the process before.
        if (!strcmp(argv[i], "--setup")) force = !getenv("NEO98_SETUP_DONE");
    }
    if (!force && (Named(argc, argv) || !Packaged())) return false;
    if (!force)
        if (const std::string root = Remembered(); !root.empty())
        {
            setenv("NEO98_WIN98_ROOT", root.c_str(), 1);
            return false;
        }
    return true;
}
// The setup window. False when the person closed it without a Windows 98
// folder: the host ends then.
inline bool Ask()
{
    SetupWindow::Request request;
    request.python = Python();
    request.script = Script();
    request.target = HostSettings::DataDirectory() + "/Machines/Windows98";
    request.work = HostSettings::DataDirectory() + "/setup";
    if (const char *source = getenv("NEO98_SETUP_SOURCE"); source && *source)
    {
        request.source = source;
        request.automatic = true;
    }
    if (const char *target = getenv("NEO98_SETUP_TARGET"); target && *target) request.target = target;
    if (const char *given = getenv("NEO98_SETUP_KEY_STDIN"); given && *given == '1')
    {
        char line[128] = "";
        if (fgets(line, sizeof line, stdin)) request.key = HostSettings::Trim(line);
        memset(line, 0, sizeof line);
    }
    const char *driver = getenv("SDL_VIDEODRIVER");
    request.hidden = driver && !strcmp(driver, "dummy");
    if (request.hidden && !request.automatic)
    {
        fprintf(stderr, "Setup requires a desktop.\n");
        return false;
    }
    // Windows shows paths with '\', and so does the window.
    for (std::string *path : {&request.python, &request.script, &request.target, &request.work, &request.source})
        for (auto &c : *path) if (c == '/') c = '\\';
    std::string chosen = SetupWindow::Run(std::move(request));
    if (chosen.empty()) return false;
    char real[PATH_MAX];
    if (realpath(chosen.c_str(), real)) chosen = real;
    for (auto &c : chosen) if (c == '\\') c = '/';
    if (!Valid(chosen) || !Remember(chosen))
    {
        fprintf(stderr, "Could not keep the Windows 98 folder in %s\n", MachinePathFile().c_str());
        return false;
    }
    setenv("NEO98_WIN98_ROOT", chosen.c_str(), 1);
    setenv("NEO98_SETUP_DONE", "1", 1);
    printf("NEO98 HOST setup machine: %s\n", chosen.c_str());
    return true;
}
}
