%ifndef _IRQ_INC_
%define _IRQ_INC_

;---------------------------------
; Hardware interrupt entry stubs, QKernel only
;
; Unlike the exception stubs (idt.inc), these return: IRQ_COMMON saves
; every register and DS/ES, loads the kernel data segments, calls
;   QOS_C_CALL void irq_handler(std::uint32_t vector, std::uint32_t cs)
; (cs: the interrupted code's segment, so its ring)
; (Src/cpp/kernel/irq.cpp), restores everything and returns with IRET,
; so the interrupted code (kernel or ring 3) carries on unchanged.
;
; qos::irq::init points vectors 0x20-0x57 (0x20-0x2F: the 8259, remapped by
; qos::pic::init; 0x30-0x3F: the local APIC's own; 0x40-0x57: the I/O
; APIC's 24 inputs) at IRQ_STUBS + n *
; IRQ_STUB_SIZE, and vector 0xFF (the local APIC's spurious vector) at
; IRQ_STUB_SPURIOUS. Each stub pushes its vector as a dword (vectors 0x80
; and up would be sign-extended as a byte).
;---------------------------------

GLOBAL IRQ_STUBS			; used by qos::irq::init (irq.cpp)
GLOBAL IRQ_STUB_SPURIOUS
EXTERN irq_handler			; irq.cpp

%define IRQ_STUB_SIZE		12		; must match IRQ_STUB_SIZE in irq.cpp
%define IRQ_FIRST_VECTOR	0x20		; IRQ_STUBS[0]
%define IRQ_STUB_COUNT		56		; 0x20-0x57
%define IRQ_DATA_SELECTOR	0x20		; kernel data

%macro IRQ_STUB 1
%%start:
	PUSH DWORD %1			; vector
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
;---------------------------------
IRQ_COMMON:
	PUSHAD				; 32 bytes
	PUSH DS
	PUSH ES

	MOV AX, IRQ_DATA_SELECTOR
	MOV DS, AX
	MOV ES, AX

	CLD				; a program's DF: the kernel's string instructions go up
	MOV EAX, [ESP + 8 + 32]		; the vector the stub pushed
	MOV EDX, [ESP + 8 + 32 + 8]	; the interrupted CS (above the vector and EIP)
	CALL irq_handler

	POP ES
	POP DS
	POPAD
	ADD ESP, 4			; the vector
	IRETD
;---------------------------------


%endif
