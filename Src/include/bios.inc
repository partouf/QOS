%ifndef _BIOS_INC_
%define _BIOS_INC_

;---------------------------------
; Calling BIOS interrupts from protected mode
;
;   QOS_C_CALL void bios_interrupt(std::uint8_t number, qos::bios::Regs *regs);
;   (regparm(3): number in EAX, regs in EDX; see qos/boot/bios.h)
;
; Switches to real mode, loads EAX..EBP, DS and ES from *regs, runs
; INT number with interrupts enabled, stores the registers, DS, ES and
; EFLAGS back into *regs, and returns to protected mode with the
; caller's interrupt flag, segments, stack, GDT and IDT restored.
;
; Requirements, all true for stage 2:
; - this code and the data below are below 64KB (real mode CS/DS = 0)
; - ESP is within 0x90000..0x9FFFF, so the stack can stay where it is
;   with SS = 0x9000 in real mode
; - the real mode interrupt table at 0 and the BIOS data area are
;   intact, and the PIC still has the BIOS mapping
; - GDT entries 5 (0x28, 16bit code) and 6 (0x30, 16bit data) exist
;
; Included by corestg2.asm (ELF object).
;---------------------------------

GLOBAL bios_interrupt

%define BIOS_CODE32		0x08	; GDT 1
%define BIOS_STACK32		0x10	; GDT 2
%define BIOS_DATA32		0x20	; GDT 4
%define BIOS_CODE16		0x28	; GDT 5
%define BIOS_DATA16		0x30	; GDT 6
%define BIOS_RM_STACK_SEG	0x9000

; qos::bios::Regs
%define BIOS_REGS_EAX		0
%define BIOS_REGS_EBX		4
%define BIOS_REGS_ECX		8
%define BIOS_REGS_EDX		12
%define BIOS_REGS_ESI		16
%define BIOS_REGS_EDI		20
%define BIOS_REGS_EBP		24
%define BIOS_REGS_DS		28
%define BIOS_REGS_ES		30
%define BIOS_REGS_EFLAGS	32
%define BIOS_REGS_SIZE		36


SECTION .rodata
bios_rm_idt:	DW 0x03FF		; real mode interrupt table
		DD 0

SECTION .bss
bios_regs:	RESB BIOS_REGS_SIZE	; copy of *regs below 64KB
bios_regs_ptr:	RESD 1
bios_saved_esp:	RESD 1
bios_saved_idt:	RESB 6
bios_saved_gdt:	RESB 6


SECTION .text
BITS 32

bios_interrupt:
	PUSH EBP
	PUSH EBX
	PUSH ESI
	PUSH EDI
	PUSHFD
	CLI

	MOV [bios_int_number], AL	; patch the INT below (written through DS)
	MOV [bios_regs_ptr], EDX
	SIDT [bios_saved_idt]
	SGDT [bios_saved_gdt]

	CLD				; *regs -> bios_regs
	MOV ESI, EDX
	MOV EDI, bios_regs
	MOV ECX, BIOS_REGS_SIZE
	REP MOVSB

	MOV [bios_saved_esp], ESP
	JMP BIOS_CODE16:bios_pm16

BITS 16
bios_pm16:
	; 16bit protected mode: load 64KB limits, as real mode expects
	MOV AX, BIOS_DATA16
	MOV DS, AX
	MOV ES, AX
	MOV FS, AX
	MOV GS, AX
	MOV SS, AX

	MOV EAX, CR0
	AND EAX, ~1			; leave protected mode
	MOV CR0, EAX
	JMP 0:bios_rm

bios_rm:
	XOR AX, AX
	MOV DS, AX
	MOV FS, AX
	MOV GS, AX
	MOV AX, BIOS_RM_STACK_SEG	; same linear stack: 0x90000 + SP
	MOV SS, AX
	LIDT [bios_rm_idt]

	MOV AX, [bios_regs + BIOS_REGS_ES]
	MOV ES, AX
	MOV EAX, [bios_regs + BIOS_REGS_EAX]
	MOV EBX, [bios_regs + BIOS_REGS_EBX]
	MOV ECX, [bios_regs + BIOS_REGS_ECX]
	MOV EDX, [bios_regs + BIOS_REGS_EDX]
	MOV ESI, [bios_regs + BIOS_REGS_ESI]
	MOV EDI, [bios_regs + BIOS_REGS_EDI]
	MOV EBP, [bios_regs + BIOS_REGS_EBP]
	PUSH WORD [bios_regs + BIOS_REGS_DS]
	POP DS				; DS last, bios_regs is read through DS = 0

	STI
	DB 0xCD				; INT imm8
bios_int_number:
	DB 0x00
	CLI

	PUSHFD
	PUSH DS
	PUSH EAX
	XOR AX, AX
	MOV DS, AX
	POP EAX
	MOV [bios_regs + BIOS_REGS_EAX], EAX
	MOV [bios_regs + BIOS_REGS_EBX], EBX
	MOV [bios_regs + BIOS_REGS_ECX], ECX
	MOV [bios_regs + BIOS_REGS_EDX], EDX
	MOV [bios_regs + BIOS_REGS_ESI], ESI
	MOV [bios_regs + BIOS_REGS_EDI], EDI
	MOV [bios_regs + BIOS_REGS_EBP], EBP
	POP AX
	MOV [bios_regs + BIOS_REGS_DS], AX
	MOV [bios_regs + BIOS_REGS_ES], ES
	POP EAX
	MOV [bios_regs + BIOS_REGS_EFLAGS], EAX

	; ours again: a BIOS extension may have loaded its own (memdisk does,
	; to copy from its image in high memory)
	O32 LGDT [bios_saved_gdt]
	MOV EAX, CR0
	OR EAX, 1			; back to protected mode
	MOV CR0, EAX
	JMP BIOS_CODE32:bios_pm32

BITS 32
bios_pm32:
	MOV AX, BIOS_DATA32
	MOV DS, AX
	MOV ES, AX
	MOV FS, AX
	MOV GS, AX
	MOV AX, BIOS_STACK32
	MOV SS, AX
	MOV ESP, [bios_saved_esp]
	LIDT [bios_saved_idt]

	CLD				; bios_regs -> *regs
	MOV ESI, bios_regs
	MOV EDI, [bios_regs_ptr]
	MOV ECX, BIOS_REGS_SIZE
	REP MOVSB

	POPFD				; caller's interrupt flag
	POP EDI
	POP ESI
	POP EBX
	POP EBP
	RET
;---------------------------------


%endif
