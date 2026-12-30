// SPDX-License-Identifier: GPL-2.0-or-later
// The window "Set up Neo98" of the Windows host: the person names a Windows
// 98 folder, an archive of one or a Windows 98 SE CD image and, for the
// image, the product key; the window runs setup (tools/linux_setup.py with
// the Python of the setup toolkit) and shows what it prints and the screen of
// the installation. tools/host_setup_windows.h decides when it opens.
// Compiled against the real Windows headers, without the POSIX layer.
#pragma once
#include <string>

namespace SetupWindow
{
struct Request
{
    // The Python of the setup toolkit; empty for python.exe of the PATH.
    std::string python;
    // tools/linux_setup.py, beside the other scripts of setup.
    std::string script;
    // The folder offered for an import or a new installation, and the one
    // setup keeps its unfinished work in.
    std::string target, work;
    // Tests: the source is filled in and Start pressed at once; the window
    // closes after that one run, whatever came of it.
    std::string source;
    bool automatic = false;
    // Tests: the product key, which the host read from its own standard
    // input. It is never part of a command line or a log.
    std::string key;
    // Without a screen (SDL's dummy driver) the window is built and never
    // shown.
    bool hidden = false;
};
// Whether a folder holds the files Windows 98 starts from.
bool Valid(const std::string &root);
// The Windows 98 folder to start from, as the person named it; empty when
// they gave up.
std::string Run(Request request);
}
