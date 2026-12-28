// SPDX-License-Identifier: GPL-2.0-or-later
// The way of the Windows host between its own 64-bit code and the 32-bit
// code of a guest that runs on the processor itself
// (tools/host_windows/direct_cpu.cpp). The guest runs on the 32-bit code
// segment 64-bit Windows keeps for its 32-bit programs (23h); an IRETQ goes
// there, and a far call to the 64-bit code segment (33h) that the engine put
// into every gate comes back. R12 holds the frame while the guest runs: 32-bit
// code has no way to name it.
//
// The offsets are those of DirectFrame in direct_cpu.cpp.
#define F_GPR 0
#define F_IP 64
#define F_FLAGS 72
#define F_GATE 80
#define F_HOST_SP 128
#define F_HOST_FS 136
#define F_GUEST_FS 144
#define F_EVENT 152
#define F_HOST_GS 160
#define F_GUEST_DS 192
#define F_GUEST_ES 200
#define F_HOST_FP 256
#define F_GUEST_FP 768

    .intel_syntax noprefix
    .text

// void neo98_windirect_enter(DirectFrame *frame): runs the guest from the
// registers of the frame and returns when it comes back, by a gate (event
// 1) or because the exception handler or the watchdog sent the thread to
// neo98_windirect_finish.
    .globl neo98_windirect_enter
    .p2align 4
neo98_windirect_enter:
    push rbx
    push rbp
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    mov r12, rcx
    fxsave64 [r12 + F_HOST_FP]
    mov [r12 + F_HOST_SP], rsp
    rdfsbase rax
    mov [r12 + F_HOST_FS], rax
    rdgsbase rax
    mov [r12 + F_HOST_GS], rax
    fxrstor [r12 + F_GUEST_FP]
// The exception handler continues here after a fault it settled itself: the
// registers of the guest are in the frame, its floating point state is the
// processor's already, and RSP is the host's stack of this run.
    .globl neo98_windirect_resume
neo98_windirect_resume:
    // The data segments of the guest: the flat one of Windows (2Bh), or its
    // code segment (23h) where the guest has its own code selector there.
    // They are mostly what the frame asks for already.
    mov eax, [r12 + F_GUEST_DS]
    mov ecx, ds
    cmp ax, cx
    je 1f
    mov ds, eax
1:  mov eax, [r12 + F_GUEST_ES]
    mov ecx, es
    cmp ax, cx
    je 2f
    mov es, eax
2:  mov rax, [r12 + F_GUEST_FS]
    wrfsbase rax
    push 0x2b
    push qword ptr [r12 + F_GPR + 32]
    push qword ptr [r12 + F_FLAGS]
    push 0x23
    push qword ptr [r12 + F_IP]
    mov eax, [r12 + F_GPR]
    mov ecx, [r12 + F_GPR + 8]
    mov edx, [r12 + F_GPR + 16]
    mov ebx, [r12 + F_GPR + 24]
    mov ebp, [r12 + F_GPR + 40]
    mov esi, [r12 + F_GPR + 48]
    mov edi, [r12 + F_GPR + 56]
    iretq

// The far call of a gate arrives here through the jump at the bridge address
// (five bytes below 4 GiB: jmp [r12 + F_GATE]). RSP is the guest's stack with
// the return address and the code segment of the call on it.
    .globl neo98_windirect_gate
    .p2align 4
neo98_windirect_gate:
    mov [r12 + F_GPR], rax
    mov [r12 + F_GPR + 8], rcx
    mov [r12 + F_GPR + 16], rdx
    mov [r12 + F_GPR + 24], rbx
    mov [r12 + F_GPR + 32], rsp
    mov [r12 + F_GPR + 40], rbp
    mov [r12 + F_GPR + 48], rsi
    mov [r12 + F_GPR + 56], rdi
    mov qword ptr [r12 + F_EVENT], 1
    mov rsp, [r12 + F_HOST_SP]
    pushfq
    pop qword ptr [r12 + F_FLAGS]
// The exception handler and the watchdog send the thread here with the
// registers of the guest in the frame, R12 the frame and RSP the host's
// stack of this run.
    .globl neo98_windirect_finish
neo98_windirect_finish:
    // What the guest left in DS and ES. Windows does not tell: its context
    // names 2Bh for both whatever they hold.
    mov eax, ds
    mov [r12 + F_GUEST_DS], rax
    mov eax, es
    mov [r12 + F_GUEST_ES], rax
    fxsave [r12 + F_GUEST_FP]
    mov rax, [r12 + F_HOST_GS]
    wrgsbase rax
    mov rax, [r12 + F_HOST_FS]
    wrfsbase rax
    fxrstor64 [r12 + F_HOST_FP]
    cld
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    ret
