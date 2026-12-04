
ORG 0x0600

%include	"fs.inc"		; symbols only, no bytes

BEGIN:
JMP StartCore

;---------------------------------
KERNID:		DB 'QCore v0.1',0

CPU_HURAY:	DB 'Huray! 386 gevonden',0
CPU_ERROR:	DB 'Ey! Dit is geen 386!',0
CPU_NO686:	DB 'Needs an i686 CPU',0	; stage 2 and QKernel use cmov

A20MSG:		DB 'Setting A20 line...',0

STG2MSG:	DB 'Loading QCore2...',0
STG2ERR:	DB 'QCore2 not found or unreadable',0
STG2FILE:	DB 'QCore2',0,0, 0,0,0,0, FS_ATTR_CORE	; 12 byte name + attribute

BOOTDRV:	DB 0			; boot drive, passed in DL by the boot sector


%define _USE_PRINT_
; _USE_SHOWHEX_ left out to save space: define it again to use the
; commented-out SHOWHEX_BYTE calls below
%include	"display.inc"

%include	"globals.inc"

%include	"cmos.inc"

%include	"coregdt.inc"

%include	"A20.inc"

%include	"mem.inc"

%include	"string.inc"

%include	"drive.inc"

%include	"file.inc"

;---------------------------------


StartCore:
	MOV [BOOTDRV], DL	; boot sector jumps here with DL = boot drive

	;-------------------------------
;	CALL CLS

	MOV SI,KERNID
	CALL PRINTLN
	;-------------------------------


	;-------------------------------
	; load stage 2 (QCore2) to OFFSET_STAGE2
	MOV SI, STG2MSG
	CALL PRINTLN

	MOV SI, STG2FILE
	MOV DI, OFFSET_STAGE2
	MOV DL, [BOOTDRV]
	CALL LOAD_FILE
	JNC STG2_LOADED

	MOV SI, STG2ERR
	CALL PRINTLN
STG2_HANG:
	HLT
	JMP STG2_HANG

STG2_LOADED:
	;-------------------------------


	;-------------------------------
	; BaseMem low order byte
	MOV AL, 0x15
	CALL CMOS_READBYTE
;	CALL SHOWHEX_BYTE

	; BaseMem high order byte
	MOV AL, 0x16
	CALL CMOS_READBYTE
;	CALL SHOWHEX_BYTE

;	CALL PRINTCRLF
	;-------------------------------


	;-------------------------------
	CALL DETECT_CPU
	CALL PRINTCRLF
	;-------------------------------


	;-------------------------------
	MOV SI, A20MSG
	CALL PRINTLN

	CALL SET_A20LINE
	;-------------------------------



	MOV [GDT_INSTALL_END+1], WORD OFFSET_STAGE2
	MOV [GDT_INSTALL_END+3], WORD 0x0008



	CALL GDT_COPY_TO_LOW

	MOV DL, [BOOTDRV]	; stage 2 gets the boot drive in DL


	; Uiteraard werkt deze shit nog niet!
	; (bedoeling is GDT aanmaken en naar Protected Mode gaan)


	;-------------------------------
	GDT_INSTALL:
		CLI
	GDT_INSTALL_BEGIN:
		LGDT [GDTR]	; load general description table

		MOV AX, 8

		MOV GS, AX
		MOV DS, AX
		MOV ES, AX
		MOV FS, AX

		MOV EAX, CR0
		OR EAX, 1
		MOV CR0, EAX		; set PMode thingy


	GDT_INSTALL_END:
		JMP 0x0000:0x0000
	;-------------------------------


;-------------------
DETECT_CPU:
	PUSH EAX
	PUSH EDI
	PUSH ESI
	PUSH ES
	PUSH DS

DETECT_CPU_BEGIN:
	PUSHF

	XOR AH, AH
	PUSH AX
	POPF

	; Check for 8086/8088
	PUSHF
	POP AX
	AND AH, 0xF0
	CMP AH, 0xF0
	JE DETECT_CPU_NO386


	; Check for 286
	MOV AH, 0xF0
	PUSH AX
	POPF

	PUSHF
	POP AX
	AND AH, 0xF0
	JZ DETECT_CPU_NO386

	POPF

	MOV SI, CPU_HURAY
	CALL PRINTLN

	; The C++ code (stage 2, QKernel) is built for i686: it needs CPUID
	; (EFLAGS.ID, bit 21, can be toggled) reporting cmov (leaf 1, EDX
	; bit 15). This also guards the CPUID below.
	PUSHFD
	POP EAX
	MOV ECX, EAX
	XOR EAX, 1 << 21
	PUSH EAX
	POPFD
	PUSHFD
	POP EAX
	PUSH ECX
	POPFD
	XOR EAX, ECX
	BT EAX, 21
	JNC DETECT_CPU_NO686

	MOV EAX, 1
	CPUID
	BT EDX, 15
	JC DETECT_CPU_686

DETECT_CPU_NO686:
	MOV SI, CPU_NO686
	CALL PRINTLN
DETECT_CPU_HANG:
	HLT
	JMP DETECT_CPU_HANG

DETECT_CPU_686:

	; 32Bit code !!!!

	MOV EAX, DWORD [ADDR_CLIPBOARD]
	CALL MEMADDR_32BIT_TO_DEST

	XOR EAX, EAX
	CPUID

	MOV [DS:EDI], EBX
	MOV [DS:EDI+4], EDX
	MOV [DS:EDI+8], ECX
	; end 32Bit code


	MOV EAX, DWORD [ADDR_CLIPBOARD]
	CALL MEMADDR_32BIT_TO_SRC
	CALL PRINT

	JMP DETECT_CPU_END

DETECT_CPU_NO386:
	MOV SI, CPU_ERROR
	CALL PRINTLN

DETECT_CPU_END:
	POP DS
	POP ES
	POP ESI
	POP EDI
	POP EAX

	RET
;-------------------



;-------------------
times 1024-($-$$)	DB 0
