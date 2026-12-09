

;------------------------
;------------------------
; BOOTSECTOR (S1)
;------------------------

ORG 0x7C00				; MemAddr for BootSectors

%include	"fs.inc"			; symbols only, no bytes

JMP StartBoot				; Skip the data

;------------------------
;-- Data
;------------------------
MSG_LOAD:	DB 'Loading '
OSID:		DB 'QOS v0.1',0
CHECKSYS:	DB 'QCore',0,0,0, 0,0,0,0 ,FS_ATTR_CORE	; QCoreFile signature 12b + 1b
BOOTDRV:	DB 0
;------------------------

MSG_NOBOOT:		DB 'QCore not found...',0
MSG_LoadingCore:	DB 'Loading QCore...',0
MSG_SECTERR:		DB 'Error Copying Sector...',0

;------------------------

%include	"globals.inc"

%define _USE_PRINT_
%include	"display.inc"

%include 	"string.inc"

%include	"drive.inc"

;------------------------
StartBoot:
	; The BIOS jumps here as 0000:7C00 or as 07C0:0000, with DS and ES as
	; it likes (SeaBIOS happens to leave them 0, AMI doesn't): CS:IP to
	; 0000:7Cxx, which ORG 0x7C00 assumes, then DS and ES to 0
	JMP 0x0000:StartBootNormalized
StartBootNormalized:
	CLI			; Disable interrupts
		XOR AX, AX
		MOV DS, AX
		MOV ES, AX
		MOV AX, 0x9000		; Put stack at 0x90000
		MOV SS, AX		; StackSegment = 9000 and
		MOV SP, 0		; StackPointer = 0000 => Stack = 90000
	STI			; Enable interrupts

	MOV [BOOTDRV],DL	; Store bootdrive (set by bios in DL)


LoadRoot:
	MOV SI, MSG_LOAD	; Set SI to the LoadMessage
	CALL PRINTLN		; Show the Message

	MOV DX, SEGMENT_STAGE1
	MOV DS, DX
	MOV DX, OFFSET_STAGE1
	MOV DI, DX


	XOR DX, DX
	MOV DL, [BOOTDRV]

	MOV AX,1		; Sectors to read
	MOV CX,3		; Sector 3 (RootDir)


	CALL LOAD_SECTOR

	JC Error2

	JMP CHECKIT

ENDITALL:
	RET
;------------------------

;------------------------
Error:
	MOV SI, MSG_NOBOOT
	CALL PRINT
;------------------------
HANG:
	WAIT
	JMP HANG
Error2:
	MOV SI, MSG_SECTERR
	CALL PRINT
	JMP HANG

;------------------------
CHECKIT:
	MOV AX, SEGMENT_STAGE1
	MOV ES, AX
	MOV SI, OFFSET_STAGE1			; MEMAdr 0060:0000 = 0000:0600

	; Check if there are files in the root
	LODSB				; AL=[SI] INC SI
	OR AL, AL
	JZ Error			; AL=0? Error (no files)


	ADD SI, FS_FILE_TABLE.files - 1	; skip the rest of the header (LODSB read the count)


	MOV DI, CHECKSYS		; DI=CHECKSYS MEM Adr
	CHECKIT_FOREACHFILE:

		CALL MATCH_NAME_ATTR
		JNZ CHECKIT_FOUND

		ADD SI, FS_FILE_ENTRY_size

		DEC AL
		JNZ CHECKIT_FOREACHFILE

	CHECKIT_ENDFOREACHFILE:

	CHECKIT_NOTFOUND:
		JMP Error

	CHECKIT_FOUND:
		JMP LOADCORE
;------------------------



;------------------------
LOADCORE:
	PUSH SI
	MOV SI, MSG_LoadingCore
	CALL PRINTLN
	POP SI

	; assume SI points to File-ID
	MOV CX, [SI + FS_FILE_ENTRY.sector]	; CL = sector, CH = cylinder 0

	; sectors = (size + 511) / 512: QCore is below 64KB, so the low word
	; is enough, and the shift by 9 is AH shifted by 1
	MOV AX, [SI + FS_FILE_ENTRY.size]
	ADD AX, 511
	MOV BL, AH
	SHR BL, 1


	MOV AX, SEGMENT_STAGE1
	MOV DS, AX
	MOV AX, OFFSET_STAGE1
	MOV DI, AX

	XOR DX, DX
	MOV DL, [BOOTDRV]


	MOV AL, BL
	CALL LOAD_SECTOR


	;MOV [LOADCOREJUMP+1], DX	; set jump to 0x0060:begin
LOADQCore:
	WAIT			; Wait for something to make sure everything goes ok
	MOV AX, SEGMENT_STAGE1
	MOV DS, AX		; Set DestinationSegment to 60h
	MOV ES, AX		; Set ExtraSegment to 60h

LOADCOREJUMP:
	JMP SEGMENT_STAGE1:OFFSET_STAGE1	; Jump to the sector that was written to mem segment 60h
;------------------------


; Sector 0 has an MBR's layout (Docs/PartitionedDisk.md): this code in
; bytes 0-439 (NASM fails with a negative count if it grows past them),
; the disk signature (440-443), 0 (444-445), the partition table (446-509:
; four entries of 16 bytes), 0x55AA. The image leaves the signature and the
; table empty: they belong to a disk, written when one is made
; (tools/make_data_disk.sh: QOS's file system as entry 1, active, type
; 0x7F, sectors 1-65535, its whole reach; a FAT32 data partition after
; it), and updates of QOS keep them (tools/probe.py --flash writes from
; sector 1). The boot itself doesn't read the table: QOS's file system
; starts at sector 0, as always. Src/boot_legacy.asm is the layout before.
times 440-($-$$)	DB 0
DD 0			; the disk signature: the disk's
DW 0
times 64	DB 0	; the partition table: the disk's
DW 0xAA55
