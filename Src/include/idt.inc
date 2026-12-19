%ifndef _IDT_INC_
%define _IDT_INC_

;---------------------------------
; Exception entry stubs for the protected mode IDT
;
; The IDT itself is built and loaded in C++ (Src/cpp/common/idt.cpp,
; qos::idt::init), which points gate N at ISR_STUBS + N * ISR_STUB_SIZE.
; Every stub ends in ISR_COMMON, which calls the C++ isr_handler and
; doesn't return (hardware interrupts use irq.inc, which does).
;
; Included by corestg2.asm and qkernel.asm, assembled as ELF objects.
;---------------------------------

GLOBAL ISR_STUBS			; used by qos::idt::init (idt.cpp)
EXTERN isr_handler			; idt.cpp

%define ISR_STUB_SIZE		9		; must match ISR_STUB_SIZE in idt.cpp
%define IDT_DATA_SELECTOR	0x20		; GDT 4


;---------------------------------
; Exception stubs
;
; Each stub is ISR_STUB_SIZE bytes. Stubs push a dummy error code
; where the CPU does not push one, so ISR_COMMON always sees the
; same stack layout.
;---------------------------------
%macro ISR_STUB 1
%%start:
%if (%1 == 8) || (%1 >= 10 && %1 <= 14) || (%1 == 17) || (%1 == 21) || (%1 == 29) || (%1 == 30)
	; the CPU already pushed an error code
%else
	PUSH BYTE 0			; dummy error code
%endif
	PUSH BYTE %1			; vector
	JMP NEAR ISR_COMMON
	times ISR_STUB_SIZE-($-%%start) NOP
%endmacro

ISR_STUBS:
%assign _isr_vector 0
%rep 32
	ISR_STUB %[_isr_vector]
%assign _isr_vector _isr_vector+1
%endrep


;---------------------------------
; ISR_COMMON
;
; Stack: [ESP] vector, [ESP+4] error code,
;        [ESP+8] EIP, [ESP+12] CS, [ESP+16] EFLAGS
; (qos::idt::Frame in C++; SS and DS both have base 0, so ESP is
; a valid pointer for C++)
;
; Assembled as 64-bit code (QKernel in the 64-bit image, Docs/LongMode.md)
; the stubs push the same bytes, as quadwords (PUSH BYTE sign-extends), and
; the CPU's part is RIP, CS, RFLAGS, RSP, SS, always: the frame is
; qos::idt::Frame's 64-bit form, passed in RDI (System V); DS and ES mean
; nothing to 64-bit code.
;---------------------------------
ISR_COMMON:
%if __?BITS?__ == 64
	CLI
	CLD				; a program's DF: the kernel's string instructions go up
	MOV RDI, RSP			; const Frame *frame
	AND RSP, -16			; the call's alignment (the frame is 7 quadwords)
	CALL isr_handler		; prints and halts, never returns
%else
	CLI
	CLD				; a program's DF: the kernel's string instructions go up
	MOV AX, IDT_DATA_SELECTOR	; DS may be what faulted
	MOV DS, AX
	MOV ES, AX

	MOV EAX, ESP			; const Frame *frame
	CALL isr_handler		; prints and halts, never returns
%endif
;---------------------------------


%endif
