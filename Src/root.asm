;------------------------
;------------------------
; ROOT Directory Index Prefix (S3)
;
; File table of the root directory (FS_FILE_TABLE, see fs.inc): only the
; core files; compile.sh adds every other file and directory afterwards
; with tools/qosfs. QCORE_SECTOR, QCORE2_* and QKERNEL_* (sector, sectors,
; size) come from compile.sh, which measures the files after linking them.
; The core files must stay in the root: the boot sector and stage 1 only
; search here.
;------------------------

%include	"fs.inc"

%ifndef QKERNEL_SIZE
%error "QCORE_SECTOR / QCORE2_* / QKERNEL_* not defined: build with compile.sh"
%endif

istruc FS_FILE_TABLE
	at FS_FILE_TABLE.file_count,	DB 3
iend

;	name		attributes	sector		span		offset	size
FS_FILE	'QCore',	FS_ATTR_CORE,	QCORE_SECTOR,	2,		0,	1024	; stage 1 (corefile)
FS_FILE	'QCore2',	FS_ATTR_CORE,	QCORE2_SECTOR,	QCORE2_SECTORS,	0,	QCORE2_SIZE	; stage 2 (corestg2), loaded by stage 1
FS_FILE	'QKernel',	FS_ATTR_CORE,	QKERNEL_SECTOR,	QKERNEL_SECTORS, 0,	QKERNEL_SIZE	; loaded by stage 2


times 512-($-$$)	DB 0
