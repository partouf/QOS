%ifndef _FILE_INC_
%define _FILE_INC_

;------------------------
; QOS filesystem access (real mode, BIOS), see Docs/FileSys.txt
;
; Requires: drive.inc, string.inc, globals.inc
;------------------------

%define FILE_ENTRY_SIZE		20	; name 12, attribute 1, sector 2, span 1, begin 2, length 2
%define FILE_ENTRY_SECTOR	13
%define FILE_ENTRY_SPAN		15
%define FILE_TABLE_HEADER	12	; file count 1, other 11


;------------------------
; LOAD_FILE()
;
; Loads a file from the root directory.
;
; DS:SI = 12 byte file name followed by the attribute byte
; DS:DI = destination buffer
; DL    = drive
;
; Returns CF set when the file is not found or can't be read.
;
; Reads the root directory (sector SECTOR_ROOT) to OFFSET_ROOTBUF.
; Like the boot sector, the file is read with one BIOS call on
; cylinder 0, head 0: it has to lie within sectors 1..18.
;------------------------
LOAD_FILE:
	PUSH AX
	PUSH BX
	PUSH CX
	PUSH DX
	PUSH SI
	PUSH DI

LOAD_FILE_BEGIN:
	MOV BX, DI			; keep the destination
	MOV DI, SI			; DI = name to look for (CMPSTR compares [SI] with [DI])

	; read the root directory
	PUSH DI
	MOV DI, OFFSET_ROOTBUF
	MOV AL, 1
	MOV CX, SECTOR_ROOT		; CL = sector, CH = cylinder 0
	XOR DH, DH			; head 0
	CALL LOAD_SECTOR
	POP DI
	JC LOAD_FILE_ERROR

	; search the file table
	MOV SI, OFFSET_ROOTBUF
	MOV AL, [SI]			; number of files
	OR AL, AL
	JZ LOAD_FILE_ERROR
	ADD SI, FILE_TABLE_HEADER

LOAD_FILE_FOR:
	CALL CMPSTR			; ZF = 0 when name and attribute match
	JNZ LOAD_FILE_FOUND
	ADD SI, FILE_ENTRY_SIZE
	DEC AL
	JNZ LOAD_FILE_FOR
	JMP LOAD_FILE_ERROR

LOAD_FILE_FOUND:
	MOV CX, [SI + FILE_ENTRY_SECTOR]	; CL = sector, CH = cylinder 0
	MOV AL, [SI + FILE_ENTRY_SPAN]
	MOV DI, BX
	XOR DH, DH			; head 0
	CALL LOAD_SECTOR
	JC LOAD_FILE_ERROR

	CLC
	JMP LOAD_FILE_END

LOAD_FILE_ERROR:
	STC

LOAD_FILE_END:
	POP DI
	POP SI
	POP DX
	POP CX
	POP BX
	POP AX
	RET
;------------------------


%endif
