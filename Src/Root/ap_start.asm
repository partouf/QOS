;------------------------
; AP startup trampoline (Docs/SMP.md, milestone 1)
;
; An application processor (AP) woken with INIT and STARTUP (vector 0x08)
; starts here in real mode at 0x0800:0000 = linear 0x8000. QKernel copies
; this flat binary to 0x8000 (qos::smp, Src/cpp/kernel/processors/smp.cpp) and fills
; in the parameter block at BLOCK before each wake-up; the APs start one
; after another, so one block is enough.
;
; Real mode -> protected mode with QKernel's GDT -> paging with QKernel's
; page directory (CR4 and EFER as the BSP has them: PAE, NXE) -> the stack the BSP prepared -> ap_main(cpu) (QOS_CALL:
; the argument in EAX). Progress is written into the block, so the BSP can
; say how far an AP got if it doesn't arrive.
;
; Embedded in QKernel by qkernel.asm (incbin of Output/ap_start.bin).
;
; In the 64-bit image (-DQOS_64, Output/ap_start64.bin, Docs/LongMode.md)
; KERNEL_CODE is a 64-bit segment: protected mode uses KERNEL_CODE_32, EFER
; from the block has LME too, so turning paging on activates long mode, and
; a far jump into KERNEL_CODE reaches ap_main(cpu) in 64-bit code (the
; argument in RDI).
;------------------------
BITS 16
ORG 0x8000

; The parameter block (mirrored by qos::smp::detail::ApStartBlock)
%define BLOCK			0x8F00
%define BLOCK_GDTR		BLOCK + 0	; word limit, dword base (sgdt layout)
%define BLOCK_CR3		BLOCK + 8
%define BLOCK_STACK_TOP		BLOCK + 12
%define BLOCK_CPU		BLOCK + 16
%define BLOCK_ENTRY		BLOCK + 20
%define BLOCK_PROGRESS		BLOCK + 24
%define BLOCK_CR4		BLOCK + 28
%define BLOCK_EFER		BLOCK + 32
%define MSR_EFER		0xC0000080

%define KERNEL_CODE		0x08	; QKernel's GDT (Src/cpp/kernel/processors/gdt.cpp)
%ifdef QOS_64
%define KERNEL_CODE_32		0x58	; gdt::KERNEL_CODE_32: for protected mode on the way
%else
%define KERNEL_CODE_32		KERNEL_CODE
%endif
%define KERNEL_STACK		0x10
%define KERNEL_DATA		0x20
%define CR0_PE			0x00000001
%define CR0_PG_WP		0x80010000

ap_start:
	CLI
	CLD
	XOR AX, AX
	MOV DS, AX
	MOV BYTE [BLOCK_PROGRESS], 1		; running in real mode

	; o32: the GDT is above 1MB, a 16-bit LGDT would only take 24 bits of base
	O32 LGDT [BLOCK_GDTR]
	MOV EAX, CR0
	OR EAX, CR0_PE
	MOV CR0, EAX
	JMP DWORD KERNEL_CODE_32:protected_mode	; 32-bit offset: the code segment's base is 0

BITS 32
protected_mode:
	MOV AX, KERNEL_DATA
	MOV DS, AX
	MOV ES, AX
	MOV FS, AX
	MOV GS, AX
	MOV AX, KERNEL_STACK
	MOV SS, AX
	MOV BYTE [BLOCK_PROGRESS], 2		; protected mode

	; PAE and NXE before paging: the BSP's tables may use both
	MOV EAX, CR4
	OR EAX, [BLOCK_CR4]
	MOV CR4, EAX
	MOV EBX, [BLOCK_EFER]
	TEST EBX, EBX
	JZ .no_efer
	MOV ECX, MSR_EFER
	RDMSR
	OR EAX, EBX
	WRMSR
.no_efer:
	MOV EAX, [BLOCK_CR3]
	MOV CR3, EAX
	MOV EAX, CR0
	OR EAX, CR0_PG_WP
	MOV CR0, EAX
	MOV BYTE [BLOCK_PROGRESS], 3		; paging on
%ifdef QOS_64
	JMP KERNEL_CODE:long_mode		; EFER.LMA since paging is on: into 64-bit code

BITS 64
long_mode:
	MOVSXD RSP, DWORD [BLOCK_STACK_TOP]	; the kernel area, in the top 2GB: sign-extended
	MOV EDI, [BLOCK_CPU]			; (32-bit loads clear the upper halves)
	MOV BYTE [BLOCK_PROGRESS], 4		; calling ap_main
	MOVSXD RAX, DWORD [BLOCK_ENTRY]		; QKernel's top 2GB: sign-extended
	CALL RAX				; ap_main(cpu) doesn't return
%else
	MOV ESP, [BLOCK_STACK_TOP]
	MOV EAX, [BLOCK_CPU]
	MOV BYTE [BLOCK_PROGRESS], 4		; calling ap_main
	CALL [BLOCK_ENTRY]			; ap_main(cpu) doesn't return
%endif
halt:
	CLI
	HLT
	JMP halt

ap_start_end:
%if ap_start_end - ap_start > BLOCK - 0x8000
%error "the trampoline runs into its parameter block"
%endif
