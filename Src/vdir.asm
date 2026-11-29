;------------------------
;------------------------
; VDIR Prefix (S2)
;
; Directory table (FS_VDIR, see fs.inc). The root directory has no
; entry: its file table is always sector 3.
;------------------------

%include	"fs.inc"

istruc FS_VDIR
	at FS_VDIR.directory_count,	DB 2
iend

;	name	file table sector
FS_DIR	'bin',	4
FS_DIR	'mods',	5

times 512-($-$$)	DB 0
