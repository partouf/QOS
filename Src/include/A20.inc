
%ifndef _A20_INC_
%define _A20_INC_


;-------------------------------
SET_A20LINE:
	PUSH AX
	PUSH CX

SET_A20LINE_BEGIN:

	CLI
	XOR CX, CX


	CALL KEYB_WAIT_INPUT_EMPTY


	MOV AL, 0x00D1
	OUT 0x64, AL


	CALL KEYB_WAIT_INPUT_EMPTY


	MOV AL, 0x00DF
	OUT 0x60, AL


	CALL IO_DELAY


SET_A20LINE_END:
	POP CX
	POP AX

	RET
;-------------------------------



;-------------------------------
KEYB_WAIT_INPUT_EMPTY:
	PUSH AX

KEYB_WAIT_INPUT_EMPTY_BEGIN:

	IN AL, 0x64
	TEST AL, 0x02
	LOOPNZ KEYB_WAIT_INPUT_EMPTY_BEGIN

KEYB_WAIT_INPUT_EMPTY_END:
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

IO_DELAY_END:
	POP CX
	POP AX
	RET
;-------------------------------




%endif
