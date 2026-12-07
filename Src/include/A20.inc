
%ifndef _A20_INC_
%define _A20_INC_

; The A20 line on, in the order Linux uses (arch/x86/boot/a20.c): nothing
; if it already is (most firmware leaves it on), else the BIOS (INT 15h
; AX=2401h), else the keyboard controller (command D1h, output port DFh),
; else "fast A20" (port 92h bit 1; bit 0 would reset the machine, so it
; stays 0). Each step is checked: QEMU's SeaBIOS works with any of them,
; real machines not always (no or an emulated keyboard controller).
; Real mode, DS = 0.

;-------------------------------
SET_A20LINE:
	PUSH AX
	PUSH CX

	CALL A20_IS_ON
	JNZ SET_A20LINE_END

	MOV AX, 0x2401		; BIOS: enable A20
	INT 0x15
	CALL A20_IS_ON
	JNZ SET_A20LINE_END

	CLI
	XOR CX, CX
	CALL KEYB_WAIT_INPUT_EMPTY
	MOV AL, 0xD1		; write the output port
	OUT 0x64, AL
	CALL KEYB_WAIT_INPUT_EMPTY
	MOV AL, 0xDF		; A20 on
	OUT 0x60, AL
	CALL IO_DELAY
	CALL A20_IS_ON
	JNZ SET_A20LINE_END

	IN AL, 0x92		; fast A20
	OR AL, 0x02
	AND AL, 0xFE		; never the reset bit
	OUT 0x92, AL

SET_A20LINE_END:
	POP CX
	POP AX
	RET
;-------------------------------


;-------------------------------
; A20_IS_ON: ZF clear if A20 is on: 0000:0500 and FFFF:0510 (1MB higher)
; are different memory then. Changes AX.
A20_IS_ON:
	PUSH ES
	MOV AX, 0xFFFF
	MOV ES, AX
	MOV AL, [0x0500]	; keep 0000:0500
	PUSH AX
	MOV BYTE [0x0500], 0x00
	MOV BYTE [ES:0x0510], 0xFF
	CMP BYTE [0x0500], 0xFF	; the same byte: A20 off (ZF set)
	POP AX
	MOV [0x0500], AL	; 0000:0500 back (MOV keeps the flags)
	POP ES
	RET
;-------------------------------


;-------------------------------
; Wait until the keyboard controller takes input (status bit 1 clear), at
; most CX polls (CX = 0: 65536)
KEYB_WAIT_INPUT_EMPTY:
	PUSH AX
KEYB_WAIT_INPUT_EMPTY_BEGIN:
	IN AL, 0x64
	TEST AL, 0x02
	LOOPNZ KEYB_WAIT_INPUT_EMPTY_BEGIN
	POP AX
	RET
;-------------------------------


;-------------------------------
IO_DELAY:
	PUSH AX
	PUSH CX
	MOV CX, 0x14
IO_DELAY_BEGIN:
	OUT 0x00ED, AX
	LOOP IO_DELAY_BEGIN
	POP CX
	POP AX
	RET
;-------------------------------

%endif
