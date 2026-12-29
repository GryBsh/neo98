// SPDX-License-Identifier: GPL-2.0-or-later
// Flat 32-bit guest code on the processor of the Windows x64 host itself,
// behind X86::Cpu: what tools/host_direct_cpu.inc is to Linux x64. Chosen
// with NEO98_CPU=native; without it the provider does not register and the
// host runs everything in Unicorn as before.
//
// The guest runs in the host process on the 32-bit code segment that 64-bit
// Windows keeps for its 32-bit programs (23h). Its 4 GiB lie at the same
// addresses in the host: the range from 64 KiB to 4 GiB is reserved when
// the provider registers, as placeholders that views of sections replace.
// Every processor has a section of 4 GiB for its own pages, which the host
// sees whole at `memory`, and the processor whose guest runs shows its
// pages at the guest's addresses; the processors take turns there
// (Activate). Host pages of MapHost are shown as views of their own section
// when they are a block of src/windows_shared_memory.h, and are copied in
// and out at every entry otherwise.
//
// A gate is a far call to the 64-bit code segment (33h) at the bridge
// address, which the guest sees in place of the HLT the host sees. Every
// other event is an exception of Windows that the vectored handler below
// turns into a return of the entry (direct_bridge.S).
//
// What 64-bit Windows does not allow, and what follows from it:
// - A program cannot make segments, so only flat code runs here. The pair of
//   src/x86_cpu_dual.cpp gives 16-bit code to Unicorn (Runs16Bit is false).
// - FS is the selector of Windows (53h) with the base written by WRFSBASE.
//   Windows sets that base back to zero at every thread switch. The next
//   access through FS then faults in the first 64 KiB, which no guest maps
//   here, and the handler writes the base again.
// - Windows delivers an exception on the stack of the thread, which is the
//   guest's stack while the guest runs: every fault of the guest writes
//   about 4 KiB below its ESP, and a fault with less stack than that ends
//   the host.
// - RDTSC and CPUID cannot be trapped: the guest sees the processor and the
//   counter of the host.
// - The two pages Windows keeps at 7FFE0000h and 7FFED000h, and anything
//   else that was below 4 GiB before the reservation, cannot be replaced.
//   A guest page there exists for the host only.
#ifndef _WIN32
#error "direct_cpu.cpp belongs to the Windows host"
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <immintrin.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <map>
#include <new>
#include <vector>
#include "../../src/windows_shared_memory.h"
#include "../../src/x86_cpu.h"

#ifndef MEM_COALESCE_PLACEHOLDERS
#define MEM_COALESCE_PLACEHOLDERS 0x00000001
#define MEM_PRESERVE_PLACEHOLDER 0x00000002
#define MEM_REPLACE_PLACEHOLDER 0x00004000
#define MEM_RESERVE_PLACEHOLDER 0x00040000
#endif

namespace X86
{
// hv_cpu.cpp.
bool WindowsHypervisorUsable();
namespace
{
constexpr unsigned Page = 4096, Pages = 1u << 20;
constexpr uint64_t AddressBytes = 1ull << 32;
// No guest page below: an access through FS after Windows took its base
// away has to fault.
constexpr unsigned Minimum = 0x10000;
// The engine's own pages among the guest's: the target of the far call of
// every gate, and above it a stack for a guest that has none (Run).
constexpr unsigned BridgeAddress = 0xfff00000, BridgeBytes = 0x20000;
constexpr unsigned ScratchBase = BridgeAddress + 0x10000, ScratchTop = ScratchBase + 0xf000;
// Bits of a page beside its rights.
constexpr unsigned char Mapped = 8, Hosted = 16, Copied = 32, Used = 64;

// The offsets are those of direct_bridge.S.
struct alignas(64) DirectFrame
{
    uint64_t gpr[8];
    uint64_t ip, flags;
    uint64_t gate;
    uint64_t unused0[5];
    uint64_t host_sp, host_fs, guest_fs, event, host_gs;
    // The exception the handler saw (event 2).
    uint64_t code, info0, info1;
    // The selectors in DS and ES, the processor's own: what the guest gets
    // at the entry and what it left there. The bridge reads them from the
    // processor: the context Windows hands out names the flat data selector
    // whatever the registers hold.
    uint64_t guest_ds, guest_es;
    uint64_t unused1[6];
    unsigned char host_fp[512];
    unsigned char guest_fp[512];
};
static_assert(offsetof(DirectFrame, ip) == 64 && offsetof(DirectFrame, gate) == 80 &&
              offsetof(DirectFrame, host_sp) == 128 && offsetof(DirectFrame, guest_fs) == 144 &&
              offsetof(DirectFrame, event) == 152 && offsetof(DirectFrame, host_gs) == 160 &&
              offsetof(DirectFrame, guest_ds) == 192 && offsetof(DirectFrame, guest_es) == 200 &&
              offsetof(DirectFrame, host_fp) == 256 && offsetof(DirectFrame, guest_fp) == 768,
              "direct_bridge.S");
extern "C" void neo98_windirect_enter(DirectFrame *);
extern "C" void neo98_windirect_resume();
extern "C" void neo98_windirect_gate();
extern "C" void neo98_windirect_finish();
enum : uint64_t { EventGate = 1, EventException = 2, EventKick = 3 };

// The image of FXSAVE in its 32-bit form.
struct FxState
{
    uint16_t cwd, swd;
    uint8_t ftw, reserved0;
    uint16_t fop;
    uint32_t fip;
    uint16_t fcs, reserved1;
    uint32_t fdp;
    uint16_t fds, reserved2;
    uint32_t mxcsr, mxcsr_mask;
    uint8_t st[8][16];
    uint8_t xmm[16][16];
    uint8_t rest[96];
};
static_assert(sizeof(FxState) == 512, "FXSAVE");

uint64_t Microseconds()
{
    static LARGE_INTEGER frequency = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return uint64_t(now.QuadPart / frequency.QuadPart) * 1000000 +
           uint64_t(now.QuadPart % frequency.QuadPart) * 1000000 / uint64_t(frequency.QuadPart);
}
DWORD Native(unsigned prot)
{
    if (prot & Prot::Exec) return prot & Prot::Write ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    return prot & Prot::Write ? PAGE_READWRITE : prot & Prot::Read ? PAGE_READONLY : PAGE_NOACCESS;
}
// A page of a view can be given any protection that asks for no more than
// the view was mapped with.
unsigned Access(DWORD protect)
{
    switch (protect)
    {
    case PAGE_READONLY: return 1;
    case PAGE_READWRITE: return 3;
    case PAGE_EXECUTE_READ: return 5;
    case PAGE_EXECUTE_READWRITE: return 7;
    }
    return 0;
}
// One byte for every page of the guest's 4 GiB, zero until it is written,
// and backed by the host only where it was.
class PageBytes
{
    unsigned char *bytes;

  public:
    PageBytes() : bytes(static_cast<unsigned char *>(VirtualAlloc(nullptr, Pages, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)))
    {
        if (!bytes) abort();
    }
    ~PageBytes() { VirtualFree(bytes, 0, MEM_RELEASE); }
    PageBytes(const PageBytes &) = delete;
    PageBytes &operator=(const PageBytes &) = delete;
    unsigned char &operator[](size_t page) { return bytes[page]; }
    const unsigned char &operator[](size_t page) const { return bytes[page]; }
    unsigned char *data() { return bytes; }
};

class DirectCpu;
// The guest's addresses in the host process, which all processors share.
struct DirectArena
{
    using Alloc2 = PVOID(WINAPI *)(HANDLE, PVOID, SIZE_T, ULONG, ULONG, void *, ULONG);
    using Map3 = PVOID(WINAPI *)(HANDLE, HANDLE, PVOID, ULONG64, SIZE_T, ULONG, ULONG, void *, ULONG);
    using Unmap2 = BOOL(WINAPI *)(HANDLE, PVOID, ULONG);
    using Compare = BOOL(WINAPI *)(HANDLE, HANDLE);
    Alloc2 alloc2 = nullptr;
    Map3 map3 = nullptr;
    Unmap2 unmap2 = nullptr;
    Compare compare = nullptr;
    bool tried = false, ready = false;
    const char *failure = "";
    // Placeholders and views, by their first address. They cover what the
    // reservation got and nothing else.
    struct Piece { uint64_t end; bool view; };
    std::map<uint64_t, Piece> pieces;
    // Not zero for a page that was not free at the reservation or that is
    // the bridge.
    unsigned char *blocked = nullptr;
    DirectCpu *owner = nullptr;
    SwitchCost cost = {};
    bool counting = false;
    // The thread that runs guests, for the watchdog.
    HANDLE thread = nullptr;
    DWORD thread_id = 0;
    CRITICAL_SECTION kick_lock;
    std::atomic<DirectFrame *> live{nullptr};
    std::atomic<DirectCpu *> running{nullptr};
    std::atomic<unsigned> open_runs{0};
    std::atomic<bool> late_tick{false};
    std::atomic<uint64_t> entries{0};
    uint64_t repairs = 0, kicked_faults = 0;

