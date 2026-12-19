;---------------------------------
; QKernel: entry code
;
; Loaded by stage 2 (Src/cpp/stage2/stage2_main.cpp) to 0x100000, its
; link address (qkernel.ld), and entered in 32bit protected mode with
; the GDT from stage 1, interrupts disabled and EAX = const BootInfo *.
; .text, .rodata and .data run where they are loaded; .bss is cleared
; here. In the 64-bit image (QOS_64, Docs/LongMode.md) the entry then
; switches into long mode (long_mode.inc).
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

%ifdef QOS_64
	JMP enter_long_mode		; EBX = const BootInfo *
%else
	MOV EAX, EBX
	CALL kernel_main		; kernel_main(const qos::BootInfo *)

END:					; kernel_main is done: wait for interrupts (the
	STI				; timer, the keyboard), forever
	HLT
	JMP END
%endif


%ifdef QOS_64
%include	"long_mode.inc"
%endif

; The AP startup trampoline (Src/Root/ap_start.asm, assembled first by
; build_kernel in tools/build_lib.sh): qos::smp copies it to 0x8000
GLOBAL ap_start_code, ap_start_code_end
SECTION .rodata
ap_start_code:
%ifdef QOS_64
	INCBIN	"Output/x86_64/ap_start.bin"
%else
	INCBIN	"Output/ap_start.bin"
%endif
ap_start_code_end:

SECTION .text
%ifdef QOS_64
BITS 64					; the stubs in their 64-bit forms
%endif

%include	"idt.inc"

%include	"irq.inc"

%include	"syscall.inc"

%include	"usermode.inc"



SECTION .note.GNU-stack noalloc noexec nowrite progbits
