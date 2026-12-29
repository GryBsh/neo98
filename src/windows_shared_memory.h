// SPDX-License-Identifier: GPL-2.0-or-later
// Host service pages as sections of Windows, so that the direct processor of
// the Windows host (tools/host_windows/direct_cpu.cpp) shows a guest the
// same physical bytes the host writes. It is what linux_shared_memory.h is
// to the native processor of Linux: that one maps a memory file into the
// guest, this one maps a view of the section. Bytes of any other kind the
// processor copies in and out at every entry of the guest.
#pragma once
#if defined(_WIN32) && defined(__x86_64__)
#include <cstdint>
#include <vector>
namespace WindowsSharedMemory
{
// handle is the section (a HANDLE of Windows, kept as a pointer so that this
// header needs no header of Windows).
struct Block { unsigned char *host; uint64_t bytes; void *handle; };
std::vector<Block> &Blocks();
// A block of zeroed bytes, a whole number of 4 KiB pages. With `reserved`
// the block takes the place of that reservation of the host (made with
// mmap and no protection), and with `committed` false its pages come when
// mprotect first gives them a protection (the session arena reserves 4 GiB
// and uses a part).
void *Allocate(uint64_t bytes, void *reserved = nullptr, bool committed = true);
bool Find(const void *host, uint64_t bytes, void *&handle, uint64_t &offset);
// The bytes of the block that starts at `host`; 0 for anything else.
uint64_t Bytes(const void *host);
// False for memory that is no block of this kind.
bool Free(void *host);
}
#endif