    bool Reserve()
    {
        if (tried) return ready;
        tried = true;
        const HMODULE base = GetModuleHandleW(L"kernelbase.dll");
        alloc2 = base ? reinterpret_cast<Alloc2>(reinterpret_cast<void *>(GetProcAddress(base, "VirtualAlloc2"))) : nullptr;
        map3 = base ? reinterpret_cast<Map3>(reinterpret_cast<void *>(GetProcAddress(base, "MapViewOfFile3"))) : nullptr;
        unmap2 = base ? reinterpret_cast<Unmap2>(reinterpret_cast<void *>(GetProcAddress(base, "UnmapViewOfFile2"))) : nullptr;
        compare = base ? reinterpret_cast<Compare>(reinterpret_cast<void *>(GetProcAddress(base, "CompareObjectHandles"))) : nullptr;
        if (!alloc2 || !map3 || !unmap2) { failure = "this Windows has no placeholders (VirtualAlloc2)"; return false; }
        if (!IsProcessorFeaturePresent(22)) { failure = "the processor or Windows has no WRFSBASE"; return false; } // PF_RDWRFSGSBASE_AVAILABLE
        blocked = static_cast<unsigned char *>(VirtualAlloc(nullptr, Pages, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!blocked) { failure = "no memory"; return false; }
        memset(blocked, 1, Minimum / Page);
        const HANDLE process = GetCurrentProcess();
        for (uint64_t at = Minimum; at < AddressBytes;)
        {
            MEMORY_BASIC_INFORMATION info;
            if (!VirtualQuery(reinterpret_cast<void *>(at), &info, sizeof info)) { failure = "VirtualQuery failed"; return false; }
            uint64_t end = reinterpret_cast<uint64_t>(info.BaseAddress) + info.RegionSize;
            if (end > AddressBytes) end = AddressBytes;
            // A reservation starts at a multiple of 64 KiB.
            uint64_t begin = info.State == MEM_FREE ? (at + 0xffff) & ~0xffffull : end;
            if (begin < end && !alloc2(process, reinterpret_cast<void *>(begin), end - begin,
                                       MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, nullptr, 0))
                begin = end;
            if (begin < end) pieces[begin] = {end, false};
            else begin = end;
            for (uint64_t page = at / Page; page < begin / Page; ++page) blocked[page] = 1;
            if (begin > at && getenv("NEO98_TRACE_CPU"))
                fprintf(stderr, "CPU native: %08llx-%08llx is not the guest's (state %lx)\n",
                        (unsigned long long)at, (unsigned long long)begin, (unsigned long)info.State);
            at = end;
        }
        // The bridge: the target of the far call of every gate.
        if (!Carve(BridgeAddress, uint64_t(BridgeAddress) + BridgeBytes)) { failure = "the bridge address is taken"; return false; }
        auto *bridge = static_cast<unsigned char *>(
            alloc2(process, reinterpret_cast<void *>(uintptr_t(BridgeAddress)), BridgeBytes,
                   MEM_RESERVE | MEM_COMMIT | MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, nullptr, 0));
        if (!bridge) { failure = "no memory for the bridge"; return false; }
        pieces.erase(BridgeAddress);
        for (unsigned page = BridgeAddress / Page; page < (BridgeAddress + BridgeBytes) / Page; ++page) blocked[page] = 1;
        // jmp qword ptr [r12 + 80]
        static const unsigned char jump[] = {0x41, 0xff, 0x64, 0x24, offsetof(DirectFrame, gate)};
        memcpy(bridge, jump, sizeof jump);
        DWORD before;
        if (!VirtualProtect(bridge, ScratchBase - BridgeAddress, PAGE_EXECUTE_READ, &before)) { failure = "the bridge cannot be executed"; return false; }
        InitializeCriticalSection(&kick_lock);
        if (!AddVectoredExceptionHandler(1, Handler)) { failure = "no exception handler"; return false; }
        const HANDLE watchdog = CreateThread(nullptr, 0x10000, Watchdog, nullptr, 0, nullptr);
        if (!watchdog) { failure = "no watchdog thread"; return false; }
        SetThreadPriority(watchdog, THREAD_PRIORITY_TIME_CRITICAL);
        CloseHandle(watchdog);
        ready = true;
        return true;
    }
    // One placeholder from begin to end, out of the placeholders there.
    bool Carve(uint64_t begin, uint64_t end)
    {
        auto first = pieces.upper_bound(begin);
        if (first == pieces.begin()) return false;
        --first;
        if (first->second.view || first->second.end <= begin) return false;
        auto last = first;
        uint64_t covered = first->second.end;
        while (covered < end)
        {
            ++last;
            if (last == pieces.end() || last->first != covered || last->second.view) return false;
            covered = last->second.end;
        }
        if (last != first)
        {
            cost.map_calls += counting;
            if (!VirtualFree(reinterpret_cast<void *>(first->first), covered - first->first,
                             MEM_RELEASE | MEM_COALESCE_PLACEHOLDERS))
                return false;
            first->second.end = covered;
            pieces.erase(std::next(first), std::next(last));
        }
        if (first->first == begin && first->second.end == end) return true;
        cost.map_calls += counting;
        if (!VirtualFree(reinterpret_cast<void *>(begin), end - begin, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER))
            return false;
        const uint64_t whole_end = first->second.end;
        if (first->first < begin)
        {
            first->second.end = begin;
            pieces[begin] = {end, false};
        }
        else
            first->second.end = end;
        if (end < whole_end) pieces[end] = {whole_end, false};
        return true;
    }
    bool MapView(HANDLE section, uint64_t offset, uint64_t begin, uint64_t end, DWORD protect)
    {
        if (!Carve(begin, end)) return false;
        cost.map_calls += counting;
        if (!map3(section, GetCurrentProcess(), reinterpret_cast<void *>(begin), offset, end - begin,
                  MEM_REPLACE_PLACEHOLDER, protect, nullptr, 0))
            return false;
        pieces[begin].view = true;
        return true;
    }
    void UnmapView(uint64_t begin)
    {
        cost.map_calls += counting;
        if (unmap2(GetCurrentProcess(), reinterpret_cast<void *>(begin), MEM_PRESERVE_PLACEHOLDER))
            pieces[begin].view = false;
    }
    static LONG CALLBACK Handler(EXCEPTION_POINTERS *exception);
    static DWORD WINAPI Watchdog(void *);
    // Takes the guest thread out of guest code, from another thread.
    void Kick();
};
DirectArena arena;

// An exception of the guest: the thread goes on in the host, in
// neo98_windirect_finish, with the guest's registers in the frame.
LONG CALLBACK DirectArena::Handler(EXCEPTION_POINTERS *exception)
{
    CONTEXT &context = *exception->ContextRecord;
    DirectFrame *frame = arena.live.load(std::memory_order_relaxed);
    const EXCEPTION_RECORD &record = *exception->ExceptionRecord;
    if (!frame || GetCurrentThreadId() != arena.thread_id) return EXCEPTION_CONTINUE_SEARCH;
    // The watchdog took the thread out of the guest while Windows was still
    // at work on a fault of the guest (it suspends a thread inside its
    // kernel too): Windows then reports that fault with the registers the
    // watchdog set. The guest's registers are in the frame already; the
    // tick that the fault replaces comes late.
    const bool kicked = context.SegCs == 0x33 && frame->event == EventKick && context.Rsp == frame->host_sp &&
                        context.Rip == reinterpret_cast<DWORD64>(&neo98_windirect_finish);
    if (context.SegCs != 0x23 && !kicked)
    {
        // An exception of the host's own code while a guest is entered is
        // not the engine's; one that nothing handles ends the host.
        static const bool trace = getenv("NEO98_TRACE_CPU") != nullptr;
        static unsigned traced;
        if (trace && traced < 16 && ++traced)
            fprintf(stderr, "DIRECT host exception code=%08lx rip=%llx rsp=%llx info=%llx,%llx event=%llu host_sp=%llx\n",
                    record.ExceptionCode, (unsigned long long)context.Rip, (unsigned long long)context.Rsp,
                    (unsigned long long)(record.NumberParameters > 0 ? record.ExceptionInformation[0] : 0),
                    (unsigned long long)(record.NumberParameters > 1 ? record.ExceptionInformation[1] : 0),
                    (unsigned long long)frame->event, (unsigned long long)frame->host_sp);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (kicked)
    {
        ++arena.kicked_faults;
        arena.late_tick.store(true, std::memory_order_relaxed);
    }
    else
    {
        const DWORD64 *registers = &context.Rax; // RAX RCX RDX RBX RSP RBP RSI RDI
        for (unsigned i = 0; i < 8; ++i) frame->gpr[i] = uint32_t(registers[i]);
        frame->ip = uint32_t(context.Rip);
        frame->flags = context.EFlags;
        context.SegCs = 0x33;
        context.Rsp = frame->host_sp;
        context.R12 = reinterpret_cast<DWORD64>(frame);
        context.EFlags = 0x202;
    }
    // Windows took the base of FS away at a thread switch, and this is the
    // access through FS that followed: once more with the base.
    if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && frame->guest_fs && _readfsbase_u64() != frame->guest_fs)
    {
        ++arena.repairs;
        frame->event = 0;
        context.Rip = reinterpret_cast<DWORD64>(&neo98_windirect_resume);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    frame->event = EventException;
    frame->code = record.ExceptionCode;
    frame->info0 = record.NumberParameters > 0 ? record.ExceptionInformation[0] : 0;
    frame->info1 = record.NumberParameters > 1 ? record.ExceptionInformation[1] : 0;
    context.Rip = reinterpret_cast<DWORD64>(&neo98_windirect_finish);
    return EXCEPTION_CONTINUE_EXECUTION;
}
void DirectArena::Kick()
{
    EnterCriticalSection(&kick_lock);
    const HANDLE target = thread;
    if (target && GetCurrentThreadId() != thread_id && SuspendThread(target) != DWORD(-1))
    {
        CONTEXT context;
        context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER | CONTEXT_SEGMENTS;
        DirectFrame *frame = live.load(std::memory_order_relaxed);
        if (frame && GetThreadContext(target, &context) && context.SegCs == 0x23)
        {
            const DWORD64 *registers = &context.Rax;
            for (unsigned i = 0; i < 8; ++i) frame->gpr[i] = uint32_t(registers[i]);
            frame->ip = uint32_t(context.Rip);
            frame->flags = context.EFlags;
            frame->event = EventKick;
            context.SegCs = 0x33;
            context.Rsp = frame->host_sp;
            context.R12 = reinterpret_cast<DWORD64>(frame);
            context.EFlags = 0x202;
            context.Rip = reinterpret_cast<DWORD64>(&neo98_windirect_finish);
            context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER | CONTEXT_SEGMENTS;
            SetThreadContext(target, &context);
        }
        else if (open_runs.load(std::memory_order_relaxed))
            late_tick.store(true, std::memory_order_relaxed);
        ResumeThread(target);
    }
    LeaveCriticalSection(&kick_lock);
}

struct DirectContext
{
    uint64_t gpr[8] = {};
    uint64_t ip = 0;
    unsigned regs[Reg::Fp0] = {};
    FxState fp = {};
    DescriptorTable gdtr, ldtr;
};
struct DirectRunRecord;
DirectRunRecord *open_runs_list = nullptr;

class DirectCpu final : public Cpu
{
  public:
    DirectContext state;
    HANDLE section = nullptr;
    unsigned char *bytes = nullptr;
    PageBytes rights, readable, writable, armed;
    // Runs of mapped pages: first page to the page after the last.
    std::map<unsigned, unsigned> spans;
    struct Host
    {
        unsigned size;
        HANDLE section; // null for bytes that are copied in and out
        uint64_t offset;
        unsigned char *host;
    };
    std::map<unsigned, Host> hosts;
    unsigned copies = 0;
    // What the guest sees at a run of pages.
    struct Show
    {
        int kind = -1; // 0 own pages, 1 a host block, 2 the gate pages
        HANDLE section = nullptr;
        uint64_t offset = 0;
        DWORD protect = 0;
    };
    struct View
    {
        uint64_t end;
        Show show;
        // The protection the view was mapped with.
        DWORD mapped;
        // A page of the view has another protection than the view was
        // mapped with.
        bool changed;
    };
    // The views of this processor at the guest's addresses, while it owns
    // the arena.
    std::map<uint64_t, View> views;
    struct Run { uint64_t begin, end; Show show; };
    std::vector<Run> layout;
    bool layout_stale = true;

    GateHook gate = nullptr;
    void *gate_context = nullptr;
    unsigned gate_begin = 0, gate_end = 0;
    bool execute_gate_code = false, return_gates = false;
    HANDLE gate_section = nullptr;
    unsigned char *gate_bytes = nullptr;
    unsigned gate_first = 0, gate_pages = 0;
    FaultHook fault = nullptr;
    void *fault_context = nullptr;
    InterruptHook interrupt = nullptr;
    void *interrupt_context = nullptr;
    PortInputHook port_in = nullptr;
    PortOutputHook port_out = nullptr;
    void *port_context = nullptr;
    BudgetHook budget = nullptr, time_slice = nullptr;
    void *budget_context = nullptr, *time_context = nullptr;
    WriteHook write_hook = nullptr;
    void *write_context = nullptr;
    struct Trace { unsigned address; TraceHook hook; void *context; };
    std::vector<Trace> traces;
    DeviceAccess device_access = nullptr;
    void *device_context = nullptr;
    unsigned device_base = 0, device_size = 0;
    struct Frame { Frame *previous; bool stopped = false; };
    Frame *frame = nullptr;
    std::atomic<bool> requested{false};
    uint64_t entries = 0, gates = 0, faults = 0, kicks = 0, shown = 0;

    ~DirectCpu() override
    {
        if (arena.owner == this)
        {
            Hide();
            arena.owner = nullptr;
        }
        for (auto &host : hosts)
            if (host.second.section) CloseHandle(host.second.section);
        if (gate_bytes) UnmapViewOfFile(gate_bytes);
        if (gate_section) CloseHandle(gate_section);
        if (bytes) UnmapViewOfFile(bytes);
        if (section) CloseHandle(section);
        if (getenv("NEO98_NATIVE_STATS"))
            fprintf(stderr, "DIRECT STATS entries=%llu gates=%llu faults=%llu kicks=%llu views=%llu fs_repairs=%llu kicked_faults=%llu\n",
                    (unsigned long long)entries, (unsigned long long)gates, (unsigned long long)faults,
                    (unsigned long long)kicks, (unsigned long long)shown, (unsigned long long)arena.repairs,
                    (unsigned long long)arena.kicked_faults);
    }
    unsigned Open()
    {
        if (!arena.Reserve())
        {
            fprintf(stderr, "neo98: no direct x86 execution: %s\n", arena.failure);
            return CpuError::Arch;
        }
        section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE | SEC_RESERVE, 1, 0, nullptr);
        if (!section) return CpuError::NoMemory;
        bytes = static_cast<unsigned char *>(MapViewOfFile(section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
        if (!bytes) return CpuError::NoMemory;
        state.regs[Reg::Cs] = 8;
        state.regs[Reg::Ss] = state.regs[Reg::Ds] = state.regs[Reg::Es] = 16;
        state.regs[Reg::Eflags] = 0x202;
        state.regs[Reg::Cr0] = 1;
        state.fp.cwd = 0x37f;
        state.fp.mxcsr = 0x1f80;
        gpr = reinterpret_cast<unsigned long long *>(state.gpr);
        eip = reinterpret_cast<const unsigned long long *>(&state.ip);
        memory = bytes;
        page_read = readable.data();
        page_write = writable.data();
        if (getenv("NEO98_TRACE_CPU")) fprintf(stderr, "CPU native mode=direct host=windows\n");
        return CpuError::Ok;
    }
    CpuBackend Backend() const override { return CpuBackend::Native; }
    bool Runs16Bit() const override { return false; }
    // The guest reads the selectors of Windows out of its segment registers.
    unsigned GuestSelector(unsigned value) const override
    {
        switch (value & 0xffff)
        {
        case 0x23: return state.regs[Reg::Cs];
        case 0x2b: return state.regs[state.regs[Reg::Ds] != state.regs[Reg::Cs] ? Reg::Ds : Reg::Ss];
        case 0x53: return state.regs[Reg::Fs];
        }
        return value;
    }

    // ------------------------------------------------------------ registers
    unsigned FullTag() const
    {
        unsigned tag = 0;
        const unsigned top = (state.fp.swd >> 11) & 7;
        for (unsigned i = 0; i < 8; ++i)
        {
            unsigned kind = 3;
            if (state.fp.ftw & (1u << i))
            {
                const uint8_t *value = state.fp.st[(i - top) & 7];
                uint64_t mantissa;
                memcpy(&mantissa, value, 8);
                const unsigned exponent = (value[8] | (value[9] << 8)) & 0x7fff;
                kind = exponent == 0x7fff ? 2 : !exponent ? (mantissa ? 2 : 1) : (mantissa >> 63) ? 0 : 2;
            }
            tag |= kind << (i * 2);
        }
        return tag;
    }
    unsigned Get(int reg, unsigned &value) override
    {
        if (reg < 0 || reg >= Reg::Fp0) return CpuError::Argument;
        if (reg <= Reg::Edi) { value = unsigned(state.gpr[reg]); return CpuError::Ok; }
        switch (reg)
        {
        case Reg::Eip: value = unsigned(state.ip); break;
        case Reg::Fpcw: value = state.fp.cwd; break;
        case Reg::Fpsw: value = state.fp.swd; break;
        case Reg::Fptag: value = FullTag(); break;
        case Reg::Fip: value = state.fp.fip; break;
        case Reg::Fcs: value = state.fp.fcs; break;
        case Reg::Fdp: value = state.fp.fdp; break;
        case Reg::Fds: value = state.fp.fds; break;
        case Reg::Fop: value = state.fp.fop; break;
        case Reg::Mxcsr: value = state.fp.mxcsr; break;
        default: value = state.regs[reg];
        }
        return CpuError::Ok;
    }
    unsigned Set(int reg, unsigned value) override
    {
        if (reg < 0 || reg >= Reg::Fp0) return CpuError::Argument;
        if (reg <= Reg::Edi) { state.gpr[reg] = value; return CpuError::Ok; }
        switch (reg)
        {
        case Reg::Eip: state.ip = value; break;
        case Reg::Fpcw: state.fp.cwd = uint16_t(value); break;
        case Reg::Fpsw: state.fp.swd = uint16_t(value); break;
        case Reg::Fptag:
            state.fp.ftw = 0;
            for (unsigned i = 0; i < 8; ++i)
                if (((value >> (i * 2)) & 3) != 3) state.fp.ftw |= uint8_t(1u << i);
            break;
        case Reg::Fip: state.fp.fip = value; break;
        case Reg::Fcs: state.fp.fcs = uint16_t(value); break;
        case Reg::Fdp: state.fp.fdp = value; break;
        case Reg::Fds: state.fp.fds = uint16_t(value); break;
        case Reg::Fop: state.fp.fop = uint16_t(value) & 0x7ff; break;
        // A reserved bit would fault in the FXRSTOR of the entry.
        case Reg::Mxcsr: state.fp.mxcsr = value & 0xffff; break;
        case Reg::Es: case Reg::Cs: case Reg::Ss: case Reg::Ds: case Reg::Fs: case Reg::Gs:
            state.regs[reg] = value & 0xffff;
            break;
        default: state.regs[reg] = value;
        }
        return CpuError::Ok;
    }
    unsigned GetWide(int reg, void *out) override
    {
        if (!out) return CpuError::Argument;
        const unsigned top = (state.fp.swd >> 11) & 7;
        if (reg == Reg::Gdtr || reg == Reg::Ldtr)
            *static_cast<DescriptorTable *>(out) = reg == Reg::Gdtr ? state.gdtr : state.ldtr;
        else if (reg >= Reg::Fp0 && reg <= Reg::Fp7) memcpy(out, state.fp.st[((reg - Reg::Fp0) - top) & 7], 16);
        else if (reg >= Reg::Xmm0 && reg <= Reg::Xmm7) memcpy(out, state.fp.xmm[reg - Reg::Xmm0], 16);
        else return CpuError::Argument;
        return CpuError::Ok;
    }
    unsigned SetWide(int reg, const void *in) override
    {
        if (!in) return CpuError::Argument;
        const unsigned top = (state.fp.swd >> 11) & 7;
        if (reg == Reg::Gdtr || reg == Reg::Ldtr)
            (reg == Reg::Gdtr ? state.gdtr : state.ldtr) = *static_cast<const DescriptorTable *>(in);
        else if (reg >= Reg::Fp0 && reg <= Reg::Fp7)
        {
            uint8_t *value = state.fp.st[((reg - Reg::Fp0) - top) & 7];
            memset(value, 0, 16);
            memcpy(value, in, 10);
        }
        else if (reg >= Reg::Xmm0 && reg <= Reg::Xmm7) memcpy(state.fp.xmm[reg - Reg::Xmm0], in, 16);
        else return CpuError::Argument;
        return CpuError::Ok;
    }
    unsigned NewContext(CpuContext *&out) override
    {
        out = reinterpret_cast<CpuContext *>(new (std::nothrow) DirectContext);
        return out ? CpuError::Ok : CpuError::NoMemory;
    }
    void FreeContext(CpuContext *context) override { delete reinterpret_cast<DirectContext *>(context); }
    unsigned Save(CpuContext *context) override
    {
        if (!context) return CpuError::Argument;
        *reinterpret_cast<DirectContext *>(context) = state;
        return CpuError::Ok;
    }
    unsigned Restore(const CpuContext *context) override
    {
        if (!context) return CpuError::Argument;
        state = *reinterpret_cast<const DirectContext *>(context);
        return CpuError::Ok;
    }
    unsigned ContextGet(const CpuContext *context, int reg, unsigned &value) override
    {
        if (!context) return CpuError::Argument;
        const DirectContext previous = state;
        state = *reinterpret_cast<const DirectContext *>(context);
        const unsigned result = Get(reg, value);
        state = previous;
        return result;
    }
    // The base of the segment a selector of the guest's tables names.
    unsigned Base(unsigned selector)
    {
        if (!(selector & ~3u)) return 0;
        const DescriptorTable &table = selector & 4 ? state.ldtr : state.gdtr;
        const unsigned offset = selector & ~7u;
        uint64_t raw = 0;
        if (offset + 7 > table.limit || Read(table.base + offset, &raw, 8)) return 0;
        return unsigned(((raw >> 16) & 0xffffff) | ((raw >> 32) & 0xff000000));
    }

    // --------------------------------------------------------------- memory
    bool ValidRange(unsigned address, unsigned size) const
    {
        return address >= Minimum &&
               (uint64_t(address) + size <= BridgeAddress || address >= uint64_t(BridgeAddress) + BridgeBytes);
    }
    unsigned Range(unsigned address, unsigned size, bool occupied) const
    {
        if (!size || (address % Page) || (size % Page) || uint64_t(address) + size > AddressBytes) return CpuError::Argument;
        for (uint64_t a = address; a < uint64_t(address) + size; a += Page)
            if (bool(rights[a / Page] & Mapped) != occupied) return occupied ? CpuError::NoMemory : CpuError::Map;
        return CpuError::Ok;
    }
    bool InDevice(uint64_t address) const
    {
        return device_access && address >= device_base && address < uint64_t(device_base) + device_size;
    }
    bool WithinDevice(unsigned address, unsigned size) const
    {
        return size && InDevice(address) && InDevice(uint64_t(address) + size - 1);
    }
    bool Has(unsigned address, unsigned size) const
    {
        if (uint64_t(address) + size > AddressBytes) return false;
        for (uint64_t a = address; a < uint64_t(address) + size; a = (a / Page + 1) * Page)
            if (!(rights[a / Page] & Mapped)) return false;
        return true;
    }
    bool InGate(unsigned address) const { return gate && address >= gate_begin && address <= gate_end; }
    bool GatePage(unsigned page) const
    {
        return gate && page * uint64_t(Page) <= gate_end && (page + 1) * uint64_t(Page) > gate_begin;
    }
    // What the host may do to a page in place (Cpu::page_read, page_write).
    // A write to a gate page has to reach the page the guest sees.
    void Access(unsigned page)
    {
        const unsigned char r = rights[page];
        const bool plain = (r & Mapped) && !(r & (Hosted | Copied));
        readable[page] = plain && (r & Prot::Read);
        writable[page] = plain && (r & Prot::Write) && !GatePage(page);
    }
    const Host *last_host = nullptr;
    unsigned last_host_address = 0;
    // The host bytes MapHost gave for a page, with their first address.
    const Host *HostAt(unsigned address, unsigned &first)
    {
        if (last_host && address >= last_host_address && address - last_host_address < last_host->size)
        {
            first = last_host_address;
            return last_host;
        }
        auto found = hosts.upper_bound(address);
        if (found == hosts.begin()) return nullptr;
        --found;
        if (address - found->first >= found->second.size) return nullptr;
        last_host = &found->second;
        first = last_host_address = found->first;
        return last_host;
    }
    void AddSpan(unsigned first, unsigned end)
    {
        auto next = spans.lower_bound(first);
        if (next != spans.begin())
        {
            auto before = std::prev(next);
            if (before->second == first)
            {
                first = before->first;
                spans.erase(before);
            }
        }
        if (next != spans.end() && next->first == end)
        {
            end = next->second;
            spans.erase(next);
        }
        spans[first] = end;
    }
    void RemoveSpan(unsigned first, unsigned end)
    {
        auto at = spans.upper_bound(first);
        if (at != spans.begin()) --at;
        while (at != spans.end() && at->first < end)
        {
            const unsigned begin = at->first, stop = at->second;
            if (stop <= first) { ++at; continue; }
            at = spans.erase(at);
            if (begin < first) spans[begin] = first;
            if (stop > end) at = spans.emplace(end, stop).first;
        }
    }
    Show Wanted(unsigned page)
    {
        Show show;
        const unsigned char r = rights[page];
        if (!(r & Mapped) || arena.blocked[page]) return show;
        unsigned prot = r & 7;
        if (write_hook && armed[page]) prot &= ~unsigned(Prot::Write);
        const bool gate_page = GatePage(page);
        // Without code in the gates every gate has to trap.
        if (gate_page && !execute_gate_code) prot &= ~unsigned(Prot::Exec);
        show.protect = Native(prot);
        if (r & Hosted)
        {
            unsigned first = 0;
            const Host *host = HostAt(page * Page, first);
            if (!host) return show;
            show.kind = 1;
            show.section = host->section;
            show.offset = host->offset + (uint64_t(page) * Page - first);
        }
        else if (gate_page && execute_gate_code && gate_bytes && page >= gate_first && page - gate_first < gate_pages)
        {
            show.kind = 2;
            show.section = gate_section;
            show.offset = uint64_t(page - gate_first) * Page;
        }
        else
        {
            show.kind = 0;
            show.section = section;
            show.offset = uint64_t(page) * Page;
        }
        return show;
    }
    static bool Follows(const Show &first, const Show &next, uint64_t pages)
    {
        return next.kind == first.kind && next.section == first.section && next.protect == first.protect &&
               next.offset == first.offset + pages * Page;
    }
    bool MapRun(uint64_t begin, uint64_t end, const Show &show)
    {
        // A view cannot be without access from the start.
        const DWORD protect = show.protect == PAGE_NOACCESS ? PAGE_READONLY : show.protect;
        if (!arena.MapView(show.section, show.offset, begin, end, protect))
        {
            fprintf(stderr, "neo98: direct x86: no view at %08llx-%08llx (error %lu)\n", (unsigned long long)begin,
                    (unsigned long long)end, GetLastError());
            return false;
        }
        ++shown;
        bool changed = false;
        if (show.protect == PAGE_NOACCESS)
        {
            DWORD before;
            VirtualProtect(reinterpret_cast<void *>(begin), end - begin, PAGE_NOACCESS, &before);
            changed = true;
        }
        views[begin] = {end, show, protect, changed};
        return true;
    }
    void BuildLayout()
    {
        layout.clear();
        for (const auto &span : spans)
            for (unsigned page = span.first; page < span.second;)
            {
                const Show show = Wanted(page);
                unsigned next = page + 1;
                if (show.kind >= 0)
                    while (next < span.second && Follows(show, Wanted(next), next - page)) ++next;
                if (show.kind >= 0) layout.push_back({uint64_t(page) * Page, uint64_t(next) * Page, show});
                page = next;
            }
        layout_stale = false;
    }
    void Hide()
    {
        for (const auto &view : views) arena.UnmapView(view.first);
        views.clear();
    }
    // This processor's pages at the guest's addresses, in place of those of
    // the processor that ran before. A view of a host block that both show
    // alike stays.
    unsigned Activate()
    {
        if (arena.owner == this) return CpuError::Ok;
        const uint64_t began = Microseconds();
        arena.counting = true;
        if (layout_stale) BuildLayout();
        std::map<uint64_t, View> kept;
        if (DirectCpu *before = arena.owner)
        {
            size_t at = 0;
            for (const auto &view : before->views)
            {
                while (at < layout.size() && layout[at].begin < view.first) ++at;
                const View &v = view.second;
                if (at < layout.size() && layout[at].begin == view.first && layout[at].end == v.end && v.show.kind == 1 &&
                    !v.changed && layout[at].show.kind == 1 && layout[at].show.offset == v.show.offset &&
                    layout[at].show.protect == v.show.protect && arena.compare &&
                    arena.compare(layout[at].show.section, v.show.section))
                    kept[view.first] = {v.end, layout[at].show, v.mapped, false};
                else
                    arena.UnmapView(view.first);
            }
            before->views.clear();
        }
        arena.owner = this;
        views.swap(kept);
        bool okay = true;
        for (const auto &run : layout)
            if (!views.count(run.begin) && !MapRun(run.begin, run.end, run.show)) okay = false;
        arena.counting = false;
        ++arena.cost.switches;
        arena.cost.microseconds += Microseconds() - began;
        return okay ? unsigned(CpuError::Ok) : unsigned(CpuError::Map);
    }
    // The guest's addresses follow a change of the pages from first to
    // last, when this processor owns them.
    bool Apply(unsigned first, unsigned last)
    {
        layout_stale = true;
        if (arena.owner != this) return true;
        // A view that shows other bytes than a page now wants goes, and
        // everything else it showed is shown again.
        for (bool again = true; again;)
        {
            again = false;
            auto at = views.upper_bound(uint64_t(first) * Page);
            if (at != views.begin()) --at;
            for (; at != views.end() && at->first <= uint64_t(last) * Page; ++at)
            {
                const uint64_t begin = at->first, end = at->second.end;
                if (end <= uint64_t(first) * Page) continue;
                bool fits = true;
                const unsigned from = std::max<uint64_t>(first, begin / Page), to = std::min<uint64_t>(last, end / Page - 1);
                for (unsigned page = from; page <= to && fits; ++page)
                {
                    const Show show = Wanted(page);
                    if (show.kind < 0)
                    {
                        // A page of a view that nothing is to be seen at
                        // stays without access. Not in a view of a host
                        // block: the block is forgotten and its handle
                        // closed, and Windows gives the number of a closed
                        // handle to the next one, so that the next block
                        // at the address would pass for the one shown.
                        if (at->second.show.kind == 1) fits = false;
                        continue;
                    }
                    fits = show.kind == at->second.show.kind && show.section == at->second.show.section &&
                           show.offset == at->second.show.offset + (uint64_t(page) * Page - begin) &&
                           !(X86::Access(show.protect) & ~X86::Access(at->second.mapped));
                }
                if (fits) continue;
                arena.UnmapView(begin);
                views.erase(at);
                first = std::min<uint64_t>(first, begin / Page);
                last = std::max<uint64_t>(last, end / Page - 1);
                again = true;
                break;
            }
        }
        auto view = views.upper_bound(uint64_t(first) * Page);
        if (view != views.begin()) --view;
        for (unsigned page = first; page <= last;)
        {
            const uint64_t address = uint64_t(page) * Page;
            while (view != views.end() && view->second.end <= address) ++view;
            const Show show = Wanted(page);
            unsigned next = page + 1;
            if (view != views.end() && view->first <= address)
            {
                const DWORD protect = show.kind < 0 ? PAGE_NOACCESS : show.protect;
                while (next <= last && uint64_t(next) * Page < view->second.end)
                {
                    const Show more = Wanted(next);
                    if ((more.kind < 0 ? PAGE_NOACCESS : more.protect) != protect) break;
                    ++next;
                }
                DWORD before;
                ++arena.cost.protect_calls;
                if (!VirtualProtect(reinterpret_cast<void *>(address), uint64_t(next - page) * Page, protect, &before))
                    return false;
                view->second.changed = true;
            }
            else if (show.kind >= 0)
            {
                const uint64_t limit = view != views.end() ? view->first : AddressBytes;
                while (next <= last && uint64_t(next) * Page < limit && Follows(show, Wanted(next), next - page)) ++next;
                if (!MapRun(address, uint64_t(next) * Page, show)) return false;
                view = views.find(address);
            }
            page = next;
        }
        return true;
    }
    // The gate pages as the guest sees them: a far call to the bridge in
    // place of every HLT, and of the return of a return gate.
    void PrepareGate(unsigned page)
    {
        if (!gate_bytes || page < gate_first || page - gate_first >= gate_pages || !(rights[page] & Mapped) ||
            (rights[page] & (Hosted | Copied)))
            return;
        unsigned char *out = gate_bytes + uint64_t(page - gate_first) * Page;
        const unsigned char *in = bytes + uint64_t(page) * Page;
        unsigned char made[Page];
        memcpy(made, in, Page);
        const uint64_t base = uint64_t(page) * Page, start = std::max<uint64_t>(gate_begin, base),
                       end = std::min<uint64_t>(uint64_t(gate_end) + 1, base + Page);
        for (uint64_t address = start; address + 7 <= end; address += 8)
            if (bytes[address] == 0xf4 ||
                (return_gates && !((address - gate_begin) & 15) && (bytes[address] == 0xc2 || bytes[address] == 0xc3)))
            {
                unsigned char call[] = {0x9a, 0, 0, 0, 0, 0x33, 0};
                const unsigned target = BridgeAddress;
                memcpy(call + 1, &target, 4);
                memcpy(made + (address - base), call, sizeof call);
            }
        if (memcmp(out, made, Page)) memcpy(out, made, Page);
    }
    unsigned RefreshGates(unsigned address, unsigned size)
    {
        if (!gate || !size) return CpuError::Ok;
        const uint64_t end = uint64_t(address) + size;
        for (unsigned page = address / Page; page * uint64_t(Page) < end; ++page)
            if (GatePage(page)) PrepareGate(page);
        return CpuError::Ok;
    }
    // Pages of the processor's own section for a range, zeroed.
    bool Commit(unsigned address, unsigned size)
    {
        const unsigned first = address / Page, end = unsigned((uint64_t(address) + size) / Page);
        for (unsigned page = first; page < end;)
        {
            unsigned next = page + 1;
            const bool used = rights[page] & Used;
            while (next < end && bool(rights[next] & Used) == used) ++next;
            unsigned char *at = bytes + uint64_t(page) * Page;
            const size_t count = size_t(next - page) * Page;
            if (used) memset(at, 0, count);
            else if (!VirtualAlloc(at, count, MEM_COMMIT, PAGE_READWRITE)) return false;
            page = next;
        }
        return true;
    }
    unsigned Map(unsigned address, unsigned size, unsigned prot) override
    {
        const unsigned error = Range(address, size, false);
        if (error || (prot & ~7u) || !ValidRange(address, size)) return error ? error : unsigned(CpuError::Map);
        if (!Commit(address, size)) return CpuError::NoMemory;
        const unsigned first = address / Page, end = unsigned((uint64_t(address) + size) / Page);
        for (unsigned page = first; page < end; ++page)
        {
            rights[page] = (unsigned char)(prot | Mapped | Used);
            Access(page);
        }
        AddSpan(first, end);
        RefreshGates(address, size);
        return Apply(first, end - 1) ? unsigned(CpuError::Ok) : unsigned(CpuError::Map);
    }
    unsigned MapHost(unsigned address, unsigned size, unsigned prot, void *host) override
    {
        if (!host) return CpuError::Argument;
        const unsigned error = Range(address, size, false);
        if (error || (prot & ~7u) || !ValidRange(address, size)) return error ? error : unsigned(CpuError::Map);
        void *block = nullptr;
        uint64_t offset = 0;
        const unsigned first = address / Page, end = unsigned((uint64_t(address) + size) / Page);
        HANDLE own = nullptr;
        if (WindowsSharedMemory::Find(host, size, block, offset))
        {
            if (!DuplicateHandle(GetCurrentProcess(), block, GetCurrentProcess(), &own, 0, FALSE, DUPLICATE_SAME_ACCESS))
                return CpuError::Resource;
        }
        else
        {
            // Bytes of another kind: pages of this processor that carry a
            // copy while the guest runs.
            if (!Commit(address, size)) return CpuError::NoMemory;
            memcpy(bytes + address, host, size);
            ++copies;
        }
        last_host = nullptr;
        hosts[address] = {size, own, offset, static_cast<unsigned char *>(host)};
        for (unsigned page = first; page < end; ++page)
        {
            rights[page] = (unsigned char)(prot | Mapped | (own ? Hosted : Copied | Used) | (rights[page] & Used));
            Access(page);
        }
        AddSpan(first, end);
        return Apply(first, end - 1) ? unsigned(CpuError::Ok) : unsigned(CpuError::Map);
    }
    // The host bytes of a range that is unmapped; what an entry had beside
    // the range stays.
    void ForgetHosts(unsigned address, unsigned size)
    {
        const uint64_t end = uint64_t(address) + size;
        auto at = hosts.upper_bound(address);
        if (at != hosts.begin()) --at;
        last_host = nullptr;
        std::vector<std::pair<unsigned, Host>> cut;
        while (at != hosts.end() && at->first < end)
            if (uint64_t(at->first) + at->second.size <= address) ++at;
            else
            {
                cut.push_back(*at);
                at = hosts.erase(at);
            }
        for (const auto &entry : cut)
        {
            const unsigned begin = entry.first;
            const Host &host = entry.second;
            const uint64_t stop = uint64_t(begin) + host.size;
            auto part = [&](uint64_t from, uint64_t to) {
                HANDLE own = nullptr;
                if (host.section &&
                    !DuplicateHandle(GetCurrentProcess(), host.section, GetCurrentProcess(), &own, 0, FALSE, DUPLICATE_SAME_ACCESS))
                    return;
                hosts[unsigned(from)] = {unsigned(to - from), own, host.offset + (from - begin), host.host + (from - begin)};
                copies += !own;
            };
            if (begin < address) part(begin, address);
            if (stop > end) part(end, stop);
            if (host.section) CloseHandle(host.section);
            else --copies;
        }
    }
    unsigned Unmap(unsigned address, unsigned size) override
    {
        const unsigned error = Range(address, size, true);
        if (error) return error;
        ForgetHosts(address, size);
        const unsigned first = address / Page, end = unsigned((uint64_t(address) + size) / Page);
        for (unsigned page = first; page < end; ++page)
        {
            rights[page] &= Used;
            armed[page] = 0;
            Access(page);
        }
        RemoveSpan(first, end);
        return Apply(first, end - 1) ? unsigned(CpuError::Ok) : unsigned(CpuError::Map);
    }
    unsigned Protect(unsigned address, unsigned size, unsigned prot) override
    {
        const unsigned error = Range(address, size, true);
        if (error || (prot & ~7u)) return error ? error : unsigned(CpuError::Argument);
        const unsigned first = address / Page, end = unsigned((uint64_t(address) + size) / Page);
        for (unsigned page = first; page < end; ++page)
        {
            rights[page] = (unsigned char)((rights[page] & ~7u) | prot);
            Access(page);
        }
        RefreshGates(address, size);
        return Apply(first, end - 1) ? unsigned(CpuError::Ok) : unsigned(CpuError::Map);
    }
    // The registers of a context travel one by one (Get, Set): they are the
    // flat ones any engine has.
    const char *StateRefusal() const override { return nullptr; }
    // ---------------------------------------------------------- saved states
    // Every run of mapped pages with the same rights and the same backing
    // (src/x86_cpu.h); the bridge and a device are not among the spans.
    bool Regions(RegionVisitor visitor, void *context) override
    {
        auto host_at = [&](unsigned page) -> unsigned char * {
            if (!(rights[page] & (Hosted | Copied))) return nullptr;
            unsigned first = 0;
            const Host *host = HostAt(page * Page, first);
            return host ? host->host + (uint64_t(page) * Page - first) : nullptr;
        };
        for (const auto &span : spans)
            for (unsigned page = span.first; page < span.second;)
            {
                unsigned char *host = host_at(page);
                unsigned stop = page + 1;
                while (stop < span.second && (rights[stop] & 7) == (rights[page] & 7) &&
                       host_at(stop) == (host ? host + uint64_t(stop - page) * Page : nullptr))
                    ++stop;
                visitor(context, page * Page, (stop - page) * Page, rights[page] & 7, host);
                page = stop;
            }
        return true;
    }
    unsigned MapDevice(unsigned address, unsigned size, DeviceAccess access, void *context) override
    {
        if (device_access || !access || Range(address, size, false)) return CpuError::Argument;
        device_base = address;
        device_size = size;
        device_access = access;
        device_context = context;
        return CpuError::Ok;
    }
    // The host bytes of a guest address up to the end of its page.
    unsigned char *Bytes(unsigned address)
    {
        if (rights[address / Page] & (Hosted | Copied))
        {
            unsigned first = 0;
            const Host *host = HostAt(address, first);
            return host ? host->host + (address - first) : nullptr;
        }
        return bytes + address;
    }
    unsigned Read(unsigned address, void *out, unsigned size) override
    {
        if (out && WithinDevice(address, size))
        {
            device_access(device_context, address, static_cast<unsigned char *>(out), size, false);
            return CpuError::Ok;
        }
        if (!Has(address, size) || (!out && size)) return CpuError::ReadUnmapped;
        auto *to = static_cast<unsigned char *>(out);
        for (uint64_t at = address, end = uint64_t(address) + size; at < end;)
        {
            const uint64_t stop = std::min<uint64_t>(end, (at / Page + 1) * Page);
            const unsigned char *from = Bytes(unsigned(at));
            if (!from) return CpuError::ReadUnmapped;
            memcpy(to + (at - address), from, stop - at);
            at = stop;
        }
        return CpuError::Ok;
    }
    unsigned Write(unsigned address, const void *in, unsigned size) override
    {
        if (in && WithinDevice(address, size))
        {
            device_access(device_context, address, static_cast<unsigned char *>(const_cast<void *>(in)), size, true);
            return CpuError::Ok;
        }
        if (!Has(address, size) || (!in && size)) return CpuError::WriteUnmapped;
        const auto *from = static_cast<const unsigned char *>(in);
        bool gates = false;
        for (uint64_t at = address, end = uint64_t(address) + size; at < end;)
        {
            const uint64_t stop = std::min<uint64_t>(end, (at / Page + 1) * Page);
            unsigned char *to = Bytes(unsigned(at));
            if (!to) return CpuError::WriteUnmapped;
            memcpy(to, from + (at - address), stop - at);
            gates = gates || GatePage(unsigned(at / Page));
            at = stop;
        }
        if (gates && size) RefreshGates(address & ~(Page - 1), unsigned(((uint64_t(address) + size + Page - 1) & ~uint64_t(Page - 1)) - (address & ~(Page - 1))));
        return CpuError::Ok;
    }
    unsigned InvalidateCode(unsigned, unsigned) override { return CpuError::Ok; }
    unsigned FlushCode() override { return CpuError::Ok; }
    void *HostPointer(unsigned address, unsigned size) override
    {
        if (!Has(address, size)) return nullptr;
        const uint64_t end = uint64_t(address) + size;
        if (rights[address / Page] & (Hosted | Copied))
        {
            unsigned first = 0;
            const Host *host = HostAt(address, first);
            return host && end <= uint64_t(first) + host->size ? host->host + (address - first) : nullptr;
        }
        // A span that crosses host bytes and own pages lies in no one piece.
        for (uint64_t a = address; a < end; a = (a / Page + 1) * Page)
            if (rights[a / Page] & (Hosted | Copied)) return nullptr;
        return bytes + address;
    }
    // Copied host bytes into the guest's pages before it runs, and back.
    void CopyIn()
    {
        if (!copies) return;
        for (const auto &host : hosts)
            if (!host.second.section) memcpy(bytes + host.first, host.second.host, host.second.size);
    }
    void CopyOut()
    {
        if (!copies) return;
        for (const auto &host : hosts)
            if (!host.second.section) memcpy(host.second.host, bytes + host.first, host.second.size);
    }

    // ---------------------------------------------------------------- hooks
    unsigned SetGateHook(unsigned begin, unsigned end, GateHook hook, void *context) override
    {
        if (begin > end) return CpuError::Argument;
        const unsigned old_first = gate_first, old_pages = gate ? gate_pages : 0;
        if (gate_bytes) UnmapViewOfFile(gate_bytes);
        if (gate_section)
        {
            // The views of the pages that were gates go with their section.
            if (arena.owner == this) Hide();
            CloseHandle(gate_section);
        }
        gate_bytes = nullptr;
        gate_section = nullptr;
        gate_begin = begin;
        gate_end = end;
        gate = hook;
        gate_context = context;
        gate_first = begin / Page;
        gate_pages = end / Page - gate_first + 1;
        gate_section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE | SEC_COMMIT, 0,
                                          gate_pages * Page, nullptr);
        if (gate_section)
            gate_bytes = static_cast<unsigned char *>(MapViewOfFile(gate_section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
        if (!gate_bytes) return CpuError::NoMemory;
        for (unsigned page = gate_first; page - gate_first < gate_pages; ++page) Access(page);
        for (unsigned page = old_first; page - old_first < old_pages; ++page) Access(page);
        RefreshGates(gate_first * Page, gate_pages * Page);
        layout_stale = true;
        if (arena.owner == this)
        {
            // Everything anew: pages left and joined the gates.
            Hide();
            arena.owner = nullptr;
        }
        return CpuError::Ok;
    }
    unsigned SetGateCodeExecution(bool enabled) override
    {
        execute_gate_code = enabled;
        if (!gate) return CpuError::Ok;
        RefreshGates(gate_first * Page, gate_pages * Page);
        return Apply(gate_first, gate_first + gate_pages - 1) ? unsigned(CpuError::Ok) : unsigned(CpuError::Map);
    }
    unsigned SetReturnGateExecution(bool enabled) override
    {
        return_gates = enabled;
        return SetGateCodeExecution(enabled);
    }
    unsigned SetFaultHook(FaultHook hook, void *context) override
    {
        fault = hook;
        fault_context = context;
        return CpuError::Ok;
    }
    unsigned SetInterruptHook(InterruptHook hook, void *context) override
    {
        interrupt = hook;
        interrupt_context = context;
        return CpuError::Ok;
    }
    unsigned SetPortHooks(PortInputHook in, PortOutputHook out, void *context) override
    {
        port_in = in;
        port_out = out;
        port_context = context;
        return CpuError::Ok;
    }
    unsigned SetBudgetHook(BudgetHook hook, void *context, bool &counted) override
    {
        budget = hook;
        budget_context = context;
        counted = false;
        return CpuError::Ok;
    }
    unsigned SetTimeSliceHook(BudgetHook hook, void *context) override
    {
        time_slice = hook;
        time_context = context;
        return CpuError::Ok;
    }
    unsigned WatchWrites(WriteHook hook, void *context) override
    {
        write_hook = hook;
        write_context = context;
        return CpuError::Ok;
    }
    void UnwatchWrites() override
    {
        if (!write_hook) return;
        write_hook = nullptr;
        for (const auto &span : std::map<unsigned, unsigned>(spans))
            for (unsigned page = span.first; page < span.second; ++page)
                if (armed[page])
                {
                    armed[page] = 0;
                    Apply(page, page);
                }
    }
    void RearmWrites(unsigned address, unsigned size) override
    {
        if (!write_hook || !size) return;
        for (uint64_t page = address / Page; page <= (uint64_t(address) + size - 1) / Page; ++page)
            if (!armed[page])
            {
                armed[page] = 1;
                if ((rights[page] & Mapped) && (rights[page] & Prot::Write)) Apply(unsigned(page), unsigned(page));
            }
    }
    // The first write of the guest to an armed page: report it and give the
    // page its write access back.
    bool WatchedWrite(unsigned address)
    {
        const unsigned page = address / Page;
        if (!write_hook || !armed[page] || !(rights[page] & Mapped) || !(rights[page] & Prot::Write)) return false;
        armed[page] = 0;
        if (!Apply(page, page)) return false;
        write_hook(*this, page * Page, Page, write_context);
        return true;
    }
    unsigned AddTrace(TraceKind kind, unsigned begin, unsigned end, TraceHook hook, void *context) override
    {
        if (kind != TraceKind::Instruction || begin != end || !hook || traces.size() == 4) return CpuError::Hook;
        traces.push_back({begin, hook, context});
        return CpuError::Ok;
    }
    bool LateTick() override { return arena.late_tick.exchange(false, std::memory_order_relaxed); }
    bool SwitchCosts(SwitchCost &out) const override
    {
        out = arena.cost;
        return true;
    }
    void Stop() override
    {
        if (frame) frame->stopped = true;
    }
    void RequestStop() override
    {
        requested.store(true);
        if (arena.running.load() == this && arena.live.load()) arena.Kick();
    }
    void Budget(int) override {}
    void *DetachFrame() override;
    void AttachFrame(void *opaque) override;

    // ------------------------------------------------------------ execution
    // IN and OUT with the port in DX or in the instruction.
    bool PortInstruction()
    {
        unsigned char op[3] = {};
        if (Read(unsigned(state.ip), op, 3)) return false;
        const unsigned prefix = op[0] == 0x66;
        const unsigned char *code = op + prefix;
        if (code[0] < 0xe4 || code[0] > 0xef || (code[0] >= 0xe8 && code[0] <= 0xeb)) return false;
        const bool output = code[0] & 2, immediate = code[0] < 0xe8;
        const unsigned size = (code[0] & 1) ? (prefix ? 2 : 4) : 1, mask = size == 1 ? 255 : size == 2 ? 65535 : ~0u;
        const unsigned port = immediate ? code[1] : unsigned(state.gpr[Reg::Edx]) & 0xffff;
        if (output && port_out) port_out(*this, port, size, unsigned(state.gpr[Reg::Eax]) & mask, port_context);
        else if (!output && port_in)
            state.gpr[Reg::Eax] = (unsigned(state.gpr[Reg::Eax]) & ~mask) | (port_in(*this, port, size, port_context) & mask);
        else return false;
        state.ip = unsigned(state.ip + (immediate ? 2 : 1) + prefix);
        return true;
    }
    // A selector of the guest's tables on its way into a segment register:
    // Windows has no such selector, so the load faults. Every data segment
    // here is flat, and FS gets its base at the next entry.
    bool SegmentInstruction()
    {
        unsigned char op[3] = {};
        if (Read(unsigned(state.ip), op, 3)) return false;
        const unsigned prefix = op[0] == 0x66;
        const unsigned char *code = op + prefix;
        unsigned esp = unsigned(state.gpr[Reg::Esp]), value = 0;
        if (code[0] == 0x8e && (code[1] & 0xc0) == 0xc0)
        {
            const unsigned segment = (code[1] >> 3) & 7;
            if (segment > 5 || segment == 1) return false;
            state.regs[Reg::Es + segment] = unsigned(state.gpr[code[1] & 7]) & 0xffff;
            state.ip = unsigned(state.ip + 2 + prefix);
            return true;
        }
        int segment = code[0] == 0x07 ? Reg::Es : code[0] == 0x17 ? Reg::Ss : code[0] == 0x1f ? Reg::Ds : -1;
        unsigned length = 1;
        if (code[0] == 0x0f && (code[1] == 0xa1 || code[1] == 0xa9))
        {
            segment = code[1] == 0xa1 ? Reg::Fs : Reg::Gs;
            length = 2;
        }
        if (segment < 0 || Read(esp, &value, 4)) return false;
        state.regs[segment] = value & 0xffff;
        state.gpr[Reg::Esp] = unsigned(esp + (prefix ? 2 : 4));
        state.ip = unsigned(state.ip + length + prefix);
        return true;
    }
    // Windows delivers every exception of the guest on the guest's stack
    // and needs about 4 KiB there. A page with the write watch armed counts
    // as written: the exception frame would be the first write.
    bool StackSafe(unsigned esp)
    {
        for (unsigned back : {1u, 0x1000u, 0x2000u})
        {
            const unsigned page = unsigned(esp - back) / Page;
            if (arena.blocked[page] || (rights[page] & (Mapped | Prot::Write)) != (Mapped | Prot::Write)) return false;
            if (write_hook && armed[page] && !WatchedWrite(page * Page)) return false;
        }
        return true;
    }
    unsigned Run(unsigned begin, unsigned until, unsigned instructions) override;
};

// The runs that are open on the host stack, the innermost first.
struct DirectRunRecord
{
    DirectRunRecord *previous;
    DirectCpu *cpu;
    void *saved_frame = nullptr;
};
void *DirectCpu::DetachFrame()
{
    auto *saved = open_runs_list;
    if (!saved)
    {
        frame = nullptr;
        return nullptr;
    }
    open_runs_list = nullptr;
    // Yielding a fiber suspends the whole native call stack: the frames of
    // its runs go with it, and the processors are idle for the next fiber.
    for (auto *run = saved; run; run = run->previous)
    {
        run->saved_frame = run->cpu->frame;
        run->cpu->frame = nullptr;
    }
    return saved;
}
void DirectCpu::AttachFrame(void *opaque)
{
    auto *saved = static_cast<DirectRunRecord *>(opaque);
    if (!saved)
    {
        frame = nullptr;
        return;
    }
    for (auto *run = saved; run; run = run->previous)
        if (run->saved_frame) run->cpu->frame = static_cast<Frame *>(run->saved_frame);
    open_runs_list = saved;
}
unsigned DirectCpu::Run(unsigned begin, unsigned until, unsigned instructions)
{
    if (arena.thread_id != GetCurrentThreadId())
    {
        EnterCriticalSection(&arena.kick_lock);
        if (arena.thread) CloseHandle(arena.thread);
        arena.thread = nullptr;
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &arena.thread, 0, FALSE,
                        DUPLICATE_SAME_ACCESS);
        arena.thread_id = GetCurrentThreadId();
        LeaveCriticalSection(&arena.kick_lock);
    }
    DirectRunRecord record{open_runs_list, this};
    open_runs_list = &record;
    ++arena.open_runs;
    Frame local{frame};
    frame = &local;
    struct Scope
    {
        DirectCpu &cpu;
        DirectRunRecord &record;
        Frame *previous;
        ~Scope()
        {
            cpu.frame = previous;
            open_runs_list = record.previous;
            --arena.open_runs;
        }
    } scope{*this, record, local.previous};
    requested = false;
    state.ip = begin;
    unsigned count = 0;
    bool service_gate = InGate(unsigned(state.ip));
    unsigned char until_opcode = 0;
    const bool checked_until = until && Has(until, 1) &&
                               (!InGate(until) || (execute_gate_code && (Read(until, &until_opcode, 1) || until_opcode != 0xf4)));
    const bool step = instructions || budget || checked_until || !traces.empty();
    while (!local.stopped && !requested)
    {
        const unsigned ip = unsigned(state.ip);
        if ((until && ip == until) || (instructions && count >= instructions)) return CpuError::Ok;
        if (InGate(ip) && (!execute_gate_code || service_gate))
        {
            service_gate = false;
            if (time_slice)
            {
                time_slice(*this, ip, time_context);
                if (local.stopped || requested) break;
            }
            gate(*this, ip, gate_context);
            if (local.stopped || requested) break;
            if (unsigned(state.ip) != ip) continue;
            unsigned char code[5];
            if (return_gates && !Read(ip, code, 3) && (code[0] == 0xc2 || code[0] == 0xc3))
            {
                unsigned target;
                const unsigned sp = unsigned(state.gpr[Reg::Esp]);
                if (Read(sp, &target, 4)) return CpuError::ReadUnmapped;
                state.gpr[Reg::Esp] = unsigned(sp + 4 + (code[0] == 0xc2 ? code[1] | (unsigned(code[2]) << 8) : 0));
                state.ip = target;
                ++count;
                continue;
            }
            if (!Read(ip, code, 5) && code[0] == 0xe9)
            {
                unsigned displacement = 0;
                memcpy(&displacement, code + 1, 4);
                state.ip = unsigned(ip + 5 + displacement);
                ++count;
                continue;
            }
        }
        if (budget)
        {
            budget(*this, ip, budget_context);
            if (local.stopped || requested) break;
        }
        for (const auto &trace : traces)
            if (trace.address == ip) trace.hook(*this, ip, 0, trace.context);
        if (local.stopped || requested) break;
        if (state.regs[Reg::Cs] & 4) return CpuError::Exception; // 16-bit code is the pair's
        if (const unsigned error = Activate()) return error;
        DirectFrame bridge;
        memcpy(bridge.gpr, state.gpr, sizeof bridge.gpr);
        bridge.ip = ip;
        const unsigned guest_flags = state.regs[Reg::Eflags];
        // The flags a program may change, and interrupts enabled.
        bridge.flags = (guest_flags & 0x00240dd5) | 0x202;
        bridge.gate = reinterpret_cast<uint64_t>(&neo98_windirect_gate);
        bridge.guest_fs = Base(state.regs[Reg::Fs]);
        // DS and ES hold the flat data selector of Windows, or its code
        // selector where the guest put its own code selector there: the
        // scanner of AntiVir reads the memory of DOS through DS = CS, and
        // the context of an exception has to say so.
        const unsigned guest_cs = state.regs[Reg::Cs];
        bridge.guest_ds = guest_cs && state.regs[Reg::Ds] == guest_cs ? 0x23 : 0x2b;
        bridge.guest_es = guest_cs && state.regs[Reg::Es] == guest_cs ? 0x23 : 0x2b;
        bridge.event = 0;
        bridge.code = bridge.info0 = bridge.info1 = 0;
        memcpy(bridge.guest_fp, &state.fp, sizeof state.fp);
        // A guest whose stack pointer names no stack (the two instructions
        // that ask CPUID before a process has one) runs on a stack of the
        // engine: an exception there, the single step of a counted run
        // among them, would end the host. What it leaves in ESP counts
        // from the guest's own value.
        const unsigned guest_esp = unsigned(state.gpr[Reg::Esp]);
        const bool scratch = !StackSafe(guest_esp);
        if (scratch) bridge.gpr[Reg::Esp] = ScratchTop;
        const bool gate_step = InGate(ip) && !execute_gate_code;
        if (step || gate_step) bridge.flags |= 0x100;
        DWORD before;
        if (gate_step && !VirtualProtect(reinterpret_cast<void *>(uintptr_t(ip & ~(Page - 1))), Page,
                                         Native(rights[ip / Page] & 7), &before))
            return CpuError::Map;
        // Before the entry, for an entry the host does not come back from.
        static const bool trace_enter = getenv("NEO98_TRACE_DIRECT_ENTER") != nullptr;
        if (trace_enter)
            fprintf(stderr, "DIRECT entering ip=%08x esp=%08x flags=%llx step=%d until=%08x instructions=%u budget=%d fs=%llx\n", ip,
                    unsigned(state.gpr[Reg::Esp]), (unsigned long long)bridge.flags, step, until, instructions, budget != nullptr,
                    (unsigned long long)bridge.guest_fs);
        CopyIn();
        ++entries;
        arena.entries.fetch_add(1, std::memory_order_relaxed);
        arena.running.store(this, std::memory_order_relaxed);
        arena.live.store(&bridge, std::memory_order_release);
        neo98_windirect_enter(&bridge);
        arena.live.store(nullptr, std::memory_order_release);
        arena.running.store(nullptr, std::memory_order_relaxed);
        if (gate_step && !Apply(ip / Page, ip / Page)) return CpuError::Map;
        CopyOut();
        // The upper halves are not the guest's, and nothing says they are zero.
        for (unsigned i = 0; i < 8; ++i) state.gpr[i] = uint32_t(bridge.gpr[i]);
        state.ip = uint32_t(bridge.ip);
        if (!(guest_flags & 0x100)) bridge.flags &= ~0x100ull;
        state.regs[Reg::Eflags] = unsigned(bridge.flags);
        memcpy(&state.fp, bridge.guest_fp, sizeof state.fp);
        for (const auto &segment : {std::pair<int, uint64_t>{Reg::Ds, bridge.guest_ds}, {Reg::Es, bridge.guest_es}})
            if (uint16_t(segment.second) == 0x23) state.regs[segment.first] = guest_cs;
            else if (uint16_t(segment.second) == 0x2b && guest_cs && state.regs[segment.first] == guest_cs)
                state.regs[segment.first] = state.regs[Reg::Ss];
        if (bridge.event == EventGate)
        {
            // The far call of the gate left its return address and the code
            // segment on the stack.
            unsigned saved[2];
            const unsigned sp = unsigned(state.gpr[Reg::Esp]);
            if (scratch && sp >= ScratchBase && sp - ScratchBase <= 0x10000 - sizeof saved)
                memcpy(saved, reinterpret_cast<const void *>(uintptr_t(sp)), sizeof saved);
            else if (Read(sp, saved, sizeof saved)) return CpuError::Exception;
            state.gpr[Reg::Esp] = unsigned(sp + 8);
            state.ip = unsigned(saved[0] - 7);
        }
        if (scratch) state.gpr[Reg::Esp] = unsigned(state.gpr[Reg::Esp] - ScratchTop + guest_esp);
        if (until && unsigned(state.ip) == until) return CpuError::Ok;
        static const char *const trace = getenv("NEO98_TRACE_DIRECT");
        static const uint64_t trace_from = trace ? strtoull(trace, nullptr, 0) : 0;
        if (trace && arena.entries.load(std::memory_order_relaxed) - trace_from < 300)
            fprintf(stderr, "DIRECT enter=%08x next=%08x event=%llu code=%08llx info=%llx,%llx esp=%08x fs=%08llx\n", ip,
                    unsigned(state.ip), (unsigned long long)bridge.event, (unsigned long long)bridge.code,
                    (unsigned long long)bridge.info0, (unsigned long long)bridge.info1, unsigned(state.gpr[Reg::Esp]),
                    (unsigned long long)bridge.guest_fs);
        if (bridge.event == EventGate)
        {
            ++gates;
            service_gate = true;
            continue;
        }
        if (bridge.event == EventKick)
        {
            ++kicks;
            if (requested) break;
            if (time_slice) time_slice(*this, unsigned(state.ip), time_context);
            continue;
        }
        if (bridge.event != EventException) return CpuError::Exception;
        ++faults;
        if (requested) break;
        const unsigned next = unsigned(state.ip);
        const DWORD code = DWORD(bridge.code);
        // Windows names the single step and the breakpoint of 32-bit code
        // differently (STATUS_WX86_SINGLE_STEP, STATUS_WX86_BREAKPOINT).
        if (code == EXCEPTION_SINGLE_STEP || code == 0x4000001e)
        {
            ++count;
            unsigned char opcode = 0;
            service_gate = InGate(next) && (!execute_gate_code || (!Read(next, &opcode, 1) && opcode == 0xf4));
            continue;
        }
        if (code == EXCEPTION_BREAKPOINT || code == 0x4000001f)
        {
            if (!interrupt) return CpuError::Exception;
            // Windows reports the address of the INT3 itself.
            unsigned char opcode = 0;
            if (!Read(next, &opcode, 1) && opcode == 0xcc) state.ip = unsigned(next + 1);
            interrupt(*this, 3, interrupt_context);
            continue;
        }
        if (code == EXCEPTION_ILLEGAL_INSTRUCTION)
        {
            // INT 2Eh, by which the NTDLL of Windows 98 calls its system,
            // is the old system call of Windows NT; 64-bit Windows answers
            // it from 32-bit code of a 64-bit process with this exception.
            unsigned char op[2] = {};
            if (interrupt && !Read(next, op, 2) && op[0] == 0xcd)
            {
                state.ip = unsigned(next + 2);
                interrupt(*this, op[1], interrupt_context);
                continue;
            }
            return CpuError::InvalidInstruction;
        }
        if (code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_INT_OVERFLOW ||
            (code >= EXCEPTION_FLT_DENORMAL_OPERAND && code <= EXCEPTION_FLT_UNDERFLOW) || code == 0xc00002b4 ||
            code == 0xc00002b5)
        {
            if (!interrupt) return CpuError::Exception;
            interrupt(*this, 0, interrupt_context);
            continue;
        }
        const bool page_fault = code == EXCEPTION_ACCESS_VIOLATION && bridge.info1 < AddressBytes;
        if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_PRIV_INSTRUCTION) return CpuError::Exception;
        unsigned char gate_opcode = 0;
        if (InGate(next) && (!execute_gate_code || (!Read(next, &gate_opcode, 1) && gate_opcode == 0xf4)))
        {
            service_gate = true;
            continue;
        }
        if (!page_fault)
        {
            if (SegmentInstruction() || PortInstruction()) continue;
            unsigned char op[2] = {};
            const bool fetched = !Read(next, op, 2);
            // CLI and STI of a protected-mode application go on.
            if (fetched && (op[0] == 0xfa || op[0] == 0xfb))
            {
                state.ip = unsigned(next + 1);
                continue;
            }
            if (interrupt && fetched && op[0] == 0xcd)
            {
                state.ip = unsigned(next + 2);
                interrupt(*this, op[1], interrupt_context);
                continue;
            }
            if (interrupt)
            {
                interrupt(*this, 13, interrupt_context);
                continue;
            }
            return CpuError::Exception;
        }
        const unsigned address = unsigned(bridge.info1);
        if (InDevice(address)) return CpuError::Device;
        const bool fetch = bridge.info0 == 8, write = bridge.info0 == 1, mapped = rights[address / Page] & Mapped;
        if (write && mapped && WatchedWrite(address)) continue;
        const unsigned kind = fetch   ? (mapped ? CpuFault::FetchProtected : CpuFault::FetchUnmapped)
                              : write ? (mapped ? CpuFault::WriteProtected : CpuFault::WriteUnmapped)
                                      : (mapped ? CpuFault::ReadProtected : CpuFault::ReadUnmapped);
        if (fault && fault(*this, kind, address, 1, fault_context)) continue;
        return fetch   ? (mapped ? CpuError::FetchProtected : CpuError::FetchUnmapped)
               : write ? (mapped ? CpuError::WriteProtected : CpuError::WriteUnmapped)
                       : (mapped ? CpuError::ReadProtected : CpuError::ReadUnmapped);
    }
    return CpuError::Ok;
}

// The time slices: a tick every two milliseconds takes the guest thread out
// of guest code, where the run loop asks the time slice hook. It also
// carries a stop another thread asked for while no tick was due.
DWORD WINAPI DirectArena::Watchdog(void *)
{
    uint64_t seen = 0;
    unsigned idle = 0;
    for (;;)
    {
        // A host that has run no guest for a while is looked at less often.
        Sleep(idle > 50 ? 20 : 2);
        const uint64_t now = arena.entries.load(std::memory_order_relaxed);
        DirectFrame *frame = arena.live.load(std::memory_order_acquire);
        if (now == seen && !frame)
        {
            if (idle <= 50) ++idle;
            if (arena.open_runs.load(std::memory_order_relaxed)) arena.late_tick.store(true, std::memory_order_relaxed);
            continue;
        }
        idle = 0;
        seen = now;
        DirectCpu *cpu = arena.running.load(std::memory_order_relaxed);
        if (!frame || !cpu)
        {
            if (arena.open_runs.load(std::memory_order_relaxed)) arena.late_tick.store(true, std::memory_order_relaxed);
            continue;
        }
        arena.Kick();
    }
    return 0;
}

unsigned MakeDirect(Cpu *&out)
{
    auto *cpu = new (std::nothrow) DirectCpu;
    if (!cpu) return CpuError::NoMemory;
    const unsigned error = cpu->Open();
    if (error)
    {
        delete cpu;
        return error;
    }
    out = cpu;
    return CpuError::Ok;
}
// The reservation comes first of all: what loads into the host later (the
// libraries of a display driver) then finds the guest's addresses taken.
struct Register
{
    Register()
    {
        const char *wanted = getenv("NEO98_CPU");
        // native+hv: with the engine in the hypervisor for 16-bit code
        // (hv_cpu.cpp) in the place of Unicorn. auto, which is also what
        // no value means: that where Windows has the hypervisor, and no
        // engine of this file where not.
        if (!wanted || !*wanted) wanted = "auto";
        if (strcmp(wanted, "native") && strcmp(wanted, "native+hv") && (strcmp(wanted, "auto") || !WindowsHypervisorUsable()))
            return;
        arena.Reserve();
        RegisterCpuBackend(CpuBackend::Native, MakeDirect, true);
    }
} registration;
} // namespace
} // namespace X86
