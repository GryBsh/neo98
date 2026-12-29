// SPDX-License-Identifier: GPL-2.0-or-later
// The x86 engines of the Windows host that run the guest on the processor,
// behind X86::Cpu: the direct one (tools/host_windows/direct_cpu.cpp,
// NEO98_CPU=native) and the one in the hypervisor (hv_cpu.cpp, NEO98_CPU=hv).
// Entry and gates, page rights and faults, FS, time slices and stops,
// processors that take turns, host pages of both kinds, the write watch,
// interrupts, ports, the floating point state and the pair with Unicorn for
// 16-bit code; for the hypervisor also 16-bit code in ring 3 on the
// processor itself, gates that hold code, device memory and many processors.
// Build and run: tools/test_cpu_windows_direct.py.
#include "../src/windows_shared_memory.h"
#include "../src/x86_cpu.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <thread>
#include <vector>
using namespace X86;

namespace
{
constexpr unsigned Code = 0x00400000, Data = 0x00500000, Stack = 0x00600000, StackBytes = 0x10000, Teb = 0x00700000,
                   Gdt = 0x00710000, Gates = 0x70000000, GateBytes = 0x10000;
unsigned checks = 0, failures = 0;
// The engine in the hypervisor rather than the direct one.
bool hypervisor = false;
#define CHECK(condition) \
    do { \
        ++checks; \
        if (!(condition)) { ++failures; printf("FAILED line %d: %s\n", __LINE__, #condition); } \
    } while (0)
void okay(unsigned error, int line)
{
    if (error == CpuError::Ok) return;
    printf("line %d: %s\n", line, CpuErrorText(error));
    exit(1);
}
#define OK(call) okay(call, __LINE__)

struct Asm
{
    unsigned base;
    std::vector<unsigned char> b;
    explicit Asm(unsigned at = Code) : base(at) {}
    unsigned here() const { return base + unsigned(b.size()); }
    Asm &raw(std::initializer_list<unsigned char> bytes) { b.insert(b.end(), bytes); return *this; }
    Asm &d32(unsigned value) { for (int i = 0; i < 4; ++i) b.push_back((unsigned char)(value >> (8 * i))); return *this; }
    Asm &call(unsigned target) { b.push_back(0xe8); return d32(target - (here() + 4)); }
    Asm &jmp(unsigned target) { b.push_back(0xe9); return d32(target - (here() + 4)); }
    Asm &mov_eax(unsigned value) { b.push_back(0xb8); return d32(value); }
    Asm &mov_ecx(unsigned value) { b.push_back(0xb9); return d32(value); }
    Asm &load_eax(unsigned address) { b.push_back(0xa1); return d32(address); }
    Asm &store_eax(unsigned address) { b.push_back(0xa3); return d32(address); }
};
struct Seen
{
    std::vector<unsigned> gates, interrupts, faults, fault_kinds, writes;
    unsigned ticks = 0, stop_after_ticks = 0, port_value = 0, port = 0, port_size = 0;
    bool gate_returns = false, repair = false;
    void (*in_gate)(Cpu &, unsigned) = nullptr;
};
void Gate(Cpu &cpu, unsigned address, void *context)
{
    auto &seen = *static_cast<Seen *>(context);
    seen.gates.push_back(address);
    if (seen.in_gate) seen.in_gate(cpu, address);
    if (!seen.gate_returns)
    {
        cpu.Stop();
        return;
    }
    // The return of the call that reached the gate.
    unsigned esp = 0, target = 0;
    cpu.Get(Reg::Esp, esp);
    OK(cpu.Read(esp, &target, 4));
    cpu.Set(Reg::Esp, esp + 4);
    cpu.Set(Reg::Eip, target);
}
bool Fault(Cpu &cpu, unsigned kind, unsigned address, unsigned, void *context)
{
    auto &seen = *static_cast<Seen *>(context);
    seen.faults.push_back(address);
    seen.fault_kinds.push_back(kind);
    if (!seen.repair) return false;
    return cpu.Map(address & ~4095u, 4096, Prot::Read | Prot::Write) == CpuError::Ok;
}
void Interrupt(Cpu &cpu, unsigned number, void *context)
{
    static_cast<Seen *>(context)->interrupts.push_back(number);
    cpu.Stop();
}
void Tick(Cpu &cpu, unsigned, void *context)
{
    auto &seen = *static_cast<Seen *>(context);
    if (++seen.ticks >= seen.stop_after_ticks && seen.stop_after_ticks) cpu.Stop();
}
void Written(Cpu &, unsigned address, unsigned, void *context) { static_cast<Seen *>(context)->writes.push_back(address); }
unsigned PortIn(Cpu &, unsigned port, unsigned size, void *context)
{
    auto &seen = *static_cast<Seen *>(context);
    seen.port = port;
    seen.port_size = size;
    return 0x12345678;
}
void PortOut(Cpu &, unsigned port, unsigned size, unsigned value, void *context)
{
    auto &seen = *static_cast<Seen *>(context);
    seen.port = port;
    seen.port_size = size;
    seen.port_value = value;
}
unsigned Register(Cpu &cpu, int reg)
{
    unsigned value = 0;
    cpu.Get(reg, value);
    return value;
}
// A processor with code, data, a stack, flat segments, FS on a thread block
// and a region of gates that all hold HLT.
Cpu *Machine(Seen &seen, bool gate_code, bool pair = false)
{
    Cpu *cpu = nullptr;
    OK(CreateCpu(ProcessCpuBackend(), cpu, "test"));
    // The pair has to see every mapping, as it does in a process.
    if (pair) cpu = CreateDualCpu(cpu);
    OK(cpu->Map(Code, 0x2000, Prot::All));
    OK(cpu->Map(Data, 0x2000, Prot::Read | Prot::Write));
    OK(cpu->Map(Stack, StackBytes, Prot::Read | Prot::Write));
    OK(cpu->Map(Teb, 0x1000, Prot::Read | Prot::Write));
    OK(cpu->Map(Gdt, 0x1000, Prot::Read | Prot::Write));
    OK(cpu->Map(Gates, GateBytes, Prot::Read | Prot::Write));
    std::vector<unsigned char> halts(GateBytes, 0xf4);
    OK(cpu->Write(Gates, halts.data(), GateBytes));
    OK(cpu->Protect(Gates, GateBytes, Prot::Read | Prot::Exec));
    const unsigned long long descriptors[] = {
        0, 0x00cf9b000000ffffull, 0x00cf93000000ffffull,
        0xfffull | ((unsigned long long)(Teb & 0xffffff) << 16) | (0x93ull << 40) | (0x40ull << 48) |
            ((unsigned long long)(Teb >> 24) << 56)};
    OK(cpu->Write(Gdt, descriptors, sizeof descriptors));
    DescriptorTable gdt;
    gdt.base = Gdt;
    gdt.limit = sizeof descriptors - 1;
    OK(cpu->SetWide(Reg::Gdtr, &gdt));
    OK(cpu->Set(Reg::Cs, 0x08));
    for (int reg : {Reg::Ds, Reg::Es, Reg::Ss}) OK(cpu->Set(reg, 0x10));
    OK(cpu->Set(Reg::Fs, 0x18));
    OK(cpu->Set(Reg::Esp, Stack + StackBytes - 0x100));
    const unsigned self = Teb;
    OK(cpu->Write(Teb + 0x18, &self, 4));
    OK(cpu->SetGateHook(Gates, Gates + GateBytes - 1, Gate, &seen));
    OK(cpu->SetFaultHook(Fault, &seen));
    OK(cpu->SetInterruptHook(Interrupt, &seen));
    OK(cpu->SetPortHooks(PortIn, PortOut, &seen));
    if (gate_code) OK(cpu->SetGateCodeExecution(true));
    return cpu;
}
unsigned Go(Cpu &cpu, const Asm &code, unsigned until = 0, unsigned instructions = 0)
{
    OK(cpu.Write(code.base, code.b.data(), unsigned(code.b.size())));
    OK(cpu.Set(Reg::Esp, Stack + StackBytes - 0x100));
    return cpu.Run(code.base, until, instructions);
}

void Basics(bool gate_code)
{
    Seen seen;
    Cpu *cpu = Machine(seen, gate_code);
    CHECK(cpu->Backend() == CpuBackend::Native && cpu->Runs16Bit() == hypervisor);
    // Memory, a call of a gate that stops, and the registers afterwards.
    unsigned value = 37;
    OK(cpu->Write(Data, &value, 4));
    Asm sum;
    sum.mov_eax(5).raw({0x03, 0x05}).d32(Data).store_eax(Data + 4).call(Gates + 0x20).raw({0x40});
    OK(Go(*cpu, sum));
    CHECK(seen.gates.size() == 1 && seen.gates[0] == Gates + 0x20);
    CHECK(Register(*cpu, Reg::Eax) == 42 && Register(*cpu, Reg::Eip) == Gates + 0x20);
    CHECK(Register(*cpu, Reg::Esp) == Stack + StackBytes - 0x104);
    OK(cpu->Read(Data + 4, &value, 4));
    CHECK(value == 42);
    OK(cpu->Read(Stack + StackBytes - 0x104, &value, 4));
    CHECK(value == sum.here() - 1);
    // A gate that answers and returns: the guest goes on, a thousand times.
    seen = {};
    seen.gate_returns = true;
    Asm loop;
    loop.mov_ecx(1000).raw({0x31, 0xc0});
    const unsigned top = loop.here();
    loop.raw({0x40}).call(Gates + 0x40).raw({0x49, 0x75, (unsigned char)(top - (loop.here() + 3))});
    loop.jmp(Gates + 0x60);
    seen.in_gate = [](Cpu &cpu, unsigned address) {
        if (address == Gates + 0x60) cpu.RequestStop();
    };
    OK(Go(*cpu, loop));
    CHECK(seen.gates.size() == 1001 && seen.gates[999] == Gates + 0x40 && seen.gates.back() == Gates + 0x60);
    CHECK(Register(*cpu, Reg::Eax) == 1000 && Register(*cpu, Reg::Ecx) == 0);
    // `until` at a gate ends the run without the hook; elsewhere too.
    seen = {};
    Asm to_gate;
    to_gate.mov_eax(7).jmp(Gates + 0x80);
    OK(Go(*cpu, to_gate, Gates + 0x80));
    CHECK(seen.gates.empty() && Register(*cpu, Reg::Eax) == 7 && Register(*cpu, Reg::Eip) == Gates + 0x80);
    Asm counted;
    counted.raw({0x31, 0xc0, 0x40, 0x40, 0x40, 0x40, 0x40}).jmp(Gates);
    OK(Go(*cpu, counted, Code + 5));
    CHECK(Register(*cpu, Reg::Eax) == 3 && Register(*cpu, Reg::Eip) == Code + 5);
    OK(Go(*cpu, counted, 0, 3));
    CHECK(Register(*cpu, Reg::Eax) == 2 && Register(*cpu, Reg::Eip) == Code + 4);
    // FS reaches the thread block.
    seen = {};
    Asm fs;
    fs.raw({0x64, 0xa1}).d32(0x18).jmp(Gates);
    OK(Go(*cpu, fs));
    CHECK(Register(*cpu, Reg::Eax) == Teb);
    // And it still does after Windows took its base away many times.
    Asm many;
    many.mov_ecx(60000000);
    const unsigned again = many.here();
    many.raw({0x64, 0xa1}).d32(0x18).raw({0x3d}).d32(Teb).raw({0x75, 0x03, 0x49, 0x75, (unsigned char)(again - (many.here() + 5))});
    many.jmp(Gates);
    OK(Go(*cpu, many));
    CHECK(Register(*cpu, Reg::Ecx) == 0 && Register(*cpu, Reg::Eax) == Teb);
    // PUSH FS, POP FS loads the selector of Windows again and loses the base.
    Asm reload;
    reload.raw({0x0f, 0xa0, 0x0f, 0xa1, 0x64, 0xa1}).d32(0x18).jmp(Gates);
    OK(Go(*cpu, reload));
    CHECK(Register(*cpu, Reg::Eax) == Teb);
    // The floating point state both ways.
    Asm fp;
    fp.raw({0xd9, 0xe8, 0xd9, 0xe8, 0xde, 0xc1}); // fld1, fld1, faddp
    fp.raw({0x0f, 0x28, 0xc1});                   // movaps xmm0, xmm1
    fp.jmp(Gates);
    const float four[4] = {1.5f, 2.5f, 3.5f, 4.5f};
    unsigned char wide[16];
    memcpy(wide, four, 16);
    OK(cpu->SetWide(Reg::Xmm1, wide));
    OK(cpu->Set(Reg::Fpcw, 0x27f));
    OK(Go(*cpu, fp));
    memset(wide, 0, sizeof wide);
    OK(cpu->GetWide(Reg::Xmm0, wide));
    CHECK(!memcmp(wide, four, 16));
    const unsigned top_of_stack = (Register(*cpu, Reg::Fpsw) >> 11) & 7;
    OK(cpu->GetWide(Reg::Fp0 + top_of_stack, wide));
    const unsigned char two[10] = {0, 0, 0, 0, 0, 0, 0, 0x80, 0x00, 0x40};
    CHECK(!memcmp(wide, two, 10) && Register(*cpu, Reg::Fpcw) == 0x27f);
    CHECK(((Register(*cpu, Reg::Fptag) >> (top_of_stack * 2)) & 3) == 0);
    OK(cpu->Set(Reg::Fptag, 0xffff));
    // A context brings a whole state back.
    CpuContext *context = nullptr;
    OK(cpu->NewContext(context));
    OK(cpu->Set(Reg::Ebx, 0x1234));
    OK(cpu->Save(context));
    OK(cpu->Set(Reg::Ebx, 0));
    unsigned ebx = 1;
    OK(cpu->ContextGet(context, Reg::Ebx, ebx));
    CHECK(ebx == 0x1234 && Register(*cpu, Reg::Ebx) == 0);
    OK(cpu->Restore(context));
    CHECK(Register(*cpu, Reg::Ebx) == 0x1234);
    cpu->FreeContext(context);
    delete cpu;
}
void Faults()
{
    Seen seen;
    Cpu *cpu = Machine(seen, true);
    OK(cpu->Map(0x00800000, 0x1000, Prot::Read));
    OK(cpu->Map(0x00801000, 0x1000, Prot::None));
    struct Case { bool write; unsigned address, kind, error; } cases[] = {
        {true, 0x00800010, CpuFault::WriteProtected, CpuError::WriteProtected},
        {false, 0x00801010, CpuFault::ReadProtected, CpuError::ReadProtected},
        {true, 0x00801010, CpuFault::WriteProtected, CpuError::WriteProtected},
        {false, 0x00900010, CpuFault::ReadUnmapped, CpuError::ReadUnmapped},
        {true, 0x00900010, CpuFault::WriteUnmapped, CpuError::WriteUnmapped}};
    for (const auto &c : cases)
    {
        seen = {};
        Asm access;
        if (c.write) access.mov_eax(1).store_eax(c.address);
        else access.load_eax(c.address);
        access.jmp(Gates);
        const unsigned error = Go(*cpu, access);
        CHECK(error == c.error && seen.faults.size() == 1 && seen.faults[0] == c.address && seen.fault_kinds[0] == c.kind);
        CHECK(Register(*cpu, Reg::Eip) == Code + (c.write ? 5 : 0));
    }
    // Code that is not there, and code in a page without the right.
    seen = {};
    CHECK(cpu->Run(0x00a00000, 0) == CpuError::FetchUnmapped && seen.fault_kinds.back() == CpuFault::FetchUnmapped);
    Asm jump_data;
    jump_data.jmp(Data);
    CHECK(Go(*cpu, jump_data) == CpuError::FetchProtected && seen.faults.back() == Data);
    // A fault the hook repairs is tried again.
    seen = {};
    seen.repair = true;
    Asm repaired;
    repaired.mov_eax(0x55aa).store_eax(0x00900020).load_eax(0x00900020).jmp(Gates);
    OK(Go(*cpu, repaired));
    CHECK(seen.faults.size() == 1 && Register(*cpu, Reg::Eax) == 0x55aa);
    // Protect changes one page; unmapped and mapped again a page is empty.
    seen = {};
    OK(cpu->Protect(0x00800000, 0x1000, Prot::Read | Prot::Write));
    Asm now_writable;
    now_writable.mov_eax(0x77).store_eax(0x00800010).jmp(Gates);
    OK(Go(*cpu, now_writable));
    unsigned value = 0;
    OK(cpu->Read(0x00800010, &value, 4));
    CHECK(value == 0x77 && seen.faults.empty());
    OK(cpu->Unmap(0x00800000, 0x1000));
    CHECK(cpu->Read(0x00800010, &value, 4) == CpuError::ReadUnmapped);
    Asm gone;
    gone.load_eax(0x00800010).jmp(Gates);
    CHECK(Go(*cpu, gone) == CpuError::ReadUnmapped);
    OK(cpu->Map(0x00800000, 0x1000, Prot::Read | Prot::Write));
    OK(Go(*cpu, gone));
    CHECK(Register(*cpu, Reg::Eax) == 0);
    // Interrupts: INT n and INT3 stand behind the instruction, a division
    // by zero at it.
    seen = {};
    Asm int21;
    int21.raw({0xcd, 0x21}).jmp(Gates);
    OK(Go(*cpu, int21));
    CHECK(seen.interrupts.size() == 1 && seen.interrupts[0] == 0x21 && Register(*cpu, Reg::Eip) == Code + 2);
    seen = {};
    Asm int2e;
    int2e.mov_eax(0x107).raw({0xcd, 0x2e}).jmp(Gates);
    OK(Go(*cpu, int2e));
    CHECK(seen.interrupts.size() == 1 && seen.interrupts[0] == 0x2e && Register(*cpu, Reg::Eip) == Code + 7 &&
          Register(*cpu, Reg::Eax) == 0x107);
    seen = {};
    Asm int3;
    int3.raw({0x90, 0xcc}).jmp(Gates);
    OK(Go(*cpu, int3));
    CHECK(seen.interrupts.size() == 1 && seen.interrupts[0] == 3 && Register(*cpu, Reg::Eip) == Code + 2);
    seen = {};
    Asm divide;
    divide.raw({0x31, 0xd2, 0x31, 0xc9, 0xf7, 0xf1}).jmp(Gates);
    OK(Go(*cpu, divide));
    CHECK(seen.interrupts.size() == 1 && seen.interrupts[0] == 0 && Register(*cpu, Reg::Eip) == Code + 4);
    // Ports, and CLI and STI, which go on.
    seen = {};
    Asm ports;
    ports.raw({0xfa, 0xfb, 0xe4, 0x60, 0x66, 0xba, 0xf8, 0x03, 0xee}).jmp(Gates);
    OK(Go(*cpu, ports));
    CHECK((Register(*cpu, Reg::Eax) & 0xff) == 0x78 && seen.port == 0x3f8 && seen.port_size == 1 && seen.port_value == 0x78);
    CHECK(seen.gates.size() == 1);
    // A selector of the guest's own tables in a segment register.
    seen = {};
    Asm segment;
    segment.raw({0x66, 0xb8, 0x10, 0x00, 0x8e, 0xc0, 0x66, 0xb8, 0x18, 0x00, 0x8e, 0xe0, 0x64, 0xa1}).d32(0x18).jmp(Gates);
    OK(Go(*cpu, segment));
    CHECK(Register(*cpu, Reg::Eax) == Teb && Register(*cpu, Reg::Es) == 0x10 && Register(*cpu, Reg::Fs) == 0x18);
    // Code the guest writes over itself.
    seen = {};
    Asm patch;
    patch.raw({0xc6, 0x05}).d32(Code + 9).raw({0x09, 0x90}).mov_eax(1).jmp(Gates);
    OK(Go(*cpu, patch));
    CHECK(Register(*cpu, Reg::Eax) == 9);
    delete cpu;
}
void Slices()
{
    Seen seen;
    Cpu *cpu = Machine(seen, true);
    OK(cpu->SetTimeSliceHook(Tick, &seen));
    seen.stop_after_ticks = 5;
    Asm spin;
    spin.raw({0x40, 0xeb, 0xfd});
    const auto began = std::chrono::steady_clock::now();
    OK(Go(*cpu, spin));
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    CHECK(seen.ticks == 5 && took >= 5 && took < 2000 && Register(*cpu, Reg::Eax) > 1000);
    // A stop another thread asks for.
    OK(cpu->SetTimeSliceHook(nullptr, nullptr));
    std::thread stopper([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        cpu->RequestStop();
    });
    OK(Go(*cpu, spin));
    stopper.join();
    CHECK(Register(*cpu, Reg::Eip) >= Code && Register(*cpu, Reg::Eip) < Code + 3);
    delete cpu;
}
// The tick of the watchdog that arrives while Windows is at work on a fault
// or a single step of the guest: Windows reports it with the registers the
// watchdog set, and the engine has to take it for the guest's all the same.
void KickedFaults()
{
    Seen seen;
    Cpu *cpu = Machine(seen, true);
    Asm access, count;
    access.load_eax(0x00900010).jmp(Gates);
    count.raw({0x40, 0x40, 0x40, 0x40, 0x40, 0x40}).jmp(Gates);
    unsigned runs = 0, wrong = 0;
    const auto began = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - began < std::chrono::milliseconds(300))
    {
        seen.faults.clear();
        seen.fault_kinds.clear();
        ++runs;
        if (Go(*cpu, access) != CpuError::ReadUnmapped || seen.faults.size() != 1 || seen.faults[0] != 0x00900010 ||
            Register(*cpu, Reg::Eip) != Code)
            ++wrong;
        OK(cpu->Set(Reg::Eax, 0));
        if (Go(*cpu, count, 0, 3) || Register(*cpu, Reg::Eax) != 3 || Register(*cpu, Reg::Eip) != Code + 3) ++wrong;
    }
    CHECK(runs > 100 && !wrong);
    delete cpu;
}
void Turns()
{
    Seen seen[2];
    Cpu *cpu[2] = {Machine(seen[0], true), Machine(seen[1], true)};
    // A block of the host both show at different addresses, and bytes of
    // another kind that are copied.
    auto *block = static_cast<unsigned *>(WindowsSharedMemory::Allocate(0x2000));
    CHECK(block != nullptr);
    static unsigned plain[1024];
    OK(cpu[0]->MapHost(0x80000000, 0x2000, Prot::Read | Prot::Write, block));
    OK(cpu[1]->MapHost(0x80010000, 0x1000, Prot::Read | Prot::Write, block + 1024));
    OK(cpu[0]->MapHost(0x00c00000, 0x1000, Prot::Read | Prot::Write, plain));
    CHECK(cpu[0]->HostPointer(0x80001000, 16) == block + 1024 && cpu[0]->HostPointer(0x00c00000, 4) == plain);
    Asm bump[2] = {Asm(Code), Asm(Code)};
    // inc [own data]; inc [shared]; inc [copied]; jmp gate
    bump[0].raw({0xff, 0x05}).d32(Data).raw({0xff, 0x05}).d32(0x80001000).raw({0xff, 0x05}).d32(0x00c00000).jmp(Gates);
    bump[1].raw({0xff, 0x05}).d32(Data).raw({0xff, 0x05}).d32(0x80010000).jmp(Gates);
    unsigned start[2] = {100, 5000};
    for (int i = 0; i < 2; ++i) OK(cpu[i]->Write(Data, &start[i], 4));
    plain[0] = 7;
    for (int round = 0; round < 200; ++round)
        for (int i = 0; i < 2; ++i) OK(Go(*cpu[i], bump[i]));
    unsigned value[2] = {};
    for (int i = 0; i < 2; ++i) OK(cpu[i]->Read(Data, &value[i], 4));
    CHECK(value[0] == 300 && value[1] == 5200 && block[1024] == 400 && plain[0] == 207);
    SwitchCost cost = {};
    // The processors of the hypervisor do not share a place of the host.
    CHECK(hypervisor ? !cpu[0]->SwitchCosts(cost) : cpu[0]->SwitchCosts(cost) && cost.switches >= 399);
    // What the host writes the guest reads, in both kinds.
    block[1024] = 1000;
    plain[0] = 2000;
    OK(Go(*cpu[0], bump[0]));
    CHECK(block[1024] == 1001 && plain[0] == 2001);
    unsigned through = 0;
    OK(cpu[1]->Read(0x80010000, &through, 4));
    CHECK(through == 1001);
    through = 9;
    OK(cpu[0]->Write(0x00c00000, &through, 4));
    CHECK(plain[0] == 9);
    // A run of one processor inside a gate of the other.
    static Cpu *inner;
    static Asm *inner_code;
    inner = cpu[1];
    inner_code = &bump[1];
    seen[0] = {};
    seen[0].in_gate = [](Cpu &, unsigned) { OK(Go(*inner, *inner_code)); };
    OK(Go(*cpu[0], bump[0]));
    CHECK(block[1024] == 1003 && seen[0].gates.size() == 1 && seen[1].gates.size() == 201);
    // The write watch reports the first write to an armed page.
    Seen &watched = seen[0];
    watched = {};
    OK(cpu[0]->WatchWrites(Written, &watched));
    cpu[0]->RearmWrites(Data, 0x1000);
    Asm twice;
    twice.raw({0xff, 0x05}).d32(Data).raw({0xff, 0x05}).d32(Data + 8).jmp(Gates);
    OK(Go(*cpu[0], twice));
    CHECK(watched.writes.size() == 1 && watched.writes[0] == Data);
    OK(Go(*cpu[0], twice));
    CHECK(watched.writes.size() == 1);
    cpu[0]->RearmWrites(Data, 0x1000);
    OK(Go(*cpu[0], twice));
    CHECK(watched.writes.size() == 2);
    cpu[0]->UnwatchWrites();
    OK(cpu[0]->Unmap(0x80000000, 0x1000));
    OK(Go(*cpu[0], bump[0]));
    CHECK(block[1024] == 1004);
    delete cpu[0];
    OK(Go(*cpu[1], bump[1]));
    CHECK(block[1024] == 1005);
    delete cpu[1];
    CHECK(WindowsSharedMemory::Free(block));
}
// A block of the host that goes, and another one that comes to the same
// address: the guest reads the new one. Windows gives the number of a closed
// handle to the next one, so the engine cannot tell the blocks apart by it.
void Blocks()
{
    Seen seen;
    Cpu *cpu = Machine(seen, true);
    Asm read;
    read.load_eax(0x80000000).jmp(Gates);
    for (unsigned round = 0; round < 8; ++round)
    {
        auto *block = static_cast<unsigned *>(WindowsSharedMemory::Allocate(0x1000));
        CHECK(block != nullptr);
        block[0] = 0x5000 + round;
        OK(cpu->MapHost(0x80000000, 0x1000, Prot::Read | Prot::Write, block));
        OK(Go(*cpu, read));
        CHECK(Register(*cpu, Reg::Eax) == 0x5000 + round);
        OK(cpu->Unmap(0x80000000, 0x1000));
        CHECK(WindowsSharedMemory::Free(block));
    }
    delete cpu;
}
// The guest's own code selector in DS, as a scanner of AntiVir has it to read
// the memory of DOS: the processor holds the code selector of Windows there,
// the registers of the guest name its own, and the next entry keeps it.
void Segments()
{
    Seen seen;
    Cpu *cpu = Machine(seen, true);
    const unsigned value = 0x600d;
    OK(cpu->Write(Data + 0x80, &value, 4));
    Asm code_in_ds;
    code_in_ds.raw({0x0e, 0x1f}).jmp(Gates); // push cs; pop ds
    OK(Go(*cpu, code_in_ds));
    CHECK(Register(*cpu, Reg::Ds) == 0x08 && Register(*cpu, Reg::Es) == 0x10);
    Asm read;
    read.load_eax(Data + 0x80).raw({0x8c, 0xd9}).jmp(Gates); // mov ecx, ds
    OK(Go(*cpu, read));
    CHECK(Register(*cpu, Reg::Eax) == 0x600d && Register(*cpu, Reg::Ds) == 0x08 &&
          cpu->GuestSelector(Register(*cpu, Reg::Ecx) & 0xffff) == 0x08 && cpu->GuestSelector(0x2b) == (hypervisor ? 0x2bu : 0x10u));
    Asm stack_in_ds;
    stack_in_ds.raw({0x16, 0x1f}).jmp(Gates); // push ss; pop ds
    OK(Go(*cpu, stack_in_ds));
    CHECK(Register(*cpu, Reg::Ds) == 0x10);
    delete cpu;
}
// A device that answers 41h and notes what is written to it.
void DeviceBytes(void *context, unsigned address, unsigned char *data, unsigned size, bool write)
{
    auto &seen = *static_cast<Seen *>(context);
    if (write)
    {
        unsigned value = 0;
        memcpy(&value, data, size < 4 ? size : 4);
        seen.port = address;
        seen.port_value = value;
        return;
    }
    const unsigned value = 0x41;
    memset(data, 0, size);
    memcpy(data, &value, size < 4 ? size : 4);
}
// 16-bit code of a 32-bit process runs on the second engine of the pair,
// over the same bytes.
void Pair()
{
    Seen seen;
    Cpu *cpu = Machine(seen, true, true);
    CHECK(cpu->Runs16Bit() && cpu->Backend() == CpuBackend::Native);
    // An LDT with a 16-bit code segment over the code page and a 16-bit
    // data segment over the data page.
    constexpr unsigned Ldt = Gdt + 0x800;
    const unsigned long long ldt[] = {
        0xffffull | ((unsigned long long)(Code & 0xffffff) << 16) | (0xfbull << 40) | ((unsigned long long)(Code >> 24) << 56),
        0xffffull | ((unsigned long long)(Data & 0xffffff) << 16) | (0xf3ull << 40) | ((unsigned long long)(Data >> 24) << 56)};
    OK(cpu->Write(Ldt, ldt, sizeof ldt));
    DescriptorTable table;
    table.base = Ldt;
    table.limit = sizeof ldt - 1;
    OK(cpu->SetWide(Reg::Ldtr, &table));
    // 32-bit code first, then 16-bit code that adds to what it left.
    Asm flat;
    flat.mov_eax(0x1111).store_eax(Data + 0x40).jmp(Gates);
    OK(Go(*cpu, flat));
    CHECK(Register(*cpu, Reg::Eax) == 0x1111);
    // mov ax,[0x40]; add ax,0x2222; mov [0x44],ax
    const unsigned char sixteen[] = {0xa1, 0x40, 0x00, 0x05, 0x22, 0x22, 0xa3, 0x44, 0x00, 0xf4};
    OK(cpu->Write(Code + 0x100, sixteen, sizeof sixteen));
    CpuContext *flat_state = nullptr;
    OK(cpu->NewContext(flat_state));
    OK(cpu->Save(flat_state));
    OK(cpu->Set(Reg::Cs, 0x07));
    OK(cpu->Set(Reg::Ds, 0x0f));
    const unsigned error = cpu->Run(0x100, 0, 3);
    unsigned value = 0;
    OK(cpu->Read(Data + 0x44, &value, 4));
    if (error) printf("16-bit run: %s\n", CpuErrorText(error));
    CHECK(error == CpuError::Ok && value == 0x3333);
    // And flat code again sees what the 16-bit code wrote.
    OK(cpu->Restore(flat_state));
    cpu->FreeContext(flat_state);
    Asm after;
    after.load_eax(Data + 0x44).jmp(Gates);
    OK(Go(*cpu, after));
    CHECK(Register(*cpu, Reg::Eax) == 0x3333);
    // Memory of a device, which the direct engine cannot serve in place:
    // the second engine runs the instruction, and the first goes on.
    seen = {};
    OK(cpu->MapDevice(0xa0000000, 0x10000, DeviceBytes, &seen));
    Asm device;
    device.load_eax(0xa0000010).raw({0x40}).store_eax(0xa0000014).raw({0x40}).jmp(Gates);
    OK(Go(*cpu, device));
    CHECK(Register(*cpu, Reg::Eax) == 0x43 && seen.port == 0xa0000014 && seen.port_value == 0x42 && seen.gates.size() == 1 &&
          !(Register(*cpu, Reg::Eflags) & 0x100));
    delete cpu;
}
// What only the engine in the hypervisor does.
void Hypervisor()
{
    // 16-bit code in ring 3: memory through its data segment, INT 21h, the
    // ports, and a far jump to a gate.
    {
        Seen seen;
        Cpu *cpu = Machine(seen, true);
        constexpr unsigned Ldt = Gdt + 0x800;
        auto segment = [](unsigned base, unsigned type) {
            return 0xffffull | ((unsigned long long)(base & 0xffffff) << 16) | ((unsigned long long)type << 40) |
                   ((unsigned long long)(base >> 24) << 56);
        };
        const unsigned long long ldt[] = {segment(Code, 0xfb), segment(Data, 0xf3), segment(Gates, 0xfb)};
        OK(cpu->Write(Ldt, ldt, sizeof ldt));
        DescriptorTable table;
        table.base = Ldt;
        table.limit = sizeof ldt - 1;
        OK(cpu->SetWide(Reg::Ldtr, &table));
        const unsigned start = 0x1111;
        OK(cpu->Write(Data + 0x40, &start, 4));
        // mov ax,[0x40]; add ax,0x2222; mov [0x44],ax; int 0x21; in al,0x60; out 0x70,al; push ax; jmp 0x17:0x0030
        const unsigned char sixteen[] = {0xa1, 0x40, 0x00, 0x05, 0x22, 0x22, 0xa3, 0x44, 0x00, 0xcd, 0x21,
                                         0xe4, 0x60, 0xe6, 0x70, 0x50, 0xea, 0x30, 0x00, 0x17, 0x00};
        OK(cpu->Write(Code + 0x100, sixteen, sizeof sixteen));
        OK(cpu->Set(Reg::Cs, 0x07));
        OK(cpu->Set(Reg::Ds, 0x0f));
        OK(cpu->Set(Reg::Ss, 0x0f));
        OK(cpu->Set(Reg::Esp, 0x1000));
        unsigned error = cpu->Run(0x100, 0, 0);
        unsigned value = 0;
        OK(cpu->Read(Data + 0x44, &value, 4));
        CHECK(error == CpuError::Ok && value == 0x3333 && seen.interrupts.size() == 1 && seen.interrupts[0] == 0x21 &&
              Register(*cpu, Reg::Eip) == 0x10b && Register(*cpu, Reg::Cs) == 0x07);
        error = cpu->Run(0x10b, 0, 0);
        unsigned short pushed = 0;
        OK(cpu->Read(Data + 0xffe, &pushed, 2));
        CHECK(error == CpuError::Ok && seen.port == 0x70 && seen.port_size == 1 && seen.port_value == 0x78 && pushed == 0x3378);
        CHECK(seen.gates.size() == 1 && seen.gates[0] == Gates + 0x30 && Register(*cpu, Reg::Cs) == 0x17 &&
              Register(*cpu, Reg::Eip) == 0x30 && (Register(*cpu, Reg::Esp) & 0xffff) == 0xffe);
        delete cpu;
    }
    // The floating point state of two processors that share the virtual one.
    {
        Seen seen[2];
        Cpu *cpu[2] = {Machine(seen[0], true), Machine(seen[1], true)};
        Asm one, pi, twice;
        one.raw({0xd9, 0xe8}).jmp(Gates);   // fld1
        pi.raw({0xd9, 0xeb}).jmp(Gates);    // fldpi
        twice.raw({0xd8, 0xc0}).jmp(Gates); // fadd st0,st0
        OK(Go(*cpu[0], one));
        OK(Go(*cpu[1], pi));
        // The register at the top of the stack: the first push fills the
        // last one.
        unsigned char value[2][16] = {};
        CHECK(((Register(*cpu[0], Reg::Fpsw) >> 11) & 7) == 7 && ((Register(*cpu[1], Reg::Fpsw) >> 11) & 7) == 7);
        OK(cpu[0]->GetWide(Reg::Fp7, value[0]));
        CHECK(value[0][7] == 0x80 && value[0][8] == 0xff && value[0][9] == 0x3f && (Register(*cpu[0], Reg::Fptag) >> 14) == 0);
        OK(Go(*cpu[0], twice));
        OK(cpu[0]->GetWide(Reg::Fp7, value[0]));
        OK(cpu[1]->GetWide(Reg::Fp7, value[1]));
        CHECK(value[0][7] == 0x80 && value[0][8] == 0x00 && value[0][9] == 0x40);
        CHECK(value[1][7] == 0xc9 && value[1][8] == 0x00 && value[1][9] == 0x40);
        for (Cpu *each : cpu) delete each;
    }
    // A gate range that every entry has to leave the guest at, with a gate
    // that holds code: the hook sees it, and returns for it.
    {
        Seen seen;
        Cpu *cpu = Machine(seen, false);
        const unsigned char nop = 0x90;
        OK(cpu->Write(Gates + 0x40, &nop, 1));
        seen.gate_returns = true;
        Asm call;
        call.call(Gates + 0x40).raw({0x40}).call(Gates + 0x1040).raw({0x40});
        OK(cpu->Set(Reg::Eax, 0));
        OK(Go(*cpu, call, Code + 12));
        CHECK(seen.gates.size() == 2 && seen.gates[0] == Gates + 0x40 && seen.gates[1] == Gates + 0x1040 &&
              Register(*cpu, Reg::Eax) == 2);
        delete cpu;
    }
    // Gates that are RET stubs, as the TrueType machine has them: the hook
    // sees each before it runs, and the return is the stub's own.
    {
        Seen seen;
        Cpu *cpu = Machine(seen, false);
        const unsigned char stub[] = {0xc2, 0x04, 0x00};
        OK(cpu->Write(Gates + 0x50, stub, sizeof stub));
        OK(cpu->SetReturnGateExecution(true));
        struct Keep { static void Gate(Cpu &cpu, unsigned address, void *context)
        {
            auto &seen = *static_cast<Seen *>(context);
            seen.gates.push_back(address);
            if (address == Gates) cpu.Stop();
            else cpu.Set(Reg::Ecx, 0x77);
        } };
        OK(cpu->SetGateHook(Gates, Gates + GateBytes - 1, Keep::Gate, &seen));
        Asm call;
        call.raw({0x6a, 0x05}).call(Gates + 0x50).raw({0x41}).jmp(Gates); // push 5; call stub; inc ecx
        OK(Go(*cpu, call));
        CHECK(seen.gates.size() == 2 && seen.gates[0] == Gates + 0x50 && seen.gates[1] == Gates && Register(*cpu, Reg::Ecx) == 0x78 &&
              Register(*cpu, Reg::Esp) == Stack + StackBytes - 0x100);
        delete cpu;
    }
    // A jump to an address without memory: the fault names the address,
    // not its page.
    {
        Seen seen;
        Cpu *cpu = Machine(seen, true);
        Asm away;
        away.jmp(0x00900e00);
        const unsigned error = Go(*cpu, away);
        CHECK(error == CpuError::FetchUnmapped && seen.faults.size() == 1 && seen.faults[0] == 0x00900e00 &&
              seen.fault_kinds[0] == CpuFault::FetchUnmapped && Register(*cpu, Reg::Eip) == 0x00900e00);
        delete cpu;
    }
    // Memory of a device: Windows runs the instruction against the host.
    {
        Seen seen;
        Cpu *cpu = Machine(seen, true);
        OK(cpu->MapDevice(0xa0000000, 0x10000, DeviceBytes, &seen));
        Asm device;
        device.load_eax(0xa0000010).raw({0x40}).store_eax(0xa0000014).jmp(Gates);
        OK(Go(*cpu, device));
        CHECK(Register(*cpu, Reg::Eax) == 0x42 && seen.port == 0xa0000014 && seen.port_value == 0x42 && seen.gates.size() == 1);
        delete cpu;
    }
    // CPUID in steps, without a stack, as the runtime asks its processor.
    {
        Seen seen;
        Cpu *cpu = Machine(seen, true);
        Asm query;
        query.mov_eax(0).raw({0x0f, 0xa2});
        OK(cpu->Write(Code, query.b.data(), unsigned(query.b.size())));
        OK(cpu->Set(Reg::Esp, 0));
        OK(cpu->Run(Code, Code + 7, 2));
        CHECK(Register(*cpu, Reg::Eip) == Code + 7 && Register(*cpu, Reg::Eax) >= 1 && Register(*cpu, Reg::Ebx) != 0);
        delete cpu;
    }
    // More processors than a first logon has, all alive at once.
    {
        static Seen seen[200];
        std::vector<Cpu *> all;
        for (unsigned i = 0; i < 200; ++i) all.push_back(Machine(seen[i], true));
        unsigned wrong = 0;
        for (unsigned round = 0; round < 2; ++round)
            for (unsigned i = 0; i < 200; ++i)
            {
                Asm add;
                add.load_eax(Data).raw({0x05}).d32(i + 1).store_eax(Data).jmp(Gates);
                if (Go(*all[i], add)) ++wrong;
            }
        for (unsigned i = 0; i < 200; ++i)
        {
            unsigned value = 0;
            OK(all[i]->Read(Data, &value, 4));
            if (value != 2 * (i + 1)) ++wrong;
            delete all[i];
        }
        CHECK(!wrong);
    }
}
} // namespace

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    const char *engine = getenv("NEO98_CPU");
    hypervisor = engine && !strcmp(engine, "hv");
    // native+hv: the direct engine, with the one in the hypervisor as the
    // second engine of the pair.
    const bool both = engine && !strcmp(engine, "native+hv");
    Cpu *probe = nullptr;
    if (ProcessCpuBackend() != CpuBackend::Native || CreateCpu(CpuBackend::Native, probe) != CpuError::Ok)
    {
        printf("CPU WINDOWS DIRECT: no engine (NEO98_CPU=native or hv on a Windows x64 host)\n");
        return hypervisor ? 77 : 1;
    }
    if (both && SegmentedCpuBackend() != CpuBackend::Segmented)
    {
        printf("CPU WINDOWS PAIR: no engine in the hypervisor\n");
        return 77;
    }
    delete probe;
    Basics(false);
    Basics(true);
    Faults();
    Slices();
    KickedFaults();
    Turns();
    Blocks();
    Segments();
    Pair();
    if (hypervisor) Hypervisor();
    if (failures)
    {
        printf("CPU WINDOWS %s FAILED: %u of %u checks\n", hypervisor ? "HYPERVISOR" : both ? "PAIR" : "DIRECT", failures, checks);
        return 1;
    }
    printf("CPU WINDOWS %s PASS checks=%u\n", hypervisor ? "HYPERVISOR" : both ? "PAIR" : "DIRECT", checks);
    return 0;
}
