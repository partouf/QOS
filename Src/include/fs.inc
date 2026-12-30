%ifndef _FS_INC_
%define _FS_INC_

;------------------------
; QOS filesystem: on-disk structures (see Docs/FileSys.txt).
; The C++ equivalents are in Src/cpp/include/qos/storage/fs.h; keep both in sync.
;
; Sector numbers (SECTOR_BOOT, SECTOR_VDIR, SECTOR_ROOT) are in
; globals.inc. Field offsets: FS_FILE_ENTRY.sector etc., sizes:
; FS_FILE_ENTRY_size etc.
;
; This file only defines symbols (no bytes), so it can be included
; anywhere, including the boot sector.
;------------------------

%define FS_NAME_LENGTH		12	; file names
%define FS_DIR_NAME_LENGTH	14	; directory names
%define FS_MAX_DIRECTORIES	25	; in the VDIR table, plus the root directory
%define FS_MAX_FILES		25	; per file table

; Attribute byte: flags (see qos/storage/fs.h), except the special value FS_ATTR_CORE
%define FS_ATTR_EXECUTABLE	0x01	; a program QKernel may run
%define FS_ATTR_MODULE		0x02	; a ring 0 module QKernel may load
; File entry clearance (qos/storage/fs.h: CLEARANCE_SYSTEM ... CLEARANCE_LOWEST)
%define FS_CLEARANCE_SYSTEM		0
%define FS_ATTR_CORE		0xFF	; QCore / QCore2: the only files the loaders accept (all bits)


; One directory in the VDIR table (sector 2)
struc FS_DIR_ENTRY
	.name:			resb FS_DIR_NAME_LENGTH
	.file_table_sector:	resw 1
	.options:		resb 4		; "extra options", unused
endstruc

; VDIR table header (sector 2)
struc FS_VDIR
	.directory_count:	resb 1
	.reserved:		resb 11
	.directories:				; FS_DIR_ENTRY records follow
endstruc

; One file in a file table
struc FS_FILE_ENTRY
	.name:			resb FS_NAME_LENGTH
	.attributes:		resb 1
	.sector:		resw 1		; first sector of the file
	.clearance:			resb 1		; the owning clearance: 0 system (the core files: FS_FILE leaves it 0) ... 9
	.size:			resd 1		; size in bytes
endstruc

; File table header (sector 3 for the root directory)
struc FS_FILE_TABLE
	.file_count:		resb 1		; in this sector
	.extended:		resb 1		; 1: next_sector is another file table of the directory
	.next_sector:		resw 1
	.reserved:		resb 8
	.files:					; FS_FILE_ENTRY records follow
endstruc


;------------------------
; Writing the root table's core files (root.asm); every other entry is
; written by tools/qosfs
;
;   FS_FILE 'name', attributes, sector, size
;
; istruc pads the name with zeros and fails if it is longer than 12 bytes.
;------------------------
%macro FS_FILE 4
	istruc FS_FILE_ENTRY
		at FS_FILE_ENTRY.name,		DB %1
		at FS_FILE_ENTRY.attributes,	DB %2
		at FS_FILE_ENTRY.sector,	DW %3
		at FS_FILE_ENTRY.size,		DD %4
	iend
%endmacro


%endif
