;------------------------
;------------------------
; ROOT Directory Index Prefix (S3)
;
; File table of the root directory (FS_FILE_TABLE, see fs.inc).
; QCORE2_*, QKERNEL_*, HELLO_*, TESTMOD_*, FSMOD_*, ATAMOD_*, LS_*, MOTD_* and MOTDTXT_* (sector, sectors, size) come from
; compile.sh, which measures the files after linking them.
;------------------------

%include	"fs.inc"

%ifndef MOTDTXT_SECTORS
%error "QCORE2_* / QKERNEL_* / HELLO_* / TESTMOD_* / FSMOD_* / ATAMOD_* / LS_* / MOTD_* / MOTDTXT_* not defined: build with compile.sh"
%endif

istruc FS_FILE_TABLE
	at FS_FILE_TABLE.file_count,	DB 11
iend

;	name		attributes	sector		span		offset	size
FS_FILE	'LNK_BootSct_',	FS_ATTR_CORE,	6,		4,		0,	2048	; unused, from 2004
FS_FILE	'QCore',	FS_ATTR_CORE,	6,		2,		0,	1024	; stage 1 (corefile)
FS_FILE	'QCore2',	FS_ATTR_CORE,	QCORE2_SECTOR,	QCORE2_SECTORS,	0,	QCORE2_SIZE	; stage 2 (corestg2), loaded by stage 1
FS_FILE	'QKernel',	FS_ATTR_CORE,	QKERNEL_SECTOR,	QKERNEL_SECTORS, 0,	QKERNEL_SIZE	; loaded by stage 2
FS_FILE	'Hello',	FS_ATTR_EXECUTABLE, HELLO_SECTOR,	HELLO_SECTORS,	0,	HELLO_SIZE	; user program (ELF), loaded by stage 2
FS_FILE	'testmod',	0,		TESTMOD_SECTOR,	TESTMOD_SECTORS, 0,	TESTMOD_SIZE	; ring 0 module (PIE), loaded by stage 2
FS_FILE	'fs',		0,		FSMOD_SECTOR,	FSMOD_SECTORS,	0,	FSMOD_SIZE	; ring 0 module (PIE), loaded by stage 2
FS_FILE	'ata',		0,		ATAMOD_SECTOR,	ATAMOD_SECTORS,	0,	ATAMOD_SIZE	; ring 0 module (PIE), loaded by stage 2
FS_FILE	'ls',		FS_ATTR_EXECUTABLE, LS_SECTOR,	LS_SECTORS,	0,	LS_SIZE	; user program (ELF), loaded by stage 2
FS_FILE	'motd',		FS_ATTR_EXECUTABLE, MOTD_SECTOR, MOTD_SECTORS,	0,	MOTD_SIZE	; user program (ELF), loaded by stage 2
FS_FILE	'motd.txt',	0,		MOTDTXT_SECTOR,	MOTDTXT_SECTORS, 0,	MOTDTXT_SIZE	; text, read by motd; loaded by stage 2


times 512-($-$$)	DB 0
