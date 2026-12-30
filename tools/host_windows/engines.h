// SPDX-License-Identifier: GPL-2.0-or-later
// What a Windows host without Unicorn says where it cannot run Windows 98.
//
// The programs of the package are built without Unicorn (NEO98_NO_UNICORN;
// tools/windows_app.py, docs/WINDOWS-HOST.md). They have the two engines of
// the PC: 32-bit code on its processor (direct_cpu.cpp) and everything else
// in the hypervisor of Windows (hv_cpu.cpp). Where Windows does not offer
// that hypervisor, the 16-bit code of Windows 98 has nothing to run on, and
// the host says so before it starts or installs anything. A host with
// Unicorn runs everything there, and has nothing to say.
#pragma once
#include <cstdlib>
#include <cstring>
#include <string>

namespace X86
{
// tools/host_windows/hv_cpu.cpp
bool WindowsHypervisorUsable();
const char *WindowsHypervisorFailure();
}
namespace WindowsEngines
{
// Empty when the host can run a machine.
inline std::string Problem()
{
#ifdef NEO98_NO_UNICORN
    const char *wanted = getenv("NEO98_CPU");
    if (wanted && (!strcmp(wanted, "unicorn") || !strcmp(wanted, "native")))
        return std::string("This Neo98 is built without Unicorn, which NEO98_CPU=") + wanted +
               " needs. Leave NEO98_CPU unset, or set it to native+hv or hv.";
    if (!X86::WindowsHypervisorUsable())
        return std::string("Neo98 needs the Windows feature \"Windows Hypervisor Platform\", and this PC does not offer it (") +
               X86::WindowsHypervisorFailure() +
               ").\n\nOpen \"Turn Windows features on or off\" from the Start menu, tick \"Windows Hypervisor Platform\", "
               "restart the PC and start Neo98 again. The feature needs virtualization turned on in the firmware of the PC.";
#endif
    return {};
}
}
