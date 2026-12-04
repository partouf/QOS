
%ifndef _GLOBALS_INC_
%define _GLOBALS_INC_
;---------------------------------


;---------------------------------
; defines / equs
;---------------------------------

%define	SECTOR_BOOT		1
%define SECTOR_VDIR	2
%define	SECTOR_ROOT		3


;---------------------------------
; 16bit Realmode addresses
;---------------------------------
%define SEGMENT_STAGE1		0x0000
%define OFFSET_STAGE1		0x0600
%define OFFSET_STAGE2		0x0A00	; QCore2 is loaded and runs here (Src/Root/corestg2.ld)
%define OFFSET_ROOTBUF		0x7E00	; root directory buffer, right after the boot sector

%define SEGMENT_STACK		0x9000
%define OFFSET_STACK		0x0000

%define SEGMENT_GDT		0x0000
%define OFFSET_GDT		0x0500	; free: BIOS data area ends at 0x4FF, kernel starts at 0x600

%define SEGMENT_IDT		0x0000
%define OFFSET_IDT		0x8000	; free memory above the boot sector, room for 256 gates (2KB)


;---------------------------------
; 32bit addresses
;---------------------------------
ADDR_SCREEN_SEGMENT:		DD 0x0000B800

ADDR_CLIPBOARD:		DD 0x00090000

ADDR_VSCREENS:		DD 0x00000E00
ADDR_MOUNTS:		DD 0x00000F00
ADDR_PROCESSES:		DD 0x00001000


;---------------------------------
; others
;---------------------------------
EMPTYSTR:	DB 0



;---------------------------------
%endif
