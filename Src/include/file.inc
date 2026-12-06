%ifndef _FILE_INC_
%define _FILE_INC_

;------------------------
; QOS filesystem access (real mode, BIOS), see Docs/FileSys.txt
;
; Requires: drive.inc, string.inc, globals.inc
;------------------------

%include	"fs.inc"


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
	MOV DI, SI			; DI = name to look for (MATCH_NAME_ATTR compares [SI] with [DI])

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
	MOV AL, [SI + FS_FILE_TABLE.file_count]
	OR AL, AL
	JZ LOAD_FILE_ERROR
	ADD SI, FS_FILE_TABLE.files

LOAD_FILE_FOR:
	CALL MATCH_NAME_ATTR			; ZF = 0 when name and attribute match
	JNZ LOAD_FILE_FOUND
	ADD SI, FS_FILE_ENTRY_size
	DEC AL
	JNZ LOAD_FILE_FOR
	JMP LOAD_FILE_ERROR

LOAD_FILE_FOUND:
	MOV CX, [SI + FS_FILE_ENTRY.sector]	; CL = sector, CH = cylinder 0
	; sectors = (size + 511) / 512 (the file is below 64KB: the low word)
	MOV AX, [SI + FS_FILE_ENTRY.size]
	ADD AX, 511
	MOV AL, AH
	SHR AL, 1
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
