

%ifndef _COREGDT_INC_
%define _COREGDT_INC_

;-------------------------------
_GDT_ENTRIES:		equ 7
_GDT_STAT_SEGM_SIZE:	equ 0xFFFF

;-------------------------------

GDTR:				; the operand of LGDT: limit, then base

GDT_LIMIT:	DW (_GDT_ENTRIES * 8 - 1)
GDT_PTR:	DW OFFSET_GDT		; from globals.inc
		DW 0x0000
;-------------------------------


;--------------------------------------------------------------
;| 0..0x0600..0x80000        | 0x80000 - 0x090000 |  rest->>
;--------------------------------------------------------------


GDT_STATIC_TABLE:

; GDT 0
	DW 0x0000
	DW 0x0000
	DB 0
	DB 0
	DB 0
	DB 0

; GDT 1
; kernel and bios space, etc
; 32bit code segment, base 0, limit 4GB, execute-only (selector 0x08)
	DW 0xFFFF	; limit -> bit 0..15
	DW 0x0000	; base -> bit 0..15
	DB 0		; base -> bit 16..23
	DB 10011000b	; P(1), DPL(2), S(1), Type(4)
	DB 11001111b	; G(1), D/B(1), 0(1), AVL(1), limit bit 16..19
	DB 0		; base -> bit 24..31

;	dd	0x0000ffff
;	dd	0x00cf9a00

; GDT 2 (selector 0x10)
; Stack Segment (R/W Data Segment Expand down)
; Base 0, so stack offsets equal linear addresses and match DS
; (C++ code takes pointers to locals and reads them through DS).
; Expand-down, B=1: valid offsets are limit+1 .. 0xFFFFFFFF.
; G=1 scales the limit to (0x0008F << 12) | 0xFFF = 0x8FFFF,
; so the lowest valid stack address is 0x90000; overflowing
; below it raises #SS.
	DW 0x008F	; limit -> bit 0..15
	DW 0x0000	; base -> bit 0..15
	DB 0x00		; base -> bit 16..23
	DB 10010110b	; P(1), DPL(2), S(1), Type(4)
	DB 11000000b	; G(1), D/B(1), 0(1), AVL(1), limit bit 16..19
	DB 0		; base -> bit 24..31

; GDT 3 (selector 0x18)
; Flat mem 0x90000 and beyond (R/W Data Segment, DPL 3)
	DW 0xFFFF	; limit -> bit 0..15
	DW 0x0000	; base -> bit 0..15
	DB 0x09		; base -> bit 16..23
	DB 11110010b	; P(1), DPL(2), S(1), Type(4)
	DB 11001111b	; G(1), D/B(1), 0(1), AVL(1), limit bit 16..19
	DB 0		; base -> bit 24..31

; GDT 4 (selector 0x20)
; Flat data segment, base 0, limit 4GB, read/write
	DW 0xFFFF	; limit -> bit 0..15
	DW 0x0000	; base -> bit 0..15
	DB 0		; base -> bit 16..23
	DB 10010010b	; P(1), DPL(2), S(1), Type(4)
	DB 11001111b	; G(1), D/B(1), 0(1), AVL(1), limit bit 16..19
	DB 0		; base -> bit 24..31

; GDT 5 (selector 0x28)
; 16bit code segment, base 0, limit 64KB: used by bios_interrupt
; (Src/include/bios.inc) on its way back to real mode
	DW 0xFFFF	; limit -> bit 0..15
	DW 0x0000	; base -> bit 0..15
	DB 0		; base -> bit 16..23
	DB 10011010b	; P(1), DPL(2), S(1), Type(4)
	DB 00000000b	; G(1), D/B(1), 0(1), AVL(1), limit bit 16..19
	DB 0		; base -> bit 24..31

; GDT 6 (selector 0x30)
; 16bit data segment, base 0, limit 64KB: real mode segment limits
; for bios_interrupt
	DW 0xFFFF	; limit -> bit 0..15
	DW 0x0000	; base -> bit 0..15
	DB 0		; base -> bit 16..23
	DB 10010010b	; P(1), DPL(2), S(1), Type(4)
	DB 00000000b	; G(1), D/B(1), 0(1), AVL(1), limit bit 16..19
	DB 0		; base -> bit 24..31



;-------------------------------
GDT_COPY_TO_LOW:
	PUSH AX
	PUSH CX
	PUSH DX
	PUSH BX
	PUSH DI
	PUSH DS

GDT_COPY_TO_LOW_BEGIN:

	MOV CX, [GDT_LIMIT]		; GDT limit = size - 1
	INC CX

	MOV AX, WORD [GDT_PTR+2]
	MOV DS, AX
	MOV DI, WORD [GDT_PTR]

	MOV SI, GDT_STATIC_TABLE


	GDT_COPY_TABLE:
	LODSB
	STOSB
	
	DEC CX
	JNZ GDT_COPY_TABLE

	
GDT_COPY_TO_LOW_END:
	POP DS
	POP DI
	POP BX
	POP DX
	POP CX
	POP AX
	RET
;-------------------------------







;-------------------------------


%endif
