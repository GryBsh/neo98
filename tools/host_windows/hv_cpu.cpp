// SPDX-License-Identifier: GPL-2.0-or-later
// Guest code in a virtual machine of the Windows Hypervisor Platform, behind
// X86::Cpu. Chosen with NEO98_CPU=hv for all code, or with
// NEO98_CPU=native+hv for the code the direct engine cannot run (16-bit
// code, the DOS module, the TrueType machine); NEO98_CPU=auto, which is
// also what no value means, is native+hv where Windows has the hypervisor
// and Unicorn where not. The Windows feature "Windows Hypervisor Platform" has
// to be on.
//
// Windows lets one partition of a process map memory, so the host has one
// partition with one virtual processor, and every processor of the runtime
// is a slot of it: 4 GiB of the partition's guest physical addresses, at
// (slot + 1) * 4 GiB, which the partition maps page run by page run onto
// the processor's host memory (WHvMapGpaRange). The virtual processor runs
// in 32-bit protected mode with paging, and each slot has page tables that
// never change: they put the whole linear address space onto the slot's
// 4 GiB in 2 MiB pages. What a page may be used for is the partition's
// mapping alone. The guest's descriptor tables lie in its memory and the
// virtual processor uses them itself: 16-bit segments, FS and the privilege
// levels are the guest's own, which the direct engine beside this one
// (direct_cpu.cpp) cannot give.
//
// The virtual processor has no interrupt table. Whatever would go through
// one leaves the guest instead: every exception is an exit (the exception
// exit bitmap), INT n is the general protection fault of an empty table,
// and memory the partition does not map, or not for the access, is a memory
// exit. A gate is the HLT at its entry, an exit of its own in ring 0 and a
// general protection fault in ring 3; a gate page that holds anything else
// while the runtime wants every gate served (no SetGateCodeExecution) is a
// page the guest may not execute.
//
// An exit by HLT or exception and the way back cost about 3.7 microseconds,
// eight times a gate of the direct engine; a memory exit costs 15. In
// exchange nothing of the guest lies in the host's address space, a fault
// needs no stack of the guest, and an access to device memory is emulated
// by Windows (WinHvEmulation).
#ifndef _WIN32
#error "hv_cpu.cpp belongs to the Windows host"
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhvplatform.h>
#include <winhvemulation.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <new>
#include <vector>
#include "../../src/x86_cpu.h"

