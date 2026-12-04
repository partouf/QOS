%ifndef _STRING_INC_
%define _STRING_INC_


;------------------------
; MATCH_NAME_ATTR: compare a file entry's 12-byte name and its attribute
; byte (13 bytes) at DS:SI with those at DS:DI.
; Out: ZF = 0 (NZ) when all 13 bytes match, ZF = 1 when they don't (the
; reverse of CMP). Saves every register it uses.
MATCH_NAME_ATTR:
	PUSH AX
	PUSH CX
	PUSH DI
	PUSH SI

MATCH_NAME_ATTR_BEGIN:
	XOR CX, CX			; CX=0

	MATCH_NAME_ATTR_FOR:

		LODSB			; AL=[SI] INC SI
		MOV AH, [DI]
		CMP AL, AH
		JNE MATCH_NAME_ATTR_MISMATCH	; IF AL!=[DI] ERROR

		INC CX			; CX++
		INC DI			; DI++
		CMP CX, 13
		JNE MATCH_NAME_ATTR_FOR		; IF CX!=13 MATCH_NAME_ATTR_BEGIN

	MATCH_NAME_ATTR_FOREND:

	XOR CX, CX
	INC CX		; unset zero flag
	JMP MATCH_NAME_ATTR_END

MATCH_NAME_ATTR_MISMATCH:
	XOR CX, CX	; set zero flag

MATCH_NAME_ATTR_END:
	POP SI
	POP DI
	POP CX
	POP AX
	RET
;------------------------


%endif
