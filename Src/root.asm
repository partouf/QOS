;------------------------
;------------------------
; ROOT Directory Index Prefix (S3)
;
; File table of the root directory (FS_FILE_TABLE, see fs.inc).
; QCORE2_SECTOR, QCORE2_SECTORS and QCORE2_SIZE come from compile.sh,
; which measures stage 2 after linking it.
;------------------------

%include	"fs.inc"

%ifndef QCORE2_SECTORS
%error "QCORE2_* not defined: build with compile.sh"
%endif

istruc FS_FILE_TABLE
	at FS_FILE_TABLE.file_count,	DB 3
iend

;	name		attributes	sector		span		offset	size
FS_FILE	'LNK_BootSct_',	FS_ATTR_CORE,	6,		4,		0,	2048	; unused, from 2004
FS_FILE	'QCore',	FS_ATTR_CORE,	6,		2,		0,	1024	; stage 1 (corefile)
FS_FILE	'QCore2',	FS_ATTR_CORE,	QCORE2_SECTOR,	QCORE2_SECTORS,	0,	QCORE2_SIZE	; stage 2 (corestg2), loaded by stage 1


times 512-($-$$)	DB 0
