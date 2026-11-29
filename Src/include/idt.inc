%ifndef _IDT_INC_
%define _IDT_INC_

;---------------------------------
; Protected mode IDT
;
; One 32bit interrupt gate per CPU exception (0..31). Every
; exception prints its vector, name, error code and CS:EIP
; through vga.inc and halts.
;
; Requires (32bit code):
;   DS = flat data segment (base 0)
;   vga.inc, OFFSET_IDT (globals.inc)
;
; Notes:
; - Only 32 entries are installed; an INT above 31 hits the IDT
;   limit and shows up as #GP.
; - The PIC still maps IRQ 0..7 to vectors 8..15 (BIOS default),
;   which collide with the exceptions. Remap the PIC before STI.
; - A fault on the stack itself (bad SS/ESP) cannot be reported:
;   the CPU needs the stack to enter the handler. That ends in a
;   triple fault unless #DF gets its own task gate and TSS.
;---------------------------------

%define IDT_ENTRIES		32
%define IDT_GATE_INT32		0x8E		; P(1), DPL(00), 0, Type(1110) 32bit interrupt gate
%define IDT_CODE_SELECTOR	0x08		; GDT 1
%define IDT_DATA_SELECTOR	0x20		; GDT 4
%define ISR_STUB_SIZE		9


IDT_DESC:	DW (IDT_ENTRIES * 8 - 1)	; limit
		DD OFFSET_IDT			; base (linear)


;---------------------------------
; IDT_INITIALISE()
;
; Builds the gates at OFFSET_IDT and loads the IDT register
;---------------------------------
IDT_INITIALISE:
	PUSH EAX
	PUSH EBX
	PUSH ECX
	PUSH EDI

IDT_INITIALISE_BEGIN:
	MOV EDI, OFFSET_IDT
	MOV EBX, ISR_STUBS
	MOV ECX, IDT_ENTRIES

IDT_INITIALISE_FOR:
	MOV EAX, EBX
	MOV [EDI], AX				; offset bit 0..15
	MOV WORD [EDI+2], IDT_CODE_SELECTOR
	MOV BYTE [EDI+4], 0
	MOV BYTE [EDI+5], IDT_GATE_INT32
	SHR EAX, 16
	MOV [EDI+6], AX				; offset bit 16..31

	ADD EDI, 8
	ADD EBX, ISR_STUB_SIZE
	DEC ECX
	JNZ IDT_INITIALISE_FOR

	LIDT [IDT_DESC]

IDT_INITIALISE_END:
	POP EDI
	POP ECX
	POP EBX
	POP EAX
	RET
;---------------------------------


;---------------------------------
; Exception stubs
;
; Each stub is ISR_STUB_SIZE bytes, so IDT_INITIALISE can find
; stub N at ISR_STUBS + N * ISR_STUB_SIZE. Stubs push a dummy
; error code where the CPU does not push one, so ISR_COMMON
; always sees the same stack layout.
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
%rep IDT_ENTRIES
	ISR_STUB %[_isr_vector]
%assign _isr_vector _isr_vector+1
%endrep


ISR_MSG_EXC:	DB 'EXCEPTION ',0
ISR_MSG_ERR:	DB '  ERR ',0
ISR_MSG_AT:	DB '  AT ',0

ISR_NAMES:	DB '#DE',0, '#DB',0, 'NMI',0, '#BP',0
		DB '#OF',0, '#BR',0, '#UD',0, '#NM',0
		DB '#DF',0, 'CSO',0, '#TS',0, '#NP',0
		DB '#SS',0, '#GP',0, '#PF',0, '---',0
		DB '#MF',0, '#AC',0, '#MC',0, '#XM',0
		DB '#VE',0, '#CP',0, '---',0, '---',0
		DB '---',0, '---',0, '---',0, '---',0
		DB '#HV',0, '#VC',0, '#SX',0, '---',0


;---------------------------------
; ISR_COMMON
;
; Stack: [ESP] vector, [ESP+4] error code,
;        [ESP+8] EIP, [ESP+12] CS, [ESP+16] EFLAGS
;---------------------------------
ISR_COMMON:
	CLI
	MOV AX, IDT_DATA_SELECTOR		; DS may be what faulted
	MOV DS, AX
	MOV ES, AX

	MOV BYTE [VGA_ATTR], 0x4F		; white on red

	; start on a fresh line
	MOV EAX, [VGA_CURSOR]
	XOR EDX, EDX
	MOV ECX, VGA_COLS
	DIV ECX
	TEST EDX, EDX
	JZ ISR_COMMON_PRINT
	MOV AL, 10
	CALL VGA_PUTCHAR

ISR_COMMON_PRINT:
	MOV ESI, ISR_MSG_EXC
	CALL VGA_PRINT
	MOV EAX, [ESP]				; vector
	MOV ECX, 2
	CALL VGA_PRINTHEX

	MOV AL, ' '
	CALL VGA_PUTCHAR
	MOV ESI, [ESP]
	SHL ESI, 2
	ADD ESI, ISR_NAMES
	CALL VGA_PRINT

	MOV ESI, ISR_MSG_ERR
	CALL VGA_PRINT
	MOV EAX, [ESP+4]			; error code
	MOV ECX, 8
	CALL VGA_PRINTHEX

	MOV ESI, ISR_MSG_AT
	CALL VGA_PRINT
	MOV EAX, [ESP+12]			; CS
	MOV ECX, 4
	CALL VGA_PRINTHEX
	MOV AL, ':'
	CALL VGA_PUTCHAR
	MOV EAX, [ESP+8]			; EIP
	MOV ECX, 8
	CALL VGA_PRINTHEX

ISR_COMMON_HALT:
	HLT
	JMP ISR_COMMON_HALT
;---------------------------------


%endif
