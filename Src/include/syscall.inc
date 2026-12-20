%ifndef _SYSCALL_INC_
%define _SYSCALL_INC_

;---------------------------------
; System call entry (INT 0x80) and module call entry (INT 0x81),
; QKernel only
;
; qos::syscall::init (Src/cpp/kernel/syscalls/syscall.cpp) points IDT vector 0x80
; here, with DPL 3 so ring 3 may use INT 0x80. The CPU arrives with
; interrupts disabled (interrupt gate); from ring 3 it has already
; switched to the kernel stack from the TSS.
;
; Both save every register and DS/ES, load the kernel data segments, call
;   QOS_C_CALL void syscall_handler(qos::syscall::Frame *frame)
;   QOS_C_CALL void module_call_handler(qos::syscall::Frame *frame)
; and return with IRET. The handler's changes to the frame (EAX: the
; return value) end up in the caller's registers. qos::symbols::init
; (Src/cpp/kernel/loading/symbols.cpp) installs vector 0x81.
;
; Assembled as 64-bit code (long mode, Docs/LongMode.md) PUSHAD, PUSH DS/ES
; and IRETD don't exist: the stub saves RAX..R15 itself, leaves DS and ES
; alone (64-bit code ignores them, a 32-bit program keeps its own) and
; returns with IRETQ. Its frame, from RSP up: R15 .. R8, RDI, RSI, RBP,
; RBX, RDX, RCX, RAX, then the CPU's RIP, CS, RFLAGS, RSP, SS (15 + 5
; quadwords: RSP stays 16-byte aligned for the call).
;---------------------------------

GLOBAL SYSCALL_ENTRY
GLOBAL MODULE_CALL_ENTRY
EXTERN syscall_handler
EXTERN module_call_handler

%define SYSCALL_DATA_SELECTOR	0x20	; kernel data

; SYSCALL_STUB handler: the common entry code, calling handler
%macro SYSCALL_STUB 1
%if __?BITS?__ == 64
	PUSH RAX
	PUSH RCX
	PUSH RDX
	PUSH RBX
	PUSH RBP
	PUSH RSI
	PUSH RDI
	PUSH R8
	PUSH R9
	PUSH R10
	PUSH R11
	PUSH R12
	PUSH R13
	PUSH R14
	PUSH R15

	CLD				; a program's DF: the kernel's string instructions go up
	MOV RDI, RSP			; qos::syscall::Frame *
	CALL %1

	POP R15
	POP R14
	POP R13
	POP R12
	POP R11
	POP R10
	POP R9
	POP R8
	POP RDI
	POP RSI
	POP RBP
	POP RBX
	POP RDX
	POP RCX
	POP RAX
	IRETQ
%else
	PUSHAD				; EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI
	PUSH DS
	PUSH ES

	MOV AX, SYSCALL_DATA_SELECTOR
	MOV DS, AX
	MOV ES, AX

	CLD				; a program's DF: the kernel's string instructions go up
	MOV EAX, ESP			; qos::syscall::Frame *
	CALL %1

	POP ES
	POP DS
	POPAD
	IRETD
%endif
%endmacro

SYSCALL_ENTRY:
	SYSCALL_STUB syscall_handler

%if __?BITS?__ == 64
;---------------------------------
; The SYSCALL instruction (64-bit only: Linux programs make their system
; calls with it, bin/linux takes them; qos::syscall::prepare_core points
; LSTAR here). The CPU arrives in ring 0 with RCX = the caller's RIP, R11
; = its RFLAGS, IF clear (FMASK), and RSP still the caller's: the kernel
; stack comes from this core's TSS, reached through KERNEL_GS_BASE (SWAPGS):
; its RSP0, and RSP2 (no ring 2) to keep the caller's RSP for a moment.
; It builds the frame an INT 0x80 from ring 3 has, and goes on as that.
;---------------------------------
GLOBAL SYSCALL_INSTRUCTION_ENTRY

%define TSS_RSP0		4
%define TSS_RSP2		20
%define SYSCALL_USER_CODE	0x1B	; gdt::USER_CODE | 3
%define SYSCALL_USER_DATA	0x2B	; gdt::USER_DATA | 3

SYSCALL_INSTRUCTION_ENTRY:
	SWAPGS
	MOV [GS:TSS_RSP2], RSP
	MOV RSP, [GS:TSS_RSP0]
	PUSH SYSCALL_USER_DATA		; SS
	PUSH QWORD [GS:TSS_RSP2]	; RSP
	PUSH R11			; RFLAGS
	PUSH SYSCALL_USER_CODE		; CS
	PUSH RCX			; RIP
	SWAPGS
	SYSCALL_STUB syscall_handler
%endif

MODULE_CALL_ENTRY:
	SYSCALL_STUB module_call_handler
;---------------------------------


%endif
