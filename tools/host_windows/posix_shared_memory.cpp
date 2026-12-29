// SPDX-License-Identifier: GPL-2.0-or-later
// Host service pages as sections of Windows (src/windows_shared_memory.h).
#ifndef _WIN32
#error "posix_shared_memory.cpp belongs to the Windows host"
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "../../src/windows_shared_memory.h"

namespace WindowsSharedMemory
{
namespace
{
// free of the layer asks for a block from any thread (posix_process.cpp).
SRWLOCK lock = SRWLOCK_INIT;
struct Shared
{
    Shared() { AcquireSRWLockShared(&lock); }
    ~Shared() { ReleaseSRWLockShared(&lock); }
};
struct Exclusive
{
    Exclusive() { AcquireSRWLockExclusive(&lock); }
    ~Exclusive() { ReleaseSRWLockExclusive(&lock); }
};
} // namespace
std::vector<Block> &Blocks()
{
    static std::vector<Block> blocks;
    return blocks;
}
void *Allocate(uint64_t bytes, void *reserved, bool committed)
{
    if (!bytes || bytes > (1ull << 32)) return nullptr;
    bytes = (bytes + 4095) & ~4095ull;
    // Executable as well: a guest runs code out of such pages (the system
    // DLLs of the shared arena), and a view cannot have more rights than
    // its section.
    const HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
                                              PAGE_EXECUTE_READWRITE | (committed ? SEC_COMMIT : SEC_RESERVE),
                                              DWORD(bytes >> 32), DWORD(bytes), nullptr);
    if (!section) return nullptr;
    if (reserved && !VirtualFree(reserved, 0, MEM_RELEASE))
    {
        CloseHandle(section);
        return nullptr;
    }
    void *host = MapViewOfFileEx(section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, size_t(bytes), reserved);
    if (!host)
    {
        CloseHandle(section);
        return nullptr;
    }
    const Exclusive held;
    Blocks().push_back({static_cast<unsigned char *>(host), bytes, section});
    return host;
}
uint64_t Bytes(const void *host)
{
    const Shared held;
    for (const auto &block : Blocks())
        if (block.host == host) return block.bytes;
    return 0;
}
bool Find(const void *host, uint64_t bytes, void *&handle, uint64_t &offset)
{
    const auto pointer = reinterpret_cast<uintptr_t>(host);
    const Shared held;
    for (const auto &block : Blocks())
    {
        const auto base = reinterpret_cast<uintptr_t>(block.host);
        if (pointer >= base && pointer - base <= block.bytes && bytes <= block.bytes - (pointer - base))
        {
            handle = block.handle;
            offset = pointer - base;
            return !(offset & 4095);
        }
    }
    return false;
}
bool Free(void *host)
{
    void *handle = nullptr;
    {
        const Exclusive held;
        auto &blocks = Blocks();
        for (size_t i = 0; i < blocks.size() && !handle; ++i)
            if (blocks[i].host == host)
            {
                handle = blocks[i].handle;
                blocks.erase(blocks.begin() + i);
            }
    }
    if (!handle) return false;
    UnmapViewOfFile(host);
    CloseHandle(handle);
    return true;
}
} // namespace WindowsSharedMemory
