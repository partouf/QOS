;---------------------------------
; QKernel: entry code
;
; Loaded by stage 2 (Src/cpp/stage2/stage2_main.cpp) to 0x100000, its
; link address (qkernel.ld), and entered in 32bit protected mode with
; the GDT from stage 1, interrupts disabled and EAX = const BootInfo *.
; .text, .rodata and .data run where they are loaded; .bss is cleared
; here.
;---------------------------------
BITS 32

GLOBAL _start
EXTERN kernel_main			; Src/cpp/kernel/kernel_main.cpp
EXTERN __bss_start, __bss_end		; qkernel.ld

%define KERNEL_STACK_TOP	0x0009FC00	; same stack area as stage 2, below the EBDA


SECTION .entry				; placed first in .text by qkernel.ld

_start:
	MOV ESP, KERNEL_STACK_TOP
	MOV EBX, EAX			; keep the BootInfo pointer

	CLD
	MOV EDI, __bss_start
	MOV ECX, __bss_end
	SUB ECX, EDI
	XOR EAX, EAX
	REP STOSB

	MOV EAX, EBX
	CALL kernel_main		; kernel_main(const qos::BootInfo *)

END:					; kernel_main is done: wait for interrupts (the
	STI				; timer, the keyboard), forever
	HLT
	JMP END


SECTION .text

%include	"idt.inc"

%include	"irq.inc"

%include	"syscall.inc"

%include	"usermode.inc"



SECTION .note.GNU-stack noalloc noexec nowrite progbits
