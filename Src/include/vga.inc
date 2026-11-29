%ifndef _VGA_INC_
%define _VGA_INC_

;---------------------------------
; Protected mode text output
;
; Writes directly to VGA text memory (80x25, colour) instead
; of using BIOS INT 0x10, which is unavailable in PMode.
;
; Requires (32bit code):
;   DS = flat data segment (base 0)
;   ES = flat data segment (base 0), used when scrolling
;---------------------------------

%define VGA_TEXT_BASE		0x000B8000
%define VGA_COLS		80
%define VGA_ROWS		25
%define VGA_CRTC_INDEX		0x3D4
%define VGA_CRTC_DATA		0x3D5
%define BDA_CURSOR_POS		0x00000450	; BIOS data area, page 0: column, row


VGA_CURSOR:	DD 0		; current cell, row * VGA_COLS + column
VGA_ATTR:	DB 0x07		; light grey on black


;---------------------------------
; VGA_INIT()
;
; Continue output where the BIOS left its cursor
;---------------------------------
VGA_INIT:
	PUSH EAX
	PUSH EBX

VGA_INIT_BEGIN:
	MOVZX EAX, BYTE [BDA_CURSOR_POS+1]	; row
	IMUL EAX, EAX, VGA_COLS
	MOVZX EBX, BYTE [BDA_CURSOR_POS]	; column
	ADD EAX, EBX
	MOV [VGA_CURSOR], EAX

VGA_INIT_END:
	POP EBX
	POP EAX
	RET
;---------------------------------


;---------------------------------
; VGA_PUTCHAR()
;
; AL = character
;      10 (LF) moves to the start of the next line
;      13 (CR) moves to the start of the current line
;---------------------------------
VGA_PUTCHAR:
	PUSH EAX
	PUSH ECX
	PUSH EDX
	PUSH EDI

VGA_PUTCHAR_BEGIN:
	MOV EDI, [VGA_CURSOR]

	CMP AL, 10
	JE VGA_PUTCHAR_LF
	CMP AL, 13
	JE VGA_PUTCHAR_CR

	MOV AH, [VGA_ATTR]
	MOV [VGA_TEXT_BASE + EDI*2], AX
	INC EDI
	JMP VGA_PUTCHAR_CHECK

VGA_PUTCHAR_LF:
	ADD EDI, VGA_COLS

VGA_PUTCHAR_CR:
	MOV EAX, EDI			; EDI -= EDI % VGA_COLS
	XOR EDX, EDX
	MOV ECX, VGA_COLS
	DIV ECX
	SUB EDI, EDX

VGA_PUTCHAR_CHECK:
	CMP EDI, VGA_COLS * VGA_ROWS
	JB VGA_PUTCHAR_END

	CALL VGA_SCROLL
	SUB EDI, VGA_COLS

VGA_PUTCHAR_END:
	MOV [VGA_CURSOR], EDI
	CALL VGA_SET_HWCURSOR

	POP EDI
	POP EDX
	POP ECX
	POP EAX
	RET
;---------------------------------


;---------------------------------
; VGA_PRINT()
;
; DS:ESI = null-terminated string
;---------------------------------
VGA_PRINT:
	PUSH EAX
	PUSH ESI

VGA_PRINT_FOR:
	LODSB
	OR AL, AL
	JZ VGA_PRINT_END

	CALL VGA_PUTCHAR
	JMP VGA_PRINT_FOR

VGA_PRINT_END:
	POP ESI
	POP EAX
	RET
;---------------------------------


;---------------------------------
; VGA_PRINTLN()
;
; DS:ESI = null-terminated string, followed by a newline
;---------------------------------
VGA_PRINTLN:
	PUSH EAX

VGA_PRINTLN_BEGIN:
	CALL VGA_PRINT
	MOV AL, 10
	CALL VGA_PUTCHAR

VGA_PRINTLN_END:
	POP EAX
	RET
;---------------------------------


;---------------------------------
; VGA_PRINTHEX()
;
; EAX = value
; ECX = number of hex digits to print (1..8), lowest digits of EAX
;---------------------------------
VGA_PRINTHEX:
	PUSH EAX
	PUSH EBX
	PUSH ECX
	PUSH EDX

VGA_PRINTHEX_BEGIN:
	MOV EDX, EAX
	MOV EBX, ECX

	MOV ECX, 8			; rotate the wanted digits to the top
	SUB ECX, EBX
	SHL ECX, 2
	ROL EDX, CL

	MOV ECX, EBX

VGA_PRINTHEX_FOR:
	ROL EDX, 4
	MOV AL, DL
	AND AL, 0x0F
	ADD AL, '0'
	CMP AL, '9'
	JBE VGA_PRINTHEX_DIGIT
	ADD AL, 'A' - '9' - 1

VGA_PRINTHEX_DIGIT:
	CALL VGA_PUTCHAR
	DEC ECX
	JNZ VGA_PRINTHEX_FOR

VGA_PRINTHEX_END:
	POP EDX
	POP ECX
	POP EBX
	POP EAX
	RET
;---------------------------------


;---------------------------------
; VGA_SCROLL()
;
; Move every line up by one and clear the bottom line
;---------------------------------
VGA_SCROLL:
	PUSH EAX
	PUSH ECX
	PUSH ESI
	PUSH EDI

VGA_SCROLL_BEGIN:
	CLD
	MOV ESI, VGA_TEXT_BASE + VGA_COLS * 2
	MOV EDI, VGA_TEXT_BASE
	MOV ECX, (VGA_COLS * (VGA_ROWS - 1) * 2) / 4
	REP MOVSD

	MOV AL, ' '
	MOV AH, [VGA_ATTR]
	MOV ECX, VGA_COLS
	REP STOSW

VGA_SCROLL_END:
	POP EDI
	POP ESI
	POP ECX
	POP EAX
	RET
;---------------------------------


;---------------------------------
; VGA_SET_HWCURSOR()
;
; Move the blinking hardware cursor to VGA_CURSOR
;---------------------------------
VGA_SET_HWCURSOR:
	PUSH EAX
	PUSH EBX
	PUSH EDX

VGA_SET_HWCURSOR_BEGIN:
	MOV EBX, [VGA_CURSOR]

	MOV DX, VGA_CRTC_INDEX
	MOV AL, 0x0F			; cursor location low
	OUT DX, AL
	MOV DX, VGA_CRTC_DATA
	MOV AL, BL
	OUT DX, AL

	MOV DX, VGA_CRTC_INDEX
	MOV AL, 0x0E			; cursor location high
	OUT DX, AL
	MOV DX, VGA_CRTC_DATA
	MOV AL, BH
	OUT DX, AL

VGA_SET_HWCURSOR_END:
	POP EDX
	POP EBX
	POP EAX
	RET
;---------------------------------


%endif
