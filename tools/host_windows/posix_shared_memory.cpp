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
    Blocks().push_back({static_cast<unsigned char *>(host), bytes, section});
    return host;
}
bool Find(const void *host, uint64_t bytes, void *&handle, uint64_t &offset)
{
    const auto pointer = reinterpret_cast<uintptr_t>(host);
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
    auto &blocks = Blocks();
    for (size_t i = 0; i < blocks.size(); ++i)
        if (blocks[i].host == host)
        {
            UnmapViewOfFile(host);
            CloseHandle(blocks[i].handle);
            blocks.erase(blocks.begin() + i);
            return true;
        }
    return false;
}
} // namespace WindowsSharedMemory
