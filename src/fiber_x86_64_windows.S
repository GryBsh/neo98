// SPDX-License-Identifier: GPL-2.0-or-later
// Cooperative contexts for the Windows x64 calling convention. The slots are
// those of fiber_x86_64.S (10, 11 and 12 the frame, continuation and stack of
// Fiber::SavedFrame), with RDI and RSI in 5 and 6, which Windows has the
// callee keep, and the stack bounds of the thread block in 7 to 9. XMM6 to
// XMM15 lie below the stack pointer the context goes on with.
.text
.p2align 4
.globl neo98_switch_context
.def neo98_switch_context; .scl 2; .type 32; .endef
neo98_switch_context:
    leaq 8(%rsp), %rax
    subq $168, %rsp
    movups %xmm6, -176(%rax)
    movups %xmm7, -160(%rax)
    movups %xmm8, -144(%rax)
    movups %xmm9, -128(%rax)
    movups %xmm10, -112(%rax)
    movups %xmm11, -96(%rax)
    movups %xmm12, -80(%rax)
    movups %xmm13, -64(%rax)
    movups %xmm14, -48(%rax)
    movups %xmm15, -32(%rax)
    movq %rbx, 0(%rcx)
    movq %r12, 8(%rcx)
    movq %r13, 16(%rcx)
    movq %r14, 24(%rcx)
    movq %r15, 32(%rcx)
    movq %rdi, 40(%rcx)
    movq %rsi, 48(%rcx)
    movq %gs:0x08, %r8
    movq %r8, 56(%rcx)
    movq %gs:0x10, %r8
    movq %r8, 64(%rcx)
    movq %gs:0x1478, %r8
    movq %r8, 72(%rcx)
    movq %rbp, 80(%rcx)
    movq -8(%rax), %r8
    movq %r8, 88(%rcx)
    movq %rax, 96(%rcx)
    stmxcsr 176(%rcx)
    fnstcw 184(%rcx)
    movq 96(%rdx), %rax
    movups -176(%rax), %xmm6
    movups -160(%rax), %xmm7
    movups -144(%rax), %xmm8
    movups -128(%rax), %xmm9
    movups -112(%rax), %xmm10
    movups -96(%rax), %xmm11
    movups -80(%rax), %xmm12
    movups -64(%rax), %xmm13
    movups -48(%rax), %xmm14
    movups -32(%rax), %xmm15
    movq 0(%rdx), %rbx
    movq 8(%rdx), %r12
    movq 16(%rdx), %r13
    movq 24(%rdx), %r14
    movq 32(%rdx), %r15
    movq 40(%rdx), %rdi
    movq 48(%rdx), %rsi
    movq 56(%rdx), %r8
    movq %r8, %gs:0x08
    movq 64(%rdx), %r8
    movq %r8, %gs:0x10
    movq 72(%rdx), %r8
    movq %r8, %gs:0x1478
    movq 80(%rdx), %rbp
    ldmxcsr 176(%rdx)
    fldcw 184(%rdx)
    movq %rax, %rsp
    jmp *88(%rdx)
.p2align 4
.globl neo98_fiber_entry
.def neo98_fiber_entry; .scl 2; .type 32; .endef
neo98_fiber_entry:
    subq $40, %rsp
    movq %rbx, %rcx
    call neo98_fiber_run
    ud2
