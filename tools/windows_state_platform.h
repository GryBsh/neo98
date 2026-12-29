// SPDX-License-Identifier: GPL-2.0-or-later
// What a saved state asks of the Windows process (src/x86_state_fields.cpp),
// as tools/linux_state_platform.h answers it for Linux: where the program
// lies in memory, which build it is, which pages of a region can be written,
// and how long a block of the allocator is. The answers come from
// tools/host_windows/posix_state.cpp and the list of live blocks in
// tools/host_windows/posix_process.cpp, so that this header needs no header
// of Windows.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "../src/windows_shared_memory.h"
extern "C" size_t neo98_state_allocation_bytes(const void *);
namespace WindowsStatePlatform
{
// An address of the layout table is relative to the start of the program
// (tools/state_layout_coff.py), so the slide is that start.
struct Image { uint64_t slide = 0, begin = ~0ull, end = 0, writable = ~0ull; };
Image MainImage();
// The GUID of the debug directory, which the link writes (--build-id).
bool Identity(unsigned char out[16]);
struct Run { uint64_t begin, end; };
std::vector<Run> WritableRuns(uint64_t begin, uint64_t bytes);
inline size_t AllocationSize(const void *pointer)
{
    if (const size_t bytes = neo98_state_allocation_bytes(pointer)) return bytes;
    // A view of a section starts on 64 KiB.
    if (reinterpret_cast<uintptr_t>(pointer) & 0xffff) return 0;
    return size_t(WindowsSharedMemory::Bytes(pointer));
}
// The list keeps the bytes that were asked for, so a block has no slack.
inline size_t GoodSize(size_t bytes) { return bytes; }
}
