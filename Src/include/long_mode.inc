%ifndef _LONG_MODE_INC_
%define _LONG_MODE_INC_

;---------------------------------
; Into long mode: QKernel's entry in the 64-bit image (QOS_64,
; Docs/LongMode.md, "Step by step"). qkernel.asm jumps here in 32-bit
; protected mode (stage 2's GDT, paging off, interrupts off) with
; EBX = const BootInfo *, .bss cleared.
;
;   1. CPUID: long mode there, or a line on the screen and a halt (that
;      machine takes the 32-bit image)
;   2. the first page tables: the low 4MB identity-mapped with two 2MB
;      pages (QKernel, its stack, the BootInfo, the screen)
;   3. CR4.PAE, CR3, EFER.LME, CR0.PG (+ WP): long mode, still 32-bit code
;   4. a GDT with a 64-bit code segment, a far jump into it: 64-bit code
;   5. kernel_main(const qos::BootInfo *) in RDI (System V)
;---------------------------------

%define LONG_MODE_CODE		0x08	; long_mode_gdt
%define LONG_MODE_DATA		0x10

%define CPUID_EXTENDED_MAX	0x80000000
%define CPUID_EXTENDED		0x80000001
%define CPUID_EXT_EDX_LM	(1 << 29)
%define CR4_PAE			(1 << 5)
%define CR0_PG_WP		((1 << 31) | (1 << 16))
%define MSR_EFER		0xC0000080
%define EFER_LME		(1 << 8)
%define PAGE_PRESENT_WRITABLE	0x003
%define PAGE_LARGE		0x080	; in a directory entry: a 2MB page

%define BOOT_INFO_VGA_CURSOR	12	; qos::BootInfo::vga_cursor
%define EARLY_VGA		0xB8000
%define EARLY_COLUMNS		80
%define EARLY_ROWS		25
%define EARLY_ATTRIBUTE		0x07
%define EARLY_COM1		0x3F8
%define EARLY_COM1_STATUS	(EARLY_COM1 + 5)
%define EARLY_COM1_EMPTY	0x20	; line status: the transmitter takes a byte

; EARLY_SERIAL_BYTE: AL to COM1 (stage 2 set it up), once it takes one;
; uses DX, AH. Assembles as 32- or 64-bit code.
%macro EARLY_SERIAL_BYTE 0
	MOV AH, AL
	MOV DX, EARLY_COM1_STATUS
%%wait:
	IN AL, DX
	TEST AL, EARLY_COM1_EMPTY
	JZ %%wait
	MOV DX, EARLY_COM1
	MOV AL, AH
	OUT DX, AL
%endmacro

; EARLY_PRINT text, length: one line on the screen (at early_cursor) and
; COM1, before QKernel's own screen code runs. Addresses below 4GB, so it
; assembles as 32- or 64-bit code; uses EAX, EBX, ECX, EDX, ESI, EDI.
%macro EARLY_PRINT 2
	MOV ESI, %1
	MOV ECX, %2
	MOV EDI, [early_cursor]
%%char:
	MOV BL, [ESI]
	MOV BH, EARLY_ATTRIBUTE
	MOV [EARLY_VGA + EDI * 2], BX
	INC EDI
	MOV AL, BL
	EARLY_SERIAL_BYTE
	INC ESI
	DEC ECX
	JNZ %%char
	MOV AL, 13
	EARLY_SERIAL_BYTE
	MOV AL, 10
	EARLY_SERIAL_BYTE
	MOV EAX, EDI			; the start of the next line
	ADD EAX, EARLY_COLUMNS - 1
	XOR EDX, EDX
	MOV EBX, EARLY_COLUMNS
	DIV EBX
	IMUL EAX, EAX, EARLY_COLUMNS
	CMP EAX, EARLY_COLUMNS * EARLY_ROWS
	JB %%on_screen
	MOV EAX, EARLY_COLUMNS * (EARLY_ROWS - 1)	; no scrolling: the last line again
%%on_screen:
	MOV [early_cursor], EAX
%endmacro


SECTION .entry
BITS 32

enter_long_mode:
	; the BootInfo in ESI: CPUID overwrites EBX (and EBP would address it
	; through SS, stage 1's expand-down stack segment, from 0x90000 up)
	MOV ESI, EBX
	; the screen line after stage 2's last
	MOV EAX, [ESI + BOOT_INFO_VGA_CURSOR]
	ADD EAX, EARLY_COLUMNS - 1
	XOR EDX, EDX
	MOV ECX, EARLY_COLUMNS
	DIV ECX
	IMUL EAX, EAX, EARLY_COLUMNS
	MOV [early_cursor], EAX

	; 1. long mode there?
	MOV EAX, CPUID_EXTENDED_MAX
	CPUID
	CMP EAX, CPUID_EXTENDED
	JB .no_long_mode
	MOV EAX, CPUID_EXTENDED
	CPUID
	TEST EDX, CPUID_EXT_EDX_LM
	JZ .no_long_mode

	; 2. PML4[0] -> PDPT, PDPT[0] -> directory, directory[0, 1]: 0MB and 2MB
	; (.bss: the other entries are 0, not present)
	MOV DWORD [boot_pml4], boot_pdpt + PAGE_PRESENT_WRITABLE
	MOV DWORD [boot_pdpt], boot_directory + PAGE_PRESENT_WRITABLE
	MOV DWORD [boot_directory], 0x000000 + PAGE_LARGE + PAGE_PRESENT_WRITABLE
	MOV DWORD [boot_directory + 8], 0x200000 + PAGE_LARGE + PAGE_PRESENT_WRITABLE

	; 3. PAE, the tables, long mode enabled, paging on: long mode is active
	MOV EAX, CR4
	OR EAX, CR4_PAE
	MOV CR4, EAX
	MOV EAX, boot_pml4
	MOV CR3, EAX
	MOV ECX, MSR_EFER
	RDMSR
	OR EAX, EFER_LME
	WRMSR
	MOV EAX, CR0
	OR EAX, CR0_PG_WP
	MOV CR0, EAX			; EFER.LMA = 1: compatibility mode

	; 4. into 64-bit code
	LGDT [long_mode_gdtr]
	JMP LONG_MODE_CODE:in_long_mode

.no_long_mode:
	EARLY_PRINT no_long_mode_line, no_long_mode_line_length
.halt:
	CLI
	HLT
	JMP .halt

BITS 64
in_long_mode:
	MOV AX, LONG_MODE_DATA
	MOV DS, AX
	MOV ES, AX
	MOV FS, AX
	MOV GS, AX
	MOV SS, AX
	MOV RSP, KERNEL_STACK_TOP

	; 64-bit registers and operands: a constant through R8, its top half
	MOV RAX, 0x0123456789ABCDEF
	MOV R8, RAX
	SHR R8, 32
	CMP R8D, 0x01234567
	JNE .registers_wrong

	; 5. (the upper halves are undefined after the switch: MOV EDI clears it)
	MOV EDI, ESI
	CALL kernel_main
	JMP .halt
.registers_wrong:
	EARLY_PRINT registers_wrong_line, registers_wrong_line_length
.halt:
	CLI
	HLT
	JMP .halt


SECTION .rodata
no_long_mode_line:	DB "QKernel: this processor has no long mode (64-bit): it takes the 32-bit image"
no_long_mode_line_length equ $ - no_long_mode_line
registers_wrong_line:	DB "QKernel: in long mode, but the 64-bit registers are wrong"
registers_wrong_line_length equ $ - registers_wrong_line

SECTION .data
ALIGN 8
long_mode_gdt:
	DQ 0				; null
	DQ 0x00209A0000000000		; 0x08: code, 64-bit (L), DPL 0, present, execute/read
	DQ 0x00CF92000000FFFF		; 0x10: data, flat 4GB, read/write
long_mode_gdt_end:
long_mode_gdtr:
	DW long_mode_gdt_end - long_mode_gdt - 1
	DQ long_mode_gdt		; read as 6 bytes by the 32-bit LGDT, 10 by a 64-bit one

SECTION .bss.long_mode nobits alloc write align=4096
boot_pml4:		RESB 4096
boot_pdpt:		RESB 4096
boot_directory:		RESB 4096

SECTION .bss
early_cursor:		RESD 1		; the next screen cell of EARLY_PRINT

%endif
