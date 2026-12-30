%ifndef _IRQ_INC_
%define _IRQ_INC_

;---------------------------------
; Hardware interrupt entry stubs, QKernel only
;
; Unlike the exception stubs (idt.inc), these return: IRQ_COMMON saves
; every register and DS/ES, loads the kernel data segments, calls
;   QOS_C_CALL void irq_handler(std::uint32_t vector, qos::irq::Interrupted *interrupted)
; (interrupted: what the CPU pushed; changed, IRET goes there)
; (Src/cpp/kernel/interrupts/irq.cpp), restores everything and returns with IRET,
; so the interrupted code (kernel or ring 3) carries on unchanged.
;
; qos::irq::init points vectors 0x20-0x77 (0x20-0x2F: the 8259, remapped by
; qos::pic::init; 0x30-0x3F: the local APIC's own; 0x40-0x57: the I/O
; APIC's 24 inputs; 0x58-0x77: devices' messages, qos::device_interrupts) at IRQ_STUBS + n *
; IRQ_STUB_SIZE, and vector 0xFF (the local APIC's spurious vector) at
; IRQ_STUB_SPURIOUS. Each stub pushes its vector as a dword (vectors 0x80
; and up would be sign-extended as a byte).
;
; Assembled as 64-bit code (long mode, Docs/LongMode.md) PUSHAD, PUSH DS/ES
; and IRETD don't exist: the stub pushes its vector as a quadword (a
; 32-bit immediate, sign-extended: the vectors are below 0x80000000),
; IRQ_COMMON saves RAX..R15 itself, leaves DS and ES alone and returns
; with IRETQ.
;---------------------------------

GLOBAL IRQ_STUBS			; used by qos::irq::init (irq.cpp)
GLOBAL IRQ_STUB_SPURIOUS
EXTERN irq_handler			; irq.cpp

%define IRQ_STUB_SIZE		12		; must match IRQ_STUB_SIZE in irq.cpp
%define IRQ_FIRST_VECTOR	0x20		; IRQ_STUBS[0]
%define IRQ_STUB_COUNT		88		; 0x20-0x77
%define IRQ_DATA_SELECTOR	0x20		; kernel data

%macro IRQ_STUB 1
%%start:
%if __?BITS?__ == 64
	PUSH QWORD %1			; vector
%else
	PUSH DWORD %1			; vector
%endif
	JMP NEAR IRQ_COMMON
	times IRQ_STUB_SIZE-($-%%start) NOP
%endmacro

IRQ_STUBS:
%assign _irq_vector IRQ_FIRST_VECTOR
%rep IRQ_STUB_COUNT
	IRQ_STUB _irq_vector
%assign _irq_vector _irq_vector+1
%endrep

IRQ_STUB_SPURIOUS:
	IRQ_STUB 0xFF

;---------------------------------
; IRQ_COMMON
;
; Stack on entry: [ESP] vector, [ESP+4] EIP, CS, EFLAGS (+ ESP, SS from ring 3)
; (64-bit: [RSP] vector, [RSP+8] RIP, CS, RFLAGS, RSP, SS, always)
;---------------------------------
IRQ_COMMON:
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
	SUB RSP, 8			; 16-byte aligned for the call: the CPU's 5, the vector, 15 registers

	CLD				; a program's DF: the kernel's string instructions go up
	MOV RDI, [RSP + 8 + 120]	; the vector the stub pushed
	LEA RSI, [RSP + 8 + 120 + 8]	; RIP, CS, RFLAGS, RSP, SS (above the vector)
	CALL irq_handler

	ADD RSP, 8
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
	ADD RSP, 8			; the vector
	IRETQ
%else
	PUSHAD				; 32 bytes
	PUSH DS
	PUSH ES

	MOV AX, IRQ_DATA_SELECTOR
	MOV DS, AX
	MOV ES, AX

	CLD				; a program's DF: the kernel's string instructions go up
	MOV EAX, [ESP + 8 + 32]		; the vector the stub pushed
	LEA EDX, [ESP + 8 + 32 + 4]	; EIP, CS, EFLAGS (+ ESP, SS) (above the vector)
	CALL irq_handler

	POP ES
	POP DS
	POPAD
	ADD ESP, 4			; the vector
	IRETD
%endif
;---------------------------------


%endif
