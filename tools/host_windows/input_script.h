// SPDX-License-Identifier: GPL-2.0-or-later
// The input script of the hosts (NEO98_HOST_INPUT, tools/host_input_linux.h)
// in the Windows host (tools/neo98_windows.cpp). The script names the menu,
// the window and the clipboard of the Linux host; what stands under those
// names here is this host's own.
#pragma once
#include "window_shell.h"
#include "../host_savestate.h"
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>
namespace HostMenu
{
// menu=NAME and open=PATH: an item of the menu bar (WindowShell::Perform)
// under the name the tests give it, which is that of the Mac menu bar.
inline bool Perform(const char *name, const char *path)
{
    if (!name) return false;
    static const std::pair<const char *, const char *> other[] = {
        {"scale-1", "scale1"}, {"scale-2", "scale2"}, {"cdrom-insert", "cdrom"}, {"cdrom-eject", "eject"},
        {"edit-cut", "cut"}, {"edit-copy", "copy"}, {"edit-paste", "paste"}, {"network-online", "network"},
        {"open-program", "open"}, {"state-list", "states"}, {"game-machine-create", "game-create"},
        // Open without the question about a game machine, which this host
        // never asks.
        {"open-normal", "open"}};
    for (const auto &[from, to] : other)
        if (!strcmp(name, from)) { name = to; break; }
    return WindowShell::Perform(name, path);
}
// A message of the host itself, as the saved states have them
// (tools/host_states_linux.h).
inline void Notice(const char *title, const char *message) { WindowShell::Notice(title, message); }
// The questions of an update and its page on GitHub (tools/host_update.h).
inline void Ask(const char *title, const char *message, const std::vector<std::string> &buttons, const std::function<void(int)> &answer)
{
    WindowShell::Ask(title, message, buttons, answer);
}
inline void OpenPage(const char *address) { WindowShell::OpenPage(address); }
}
namespace LinuxGtk
{
// resize=WIDTH,HEIGHT: the host sets the size of its window.
inline std::function<void(int, int)> resize;
inline void Resize(int width, int height) { if (resize) resize(width, height); }
}
// The pb... steps put something on the clipboard of the host and read it.
// The one of this PC belongs to the person in front of it; until the host
// has one of its own for tests there is none, and the script says of each
// such step that it does not know it.
class Clipboard
{
  public:
    static inline Clipboard *current = nullptr;
    void SetText(const std::string &) {}
    void SetFiles(const std::vector<std::string> &) {}
    void SetPng(const char *) {}
    void Describe(const char *) {}
    std::string ReadText() { return {}; }
};