namespace X86
{
bool WindowsHypervisorUsable();
namespace
{
constexpr unsigned Page = 4096, Pages = 1u << 20;
constexpr uint64_t AddressBytes = 1ull << 32;
// Bits of a page beside its rights.
constexpr unsigned char Mapped = 8, Hosted = 16, Copied = 32;

// The two libraries of the platform, loaded when the engine is asked for:
// a host that never is does not need them.
#define HV_PLATFORM(X)                                                                                                 \
    X(WHvGetCapability) X(WHvCreatePartition) X(WHvSetupPartition) X(WHvDeletePartition) X(WHvSetPartitionProperty)   \
    X(WHvCreateVirtualProcessor) X(WHvDeleteVirtualProcessor) X(WHvMapGpaRange) X(WHvUnmapGpaRange)                   \
    X(WHvRunVirtualProcessor) X(WHvCancelRunVirtualProcessor) X(WHvGetVirtualProcessorRegisters)                      \
    X(WHvSetVirtualProcessorRegisters) X(WHvTranslateGva)
#define HV_EMULATION(X) X(WHvEmulatorCreateEmulator) X(WHvEmulatorDestroyEmulator) X(WHvEmulatorTryMmioEmulation)
struct Api
{
#define X(name) decltype(&::name) name = nullptr;
    HV_PLATFORM(X)
    HV_EMULATION(X)
#undef X
    bool tried = false, usable = false;
    const char *failure = "not tried";
    uint64_t exceptions = 0;
    bool Load()
    {
        if (tried) return usable;
        tried = true;
        // For tests: as on a PC where the feature is off.
        if (const char *given = getenv("NEO98_HYPERVISOR"); given && *given == '0')
        {
            failure = "NEO98_HYPERVISOR=0 turns it off";
            return false;
        }
        const HMODULE platform = LoadLibraryW(L"WinHvPlatform.dll"), emulation = LoadLibraryW(L"WinHvEmulation.dll");
        if (!platform || !emulation)
        {
            failure = "WinHvPlatform.dll or WinHvEmulation.dll is not on this Windows";
            return false;
        }
#define X(name)                                                                                                        \
    name = reinterpret_cast<decltype(name)>(reinterpret_cast<void *>(GetProcAddress(platform, #name)));              \
    if (!name) { failure = "WinHvPlatform.dll lacks " #name; return false; }
        HV_PLATFORM(X)
#undef X
#define X(name)                                                                                                        \
    name = reinterpret_cast<decltype(name)>(reinterpret_cast<void *>(GetProcAddress(emulation, #name)));             \
    if (!name) { failure = "WinHvEmulation.dll lacks " #name; return false; }
        HV_EMULATION(X)
#undef X
        WHV_CAPABILITY capability;
        UINT32 written = 0;
        memset(&capability, 0, sizeof capability);
        if (FAILED(WHvGetCapability(WHvCapabilityCodeHypervisorPresent, &capability, sizeof capability, &written)) ||
            !capability.HypervisorPresent)
        {
            failure = "the Windows feature \"Windows Hypervisor Platform\" is not turned on";
            return false;
        }
        memset(&capability, 0, sizeof capability);
        if (FAILED(WHvGetCapability(WHvCapabilityCodeExtendedVmExits, &capability, sizeof capability, &written)) ||
            !capability.ExtendedVmExits.ExceptionExit || !capability.ExtendedVmExits.X64CpuidExit)
        {
            failure = "the hypervisor does not hand out the exceptions of a guest";
            return false;
        }
        memset(&capability, 0, sizeof capability);
        if (FAILED(WHvGetCapability(WHvCapabilityCodeExceptionExitBitmap, &capability, sizeof capability, &written)))
        {
            failure = "the hypervisor does not say which exceptions it hands out";
            return false;
        }
        // Not the machine check, which is the host's.
        exceptions = capability.ExceptionExitBitmap & ~(1ull << 18);
        const uint64_t needed = (1u << 0) | (1u << 1) | (1u << 3) | (1u << 6) | (1u << 12) | (1u << 13);
        if ((exceptions & needed) != needed)
        {
            failure = "the hypervisor hands out too few of the exceptions of a guest";
            return false;
        }
        usable = true;
        return true;
    }
} api;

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

// The partition, its virtual processor and the slots of the processors.
constexpr unsigned SlotLimit = 4096, TableBytes = 5 * Page;
struct Plant
{
    WHV_PARTITION_HANDLE partition = nullptr;
    WHV_EMULATOR_HANDLE emulator = nullptr;
    SRWLOCK lock = SRWLOCK_INIT;
    bool tried = false, usable = false, watchdog = false;
    uint64_t *tables = nullptr;
    std::vector<unsigned> free_slots;
    std::vector<bool> tabled;
    unsigned next_slot = 0;
    unsigned mxcsr_mask = 0xffff;
    static uint64_t Base(unsigned slot) { return (uint64_t(slot) + 1) << 32; }
    static uint64_t TableGpa(unsigned slot) { return Page + uint64_t(slot) * TableBytes; }
    bool Open()
    {
        if (tried) return usable;
        tried = true;
        if (FAILED(api.WHvCreatePartition(&partition)))
        {
            partition = nullptr;
            return false;
        }
        UINT32 count = 1;
        WHV_EXTENDED_VM_EXITS exits;
        memset(&exits, 0, sizeof exits);
        exits.ExceptionExit = 1;
        // CPUID leaves the guest too: the hypervisor would run it itself,
        // and after it a single step that goes through the interrupt table.
        exits.X64CpuidExit = 1;
        UINT64 bitmap = api.exceptions;
        if (FAILED(api.WHvSetPartitionProperty(partition, WHvPartitionPropertyCodeProcessorCount, &count, sizeof count)) ||
            FAILED(api.WHvSetPartitionProperty(partition, WHvPartitionPropertyCodeExtendedVmExits, &exits, sizeof exits)) ||
            FAILED(api.WHvSetPartitionProperty(partition, WHvPartitionPropertyCodeExceptionExitBitmap, &bitmap, sizeof bitmap)) ||
            FAILED(api.WHvSetupPartition(partition)) || FAILED(api.WHvCreateVirtualProcessor(partition, 0, 0)))
            return false;
        tables = static_cast<uint64_t *>(VirtualAlloc(nullptr, size_t(SlotLimit) * TableBytes, MEM_RESERVE, PAGE_NOACCESS));
        if (!tables) return false;
        tabled.assign(SlotLimit, false);
        // The mask of MXCSR this processor has.
        WHV_REGISTER_NAME name = WHvX64RegisterXmmControlStatus;
        WHV_REGISTER_VALUE value;
        memset(&value, 0, sizeof value);
        if (SUCCEEDED(api.WHvGetVirtualProcessorRegisters(partition, 0, &name, 1, &value)) &&
            value.XmmControlStatus.XmmStatusControlMask)
            mxcsr_mask = value.XmmControlStatus.XmmStatusControlMask;
        usable = true;
        return true;
    }
    // A slot with its page tables: a table of four directory pointers and
    // four directories of 2 MiB pages, accessed and written already so that
    // the processor has nothing to note in them.
    bool Take(unsigned &slot)
    {
        if (!free_slots.empty())
        {
            slot = free_slots.back();
            free_slots.pop_back();
            return true;
        }
        if (next_slot == SlotLimit) return false;
        slot = next_slot;
        uint64_t *const table = tables + size_t(slot) * (TableBytes / 8);
        if (!VirtualAlloc(table, TableBytes, MEM_COMMIT, PAGE_READWRITE)) return false;
        const uint64_t gpa = TableGpa(slot);
        for (unsigned i = 0; i < 4; ++i) table[i] = (gpa + uint64_t(i + 1) * Page) | 1;
        for (unsigned i = 0; i < 2048; ++i) table[512 + i] = (Base(slot) + (uint64_t(i) << 21)) | 0xe7;
        if (FAILED(api.WHvMapGpaRange(partition, table, gpa, TableBytes,
                                      WHV_MAP_GPA_RANGE_FLAGS(WHvMapGpaRangeFlagRead | WHvMapGpaRangeFlagWrite))))
            return false;
        ++next_slot;
        return true;
    }
} plant;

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

struct HvContext
{
    uint64_t gpr[8] = {};
    uint64_t ip = 0;
    // EFLAGS, the selectors, CR0 and the debug registers; the x87 words are
    // in fp.
    unsigned regs[Reg::Fp0] = {};
    // What the processor keeps of a segment beside its selector, in the
    // order of Reg::Es to Reg::Gs.
    WHV_X64_SEGMENT_REGISTER segment[6] = {};
    FxState fp = {};
    DescriptorTable gdtr, ldtr;
};

class HvCpu;
// What all processors share: the one that runs its guest now, for the
// thread of the time slices, and the one whose registers the virtual
// processor holds.
std::atomic<HvCpu *> hv_live{nullptr};
HvCpu *hv_owner = nullptr;
std::atomic<unsigned> hv_open_runs{0};
std::atomic<bool> hv_late_tick{false};
std::atomic<uint64_t> hv_entries{0};
DWORD WINAPI Watchdog(void *);
struct HvRunRecord;
HvRunRecord *open_runs_list = nullptr;

const WHV_REGISTER_NAME CoreNames[16] = {
    WHvX64RegisterRax, WHvX64RegisterRcx, WHvX64RegisterRdx, WHvX64RegisterRbx, WHvX64RegisterRsp, WHvX64RegisterRbp,
    WHvX64RegisterRsi, WHvX64RegisterRdi, WHvX64RegisterRip, WHvX64RegisterRflags, WHvX64RegisterEs, WHvX64RegisterCs,
    WHvX64RegisterSs,  WHvX64RegisterDs,  WHvX64RegisterFs,  WHvX64RegisterGs};

class HvCpu final : public Cpu
{
  public:
    HvContext state;
    // The slot of the partition, and where its 4 GiB begin there.
    unsigned slot = ~0u;
    uint64_t base = 0;
    unsigned char *bytes = nullptr;
    // rights: the guest's rights and the bits above. shown: the flags the
    // partition maps the page with, zero where it maps nothing.
    PageBytes rights, readable, writable, armed, shown;
    // Runs of mapped pages: first page to the page after the last.
    std::map<unsigned, unsigned> spans;
    struct Host
    {
        unsigned size;
        unsigned char *host;
        // Bytes that do not begin at a page of the host cannot be mapped:
        // pages of this processor carry a copy while the guest runs.
        bool copied;
    };
    std::map<unsigned, Host> hosts;
    unsigned copies = 0;
    // The selectors and tables, the floating point state and the control
    // registers of `state` are newer than the processor's; fp_stale: the
    // processor's floating point state is newer than `state`.
    bool segments_dirty = true, tables_dirty = true, fp_dirty = true, fp_stale = false, control_dirty = true;

    GateHook gate = nullptr;
    void *gate_context = nullptr;
    unsigned gate_begin = 0, gate_end = 0;
    bool execute_gate_code = false, return_gates = false;
    // The gate page whose instruction a step executes.
    unsigned open_gate = ~0u;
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
    uint64_t entries = 0, gates = 0, faults = 0, kicks = 0, map_calls = 0;

    ~HvCpu() override
    {
        if (hv_owner == this) hv_owner = nullptr;
        if (slot != ~0u)
        {
            // The partition lets go of the slot before the bytes go.
            for (const auto &span : spans)
            {
                for (unsigned page = span.first; page < span.second; ++page) rights[page] &= (unsigned char)~Mapped;
                Apply(span.first, span.second - 1);
            }
            AcquireSRWLockExclusive(&plant.lock);
            plant.free_slots.push_back(slot);
            ReleaseSRWLockExclusive(&plant.lock);
        }
        if (bytes) VirtualFree(bytes, 0, MEM_RELEASE);
        if (getenv("NEO98_NATIVE_STATS"))
            fprintf(stderr, "HV STATS entries=%llu gates=%llu faults=%llu kicks=%llu map_calls=%llu\n",
                    (unsigned long long)entries, (unsigned long long)gates, (unsigned long long)faults,
                    (unsigned long long)kicks, (unsigned long long)map_calls);
    }
    unsigned Open()
    {
        if (!api.Load())
        {
            fprintf(stderr, "neo98: no x86 execution in the hypervisor: %s\n", api.failure);
            return CpuError::Arch;
        }
        AcquireSRWLockExclusive(&plant.lock);
        bool made = plant.Open();
        if (made && !plant.emulator)
        {
            WHV_EMULATOR_CALLBACKS callbacks;
            memset(&callbacks, 0, sizeof callbacks);
            callbacks.Size = sizeof callbacks;
            callbacks.WHvEmulatorIoPortCallback = EmulatorPort;
            callbacks.WHvEmulatorMemoryCallback = EmulatorMemory;
            callbacks.WHvEmulatorGetVirtualProcessorRegisters = EmulatorGet;
            callbacks.WHvEmulatorSetVirtualProcessorRegisters = EmulatorSet;
            callbacks.WHvEmulatorTranslateGvaPage = EmulatorTranslate;
            if (FAILED(api.WHvEmulatorCreateEmulator(&callbacks, &plant.emulator)))
            {
                plant.emulator = nullptr;
                made = false;
            }
        }
        unsigned taken = ~0u;
        made = made && plant.Take(taken);
        if (made && !plant.watchdog)
        {
            plant.watchdog = true;
            const HANDLE thread = CreateThread(nullptr, 0x10000, Watchdog, nullptr, 0, nullptr);
            if (thread) CloseHandle(thread);
        }
        ReleaseSRWLockExclusive(&plant.lock);
        if (!made) return CpuError::Resource;
        slot = taken;
        base = Plant::Base(slot);
        bytes = static_cast<unsigned char *>(VirtualAlloc(nullptr, AddressBytes, MEM_RESERVE, PAGE_NOACCESS));
        if (!bytes) return CpuError::NoMemory;
        // The floating point state of a processor that is new.
        state.fp.cwd = 0x37f;
        state.fp.mxcsr = 0x1f80;
        state.fp.mxcsr_mask = plant.mxcsr_mask;
        state.regs[Reg::Eflags] = 0x202;
        state.regs[Reg::Cr0] = 1;
        for (int reg : {Reg::Es, Reg::Cs, Reg::Ss, Reg::Ds, Reg::Fs, Reg::Gs})
            Load(reg, reg == Reg::Cs ? 8 : reg == Reg::Fs || reg == Reg::Gs ? 0 : 16);
        gpr = reinterpret_cast<unsigned long long *>(state.gpr);
        eip = reinterpret_cast<const unsigned long long *>(&state.ip);
        memory = bytes;
        page_read = readable.data();
        page_write = writable.data();
        if (getenv("NEO98_TRACE_CPU")) fprintf(stderr, "CPU native mode=hypervisor host=windows\n");
        return CpuError::Ok;
    }
    CpuBackend Backend() const override { return CpuBackend::Native; }
    bool Runs16Bit() const override { return true; }

    // ------------------------------------------------------------ registers
    // The segment a selector names in the guest's tables, as the processor
    // would load it. Without a table every segment is the flat one of its
    // privilege level, which is what a processor is before its tables exist.
    void Load(int reg, unsigned selector)
    {
        WHV_X64_SEGMENT_REGISTER &out = state.segment[reg - Reg::Es];
        memset(&out, 0, sizeof out);
        selector &= 0xffff;
        out.Selector = uint16_t(selector);
        state.regs[reg] = selector;
        segments_dirty = true;
        const DescriptorTable &table = selector & 4 ? state.ldtr : state.gdtr;
        const unsigned offset = selector & ~7u;
        uint64_t raw = 0;
        if (!table.base)
        {
            out.Limit = 0xffffffff;
            out.Attributes = uint16_t((reg == Reg::Cs ? 0xc09b : 0xc093) | ((selector & 3) << 5));
            return;
        }
        // The null selector, and one whose descriptor is not there: a
        // segment nothing can be reached through.
        if (!(selector & ~3u) || offset + 7 > table.limit || Read(table.base + offset, &raw, 8) || !(raw & (1ull << 47)))
            return;
        out.Base = unsigned(((raw >> 16) & 0xffffff) | ((raw >> 32) & 0xff000000));
        unsigned limit = unsigned((raw & 0xffff) | ((raw >> 32) & 0xf0000));
        if (raw & (1ull << 55)) limit = (limit << 12) | 0xfff;
        out.Limit = limit;
        out.Attributes = uint16_t(((raw >> 40) & 0xf0ff) | 1);
    }
    bool Bits32() const { return state.segment[Reg::Cs - Reg::Es].Attributes & 0x4000; }
    bool Flat32() const { return Bits32() && !state.segment[Reg::Cs - Reg::Es].Base; }
    unsigned Privilege() const { return (state.segment[Reg::Ss - Reg::Es].Attributes >> 5) & 3; }
    // The linear address of the next instruction; state.ip counts from the
    // base of the code segment.
    unsigned Linear() const { return unsigned(state.segment[Reg::Cs - Reg::Es].Base + state.ip); }
    void PullFp()
    {
        if (!fp_stale) return;
        fp_stale = false;
        WHV_REGISTER_NAME names[18];
        WHV_REGISTER_VALUE values[18];
        memset(values, 0, sizeof values);
        names[0] = WHvX64RegisterFpControlStatus;
        names[1] = WHvX64RegisterXmmControlStatus;
        for (int i = 0; i < 8; ++i)
        {
            names[2 + i] = WHV_REGISTER_NAME(WHvX64RegisterFpMmx0 + i);
            names[10 + i] = WHV_REGISTER_NAME(WHvX64RegisterXmm0 + i);
        }
        if (FAILED(api.WHvGetVirtualProcessorRegisters(plant.partition, 0, names, 18, values))) return;
        FxState &fp = state.fp;
        fp.cwd = values[0].FpControlStatus.FpControl;
        fp.swd = values[0].FpControlStatus.FpStatus;
        fp.ftw = values[0].FpControlStatus.FpTag;
        fp.fop = values[0].FpControlStatus.LastFpOp;
        fp.fip = values[0].FpControlStatus.LastFpEip;
        fp.fcs = values[0].FpControlStatus.LastFpCs;
        fp.fdp = values[1].XmmControlStatus.LastFpDp;
        fp.fds = values[1].XmmControlStatus.LastFpDs;
        fp.mxcsr = values[1].XmmControlStatus.XmmStatusControl;
        fp.mxcsr_mask = values[1].XmmControlStatus.XmmStatusControlMask;
        for (int i = 0; i < 8; ++i)
        {
            memset(fp.st[i], 0, 16);
            memcpy(fp.st[i], &values[2 + i], 10);
            memcpy(fp.xmm[i], &values[10 + i], 16);
        }
    }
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
        if (reg >= Reg::Fpcw && reg <= Reg::Mxcsr) PullFp();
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
        if (reg >= Reg::Fpcw && reg <= Reg::Mxcsr)
        {
            PullFp();
            fp_dirty = true;
        }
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
        case Reg::Mxcsr: state.fp.mxcsr = value & (state.fp.mxcsr_mask ? state.fp.mxcsr_mask : 0xffffu); break;
        case Reg::Es: case Reg::Cs: case Reg::Ss: case Reg::Ds: case Reg::Fs: case Reg::Gs:
            Load(reg, value);
            break;
        default: state.regs[reg] = value;
        }
        return CpuError::Ok;
    }
    unsigned GetWide(int reg, void *out) override
    {
        if (!out) return CpuError::Argument;
        if (reg == Reg::Gdtr || reg == Reg::Ldtr)
        {
            *static_cast<DescriptorTable *>(out) = reg == Reg::Gdtr ? state.gdtr : state.ldtr;
            return CpuError::Ok;
        }
        PullFp();
        const unsigned top = (state.fp.swd >> 11) & 7;
        if (reg >= Reg::Fp0 && reg <= Reg::Fp7) memcpy(out, state.fp.st[((reg - Reg::Fp0) - top) & 7], 16);
        else if (reg >= Reg::Xmm0 && reg <= Reg::Xmm7) memcpy(out, state.fp.xmm[reg - Reg::Xmm0], 16);
        else return CpuError::Argument;
        return CpuError::Ok;
    }
    unsigned SetWide(int reg, const void *in) override
    {
        if (!in) return CpuError::Argument;
        if (reg == Reg::Gdtr || reg == Reg::Ldtr)
        {
            (reg == Reg::Gdtr ? state.gdtr : state.ldtr) = *static_cast<const DescriptorTable *>(in);
            tables_dirty = true;
            return CpuError::Ok;
        }
        PullFp();
        const unsigned top = (state.fp.swd >> 11) & 7;
        if (reg >= Reg::Fp0 && reg <= Reg::Fp7)
        {
            uint8_t *value = state.fp.st[((reg - Reg::Fp0) - top) & 7];
            memset(value, 0, 16);
            memcpy(value, in, 10);
        }
        else if (reg >= Reg::Xmm0 && reg <= Reg::Xmm7) memcpy(state.fp.xmm[reg - Reg::Xmm0], in, 16);
        else return CpuError::Argument;
        fp_dirty = true;
        return CpuError::Ok;
    }
    unsigned NewContext(CpuContext *&out) override
    {
        out = reinterpret_cast<CpuContext *>(new (std::nothrow) HvContext);
        return out ? CpuError::Ok : CpuError::NoMemory;
    }
    void FreeContext(CpuContext *context) override { delete reinterpret_cast<HvContext *>(context); }
    unsigned Save(CpuContext *context) override
    {
        if (!context) return CpuError::Argument;
        PullFp();
        *reinterpret_cast<HvContext *>(context) = state;
        return CpuError::Ok;
    }
    unsigned Restore(const CpuContext *context) override
    {
        if (!context) return CpuError::Argument;
        state = *reinterpret_cast<const HvContext *>(context);
        segments_dirty = tables_dirty = fp_dirty = control_dirty = true;
        fp_stale = false;
        return CpuError::Ok;
    }
    unsigned ContextGet(const CpuContext *context, int reg, unsigned &value) override
    {
        if (!context) return CpuError::Argument;
        PullFp();
        const HvContext previous = state;
        state = *reinterpret_cast<const HvContext *>(context);
        const unsigned result = Get(reg, value);
        state = previous;
        return result;
    }
    // The registers of `state` into the processor before the guest runs.
    bool Push(bool step)
    {
        WHV_REGISTER_NAME names[48];
        WHV_REGISTER_VALUE values[48];
        unsigned n = 0;
        memset(values, 0, sizeof values);
        if (hv_owner != this)
        {
            // The virtual processor holds another processor's registers,
            // of which only the floating point state is not fetched yet.
            if (hv_owner) hv_owner->PullFp();
            hv_owner = this;
            segments_dirty = tables_dirty = control_dirty = fp_dirty = true;
        }
        for (; n < 8; ++n)
        {
            names[n] = CoreNames[n];
            values[n].Reg64 = uint32_t(state.gpr[n]);
        }
        names[n] = WHvX64RegisterRip;
        values[n++].Reg64 = uint32_t(state.ip);
        names[n] = WHvX64RegisterRflags;
        // The flags a processor has, never virtual 8086 mode.
        values[n++].Reg64 = (state.regs[Reg::Eflags] & 0x00257fd5) | 2 | (step ? 0x100 : 0);
        if (segments_dirty)
        {
            for (unsigned i = 0; i < 6; ++i)
            {
                names[n] = CoreNames[10 + i];
                values[n++].Segment = state.segment[i];
            }
            segments_dirty = false;
        }
        if (tables_dirty)
        {
            names[n] = WHvX64RegisterGdtr;
            values[n].Table.Base = state.gdtr.base;
            values[n++].Table.Limit = uint16_t(state.gdtr.limit);
            names[n] = WHvX64RegisterLdtr;
            values[n].Segment.Selector = uint16_t(state.ldtr.selector);
            values[n].Segment.Base = state.ldtr.base;
            values[n].Segment.Limit = state.ldtr.limit;
            values[n++].Segment.Attributes = state.ldtr.base ? 0x0082 : 0x0002;
            tables_dirty = false;
        }
        if (control_dirty)
        {
            // Protected mode with the numeric exception as an exception;
            // FXSAVE and the exceptions of SSE enabled; paging through the
            // tables of this slot, with entries of 64 bits.
            names[n] = WHvX64RegisterCr4;
            values[n++].Reg64 = 0x620;
            names[n] = WHvX64RegisterCr3;
            values[n++].Reg64 = Plant::TableGpa(slot);
            names[n] = WHvX64RegisterCr0;
            values[n++].Reg64 = 0x80000031;
            // No table of interrupts: whatever would go through one is a
            // general protection fault, which leaves the guest.
            names[n] = WHvX64RegisterIdtr;
            values[n].Table.Base = 0;
            values[n++].Table.Limit = 0;
            // And a task state too short for a map of the ports: IN and OUT
            // of code that may not use them (ring 3) fault without a look
            // at guest memory.
            names[n] = WHvX64RegisterTr;
            values[n].Segment.Base = 0;
            values[n].Segment.Limit = 0x20;
            values[n++].Segment.Attributes = 0x008b;
            control_dirty = false;
        }
        if (fp_dirty)
        {
            const FxState &fp = state.fp;
            names[n] = WHvX64RegisterFpControlStatus;
            values[n].FpControlStatus.FpControl = fp.cwd;
            values[n].FpControlStatus.FpStatus = fp.swd;
            values[n].FpControlStatus.FpTag = fp.ftw;
            values[n].FpControlStatus.LastFpOp = fp.fop;
            values[n].FpControlStatus.LastFpEip = fp.fip;
            values[n++].FpControlStatus.LastFpCs = fp.fcs;
            names[n] = WHvX64RegisterXmmControlStatus;
            values[n].XmmControlStatus.LastFpDp = fp.fdp;
            values[n].XmmControlStatus.LastFpDs = fp.fds;
            values[n].XmmControlStatus.XmmStatusControl = fp.mxcsr;
            values[n++].XmmControlStatus.XmmStatusControlMask = fp.mxcsr_mask;
            for (int i = 0; i < 8; ++i)
            {
                names[n] = WHV_REGISTER_NAME(WHvX64RegisterFpMmx0 + i);
                memcpy(&values[n++], fp.st[i], 10);
            }
            for (int i = 0; i < 8; ++i)
            {
                names[n] = WHV_REGISTER_NAME(WHvX64RegisterXmm0 + i);
                memcpy(&values[n++], fp.xmm[i], 16);
            }
            fp_dirty = false;
        }
        return SUCCEEDED(api.WHvSetVirtualProcessorRegisters(plant.partition, 0, names, n, values));
    }
    // And back when the guest has left.
    bool Pull()
    {
        WHV_REGISTER_VALUE values[16];
        if (FAILED(api.WHvGetVirtualProcessorRegisters(plant.partition, 0, CoreNames, 16, values))) return false;
        for (unsigned i = 0; i < 8; ++i) state.gpr[i] = uint32_t(values[i].Reg64);
        state.ip = uint32_t(values[8].Reg64);
        state.regs[Reg::Eflags] = unsigned(values[9].Reg64);
        for (unsigned i = 0; i < 6; ++i)
        {
            state.segment[i] = values[10 + i].Segment;
            state.regs[Reg::Es + i] = values[10 + i].Segment.Selector;
        }
        fp_stale = true;
        return true;
    }

    // --------------------------------------------------------------- memory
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
    void Access(unsigned page)
    {
        const unsigned char r = rights[page];
        const bool plain = (r & Mapped) && !(r & (Hosted | Copied));
        readable[page] = plain && (r & Prot::Read);
        // What the host writes to a gate goes through Write, which looks at
        // the page again.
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
    // The flags the partition should map a page with; zero for none. A
    // page the guest may not read at all is not mapped: the tables of the
    // hypervisor know no page that can be written or run and not read.
    unsigned char Wanted(unsigned page) const
    {
        const unsigned char r = rights[page];
        if (!(r & Mapped)) return 0;
        unsigned prot = r & 7;
        if (write_hook && armed[page]) prot &= ~unsigned(Prot::Write);
        // Without code in the gates every gate has to leave the guest: its
        // HLT does, anything else may not run.
        if (GatePage(page) && !execute_gate_code && page != open_gate && !Halts(page)) prot &= ~unsigned(Prot::Exec);
        if (!prot) return 0;
        return (unsigned char)(WHvMapGpaRangeFlagRead | (prot & Prot::Write ? WHvMapGpaRangeFlagWrite : 0) |
                               (prot & Prot::Exec ? WHvMapGpaRangeFlagExecute : 0));
    }
    // Whether the gates of a page all hold HLT.
    bool Halts(unsigned page) const
    {
        const unsigned char *at = nullptr;
        if (rights[page] & (Hosted | Copied))
        {
            auto found = hosts.upper_bound(page * Page);
            if (found == hosts.begin()) return false;
            --found;
            if (page * Page - found->first >= found->second.size) return false;
            at = found->second.host + (page * Page - found->first);
        }
        else at = bytes + uint64_t(page) * Page;
        const uint64_t first = std::max<uint64_t>(gate_begin, uint64_t(page) * Page),
                       last = std::min<uint64_t>(gate_end, uint64_t(page) * Page + Page - 1);
        for (uint64_t a = first; a <= last; ++a)
            if (at[a - uint64_t(page) * Page] != 0xf4) return false;
        return true;
    }
    // The host bytes the partition maps for a page.
    unsigned char *Backing(unsigned page)
    {
        if (rights[page] & Hosted)
        {
            unsigned first = 0;
            const Host *host = HostAt(page * Page, first);
            return host ? host->host + (uint64_t(page) * Page - first) : nullptr;
        }
        return bytes + uint64_t(page) * Page;
    }
    // Makes the partition map the pages from first to last as their rights
    // say now.
    bool Apply(unsigned first, unsigned last)
    {
        for (uint64_t page = first; page <= last;)
        {
            const unsigned char want = Wanted(unsigned(page)), have = shown[page];
            if (want == have)
            {
                ++page;
                continue;
            }
            unsigned char *const host = want ? Backing(unsigned(page)) : nullptr;
            uint64_t end = page + 1;
            while (end <= last && Wanted(unsigned(end)) == want && shown[end] == have &&
                   (!want || Backing(unsigned(end)) == host + (end - page) * Page))
                ++end;
            if (have)
            {
                ++map_calls;
                if (FAILED(api.WHvUnmapGpaRange(plant.partition, base + page * Page, (end - page) * Page)))
                    // Pages the partition took in more than one piece.
                    for (uint64_t one = page; one < end; ++one)
                    {
                        ++map_calls;
                        if (FAILED(api.WHvUnmapGpaRange(plant.partition, base + one * Page, Page))) return false;
                    }
                for (uint64_t one = page; one < end; ++one) shown[one] = 0;
            }
            if (want)
            {
                if (!host) return false;
                ++map_calls;
                const HRESULT hr =
                    api.WHvMapGpaRange(plant.partition, host, base + page * Page, (end - page) * Page, WHV_MAP_GPA_RANGE_FLAGS(want));
                if (FAILED(hr))
                {
                    fprintf(stderr, "neo98: the hypervisor refused memory (%08lx) at %llx, %llx bytes, flags %x\n", (unsigned long)hr,
                            (unsigned long long)(page * Page), (unsigned long long)((end - page) * Page), want);
                    return false;
                }
                for (uint64_t one = page; one < end; ++one) shown[one] = want;
            }
            page = end;
        }
        return true;
    }
    unsigned Map(unsigned address, unsigned size, unsigned prot) override
    {
        const unsigned error = Range(address, size, false);
        if (error || (prot & ~7u)) return error ? error : unsigned(CpuError::Map);
        if (InDevice(address) || InDevice(uint64_t(address) + size - 1)) return CpuError::Map;
        if (!VirtualAlloc(bytes + address, size, MEM_COMMIT, PAGE_READWRITE)) return CpuError::NoMemory;
        const unsigned first = address / Page, end = unsigned((uint64_t(address) + size) / Page);
        for (unsigned page = first; page < end; ++page)
        {
            rights[page] = (unsigned char)(prot | Mapped);
            Access(page);
        }
        AddSpan(first, end);
        return Apply(first, end - 1) ? unsigned(CpuError::Ok) : unsigned(CpuError::Map);
    }
    unsigned MapHost(unsigned address, unsigned size, unsigned prot, void *host) override
    {
        if (!host) return CpuError::Argument;
        const unsigned error = Range(address, size, false);
        if (error || (prot & ~7u)) return error ? error : unsigned(CpuError::Map);
        const bool copied = reinterpret_cast<uintptr_t>(host) % Page;
        if (copied)
        {
            if (!VirtualAlloc(bytes + address, size, MEM_COMMIT, PAGE_READWRITE)) return CpuError::NoMemory;
            memcpy(bytes + address, host, size);
            ++copies;
        }
        last_host = nullptr;
        hosts[address] = {size, static_cast<unsigned char *>(host), copied};
        const unsigned first = address / Page, end = unsigned((uint64_t(address) + size) / Page);
        for (unsigned page = first; page < end; ++page)
        {
            rights[page] = (unsigned char)(prot | Mapped | (copied ? Copied : Hosted));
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
            if (host.copied) --copies;
            auto part = [&](uint64_t from, uint64_t to) {
                hosts[unsigned(from)] = {unsigned(to - from), host.host + (from - begin), host.copied};
                copies += host.copied;
            };
            if (begin < address) part(begin, address);
            if (stop > end) part(end, stop);
        }
    }
    unsigned Unmap(unsigned address, unsigned size) override
    {
        const unsigned error = Range(address, size, true);
        if (error) return error;
        const unsigned first = address / Page, end = unsigned((uint64_t(address) + size) / Page);
        // The partition lets go before the bytes do.
        for (unsigned page = first; page < end; ++page)
        {
            const unsigned char kind = rights[page] & (Hosted | Copied);
            rights[page] = kind;
            armed[page] = 0;
            Access(page);
        }
        const bool applied = Apply(first, end - 1);
        // Own pages are empty when they are mapped again.
        for (unsigned page = first; page < end;)
        {
            unsigned stop = page + 1;
            const bool own = !(rights[page] & Hosted);
            while (stop < end && !(rights[stop] & Hosted) == own) ++stop;
            if (own) VirtualFree(bytes + uint64_t(page) * Page, uint64_t(stop - page) * Page, MEM_DECOMMIT);
            page = stop;
        }
        for (unsigned page = first; page < end; ++page) rights[page] = 0;
        ForgetHosts(address, size);
        RemoveSpan(first, end);
        return applied ? unsigned(CpuError::Ok) : unsigned(CpuError::Map);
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
        return Apply(first, end - 1) ? unsigned(CpuError::Ok) : unsigned(CpuError::Map);
    }
    // A context keeps what the processor holds of a segment beside its
    // selector, which no register of the interface sets: it travels whole,
    // to a processor of this engine and build.
    const char *StateRefusal() const override { return nullptr; }
    unsigned ContextBytes() override { return sizeof(HvContext); }
    bool ContextExport(const CpuContext *context, void *out) override
    {
        if (!context || !out) return false;
        memcpy(out, context, sizeof(HvContext));
        return true;
    }
    bool ContextImport(CpuContext *context, const void *in) override
    {
        if (!context || !in) return false;
        memcpy(static_cast<void *>(context), in, sizeof(HvContext));
        return true;
    }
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
        for (uint64_t at = address, end = uint64_t(address) + size; at < end;)
        {
            const uint64_t stop = std::min<uint64_t>(end, (at / Page + 1) * Page);
            unsigned char *to = Bytes(unsigned(at));
            if (!to) return CpuError::WriteUnmapped;
            memcpy(to, from + (at - address), stop - at);
            at = stop;
        }
        // A gate that got other bytes, or its HLT back.
        if (gate && !execute_gate_code && size && address <= gate_end && uint64_t(address) + size > gate_begin)
            Apply(address / Page, unsigned((uint64_t(address) + size - 1) / Page));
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
            if (host.second.copied) memcpy(bytes + host.first, host.second.host, host.second.size);
    }
    void CopyOut()
    {
        if (!copies) return;
        for (const auto &host : hosts)
            if (host.second.copied) memcpy(host.second.host, bytes + host.first, host.second.size);
    }

    // ---------------------------------------------------------------- hooks
    void ApplyGates(unsigned begin, unsigned end, bool present)
    {
        if (!present) return;
        Apply(begin / Page, end / Page);
    }
    unsigned SetGateHook(unsigned begin, unsigned end, GateHook hook, void *context) override
    {
        if (begin > end) return CpuError::Argument;
        const unsigned old_begin = gate_begin, old_end = gate_end;
        const bool old = gate != nullptr;
        gate_begin = begin;
        gate_end = end;
        gate = hook;
        gate_context = context;
        ApplyGates(old_begin, old_end, old);
        ApplyGates(begin, end, hook != nullptr);
        return CpuError::Ok;
    }
    unsigned SetGateCodeExecution(bool enabled) override
    {
        execute_gate_code = enabled;
        ApplyGates(gate_begin, gate_end, gate != nullptr);
        return CpuError::Ok;
    }
    unsigned SetReturnGateExecution(bool enabled) override
    {
        // The stubs are RET instructions the hook has to serve before they
        // run, and nothing in them leaves the guest: their pages stay ones
        // the guest may not execute, and Run does the return.
        return_gates = enabled;
        return CpuError::Ok;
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
    bool LateTick() override { return hv_late_tick.exchange(false, std::memory_order_relaxed); }
    void Stop() override
    {
        if (frame) frame->stopped = true;
    }
    void RequestStop() override
    {
        requested.store(true);
        if (hv_live.load() == this) api.WHvCancelRunVirtualProcessor(plant.partition, 0, 0);
    }
    void Budget(int) override {}
    void *DetachFrame() override;
    void AttachFrame(void *opaque) override;

    // ------------------------------------------------------------ execution
    // IN and OUT of code that may not use the ports (ring 3): the general
    // protection fault names no port, the instruction does.
    bool PortInstruction()
    {
        unsigned char op[3] = {};
        if (Read(Linear(), op, 3)) return false;
        const unsigned prefix = op[0] == 0x66;
        const unsigned char *code = op + prefix;
        if (code[0] < 0xe4 || code[0] > 0xef || (code[0] >= 0xe8 && code[0] <= 0xeb)) return false;
        const bool output = code[0] & 2, immediate = code[0] < 0xe8, wide = Bits32() != bool(prefix);
        const unsigned size = (code[0] & 1) ? (wide ? 4 : 2) : 1, mask = size == 1 ? 255 : size == 2 ? 65535 : ~0u;
        const unsigned port = immediate ? code[1] : unsigned(state.gpr[Reg::Edx]) & 0xffff;
        if (output && port_out) port_out(*this, port, size, unsigned(state.gpr[Reg::Eax]) & mask, port_context);
        else if (!output && port_in)
            state.gpr[Reg::Eax] = (unsigned(state.gpr[Reg::Eax]) & ~mask) | (port_in(*this, port, size, port_context) & mask);
        else return false;
        state.ip = unsigned(state.ip + (immediate ? 2 : 1) + prefix);
        return true;
    }
    // The same of code that may (ring 0): the hypervisor read the instruction.
    bool PortExit(const WHV_RUN_VP_EXIT_CONTEXT &exit)
    {
        const auto &access = exit.IoPortAccess;
        if (access.AccessInfo.StringOp || access.AccessInfo.RepPrefix) return false;
        const unsigned size = access.AccessInfo.AccessSize, mask = size == 1 ? 255 : size == 2 ? 65535 : ~0u;
        if (access.AccessInfo.IsWrite && port_out)
            port_out(*this, access.PortNumber, size, unsigned(state.gpr[Reg::Eax]) & mask, port_context);
        else if (!access.AccessInfo.IsWrite && port_in)
            state.gpr[Reg::Eax] =
                (unsigned(state.gpr[Reg::Eax]) & ~mask) | (port_in(*this, access.PortNumber, size, port_context) & mask);
        else return false;
        state.ip = unsigned(state.ip + exit.VpContext.InstructionLength);
        return true;
    }
    // An access to the memory of a device: Windows runs the instruction
    // against the callbacks below.
    bool DeviceInstruction(const WHV_RUN_VP_EXIT_CONTEXT &exit)
    {
        WHV_EMULATOR_STATUS status;
        memset(&status, 0, sizeof status);
        if (FAILED(api.WHvEmulatorTryMmioEmulation(plant.emulator, this, &exit.VpContext, &exit.MemoryAccess, &status)) ||
            !status.EmulationSuccessful)
            return false;
        return Pull();
    }
    static HRESULT CALLBACK EmulatorPort(VOID *, WHV_EMULATOR_IO_ACCESS_INFO *) { return E_NOTIMPL; }
    static HRESULT CALLBACK EmulatorMemory(VOID *context, WHV_EMULATOR_MEMORY_ACCESS_INFO *access)
    {
        auto &cpu = *static_cast<HvCpu *>(context);
        if (access->GpaAddress - cpu.base >= AddressBytes || access->AccessSize > sizeof access->Data) return E_FAIL;
        const unsigned address = unsigned(access->GpaAddress - cpu.base);
        const unsigned error = access->Direction ? cpu.Write(address, access->Data, access->AccessSize)
                                                 : cpu.Read(address, access->Data, access->AccessSize);
        return error ? E_FAIL : S_OK;
    }
    static HRESULT CALLBACK EmulatorGet(VOID *, const WHV_REGISTER_NAME *names, UINT32 count, WHV_REGISTER_VALUE *values)
    {
        return api.WHvGetVirtualProcessorRegisters(plant.partition, 0, names, count, values);
    }
    static HRESULT CALLBACK EmulatorSet(VOID *, const WHV_REGISTER_NAME *names, UINT32 count, const WHV_REGISTER_VALUE *values)
    {
        return api.WHvSetVirtualProcessorRegisters(plant.partition, 0, names, count, values);
    }
    static HRESULT CALLBACK EmulatorTranslate(VOID *, WHV_GUEST_VIRTUAL_ADDRESS gva, WHV_TRANSLATE_GVA_FLAGS flags,
                                              WHV_TRANSLATE_GVA_RESULT_CODE *code, WHV_GUEST_PHYSICAL_ADDRESS *gpa)
    {
        WHV_TRANSLATE_GVA_RESULT result;
        memset(&result, 0, sizeof result);
        const HRESULT hr = api.WHvTranslateGva(plant.partition, 0, gva, flags, &result, gpa);
        *code = result.ResultCode;
        return hr;
    }
    unsigned Run(unsigned begin, unsigned until, unsigned instructions) override;
};

// The runs that are open on the host stack, the innermost first.
struct HvRunRecord
{
    HvRunRecord *previous;
    HvCpu *cpu;
    void *saved_frame = nullptr;
};
void *HvCpu::DetachFrame()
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
void HvCpu::AttachFrame(void *opaque)
{
    auto *saved = static_cast<HvRunRecord *>(opaque);
    if (!saved)
    {
        frame = nullptr;
        return;
    }
    for (auto *run = saved; run; run = run->previous)
        if (run->saved_frame) run->cpu->frame = static_cast<Frame *>(run->saved_frame);
    open_runs_list = saved;
}
unsigned HvCpu::Run(unsigned begin, unsigned until, unsigned instructions)
{
    HvRunRecord record{open_runs_list, this};
    open_runs_list = &record;
    ++hv_open_runs;
    Frame local{frame};
    frame = &local;
    struct Scope
    {
        HvCpu &cpu;
        HvRunRecord &record;
        Frame *previous;
        ~Scope()
        {
            cpu.frame = previous;
            open_runs_list = record.previous;
            --hv_open_runs;
        }
    } scope{*this, record, local.previous};
    requested = false;
    state.ip = begin;
    unsigned count = 0;
    bool service_gate = InGate(Linear());
    unsigned char until_opcode = 0;
    const bool checked_until = until && Has(until, 1) &&
                               (!InGate(until) || (execute_gate_code && (Read(until, &until_opcode, 1) || until_opcode != 0xf4)));
    const bool step = instructions || budget || checked_until || !traces.empty();
    static const char *const trace = getenv("NEO98_TRACE_HV");
    static const uint64_t trace_from = trace ? strtoull(trace, nullptr, 0) : 0;
    while (!local.stopped && !requested)
    {
        const unsigned ip = Linear();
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
            if (Linear() != ip) continue;
            unsigned char code[5];
            if (Flat32() && return_gates && !Read(ip, code, 3) && (code[0] == 0xc2 || code[0] == 0xc3))
            {
                unsigned target;
                const unsigned sp = unsigned(state.gpr[Reg::Esp]);
                if (Read(sp, &target, 4)) return CpuError::ReadUnmapped;
                state.gpr[Reg::Esp] = unsigned(sp + 4 + (code[0] == 0xc2 ? code[1] | (unsigned(code[2]) << 8) : 0));
                state.ip = target;
                ++count;
                continue;
            }
            if (Flat32() && !Read(ip, code, 5) && code[0] == 0xe9)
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
        for (const auto &one : traces)
            if (one.address == ip) one.hook(*this, ip, 0, one.context);
        if (local.stopped || requested) break;
        const unsigned guest_flags = state.regs[Reg::Eflags];
        // The instruction of a gate that the hook left standing runs alone,
        // on a page the guest may execute for this one step.
        const bool gate_step = InGate(ip) && !execute_gate_code;
        if (gate_step)
        {
            open_gate = ip / Page;
            if (!Apply(open_gate, open_gate)) return CpuError::Map;
        }
        CopyIn();
        if (!Push(step || gate_step)) return CpuError::Resource;
        ++entries;
        hv_entries.fetch_add(1, std::memory_order_relaxed);
        WHV_RUN_VP_EXIT_CONTEXT exit;
        hv_live.store(this, std::memory_order_release);
        const HRESULT ran = api.WHvRunVirtualProcessor(plant.partition, 0, &exit, sizeof exit);
        hv_live.store(nullptr, std::memory_order_release);
        if (FAILED(ran) || !Pull()) return CpuError::Resource;
        CopyOut();
        if (gate_step)
        {
            const unsigned page = open_gate;
            open_gate = ~0u;
            if (!Apply(page, page)) return CpuError::Map;
        }
        if (!(guest_flags & 0x100)) state.regs[Reg::Eflags] &= ~0x100u;
        const unsigned next = Linear();
        const unsigned reason = exit.ExitReason;
        if (trace && hv_entries.load(std::memory_order_relaxed) - trace_from < 300)
            fprintf(stderr, "HV enter=%08x next=%08x cs=%04x reason=%x exception=%u error=%x gpa=%llx esp=%08x\n", ip, next,
                    state.regs[Reg::Cs], reason, reason == WHvRunVpExitReasonException ? exit.VpException.ExceptionType : 0u,
                    reason == WHvRunVpExitReasonException ? exit.VpException.ErrorCode : 0u,
                    (unsigned long long)(reason == WHvRunVpExitReasonMemoryAccess ? exit.MemoryAccess.Gpa - base : 0),
                    unsigned(state.gpr[Reg::Esp]));
        // Whether the guest stands at a gate that has to be served.
        auto at_gate = [&](unsigned address) {
            unsigned char opcode = 0;
            return InGate(address) && (!execute_gate_code || (!Read(address, &opcode, 1) && opcode == 0xf4));
        };
        if (reason == WHvRunVpExitReasonCanceled)
        {
            ++kicks;
            if (requested) break;
            if (time_slice) time_slice(*this, next, time_context);
            continue;
        }
        if (reason == WHvRunVpExitReasonX64Halt)
        {
            // HLT in ring 0; the processor stands behind it. The HLT of a
            // gate whose hook let it stand ends the run, as it does on the
            // emulator.
            if (gate_step && unsigned(next - 1) == ip) return CpuError::Ok;
            state.ip = unsigned(state.ip - 1);
            if (at_gate(Linear()))
            {
                ++gates;
                service_gate = true;
                continue;
            }
            if (!interrupt) return CpuError::Exception;
            interrupt(*this, 13, interrupt_context);
            continue;
        }
        if (reason == WHvRunVpExitReasonX64Cpuid)
        {
            state.gpr[Reg::Eax] = uint32_t(exit.CpuidAccess.DefaultResultRax);
            state.gpr[Reg::Ecx] = uint32_t(exit.CpuidAccess.DefaultResultRcx);
            state.gpr[Reg::Edx] = uint32_t(exit.CpuidAccess.DefaultResultRdx);
            state.gpr[Reg::Ebx] = uint32_t(exit.CpuidAccess.DefaultResultRbx);
            state.ip = unsigned(state.ip + exit.VpContext.InstructionLength);
            ++count;
            continue;
        }
        if (reason == WHvRunVpExitReasonX64IoPortAccess)
        {
            if (PortExit(exit)) continue;
            if (!interrupt) return CpuError::Exception;
            interrupt(*this, 13, interrupt_context);
            continue;
        }
        if (reason == WHvRunVpExitReasonMemoryAccess)
        {
            ++faults;
            if (requested) break;
            if (exit.MemoryAccess.Gpa - base >= AddressBytes) return CpuError::Exception;
            unsigned address = unsigned(exit.MemoryAccess.Gpa - base);
            // The processor names only the page of an instruction it could
            // not fetch; the runtime knows addresses by which it tells such
            // faults apart.
            if (exit.MemoryAccess.AccessInfo.AccessType == WHvMemoryAccessExecute && address / Page == next / Page) address = next;
            if (at_gate(next))
            {
                ++gates;
                service_gate = true;
                continue;
            }
            if (InDevice(address))
            {
                if (!DeviceInstruction(exit)) return CpuError::Device;
                // The registers are those the emulator left, the flag of
                // this engine's single step among them.
                if (!(guest_flags & 0x100)) state.regs[Reg::Eflags] &= ~0x100u;
                ++count;
                continue;
            }
            const unsigned type = exit.MemoryAccess.AccessInfo.AccessType;
            const bool fetch = type == WHvMemoryAccessExecute, write = type == WHvMemoryAccessWrite,
                       mapped = rights[address / Page] & Mapped;
            if (write && mapped && WatchedWrite(address)) continue;
            const unsigned kind = fetch   ? (mapped ? CpuFault::FetchProtected : CpuFault::FetchUnmapped)
                                  : write ? (mapped ? CpuFault::WriteProtected : CpuFault::WriteUnmapped)
                                          : (mapped ? CpuFault::ReadProtected : CpuFault::ReadUnmapped);
            if (fault && fault(*this, kind, address, 1, fault_context)) continue;
            return fetch   ? (mapped ? CpuError::FetchProtected : CpuError::FetchUnmapped)
                   : write ? (mapped ? CpuError::WriteProtected : CpuError::WriteUnmapped)
                           : (mapped ? CpuError::ReadProtected : CpuError::ReadUnmapped);
        }
        if (reason != WHvRunVpExitReasonException)
        {
            fprintf(stderr, "neo98: the hypervisor left the guest at %04x:%08x for reason %x\n", state.regs[Reg::Cs],
                    unsigned(state.ip), reason);
            return CpuError::Exception;
        }
        ++faults;
        if (requested) break;
        const unsigned vector = exit.VpException.ExceptionType;
        if (vector == 1)
        {
            if (step || gate_step)
            {
                ++count;
                service_gate = at_gate(next);
                continue;
            }
            if (!interrupt) return CpuError::Exception;
            interrupt(*this, 1, interrupt_context);
            continue;
        }
        if (vector == 3)
        {
            if (!interrupt) return CpuError::Exception;
            // The processor may stand at the INT3 or behind it.
            unsigned char opcode = 0;
            if (!Read(next, &opcode, 1) && opcode == 0xcc) state.ip = unsigned(state.ip + 1);
            interrupt(*this, 3, interrupt_context);
            continue;
        }
        if (vector == 6) return CpuError::InvalidInstruction;
        if (vector == 0 || vector == 4 || vector == 16 || vector == 19)
        {
            if (!interrupt) return CpuError::Exception;
            interrupt(*this, 0, interrupt_context);
            continue;
        }
        if (at_gate(next) && !(gate_step && next == ip))
        {
            ++gates;
            service_gate = true;
            continue;
        }
        if (vector == 13)
        {
            if (PortInstruction()) continue;
            unsigned char op[2] = {};
            const bool fetched = !Read(next, op, 2);
            // CLI and STI of a protected-mode application go on.
            if (fetched && (op[0] == 0xfa || op[0] == 0xfb))
            {
                state.ip = unsigned(state.ip + 1);
                continue;
            }
            // INT n: the table of interrupts is empty.
            if (interrupt && fetched && op[0] == 0xcd)
            {
                state.ip = unsigned(state.ip + 2);
                interrupt(*this, op[1], interrupt_context);
                continue;
            }
        }
        if (!interrupt) return CpuError::Exception;
        interrupt(*this, vector, interrupt_context);
    }
    return CpuError::Ok;
}

// The time slices: a tick every two milliseconds takes the running guest
// out of its virtual processor, where the run loop asks the time slice hook.
DWORD WINAPI Watchdog(void *)
{
    uint64_t seen = 0;
    unsigned idle = 0;
    for (;;)
    {
        // A host that has run no guest for a while is looked at less often.
        Sleep(idle > 50 ? 20 : 2);
        const uint64_t now = hv_entries.load(std::memory_order_relaxed);
        // A cancel that comes after the guest has left ends its next entry
        // at once, which is one more look at the clock.
        HvCpu *cpu = hv_live.load(std::memory_order_acquire);
        if (cpu) api.WHvCancelRunVirtualProcessor(plant.partition, 0, 0);
        if (cpu)
        {
            idle = 0;
            seen = now;
            continue;
        }
        if (hv_open_runs.load(std::memory_order_relaxed)) hv_late_tick.store(true, std::memory_order_relaxed);
        if (now == seen)
        {
            if (idle <= 50) ++idle;
        }
        else idle = 0;
        seen = now;
    }
    return 0;
}

unsigned MakeHv(Cpu *&out)
{
    auto *cpu = new (std::nothrow) HvCpu;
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
struct Register
{
    Register()
    {
        const char *wanted = getenv("NEO98_CPU");
        if (!wanted || !*wanted) wanted = "auto";
        if (!strcmp(wanted, "hv")) RegisterCpuBackend(CpuBackend::Native, MakeHv);
        // Beside the direct engine, for what that one cannot run; with
        // auto, and so without a value, only where Windows has the
        // hypervisor.
        if (!strcmp(wanted, "native+hv") || (!strcmp(wanted, "auto") && WindowsHypervisorUsable()))
            RegisterCpuBackend(CpuBackend::Segmented, MakeHv);
    }
} registration;
} // namespace
// Whether this Windows offers the hypervisor to the host: the libraries are
// there and the feature is on. Asked before any engine exists, by the
// registration of the direct engine too (NEO98_CPU=auto).
bool WindowsHypervisorUsable() { return api.Load(); }
// Why not, in the words of the check that failed.
const char *WindowsHypervisorFailure() { return api.Load() ? "" : api.failure; }
} // namespace X86
