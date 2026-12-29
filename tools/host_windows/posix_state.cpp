// SPDX-License-Identifier: GPL-2.0-or-later
// What a saved state asks of the Windows process
// (tools/windows_state_platform.h).
#ifndef _WIN32
#error "posix_state.cpp belongs to the Windows host"
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string.h>
#include "../windows_state_platform.h"

namespace WindowsStatePlatform
{
namespace
{
const IMAGE_NT_HEADERS64 *Headers(const unsigned char *&base)
{
    base = reinterpret_cast<const unsigned char *>(GetModuleHandleW(nullptr));
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    return reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
}
} // namespace
Image MainImage()
{
    const unsigned char *base = nullptr;
    const auto *headers = Headers(base);
    Image image;
    image.slide = image.begin = reinterpret_cast<uint64_t>(base);
    image.end = image.begin + headers->OptionalHeader.SizeOfImage;
    const auto *section = IMAGE_FIRST_SECTION(headers);
    for (unsigned i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
    {
        const uint64_t begin = image.begin + section->VirtualAddress;
        if ((section->Characteristics & IMAGE_SCN_MEM_WRITE) && begin < image.writable) image.writable = begin;
    }
    return image;
}
bool Identity(unsigned char out[16])
{
    const unsigned char *base = nullptr;
    const auto *headers = Headers(base);
    const auto &directory = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    const auto *entry = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY *>(base + directory.VirtualAddress);
    for (unsigned i = 0; i < directory.Size / sizeof(IMAGE_DEBUG_DIRECTORY); ++i, ++entry)
    {
        if (entry->Type != IMAGE_DEBUG_TYPE_CODEVIEW || entry->SizeOfData < 20 || !entry->AddressOfRawData) continue;
        const unsigned char *record = base + entry->AddressOfRawData;
        if (memcmp(record, "RSDS", 4)) continue;
        memcpy(out, record + 4, 16);
        return true;
    }
    return false;
}
std::vector<Run> WritableRuns(uint64_t begin, uint64_t bytes)
{
    std::vector<Run> runs;
    const uint64_t end = begin + bytes;
    for (uint64_t at = begin; at < end;)
    {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery(reinterpret_cast<const void *>(at), &info, sizeof info)) break;
        const uint64_t low = at, next = reinterpret_cast<uint64_t>(info.BaseAddress) + info.RegionSize;
        const uint64_t high = next < end ? next : end;
        const DWORD rights = info.Protect & 0xff;
        const bool open = info.State == MEM_COMMIT && !(info.Protect & PAGE_GUARD) &&
                          (rights == PAGE_READWRITE || rights == PAGE_EXECUTE_READWRITE ||
                           rights == PAGE_WRITECOPY || rights == PAGE_EXECUTE_WRITECOPY);
        if (open && low < high)
        {
            if (!runs.empty() && runs.back().end == low) runs.back().end = high;
            else runs.push_back({low, high});
        }
        if (next <= at) break;
        at = next;
    }
    return runs;
}
} // namespace WindowsStatePlatform
