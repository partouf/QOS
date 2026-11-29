;------------------------
;------------------------
; ROOT Directory Index Prefix (S3)
;
; File table of the root directory (FS_FILE_TABLE, see fs.inc).
; QCORE2_* and QKERNEL_* (sector, sectors, size) come from compile.sh,
; which measures stage 2 and QKernel after linking them.
;------------------------

%include	"fs.inc"

%ifndef QKERNEL_SECTORS
%error "QCORE2_* / QKERNEL_* not defined: build with compile.sh"
%endif

istruc FS_FILE_TABLE
	at FS_FILE_TABLE.file_count,	DB 4
iend

;	name		attributes	sector		span		offset	size
FS_FILE	'LNK_BootSct_',	FS_ATTR_CORE,	6,		4,		0,	2048	; unused, from 2004
FS_FILE	'QCore',	FS_ATTR_CORE,	6,		2,		0,	1024	; stage 1 (corefile)
FS_FILE	'QCore2',	FS_ATTR_CORE,	QCORE2_SECTOR,	QCORE2_SECTORS,	0,	QCORE2_SIZE	; stage 2 (corestg2), loaded by stage 1
FS_FILE	'QKernel',	FS_ATTR_CORE,	QKERNEL_SECTOR,	QKERNEL_SECTORS, 0,	QKERNEL_SIZE	; loaded by stage 2


times 512-($-$$)	DB 0
